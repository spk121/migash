#ifdef HAVE_CONFIG_H
#include "config.h"
#endif
#ifdef _MSC_VER
#endif

#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef MIGA_POSIX_API
#include <limits.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#ifdef MIGA_UCRT_API
#if defined(_WIN64)
#define _AMD64_
#elif defined(_WIN32)
#define _X86_
#endif
#include <handleapi.h>
#include <process.h>
#include <processthreadsapi.h>
#endif

#include "exec_command.h"
#include "miga/frame.h"

#include "ast.h"
// #include "builtins.h"
#include "builtin_store.h"
#include "miga/exec.h"
#include "exec_frame.h"
#include "exec_frame_expander.h"
#include "exec_frame_policy.h"
#include "exec_redirect.h"
#include "exec_types_internal.h"
#include "func_store.h"
#include "job_store.h"
#include "logging.h"
#include "miga/strlist.h"
#include "miga/string_t.h"
#include "token.h"
#include "trap_store.h"
#include "variable_store.h"
#include "lib.h"
#include "miga/xalloc.h"



/* ============================================================================
 * Helper Functions
 * ============================================================================ */

/**
 * Populate special shell variables into a variable store.
 * Populates $?, $!, $$, $_, $- from frame state.
 */
#if !defined(MIGA_POSIX_API) && !defined(MIGA_UCRT_API)
/* Append one argument to a system(3) command line, quoted for the command
 * processor: single quotes for a POSIX sh (where ' is written '\''), double
 * quotes for cmd.exe. A word of safe characters is appended as it is. */
static void append_system_quoted(string_t *cmdline, const string_t *word)
{
    const char *w = string_cstr(word);
    bool safe = *w != '\0';
    for (const char *p = w; *p && safe; p++)
    {
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') ||
              *p == '/' || *p == '.' || *p == '_' || *p == '-' || *p == '+' || *p == ':' ||
              *p == '=' || *p == ',' || *p == '@' || *p == '%'))
            safe = false;
    }
    if (safe)
    {
        string_append(cmdline, word);
        return;
    }
#if defined(_WIN32)
    string_append_char(cmdline, '"');
    for (const char *p = w; *p; p++)
    {
        if (*p == '"')
            string_append_cstr(cmdline, "\\\"");
        else
            string_append_char(cmdline, *p);
    }
    string_append_char(cmdline, '"');
#else
    string_append_char(cmdline, '\'');
    for (const char *p = w; *p; p++)
    {
        if (*p == '\'')
            string_append_cstr(cmdline, "'\\''");
        else
            string_append_char(cmdline, *p);
    }
    string_append_char(cmdline, '\'');
#endif
}
#endif


/* An expansion error (set -u, ${var:?word}) aborts the command: the message
 * is already on the executor. Status 2 like dash; a shell error so that a
 * non-interactive shell stops (XCU 2.8.1). */
static bool take_expansion_error(miga_frame_t *frame)
{
    if (!frame->executor->expansion_error)
        return false;
    frame->executor->expansion_error = false;
    return true;
}

/* set -x: write PS4 and the command to standard error after expansion */
static void xtrace_words(miga_frame_t *frame, const strlist_t *assignments_text,
                         const strlist_t *words)
{
    if (!frame->opt_flags || !frame->opt_flags->xtrace)
        return;
    string_t *ps4 = frame_has_variable_cstr(frame, "PS4") ? frame_get_variable_cstr(frame, "PS4")
                                                           : string_create_from_cstr("+ ");
    fflush(stdout);
    fputs(string_cstr(ps4), stderr);
    string_destroy(&ps4);
    bool first = true;
    for (int i = 0; assignments_text && i < strlist_size(assignments_text); i++)
    {
        fprintf(stderr, "%s%s", first ? "" : " ", string_cstr(strlist_at(assignments_text, i)));
        first = false;
    }
    for (int i = 0; words && i < strlist_size(words); i++)
    {
        fprintf(stderr, "%s%s", first ? "" : " ", string_cstr(strlist_at(words, i)));
        first = false;
    }
    fputc('\n', stderr);
    fflush(stderr);
}

static void populate_special_variables(variable_store_t *store, const miga_frame_t *frame)
{
    Expects_not_null(store);
    Expects_not_null(frame);
    Expects_not_null(frame->executor);

    const miga_exec_t *ex = frame->executor;
    char buf[32];

    /* $? - last exit status from frame */
    snprintf(buf, sizeof(buf), "%d", frame->last_exit_status);
    variable_store_add_cstr(store, "?", buf, false, false);

    /* $! - last background PID (shell-wide) */
    if (ex->last_background_pid_set)
    {
        snprintf(buf, sizeof(buf), "%d", ex->last_background_pid);
        variable_store_add_cstr(store, "!", buf, false, false);
    }

    /* $$ - shell PID from executor (singleton) */
    if (ex->shell_pid_valid)
    {
        snprintf(buf, sizeof(buf), "%d", ex->shell_pid);
        variable_store_add_cstr(store, "$", buf, false, false);
    }

    /* $_ - last argument from executor */
    if (ex->last_argument_set)
    {
        variable_store_add_cstr(store, "_", string_cstr(ex->last_argument), false, false);
    }

    /* $- - option flags from frame */
    if (frame->opt_flags)
    {
        char flags[16] = {0};
        int idx = 0;

        if (frame->opt_flags->allexport)
            flags[idx++] = 'a';
        if (frame->opt_flags->errexit)
            flags[idx++] = 'e';
        if (frame->opt_flags->noclobber)
            flags[idx++] = 'C';
        if (frame->opt_flags->noglob)
            flags[idx++] = 'f';
        if (frame->opt_flags->noexec)
            flags[idx++] = 'n';
        if (frame->opt_flags->nounset)
            flags[idx++] = 'u';
        if (frame->opt_flags->verbose)
            flags[idx++] = 'v';
        if (frame->opt_flags->xtrace)
            flags[idx++] = 'x';
        if (ex->is_interactive)
            flags[idx++] = 'i';

        flags[idx] = '\0';
        variable_store_add_cstr(store, "-", flags, false, false);
    }
}

/**
 * Build a temporary variable store for a simple command:
 *   - copies all variables from frame->variables
 *   - populates special vars ($?, $!, $$, $_, $-)
 *   - overlays assignment words from the command with expanded RHS
 */
static variable_store_t *build_temp_store_for_siple_command(miga_frame_t *frame,
                                                            const ast_node_t *node)
{
    Expects_not_null(frame);
    Expects_not_null(node);
    Expects_eq(node->type, AST_SIMPLE_COMMAND);

    variable_store_t *temp = variable_store_create();
    variable_store_copy_all(temp, frame->variables);
    populate_special_variables(temp, frame);

    token_list_t *assignments = node->data.simple_command.assignments;
    if (assignments)
    {
        for (int i = 0; i < token_list_size(assignments); i++)
        {
            const token_t *tok = token_list_get(assignments, i);
            string_t *value = expand_assignment_value(frame, tok);

            var_store_error_t err =
                variable_store_add(temp, tok->assignment_name, value, true, false);
            string_destroy(&value);

            if (err != VAR_STORE_ERROR_NONE)
            {
                log_warn("Failed to add variable '%s' to temporary variable store",
                         string_cstr(tok->assignment_name));
            }
        }
    }

    return temp;
}


/* Report a failed variable assignment. */
static void set_assignment_error(miga_exec_t *executor, const string_t *name, var_store_error_t err)
{
    if (err == VAR_STORE_ERROR_READ_ONLY)
        exec_set_error_printf(executor, "%s: is read only", string_cstr(name));
    else
        exec_set_error_printf(executor, "%s: cannot assign variable (error %d)", string_cstr(name),
                              err);
}

/**
 * Apply prefix assignments to the shell's variable store.
 * Used for special builtins where POSIX requires assignments to persist.
 *
 * This gets called when the executor is executing a special builtin command,
 * and when it's variable store is the shell's temp store for that command.
 * So we apply the assignments to both the temp store and the shell's main store.
 *
 */
static miga_exec_status_t apply_prefix_assignments(miga_frame_t *frame, variable_store_t *main_store,
                                              const ast_node_t *node)
{
    Expects_not_null(frame);
    Expects_not_null(node);
    Expects_eq(node->type, AST_SIMPLE_COMMAND);

    miga_exec_t *executor = frame->executor;
    const token_list_t *assignments = node->data.simple_command.assignments;
    if (!assignments)
        return MIGA_EXEC_STATUS_OK;

    for (int i = 0; i < token_list_size(assignments); i++)
    {
        const token_t *tok = token_list_get(assignments, i);
        string_t *value = expand_assignment_value(frame, tok);
        bool export_it = (frame->opt_flags && frame->opt_flags->allexport) ||
                         variable_store_is_exported(frame->variables, tok->assignment_name);
        var_store_error_t err =
            variable_store_add(frame->variables, tok->assignment_name, value, export_it, false);

        if (err != VAR_STORE_ERROR_NONE)
        {
            set_assignment_error(executor, tok->assignment_name, err);
            string_destroy(&value);
            return MIGA_EXEC_STATUS_ERROR;
        }
        /* If we get here, the variable name and value must have been valid, so no need
         * for error checking */
        variable_store_add(main_store, tok->assignment_name, value, export_it, false);
        string_destroy(&value);
    }

    return MIGA_EXEC_STATUS_OK;
}

/* ============================================================================
 * Builtin diagnostics
 * ============================================================================ */

/**
 * Builtins report usage and runtime errors through frame_set_error_printf(),
 * which only records the message on the executor. Print it to stderr now
 * (POSIX utilities write diagnostics to standard error) and clear it, so that
 * it is not mistaken later for a fatal shell error.
 */
static void report_builtin_error(miga_frame_t *frame, int exit_status)
{
    if (exit_status == 0 || !frame_has_error(frame))
    {
        if (frame_has_error(frame))
            frame_clear_error(frame);
        return;
    }
    const string_t *msg = frame_get_error_message(frame);
    fflush(builtin_stdout(frame));
    fprintf(builtin_stderr(frame), "%s\n", string_cstr(msg));
    frame_clear_error(frame);
}

/* ============================================================================
 * Temporary prefix assignments (regular builtins and functions)
 * ============================================================================ */

typedef struct
{
    string_t *name;
    string_t *old_value; /* NULL if the variable did not exist */
    bool existed;
    bool was_exported;
} saved_var_t;

typedef struct
{
    saved_var_t *items;
    int count;
} assignment_backup_t;

/**
 * Apply the command's prefix assignments to the frame's variable store for the
 * duration of the command, remembering the previous state so that
 * restore_prefix_assignments() can undo them. The variables are exported while
 * the command runs, as POSIX requires for the command's environment.
 */
static miga_exec_status_t apply_prefix_assignments_temporarily(miga_frame_t *frame,
                                                               const ast_node_t *node,
                                                               assignment_backup_t *backup)
{
    const token_list_t *assignments = node->data.simple_command.assignments;
    int n = assignments ? token_list_size(assignments) : 0;
    backup->items = n > 0 ? xcalloc((size_t)n, sizeof(saved_var_t)) : NULL;
    backup->count = 0;

    for (int i = 0; i < n; i++)
    {
        const token_t *tok = token_list_get(assignments, i);
        saved_var_t *sv = &backup->items[backup->count];
        sv->name = string_create_from(tok->assignment_name);
        sv->existed = variable_store_has_name(frame->variables, sv->name);
        if (sv->existed)
        {
            sv->old_value = string_create_from(variable_store_get_value(frame->variables, sv->name));
            sv->was_exported = variable_store_is_exported(frame->variables, sv->name);
        }
        backup->count++;

        string_t *value = expand_assignment_value(frame, tok);
        if (!value)
        {
            exec_set_error_cstr(frame->executor, "assignment expansion failed");
            return MIGA_EXEC_STATUS_ERROR;
        }
        var_store_error_t err = variable_store_add(frame->variables, sv->name, value, true, false);
        string_destroy(&value);
        if (err != VAR_STORE_ERROR_NONE)
        {
            set_assignment_error(frame->executor, sv->name, err);
            return MIGA_EXEC_STATUS_ERROR;
        }
    }
    return MIGA_EXEC_STATUS_OK;
}

static void restore_prefix_assignments(miga_frame_t *frame, assignment_backup_t *backup)
{
    for (int i = backup->count - 1; i >= 0; i--)
    {
        saved_var_t *sv = &backup->items[i];
        if (sv->existed)
            variable_store_add(frame->variables, sv->name, sv->old_value, sv->was_exported, false);
        else
            variable_store_remove(frame->variables, sv->name);
        string_destroy(&sv->name);
        if (sv->old_value)
            string_destroy(&sv->old_value);
    }
    xfree(backup->items);
    backup->items = NULL;
    backup->count = 0;
}

/* ============================================================================
 * Simple Command Execution
 * ============================================================================ */
#ifdef MIGA_POSIX_API
/* XCU 2.9.1.4: a file that execve() rejects with ENOEXEC (no #! line) is run
 * as a shell script, as if by a new shell with the arguments as its
 * positional parameters. This runs in the child forked for the command, so
 * read and run the file here and exit with its status. */
static void exec_child_run_script(miga_frame_t *frame, const char *path, char *const argv[])
{
    FILE *fp = fopen(path, "r");
    if (!fp)
    {
        fprintf(stderr, "%s: %s\n", path, strerror(errno));
        _exit(126);
    }
    strlist_t *params = strlist_create();
    for (int i = 1; argv[i]; i++)
    {
        string_t *arg = string_create_from_cstr(argv[i]);
        strlist_move_push_back(params, &arg);
    }
    frame_replace_positional_params(frame, params);
    strlist_destroy(&params);
    frame_set_arg0_cstr(frame, path);

    miga_exec_status_t st = exec_execute_stream_once(frame->executor, fp);
    fclose(fp);
    int status = frame->executor->last_exit_status;
    if (st == MIGA_EXEC_STATUS_ERROR)
    {
        const char *err = exec_get_error_cstr(frame->executor);
        if (err && err[0])
            fprintf(stderr, "%s: %s\n", path, err);
        if (status == 0)
            status = 2;
    }
    fflush(stdout);
    fflush(stderr);
    _exit(status);
}
#endif

#ifdef MIGA_POSIX_API
int exec_command_replace(miga_frame_t *frame, const char *cmd_name, char *const argv[],
                         char *const *envp, const char *search_path)
{
    /* PATH unset: the search is implementation-defined (XCU 2.9.1.4); use
     * the same default path as command -v and type, so that what they report
     * is what runs */
    char default_path_buf[1024];
    if (!search_path)
        search_path = lib_default_path(default_path_buf, sizeof default_path_buf);
    if (search_path)
        setenv("PATH", search_path, 1);
#if defined(HAVE_EXECVPE)
    execvpe(cmd_name, argv, envp);
    const char *path_env = search_path;
#else
    /* Manual PATH search fallback if execvpe is not available */
    const char *path_env = search_path;
    if (path_env && strchr(cmd_name, '/') == NULL)
    {
        /* Try each PATH entry in turn; an empty entry (PATH=, a leading,
         * trailing or doubled ':') is the current directory. A file that
         * exists but cannot be executed is remembered (status 126) while the
         * search goes on. */
        string_t *fullpath_str = string_create();
        string_t *unexecutable = NULL;
        int unexecutable_errno = 0;
        const char *entry = path_env;
        for (;;)
        {
            const char *colon = strchr(entry, ':');
            int len = colon ? (int)(colon - entry) : (int)strlen(entry);
            string_clear(fullpath_str);
            if (len == 0)
                string_append_cstr(fullpath_str, ".");
            else
                string_append_data(fullpath_str, entry, len);
            string_append_cstr(fullpath_str, "/");
            string_append_cstr(fullpath_str, cmd_name);
            execve(string_cstr(fullpath_str), argv, envp);
            if (errno == ENOEXEC)
                exec_child_run_script(frame, string_cstr(fullpath_str), argv);
            if (errno != ENOENT && errno != ENOTDIR && !unexecutable)
            {
                unexecutable = string_create_from(fullpath_str);
                unexecutable_errno = errno;
            }
            if (!colon)
                break;
            entry = colon + 1;
        }
        string_destroy(&fullpath_str);
        if (unexecutable)
        {
            fprintf(stderr, "%s: %s\n", string_cstr(unexecutable), strerror(unexecutable_errno));
            string_destroy(&unexecutable);
            return 126; // found but cannot execute (permission, format, etc.)
        }
        fprintf(stderr, "%s: command not found\n", cmd_name);
        return 127;
    }
    execve(cmd_name, argv, envp);
    if (errno == ENOEXEC)
        exec_child_run_script(frame, cmd_name, argv);
#endif
    /* Either a path with '/' failed, or the PATH search was exhausted */
    if (errno == ENOENT || (strchr(cmd_name, '/') == NULL && path_env == NULL))
    {
        fprintf(stderr, "%s: command not found\n", cmd_name);
        return 127;
    }
    /* Found but cannot be executed */
    fprintf(stderr, "%s: %s\n", cmd_name, strerror(errno));
    return 126;
}
#endif

exec_frame_execute_result_t exec_frame_execute_simple_command_impl(miga_frame_t *frame,
                                                                   const ast_node_t *node)
{
    Expects_not_null(frame);
    Expects_not_null(node);
    Expects_eq(node->type, AST_SIMPLE_COMMAND);

    miga_exec_t *executor = frame->executor;
    miga_exec_status_t status = MIGA_EXEC_STATUS_OK;
    /* Taken before any expansion, so a command substitution's child does
     * not inherit it */
    bool exec_in_place = executor->exec_in_place_pending;
    executor->exec_in_place_pending = false;

    const token_list_t *word_tokens = node->data.simple_command.words;
    const token_list_t *assign_tokens = node->data.simple_command.assignments;
    const ast_node_list_t *redirs = node->data.simple_command.redirections;

    bool has_words = (word_tokens && token_list_size(word_tokens) > 0);

    /* Assignment-only command (no words, no redirs). The lowering step always
     * allocates a redirection list, so test its size, not just the pointer. */
    bool has_redirs = (redirs && ast_node_list_size(redirs) > 0);
    if (!has_words && !has_redirs)
    {
        /* With no command name the exit status is that of the last command
         * substitution performed, or 0. record_subst_status() stores it on
         * the frame while the values are expanded and marks it valid; until
         * then $? in the values must still see the previous status. */
        frame->subst_status_valid = false;
        executor->expansion_error = false;
        strlist_t *traced = NULL;
        if (assign_tokens)
        {
            for (int i = 0; i < token_list_size(assign_tokens); i++)
            {
                const token_t *tok = token_list_get(assign_tokens, i);
                string_t *value = expand_assignment_value(frame, tok);
                if (!value || take_expansion_error(frame))
                {
                    if (value)
                        string_destroy(&value);
                    if (traced)
                        strlist_destroy(&traced);
                    if (!exec_get_error_cstr(executor))
                        exec_set_error_cstr(executor, "assignment expansion failed");
                    return (exec_frame_execute_result_t){.status = MIGA_EXEC_STATUS_ERROR,
                                                         .has_exit_status = true,
                                                         .exit_status = 2};
                }
                if (frame->opt_flags && frame->opt_flags->xtrace)
                {
                    if (!traced)
                        traced = strlist_create();
                    string_t *t = string_create_from(tok->assignment_name);
                    string_append_char(t, '=');
                    string_append(t, value);
                    strlist_move_push_back(traced, &t);
                }

                /* An exported variable stays exported; with set -a every
                 * assigned variable is exported */
                bool export_it = (frame->opt_flags && frame->opt_flags->allexport) ||
                                 variable_store_is_exported(frame->variables, tok->assignment_name);
                var_store_error_t err =
                    variable_store_add(frame->variables, tok->assignment_name, value, export_it, false);
                string_destroy(&value);

                if (err != VAR_STORE_ERROR_NONE)
                {
                    set_assignment_error(executor, tok->assignment_name, err);
                    return (exec_frame_execute_result_t){.status = MIGA_EXEC_STATUS_ERROR};
                }
            }
        }

        if (traced)
        {
            xtrace_words(frame, traced, NULL);
            strlist_destroy(&traced);
        }
        int assign_status = frame->subst_status_valid ? frame->last_exit_status : 0;
        frame->subst_status_valid = false;
        return (exec_frame_execute_result_t){.status = MIGA_EXEC_STATUS_OK,
                                             .has_exit_status = true,
                                             .exit_status = assign_status};
    }

    int cmd_exit_status = 0;

    /* Prefix assignments applied for the duration of a regular builtin or a
     * function call (restored at done_execution). */
    assignment_backup_t assignment_backup = {0};
    /* Variable store used to build the environment of an external command. */
    variable_store_t *env_store = NULL;

    /* Convert AST redirections early */
    exec_redirections_t *runtime_redirs = NULL;
    if (redirs && ast_node_list_size(redirs) > 0)
    {
        runtime_redirs = exec_redirections_create_from_ast_nodes(frame, redirs);
        if (!runtime_redirs)
        {
            status = MIGA_EXEC_STATUS_ERROR;
            cmd_exit_status = 1;
            goto out_restore_vars;
        }
    }
    if (!runtime_redirs)
        runtime_redirs = exec_redirections_create();

    /* Expand command words. With no command name the exit status is that of
     * the last command substitution, which record_subst_status() notes. */
    frame->subst_status_valid = false;
    executor->expansion_error = false;
    strlist_t *expanded_words =
        has_words ? expand_words(frame, word_tokens) : strlist_create();
    if (has_words && !expanded_words)
    {
        status = MIGA_EXEC_STATUS_ERROR;
        cmd_exit_status = 1;
        goto out_destroy_redirs;
    }
    if (take_expansion_error(frame))
    {
        /* set -u / ${var:?}: the command is not run; the shell error stops a
         * non-interactive shell. */
        status = MIGA_EXEC_STATUS_ERROR;
        cmd_exit_status = 2;
        goto out_cleanup_words_now;
    }
    /* Words that all expand to nothing ($empty, $(true)) leave no command
     * name: only the redirections and assignments are performed. */
    if (has_words && strlist_size(expanded_words) == 0)
        has_words = false;
    xtrace_words(frame, NULL, expanded_words);

    /* "command [-p] name args...": run name with function lookup disabled and
     * special built-ins treated as regular ones (XCU command). The -v and -V
     * forms, and a bare "command", are left to the builtin itself. */
    bool command_skip_functions = false;
    bool command_special_as_regular = false;
    bool command_default_path = false;
    while (has_words && strcmp(string_cstr(strlist_at(expanded_words, 0)), "command") == 0 &&
           builtin_store_has(executor->builtins, "command") &&
           !func_store_get_def_cstr(frame->functions, "command"))
    {
        int n = strlist_size(expanded_words);
        int i = 1;
        bool leave_to_builtin = false;
        while (i < n)
        {
            const char *a = string_cstr(strlist_at(expanded_words, i));
            if (strcmp(a, "--") == 0)
            {
                i++;
                break;
            }
            if (a[0] != '-' || a[1] == '\0')
                break;
            for (const char *p = a + 1; *p; p++)
            {
                if (*p == 'p')
                    command_default_path = true;
                else
                    leave_to_builtin = true; /* -v, -V, or an option error */
            }
            i++;
        }
        if (leave_to_builtin || i >= n)
            break;
        strlist_t *rest = strlist_create_slice(expanded_words, i, -1);
        strlist_destroy(&expanded_words);
        expanded_words = rest;
        command_skip_functions = true;
        command_special_as_regular = true;
    }
    (void)command_default_path; /* only the POSIX external-command path uses it */

    if (has_words)
    {
        const char *cmd_name = string_cstr(strlist_at(expanded_words, 0));

        if (token_is_reserved_word(cmd_name))
        {
            exec_set_error_printf(executor, "%s: syntax error - reserved word in command position",
                                  cmd_name);
            cmd_exit_status = 2;
            goto done_execution;
        }

        const builtin_entry_t *builtin_entry = builtin_store_find(frame->executor->builtins, cmd_name);
        bool builtin_found = builtin_entry != NULL;
        miga_builtin_category_t builtin_category =
            builtin_found ? builtin_entry->category : MIGA_BUILTIN_CATEGORY_NONE;

        /* POSIX command search order: special builtins, then functions, then
         * regular builtins, then external utilities. */
        bool is_special = builtin_found && builtin_category == MIGA_BUILTIN_CATEGORY_SPECIAL &&
                          !command_special_as_regular;
        const ast_node_t *func_body = (is_special || command_skip_functions)
                                          ? NULL
                                          : func_store_get_def_cstr(frame->functions, cmd_name);
        /* through "command", a special builtin runs as a regular one */
        bool is_regular = !is_special && func_body == NULL && builtin_found;
        bool has_assignments = assign_tokens && token_list_size(assign_tokens) > 0;

        if (has_assignments && is_special)
        {
            /* Special builtins: assignments persist in the current environment */
            miga_exec_status_t assign_st = apply_prefix_assignments(frame, frame->variables, node);
            if (assign_st != MIGA_EXEC_STATUS_OK)
            {
                status = assign_st;
                cmd_exit_status = 1;
                goto done_execution;
            }
            /* "x=1 exec cmd": cmd gets the assignments in its environment */
            if (strcmp(cmd_name, "exec") == 0 && strlist_size(expanded_words) > 1)
            {
                for (int i = 0; i < token_list_size(assign_tokens); i++)
                    variable_store_set_exported(frame->variables,
                                                token_list_get(assign_tokens, i)->assignment_name,
                                                true);
            }
        }
        else if (has_assignments && (func_body != NULL || is_regular))
        {
            /* Functions and regular builtins: assignments last for the command */
            miga_exec_status_t assign_st =
                apply_prefix_assignments_temporarily(frame, node, &assignment_backup);
            if (assign_st != MIGA_EXEC_STATUS_OK)
            {
                status = assign_st;
                cmd_exit_status = 1;
                goto done_execution;
            }
        }

        /* ────────────────────────────────────────────────
           Internal commands (builtins + functions)
           ──────────────────────────────────────────────── */
        bool is_internal = false;
        (void)is_internal; /* kept for the UCRT/ISO branches below */

        /* Shell function */
        if (func_body != NULL)
        {
            is_internal = true;

            string_t *func_name_str = string_create_from_cstr(cmd_name);
            const exec_redirections_t *func_redirs =
                func_store_get_redirections(frame->functions, func_name_str);
            string_destroy(&func_name_str);

            strlist_t *func_args = strlist_create_slice(expanded_words, 1, -1);

            miga_exec_status_t redir_st =
                (miga_exec_status_t)exec_redirect_apply_redirectons(frame, runtime_redirs);
            if (redir_st != MIGA_EXEC_STATUS_OK)
            {
                /* POSIX: a redirection error with a function or regular
                 * command fails that command (status 1); the shell goes on. */
                /* a failed apply has already undone its own redirections */
                report_builtin_error(frame, 1);
                cmd_exit_status = 1;
                strlist_destroy(&func_args);
                goto done_execution;
            }

            /* The function may unset or redefine itself while it runs: the
             * store keeps the running definition alive until it returns */
            func_store_t *defining_store = frame->functions;
            func_store_begin_call(defining_store);
            exec_frame_execute_result_t func_result =
                exec_frame_execute_function_body(frame, func_body, func_args, func_redirs);
            func_store_end_call(defining_store);
            cmd_exit_status = func_result.exit_status;
            /* A shell error in the body (a readonly assignment, an expansion
             * error, nesting too deep, ...) is an error of the call too */
            if (func_result.status == MIGA_EXEC_STATUS_ERROR)
                status = MIGA_EXEC_STATUS_ERROR;

            /* 'exit' inside the function: keep unwinding past the caller */
            if (func_result.flow == MIGA_FRAME_FLOW_TOP)
                frame_set_pending_control_flow(frame, MIGA_FRAME_FLOW_TOP, 0);

            strlist_destroy(&func_args);

            exec_redirect_restore_redirections(frame, runtime_redirs);
            goto done_execution;
        }

        /* Regular builtin */
        if (is_regular)
        {
            is_internal = true;

            miga_exec_status_t redir_st = exec_redirect_apply_redirectons(frame, runtime_redirs);
            if (redir_st != MIGA_EXEC_STATUS_OK)
            {
                /* a failed apply has already undone its own redirections */
                report_builtin_error(frame, 1);
                cmd_exit_status = 1;
                goto done_execution;
            }

            cmd_exit_status = builtin_run(frame, builtin_entry, cmd_name, expanded_words);
            report_builtin_error(frame, cmd_exit_status);

            exec_redirect_restore_redirections(frame, runtime_redirs);

            goto done_execution;
        }

        /* Special builtins */
        if (is_special)
        {
            is_internal = true;

            miga_exec_status_t redir_st =
                (miga_exec_status_t)exec_redirect_apply_redirectons(frame, runtime_redirs);
            if (redir_st != MIGA_EXEC_STATUS_OK)
            {
                /* POSIX: a redirection error with a special builtin is a
                 * shell error (a non-interactive shell exits). */
                /* a failed apply has already undone its own redirections */
                report_builtin_error(frame, 1);
                cmd_exit_status = 1;
                status = redir_st;
                goto done_execution;
            }

            cmd_exit_status = builtin_run(frame, builtin_entry, cmd_name, expanded_words);
            /* POSIX XCU 2.8.1: an error in a special built-in (a usage error
             * it reported, or a failed exec of a command) is a shell error:
             * a non-interactive shell exits, an interactive one goes on. A
             * plain non-zero status ("eval false", "return 1") is not one. */
            bool shell_error = cmd_exit_status != 0 &&
                               (frame_has_error(frame) ||
                                (strcmp(cmd_name, "exec") == 0 && strlist_size(expanded_words) > 1));
            report_builtin_error(frame, cmd_exit_status);
            if (shell_error && !executor->is_interactive)
                status = MIGA_EXEC_STATUS_ERROR;

            if (strcmp(cmd_name, "exec") == 0 && strlist_size(expanded_words) == 1)
            {
                /* "exec" with only redirections: they stay in effect */
                exec_redirect_commit_redirections(frame);
            }
            else
            {
                exec_redirect_restore_redirections(frame, runtime_redirs);
            }

            goto done_execution;
        }
    }

    /* Assignments plus redirections, no command name ("x=1 >file"): POSIX
     * performs the redirections (in a subshell environment; here: apply and
     * undo, which creates/truncates files) and the assignments persist. */
    if (!has_words)
    {
        miga_exec_status_t redir_st =
            (miga_exec_status_t)exec_redirect_apply_redirectons(frame, runtime_redirs);
        if (redir_st != MIGA_EXEC_STATUS_OK)
        {
            /* a failed apply has already undone its own redirections */
            report_builtin_error(frame, 1);
            cmd_exit_status = 1;
            goto done_execution;
        }
        /* XCU 2.9.1: the redirections are performed before the assignments
         * are expanded, so a command substitution in a value sees them */
        if (assign_tokens && token_list_size(assign_tokens) > 0)
        {
            miga_exec_status_t assign_st = apply_prefix_assignments(frame, frame->variables, node);
            if (assign_st != MIGA_EXEC_STATUS_OK)
            {
                exec_redirect_restore_redirections(frame, runtime_redirs);
                status = assign_st;
                cmd_exit_status = 1;
                goto done_execution;
            }
        }
        exec_redirect_restore_redirections(frame, runtime_redirs);
        cmd_exit_status = frame->subst_status_valid ? frame->last_exit_status : 0;
        frame->subst_status_valid = false;
        goto done_execution;
    }

    /* External command execution */
    if (has_words)
    {
        const char *cmd_name = string_cstr(strlist_at(expanded_words, 0));

        /* Environment: the shell's variables plus the prefix assignments */
        env_store = build_temp_store_for_siple_command(frame, node);

#ifdef MIGA_POSIX_API
        if (!cmd_name || *cmd_name == '\0')
        {
            exec_set_error_cstr(executor, "empty command name");
            cmd_exit_status = 127;
            goto done_execution;
        }

        int argc = strlist_size(expanded_words);
        char **argv = xcalloc((size_t)argc + 1, sizeof(char *));
        for (int i = 0; i < argc; i++)
        {
            argv[i] = xstrdup(string_cstr(strlist_at(expanded_words, i)));
        }
        argv[argc] = NULL;

        char *const *envp = variable_store_get_envp(env_store);
        /* The search path for the child: the shell's PATH as the command sees
         * it (a prefix assignment included), or the default path for
         * "command -p". The exec functions consult the process environment. */
        char default_path_buf[1024];
        const char *search_path = NULL;
        if (command_default_path)
            search_path = lib_default_path(default_path_buf, sizeof default_path_buf);
        else
            for (char *const *ep = envp; ep && *ep; ++ep)
                if (strncmp(*ep, "PATH=", 5) == 0)
                {
                    search_path = *ep + 5;
                    break;
                }

        fflush(stdout);
        fflush(stderr);
        /* The last thing a forked subshell does: run the command in this
         * process rather than in a child of it */
        pid_t pid = exec_in_place ? 0 : fork();
        if (pid == -1)
        {
            exec_set_error_printf(executor, "fork failed: %s", strerror(errno));
            cmd_exit_status = 127;
        }
        else if (pid == 0) /* child */
        {
            exec_child_signals(executor, false);
            /* Apply redirections in child */
            miga_exec_status_t redir_st = exec_apply_redirections_posix(frame, runtime_redirs);
            if (redir_st != MIGA_EXEC_STATUS_OK)
            {
                /* POSIX: redirection error on a command -> status 1 */
                report_builtin_error(frame, 1);
                _exit(1);
            }

            /* Close CLOEXEC FDs */
            fd_table_t *fds = exec_frame_get_fds(frame);
            size_t cloexec_count = 0;
            int *cloexec_fds = fd_table_get_fds_with_flag(fds, FD_IS_CLOSE_ON_EXEC, &cloexec_count);
            for (size_t j = 0; j < cloexec_count; j++)
            {
                close(cloexec_fds[j]);
            }
            xfree(cloexec_fds);

            /* Exec (exits with 126 or 127 if the command cannot be run) */
            _exit(exec_command_replace(frame, cmd_name, argv, envp, search_path));
        }
        else /* parent */
        {
            int wstatus = 0;
            pid_t waited;
            do
                waited = waitpid(pid, &wstatus, 0);
            while (waited < 0 && errno == EINTR);
            if (waited < 0)
            {
                cmd_exit_status = 127;
            }
            else if (WIFEXITED(wstatus))
            {
                cmd_exit_status = WEXITSTATUS(wstatus);
            }
            else if (WIFSIGNALED(wstatus))
            {
                cmd_exit_status = 128 + WTERMSIG(wstatus);
            }
            else
            {
                cmd_exit_status = 127;
            }
        }

        for (int i = 0; argv[i]; i++)
            xfree(argv[i]);
        xfree(argv);
        if (cmd_exit_status == 127 && !exec_get_error_cstr(executor))
        {
            exec_set_error_printf(executor, "%s: command not found", cmd_name);
        }
#elifdef MIGA_UCRT_API
        int argc = strlist_size(expanded_words);
        char **argv = xcalloc((size_t)argc + 1, sizeof(char *));
        for (int i = 0; i < argc; i++)
        {
            argv[i] = xstrdup(string_cstr(strlist_at(expanded_words, i)));
        }
        argv[argc] = NULL;

        if (!cmd_name || strlen(cmd_name) == 0)
        {
            exec_set_error_cstr(executor, "empty command name");
            cmd_exit_status = 127;
            for (int i = 0; argv[i]; i++)
                xfree(argv[i]);
            xfree(argv);
            goto done_execution;
        }

        char *const *envp = variable_store_get_envp(env_store);

        intptr_t spawn_result = 0;
        if (frame->policy && frame->policy->classification.is_background)
        {
            if (runtime_redirs && runtime_redirs->count > 0)
            {
                log_warn("Redirections for background commands are not supported on UCRT; ignoring "
                         "redirections.");
            }
            log_debug("Preparing to execute external background command: %s", cmd_name);
            for (int i = 0; i < strlist_size(expanded_words); i++)
            {
                log_debug("\targv%d: %s", i, argv[i]);
            }
            spawn_result = _spawnvpe(_P_NOWAIT, cmd_name, (const char *const *)argv,
                                     (const char *const *)envp);
        }
        else
        {
            if (runtime_redirs && runtime_redirs->count > 0)
            {
                miga_exec_status_t redir_st =
                    (miga_exec_status_t)exec_redirect_apply_redirectons(frame, runtime_redirs);
                if (redir_st != MIGA_EXEC_STATUS_OK)
                {
                    for (int i = 0; argv[i]; i++)
                        xfree(argv[i]);
                    xfree(argv);
                    /* a failed apply has already undone its own redirections */
                    report_builtin_error(frame, 1);
                    cmd_exit_status = 1;
                    goto done_execution;
                }
            }
            log_debug("Preparing to execute external command: %s", cmd_name);
            for (int i = 0; i < strlist_size(expanded_words); i++)
            {
                log_debug("\targv%d: %s", i, argv[i]);
            }
            spawn_result =
                _spawnvpe(_P_WAIT, cmd_name, (const char *const *)argv, (const char *const *)envp);
            if (runtime_redirs && runtime_redirs->count > 0)
            {
                exec_redirect_restore_redirections(frame, runtime_redirs);
            }
        }
        if (spawn_result == -1)
        {
            int err = errno;
            if (err == ENOENT)
                exec_set_error_printf(executor, "%s: command not found", cmd_name);
            else if (err == ENOEXEC)
                exec_set_error_printf(executor, "%s: not executable", cmd_name);
            else
                exec_set_error_printf(executor, "%s: execution failed (errno=%d)", cmd_name, err);
            cmd_exit_status = 127;
        }
        else
        {
            if (frame->policy && frame->policy->classification.is_background)
            {
                int pid = GetProcessId((HANDLE)spawn_result);
                frame->executor->last_background_pid = pid;
                frame->executor->last_background_pid_set = true;
                if (frame->executor->jobs)
                {
                    string_t *cmdline = string_create_from_cstr_list(argv, " ");
                    int job_id = job_store_add(frame->executor->jobs, cmdline, true);
                    if (job_id >= 0 && pid > 0)
                    {
                        job_store_add_process(frame->executor->jobs, job_id, pid,
                                              (unsigned long)spawn_result, cmdline);
                    }
                    string_destroy(&cmdline);
                }
            }
            cmd_exit_status = (int)spawn_result;
        }

        for (int i = 0; argv[i]; i++)
            xfree(argv[i]);
        xfree(argv);
        if (cmd_exit_status == 127 && !exec_get_error(executor))
        {
            exec_set_error_printf(executor, "%s: command not found", cmd_name);
        }
#else
        /* ISO C fallback using system() */
        if (!cmd_name || *cmd_name == '\0')
        {
            exec_set_error_cstr(executor, "empty command name");
            cmd_exit_status = 127;
            goto done_execution;
        }

        /* The words have already been expanded and split, so each one must
         * reach the command processor as a single argument: quote them. */
        string_t *cmdline = string_create();
        for (int i = 0; i < strlist_size(expanded_words); i++)
        {
            if (i > 0)
                string_append_cstr(cmdline, " ");
            append_system_quoted(cmdline, strlist_at(expanded_words, i));
        }

        string_t *env_fname = variable_store_write_env_file(env_store);

        int rc = system(string_cstr(cmdline));

        if (env_fname)
        {
            remove(string_cstr(env_fname));
            string_destroy(&env_fname);
        }

        string_destroy(&cmdline);

        if (rc == -1)
        {
            exec_set_error_printf(executor, "system() failed: %s", strerror(errno));
            cmd_exit_status = 127;
        }
        else
        {
            cmd_exit_status = rc;
        }

        if (cmd_exit_status == 127 && !exec_get_error(executor))
        {
            exec_set_error_printf(executor, "%s: command not found", cmd_name);
        }
#endif
    } // end of has_words == true
done_execution:
    frame->last_exit_status = cmd_exit_status;

    if (assignment_backup.items)
        restore_prefix_assignments(frame, &assignment_backup);
    if (env_store)
        variable_store_destroy(&env_store);

    /* Update $_ with last argument */
    if (strlist_size(expanded_words) > 1)
    {
        const string_t *last_arg =
            strlist_at(expanded_words, strlist_size(expanded_words) - 1);
        if (!executor->last_argument)
            executor->last_argument = string_create();
        string_set(executor->last_argument, last_arg);
        executor->last_argument_set = true;
    }

out_cleanup_words_now:
    strlist_destroy(&expanded_words);

out_destroy_redirs:
    exec_redirections_destroy(&runtime_redirs);

out_restore_vars:
    /* Every simple command yields an exit status; compound commands (if,
     * while, &&, ...) read it from the result, not from the frame. */
    frame->last_exit_status = cmd_exit_status;
    return (exec_frame_execute_result_t){
        .status = status, .has_exit_status = true, .exit_status = cmd_exit_status};
}

/* ============================================================================
 * Function Body Execution
 * ============================================================================ */

/**
 * Execute a shell function body in a new EXEC_FRAME_FUNCTION frame.
 *
 * Pushes a function frame with the given arguments and redirections,
 * executes the AST body, handles control flow, and pops the frame.
 *
 * @param frame       The calling frame (becomes the parent).
 * @param func_body   The AST node for the function body.
 * @param func_args   Positional parameters ($1, $2, ...) for the function.
 * @param func_redirs Redirections from the function definition (may be NULL).
 * @return            Execution result with status, exit code, and control flow.
 */
exec_frame_execute_result_t exec_frame_execute_function_body(miga_frame_t *frame,
                                                             const ast_node_t *func_body,
                                                             strlist_t *func_args,
                                                             const exec_redirections_t *func_redirs)
{
    Expects_not_null(frame);
    Expects_not_null(func_body);

    exec_params_t params = {0};
    params.body = func_body;
    params.arguments = func_args;
    params.redirections = func_redirs;

    return exec_in_frame(frame, EXEC_FRAME_FUNCTION, &params);
}
