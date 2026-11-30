#ifdef HAVE_CONFIG_H
#include "config.h"
#endif
#ifdef MIGA_UCRT_API
#endif
#ifdef MIGA_POSIX_API
// #define _POSIX_C_SOURCE 202405L
// Need the full power of _GNU_SOURCE for realpath()
#endif

#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef MIGA_POSIX_API
#include <sys/stat.h>
#include <sys/resource.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
#endif

#ifdef MIGA_UCRT_API
#if defined(_WIN64)
#define _AMD64_
#elif defined(_WIN32)
#define _X86_
#endif
#include <direct.h>
#include <handleapi.h> // CloseHandle
#include <io.h>
#include <process.h>
#include <processthreadsapi.h> // TerminateProcess, OpenProcess, etc.
#include <synchapi.h>          // WaitForSingleObject
#include <sys/stat.h>
#endif

#include "builtin_store.h"
#include "token.h"
#include "builtins.h"

#include "miga/exec.h"
#include "miga/getopt.h"
#include "miga/frame.h"
#include "exec_types_internal.h"
#include "exec_frame.h"
#include "exec_command.h"
#include "trap_store.h"
#include "func_store.h"
#include "job_store.h"
#include "lib.h"
#include "logging.h"
#include "miga/strlist.h"
#include "miga/string_t.h"
#include "variable_store.h"
#include "miga/xalloc.h"

#ifdef MIGA_POSIX_API
#define CHDIR chdir
#define GETCWD getcwd
#define STAT stat
#define STAT_T struct stat
#endif

#ifdef MIGA_UCRT_API
/* Constants not always available without full Windows.h */
#ifndef INFINITE
#define INFINITE 0xFFFFFFFF
#endif
#ifndef WAIT_OBJECT_0
#define WAIT_OBJECT_0 0
#endif
#define CHDIR _chdir
#define GETCWD _getcwd
#define STAT _stat
#define STAT_T struct _stat
#ifndef S_ISDIR
#define S_ISDIR(mode) (((mode) & _S_IFMT) == _S_IFDIR)
#endif
#endif // MIGA_UCRT_API

/* ============================================================================
 * colon - do nothing builtin
 * ============================================================================
 */

int builtin_colon(miga_frame_t *frame, const strlist_t *args)
{
    /* Suppress unused parameter warnings */
    (void)frame;
    (void)args;


    /* Do nothing, return success */
    return 0;
}

/* ============================================================================
 * break - exit from a loop
 * ============================================================================
 */

int builtin_break(miga_frame_t *frame, const strlist_t *args)
{
    Expects_not_null(frame);
    Expects_not_null(args);


    /* Parse optional loop count argument (default 1) */
    int loop_count = 1;

    if (strlist_size(args) > 1)
    {
        const string_t *arg_str = strlist_at(args, 1);
        int endpos = 0;
        long val = string_atol_at(arg_str, 0, &endpos);

        if (endpos != string_length(arg_str) || val <= 0)
        {
            frame_set_error_printf(frame, "break: argument '%s' is not a positive number",
                                   string_cstr(arg_str));
            return 2;
        }

        loop_count = (int)val;
    }

    if (strlist_size(args) > 2)
    {
        frame_set_error_printf(frame, "break: invalid number of arguments (%d)",
                               strlist_size(args));
        return 1;
    }

    /* Outside any loop there is nothing to leave (POSIX leaves this
     * unspecified): do nothing, as other shells do, rather than unwinding to
     * the top and ending the script */
    if (frame->loop_depth == 0)
        return 0;

    /* A count larger than the number of enclosing loops means the
     * outermost one. */
    if (loop_count > frame->loop_depth)
        loop_count = frame->loop_depth;

    frame_set_pending_control_flow(frame, MIGA_FRAME_FLOW_BREAK, loop_count);

    return 0;
}

/* ============================================================================
 * continue - skip to next iteration of a loop
 * ============================================================================
 */

int builtin_continue(miga_frame_t *frame, const strlist_t *args)
{
    Expects_not_null(frame);
    Expects_not_null(args);


    /* Parse optional loop count argument (default 1) */
    int loop_count = 1;

    if (strlist_size(args) > 1)
    {
        const string_t *arg_str = strlist_at(args, 1);
        int endpos = 0;
        long val = string_atol_at(arg_str, 0, &endpos);

        if (endpos != string_length(arg_str) || val <= 0)
        {
            frame_set_error_printf(frame, "continue: argument '%s' is not a positive number",
                                   string_cstr(arg_str));
            return 2;
        }

        loop_count = (int)val;
    }

    if (strlist_size(args) > 2)
    {
        frame_set_error_printf(frame, "continue: too many arguments (%d)", strlist_size(args));
        return 1;
    }

    /* Outside any loop there is nothing to leave (POSIX leaves this
     * unspecified): do nothing, as other shells do, rather than unwinding to
     * the top and ending the script */
    if (frame->loop_depth == 0)
        return 0;

    /* A count larger than the number of enclosing loops means the
     * outermost one. */
    if (loop_count > frame->loop_depth)
        loop_count = frame->loop_depth;

    frame_set_pending_control_flow(frame, MIGA_FRAME_FLOW_CONTINUE, loop_count);

    return 0;
}

/* ============================================================================
 * shift - remove positional parameters from the beginning
 * ============================================================================
 */

int builtin_shift(miga_frame_t *frame, const strlist_t *args)
{
    Expects_not_null(frame);
    Expects_not_null(args);


    if (!frame_has_positional_params(frame))
    {
        /* No positional parameters to shift */
        return 0;
    }

    /* Parse optional shift count argument (default 1) */
    int shift_count = 1;

    if (strlist_size(args) > 1)
    {
        const string_t *arg_str = strlist_at(args, 1);
        int endpos = 0;
        long val = string_atol_at(arg_str, 0, &endpos);

        if (endpos != string_length(arg_str) || val < 0)
        {
            frame_set_error_printf(frame, "shift: argument '%s' is not a positive number",
                                   string_cstr(arg_str));
            return 2;
        }

        shift_count = (int)val;
    }

    if (strlist_size(args) > 2)
    {
        frame_set_error_printf(frame, "shift: too many arguments (%d)", strlist_size(args));
        return 1;
    }

    /* Verify shift count doesn't exceed parameter count */
    int param_count = frame_count_positional_params(frame);
    if (shift_count > param_count)
    {
        frame_set_error_printf(
            frame, "shift: shift count (%d) exceeds number of positional parameters (%d)",
            shift_count, param_count);
        return 1;
    }

    /* Perform the shift */
    frame_shift_positional_params(frame, shift_count);

    return 0;
}

/* ============================================================================
 * dot - run file contents in current environment
 *
 * POSIX Synopsis: . filename [argument...]
 *
 * The dot utility shall execute commands from filename in the current
 * environment. If filename does not contain a slash, the shell searches
 * PATH for filename.
 *
 * If arguments are given, they become the positional parameters for the
 * duration of the sourced file execution.
 * ============================================================================
 */

typedef struct search_path_result_t
{
    string_t *full_path;
    bool found;
} search_path_result_t;

/**
 * Helper: Search PATH for a file and return the full path if found.
 * Returns {NULL, false} if not found. Caller must destroy full_path if found.
 */
static search_path_result_t dot_search_path(miga_frame_t *frame, const string_t *filename)
{
    if (!frame_has_variable_cstr(frame, "PATH"))
        return (search_path_result_t){.full_path = NULL, .found = false};

    string_t *path_var = frame_get_variable_cstr(frame, "PATH");
    if (string_empty(path_var))
    {
        string_destroy(&path_var);
        return (search_path_result_t){.full_path = NULL, .found = false};
    }

#ifdef MIGA_UCRT_API
    const char path_sep = ';';
    const char *dir_sep = "\\";
#else
    const char path_sep = ':';
    const char *dir_sep = "/";
#endif

    strlist_t *entries = strlist_create_from_string_split_char(path_var, path_sep);
    string_destroy(&path_var);

    search_path_result_t result = {.full_path = NULL, .found = false};

    for (int i = 0; i < strlist_size(entries); i++)
    {
        const string_t *entry = strlist_at(entries, i);

        string_t *full_path;
        if (string_empty(entry))
        {
            // Empty component means current directory
            full_path = string_create_from_cstr(".");
            string_append_cstr(full_path, dir_sep);
        }
        else
        {
            full_path = string_create_from(entry);
            // Add trailing separator if needed
            char last = string_back(full_path);
            if (last != '/' && last != '\\')
                string_append_cstr(full_path, dir_sep);
        }
        string_append(full_path, filename);

        FILE *test_fp = fopen(string_cstr(full_path), "r");
        if (test_fp)
        {
            fclose(test_fp);
            result = (search_path_result_t){.full_path = full_path, .found = true};
            break;
        }
        string_destroy(&full_path);
    }

    strlist_destroy(&entries);
    return result;
}

int builtin_dot(miga_frame_t *frame, const strlist_t *args)
{
    Expects_not_null(frame);
    Expects_not_null(args);


    int argc = strlist_size(args);
    if (argc < 2)
    {
        frame_set_error_printf(frame, "dot: filename argument required");
        return 2;
    }

    const string_t *filename_str = strlist_at(args, 1);
    const char *filename = string_cstr(filename_str);
    string_t *resolved_path = NULL;
    FILE *fp = NULL;

    if (string_find_first_of_cstr(filename_str, "/\\") == -1)
    {
        // No path separator: search PATH
        search_path_result_t result = dot_search_path(frame, filename_str);
        if (result.found)
        {
            resolved_path = result.full_path;
            fp = lib_fopen_script(string_cstr(resolved_path));
        }
    }
    else
    {
        fp = lib_fopen_script(filename);
    }

    if (!fp)
    {
#if defined(MIGA_POSIX_API)
        if (errno == EACCES)
        {
            frame_set_error_printf(frame, "dot: %s: permission denied", filename);
            string_destroy(&resolved_path);
            return 1;
        }
#endif
#if defined(MIGA_POSIX_API) || defined(MIGA_UCRT_API)
        char *cwd = GETCWD(NULL, 0);
        if (filename[0] == '.' && cwd)
            frame_set_error_printf(frame, "dot: %s: not found relative to '%s'", filename, cwd);
        else
            frame_set_error_printf(frame, "dot: %s: not found", filename);
        free(cwd);
#else
        frame_set_error_printf(frame, "dot: %s: not found", filename);
#endif
        string_destroy(&resolved_path);
        return 1;
    }

    // Save and replace positional parameters if extras were supplied
    strlist_t *saved_params = NULL;
    if (argc > 2)
    {
        saved_params = frame_get_all_positional_params(frame);
        strlist_t *new_params = strlist_create_slice(args, 2, -1);
        frame_replace_positional_params(frame, new_params);
        strlist_destroy(&new_params);
    }

    /* Run the file in a DOT_SCRIPT frame: it shares everything with the
     * caller but is the target for "return". */
    miga_frame_t *dot_frame = exec_frame_push(frame, EXEC_FRAME_DOT_SCRIPT, frame->executor, NULL);
    unsigned long dispatched_before = frame->executor->commands_dispatched;
    miga_exec_status_t status = exec_execute_stream_once(frame->executor, fp);
    fclose(fp);
    /* The status is that of the last command run in the file, or 0 if the
     * file ran no command at all (it was empty, or only comments) */
    int exit_status = frame->executor->commands_dispatched == dispatched_before
                          ? 0
                          : dot_frame->last_exit_status;
    /* A "return" was consumed by this frame; "exit" keeps unwinding. */
    if (dot_frame->pending_control_flow == MIGA_FRAME_FLOW_TOP || frame->executor->exit_requested)
        frame_set_pending_control_flow(frame, MIGA_FRAME_FLOW_TOP, 0);
    exec_frame_pop(&dot_frame);
    frame->last_exit_status = exit_status;

    if (saved_params)
    {
        frame_replace_positional_params(frame, saved_params);
        strlist_destroy(&saved_params);
    }

    string_destroy(&resolved_path);

    if (status == MIGA_EXEC_STATUS_ERROR && exit_status == 0)
        return 1;
    return exit_status;
}

/* ============================================================================
 * eval - Construct command by concatenating arguments
 *
 * POSIX Synopsis:
 *   eval [argument ...]
 *
 * The eval utility shall construct a command by concatenating arguments
 * together, separating each with a <space> character. The constructed
 * command shall be read and executed by the shell.
 *
 * If there are no arguments, or only null arguments, eval shall return
 * a zero exit status.
 *
 * Options:
 *   None
 *
 * Returns:
 *   If there are no arguments, or only null arguments, the exit status
 *   shall be zero. Otherwise, eval shall return the exit status of the
 *   command it executes.
 * ============================================================================
 */

int builtin_eval(miga_frame_t *frame, const strlist_t *args)
{
    Expects_not_null(frame);
    Expects_not_null(args);


    int argc = strlist_size(args);

    /* No arguments: return success */
    if (argc < 2)
    {
        return 0;
    }

    /* Concatenate all arguments with spaces */
    string_t *command = string_create();

    for (int i = 1; i < argc; i++)
    {
        if (i > 1)
        {
            string_append_char(command, ' ');
        }
        const string_t *arg = strlist_at(args, i);
        if (arg)
        {
            string_append(command, arg);
        }
    }

    /* If the result is empty, return success */
    if (string_empty(command))
    {
        string_destroy(&command);
        return 0;
    }

    /* Execute the constructed command in an EXEC_FRAME_EVAL frame
     * This ensures proper control flow handling (return, break, continue
     * pass through to enclosing contexts) */
    miga_exec_status_t status = frame_execute_string_as_eval(frame, command);
    string_destroy(&command);

    /* Get the exit status from the executed command */
    int exit_status = frame_get_last_exit_status(frame);

    /* If execution failed but exit status is 0, return 1 */
    if (status == MIGA_EXEC_STATUS_ERROR && exit_status == 0)
        return 1;

    return exit_status;
}

/* ============================================================================
 * exec - Replace the shell with a command or apply redirections
 *
 * POSIX Synopsis:
 *   exec [command [argument ...]]
 *
 * If arguments are given, replace the shell with the given command.
 * If no arguments, apply any redirections and do not execute a command.
 * If exec fails, print an error and return 127.
 * On success, does not return.
 * ============================================================================
 */
int builtin_exec(miga_frame_t *frame, const strlist_t *args)
{
    Expects_not_null(frame);
    Expects_not_null(args);


    int argc = strlist_size(args);

    // If no arguments, just apply redirections (handled by shell parser/executor)
    if (argc == 1)
    {
        // No-op: redirections are already applied by the shell before calling builtin
        return 0;
    }

#ifdef MIGA_POSIX_API
    /* Run the command with the shell's exported variables (prefix
     * assignments have been exported for it) and the shell's PATH, through
     * the same search as any external command */
    char **argv = xmalloc((size_t)argc * sizeof(char *));
    for (int i = 1; i < argc; ++i)
        argv[i - 1] = (char *)string_cstr(strlist_at(args, i));
    argv[argc - 1] = NULL;

    string_t *path = frame_has_variable_cstr(frame, "PATH") ? frame_get_variable_cstr(frame, "PATH")
                                                            : NULL;
    char *const *envp = variable_store_get_envp(frame->variables);
    fflush(stdout);
    fflush(stderr);
    int status = exec_command_replace(frame, argv[0], argv, envp, path ? string_cstr(path) : NULL);
    if (path)
        string_destroy(&path);
    xfree(argv);
    return status;
#elif defined(MIGA_UCRT_API)
    // Build argv for _execvp
    char **argv = xmalloc((argc) * sizeof(char *));
    for (int i = 1; i < argc; ++i)
    {
        argv[i - 1] = (char *)string_cstr(strlist_at(args, i));
    }
    argv[argc - 1] = NULL;

    _execvp(argv[0], argv);
    // If _execvp returns, it failed
    fprintf(stderr, "exec: %s: %s\n", argv[0], strerror(errno));
    xfree(argv);
    return 127;
#else
    (void)frame;
    (void)args;
    fprintf(stderr, "exec: not supported on this platform\n");
    return 127;
#endif
}

/* ============================================================================
 * exit - Exit the shell or current function/subshell
 * ============================================================================
 */
int builtin_exit(miga_frame_t *frame, const strlist_t *args)
{
    Expects_not_null(frame);
    Expects_not_null(args);


    /* With no operand the status is $?; inside a trap action it is the value
     * $? had when the action started (XCU exit) */
    int exit_status = frame_get_last_exit_status(frame);
    if (frame->executor && frame->executor->trap_depth > 0)
        exit_status = frame->executor->trap_entry_status;

    // Parse optional exit status argument
    if (strlist_size(args) > 1)
    {
        const string_t *arg_str = strlist_at(args, 1);
        int endpos = 0;
        long val = string_atol_at(arg_str, 0, &endpos);

        if (endpos != string_length(arg_str))
        {
            frame_set_error_printf(frame, "exit: numeric argument required");
            return 2;
        }
        exit_status = (int)(val & 0xFF);
    }

    if (strlist_size(args) > 2)
    {
        frame_set_error_printf(frame, "exit: too many arguments");
        return 1;
    }

    // Run the EXIT trap, if set. $? inside it is the exit status; an exit
    // inside the trap action replaces that status.
    frame->last_exit_status = exit_status;
    frame_run_exit_traps(frame);
    if (frame->executor && frame->executor->exit_requested)
        exit_status = frame->executor->last_exit_status;

    // Reap background jobs; only an interactive shell reports them
    if (frame->executor)
        exec_reap_background_jobs(frame->executor, frame->executor->is_interactive);

    // Unwind every frame to the top level and have the main loop stop, so
    // that the shell ends through its normal shutdown (freeing its memory,
    // the MIGA_ARENA_STATS report). A forked child (command substitution,
    // pipeline element, subshell) ends with _exit() once control returns to
    // the code that forked it. The EXIT trap has run above and runs only once.
    frame_set_pending_control_flow(frame, MIGA_FRAME_FLOW_TOP, 0);
    frame->last_exit_status = exit_status;
    exec_request_exit(frame->executor, exit_status);
    return exit_status;
}

/* ============================================================================
 * export - export variables to environment
 * ============================================================================
 */

int builtin_export(miga_frame_t *frame, const strlist_t *args)
{
    Expects_not_null(frame);
    Expects_not_null(args);


    /* Options: -p (print), and -- */
    int argc = strlist_size(args);
    bool print_mode = false;
    int first_operand = 1;
    for (; first_operand < argc; first_operand++)
    {
        const char *opt = string_cstr(strlist_at(args, first_operand));
        if (opt[0] != '-' || opt[1] == '\0')
            break;
        if (strcmp(opt, "--") == 0)
        {
            first_operand++;
            break;
        }
        for (const char *p = opt + 1; *p; p++)
        {
            if (*p != 'p')
            {
                fprintf(stderr, "export: -%c: invalid option\n", *p);
                fprintf(stderr, "export: usage: export [-p] [name[=value] ...]\n");
                return 2;
            }
            print_mode = true;
        }
    }

    /* No operands, or -p: print exported variables */
    if (print_mode || first_operand >= argc)
    {
        frame_print_exported_variables_in_export_format(frame, builtin_stdout(frame));
        return 0;
    }

    int exit_status = 0;

    for (int i = first_operand; i < argc; i++)
    {
        const string_t *arg = strlist_at(args, i);
        if (!arg || string_empty(arg))
        {
            frame_set_error_printf(frame, "export: invalid variable name '%s'", string_cstr(arg));
            exit_status = 2;
            continue;
        }

        int eq_pos = string_find_cstr(arg, "=");

        string_t *name = NULL;
        string_t *value = NULL;

        /* eq_pos == 0 should never happen. */
        if (eq_pos > 0)
        {
            /* VAR=value */
            name = string_substring(arg, 0, eq_pos);
            value = string_substring(arg, eq_pos + 1, string_length(arg));
        }
        else
        {
            /* VAR */
            name = string_create_from(arg);
            value = NULL;
        }

        {
            miga_export_status_t res = frame_export_variable(frame, name, value);

            /* Note: name and value are freed inside frame_export_variable if needed,
             * but we still own our copies */
            string_destroy(&name);
            if (value)
                string_destroy(&value);

            switch (res)
            {
            case MIGA_EXPORT_STATUS_SUCCESS:
                break;
            case MIGA_EXPORT_STATUS_INVALID_NAME:
                frame_set_error_printf(frame, "export: variable name is invalid");
                exit_status = 1;
                break;
            case MIGA_EXPORT_STATUS_INVALID_VALUE:
                frame_set_error_printf(frame, "export: variable value is invalid");
                exit_status = 1;
                break;
            case MIGA_EXPORT_STATUS_READONLY:
                frame_set_error_printf(frame, "export: variable is readonly, cannot change value");
                exit_status = 1;
                break;
            case MIGA_EXPORT_STATUS_NOT_SUPPORTED:
                frame_set_error_printf(frame, "export: failed to export to system, not supported");
                exit_status = 1;
                break;
            case MIGA_EXPORT_STATUS_SYSTEM_ERROR:
            default:
                frame_set_error_printf(frame, "export: failed to export to system");
                exit_status = 1;
                break;
            }
        }
    }

    return exit_status;
}

/* ============================================================================
 * readonly - Mark variables as read-only
 *
 * POSIX Synopsis:
 *   readonly name[=value]...
 *   readonly -p
 *
 * The readonly utility shall mark each specified variable as read-only.
 * If a value is specified, the variable is set to that value before being
 * marked readonly. A readonly variable cannot be unset or have its value
 * changed.
 *
 * Options:
 *   -p    Print all readonly variables in a format that can be re-input
 *
 * Returns:
 *   0     Success
 *   >0    An error occurred
 * ============================================================================
 */

int builtin_readonly(miga_frame_t *frame, const strlist_t *args)
{
    Expects_not_null(frame);
    Expects_not_null(args);


    int argc = strlist_size(args);
    bool print_mode = false;
    int first_operand = 1;

    /* Parse options */
    for (int i = 1; i < argc; i++)
    {
        const char *arg = string_cstr(strlist_at(args, i));

        if (arg[0] != '-')
        {
            first_operand = i;
            break;
        }

        if (strcmp(arg, "--") == 0)
        {
            first_operand = i + 1;
            break;
        }

        /* Parse option characters */
        for (const char *p = arg + 1; *p; p++)
        {
            switch (*p)
            {
            case 'p':
                print_mode = true;
                break;
            default:
                frame_set_error_printf(frame,
                                       "readonly: -%c: invalid option; usage: readonly [-p] [name[=value] ...]",
                                       *p);
                return 2;
            }
        }

        first_operand = i + 1;
    }

    /* No arguments or -p only: print readonly variables */
    if (print_mode || argc == 1)
    {
        frame_print_readonly_variables(frame, builtin_stdout(frame));
        return 0;
    }

    int exit_status = 0;

    /* Process each name[=value] argument */
    for (int i = first_operand; i < argc; i++)
    {
        const string_t *arg = strlist_at(args, i);
        if (!arg || string_empty(arg))
        {
            frame_set_error_printf(frame, "readonly: invalid variable name '%s'",
                                   arg ? string_cstr(arg) : "");
            exit_status = 1;
            continue;
        }

        int eq_pos = string_find_cstr(arg, "=");

        string_t *name = NULL;
        string_t *value = NULL;

        if (eq_pos > 0)
        {
            /* VAR=value */
            name = string_substring(arg, 0, eq_pos);
            value = string_substring(arg, eq_pos + 1, string_length(arg));
        }
        else if (eq_pos == 0)
        {
            /* =value - invalid */
            frame_set_error_printf(frame, "readonly: '=': not a valid identifier");
            exit_status = 1;
            continue;
        }
        else
        {
            /* VAR only */
            name = string_create_from(arg);
            value = NULL;
        }

        /* Validate variable name */
        const char *name_cstr = string_cstr(name);
        bool valid_name = true;

        if (string_empty(name))
        {
            valid_name = false;
        }
        else
        {
            for (const char *p = name_cstr; *p && valid_name; p++)
            {
                if (p == name_cstr)
                {
                    /* First character: must be letter or underscore */
                    if (!(*p == '_' || (*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z')))
                    {
                        valid_name = false;
                    }
                }
                else
                {
                    /* Subsequent characters: letter, digit, or underscore */
                    if (!(*p == '_' || (*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') ||
                          (*p >= '0' && *p <= '9')))
                    {
                        valid_name = false;
                    }
                }
            }
        }

        if (!valid_name)
        {
            frame_set_error_printf(frame, "readonly: %s: not a valid identifier", name_cstr);
            string_destroy(&name);
            if (value)
                string_destroy(&value);
            exit_status = 1;
            continue;
        }

        /* Check if variable is already readonly - can't change value if so */
        if (value && frame_variable_is_readonly(frame, name))
        {
            frame_set_error_printf(frame, "readonly: %s: is read only", name_cstr);
            string_destroy(&name);
            string_destroy(&value);
            exit_status = 1;
            continue;
        }

        /* Set value if provided */
        if (value)
        {
            miga_var_status_t set_result = frame_set_variable(frame, name, value);
            if (set_result != MIGA_VAR_STATUS_OK)
            {
                frame_set_error_printf(frame, "readonly: %s: cannot assign variable", name_cstr);
                string_destroy(&name);
                string_destroy(&value);
                exit_status = 1;
                continue;
            }
        }
        else if (!frame_has_variable(frame, name))
        {
            /* POSIX: readonly of a variable that is not set gives it the
             * attribute only; it stays unset (and can never be set) */
            variable_store_declare(frame->variables, name, false, false);
        }

        if (string_eq_cstr(name, "LINENO"))
        {
            /* It is unspecified in the standard if LINENO can be made readonly. We'll go with
             * 'no'*/
            fprintf(stderr, "readonly: variable 'LINENO' cannot be made readonly\n");
            exit_status = 1;
        }
        else
        {
            /* Mark variable as readonly */
            miga_var_status_t ro_result = frame_set_variable_readonly(frame, name, true);
            if (ro_result != MIGA_VAR_STATUS_OK)
            {
                frame_set_error_printf(frame, "readonly: %s: cannot make variable readonly",
                                       name_cstr);
                exit_status = 1;
            }
        }

        string_destroy(&name);
        if (value)
            string_destroy(&value);
    }

    return exit_status;
}

/* ============================================================================
 * trap - Set or display signal handlers
 *
 * POSIX Synopsis:
 *   trap [action condition ...]
 *   trap
 *
 * The trap utility shall control the execution of commands when the shell
 * receives signals or other conditions.
 *
 * If action is absent or is '-', each condition shall be reset to its
 * default value. If action is null (''), the shell shall ignore each
 * specified condition if it arises.
 *
 * Options:
 *   -l    List signal names (extension)
 *   -p    Print trap commands for the named signals
 *
 * Special conditions:
 *   EXIT (or 0)    - Executed when the shell exits
 *   ERR           - Executed when a command fails (bash extension)
 *   DEBUG         - Executed before each command (bash extension)
 *   RETURN        - Executed when a function or sourced script returns
 *
 * Returns:
 *   0     Success
 *   >0    An error occurred
 * ============================================================================
 */

/**
 * Callback for printing traps in "trap -- 'action' SIGNAL" format
 */
static void trap_print_callback(int signal_number, const string_t *action, bool is_ignored,
                                void *context)
{
    (void)context;

    const char *sig_name = frame_trap_number_to_name(signal_number);

    if (is_ignored)
    {
        printf("trap -- '' %s\n", sig_name);
    }
    else if (action && !string_empty(action))
    {
        /* Escape single quotes in the action string */
        const char *action_str = string_cstr(action);
        printf("trap -- '");
        for (const char *p = action_str; *p; p++)
        {
            if (*p == '\'')
            {
                /* End single quote, add escaped quote, start new single quote */
                printf("'\\''");
            }
            else
            {
                putchar(*p);
            }
        }
        printf("' %s\n", sig_name);
    }
}

/**
 * Parse a signal specification (name or number)
 * Returns signal number or -1 on error
 */
static int trap_parse_signal_spec(const char *spec)
{
    if (!spec || !*spec)
        return -1;

    /* Check for numeric signal */
    char *endptr;
    long val = strtol(spec, &endptr, 10);
    if (*endptr == '\0')
    {
        /* Numeric specification */
        if (val < 0 || val >= NSIG)
            return -1;
        return (int)val;
    }

    /* Try as signal name */
    return frame_trap_name_to_number(spec);
}

int builtin_trap(miga_frame_t *frame, const strlist_t *args)
{
    Expects_not_null(frame);
    Expects_not_null(args);


    int argc = strlist_size(args);
    bool list_signals = false;
    bool print_traps = false;
    int first_operand = 1;

    /* Parse options */
    for (int i = 1; i < argc; i++)
    {
        const char *arg = string_cstr(strlist_at(args, i));

        if (arg[0] != '-')
        {
            first_operand = i;
            break;
        }

        if (strcmp(arg, "--") == 0)
        {
            first_operand = i + 1;
            break;
        }

        /* Check for special case: "-" as action (reset to default) */
        if (strcmp(arg, "-") == 0 && i == 1)
        {
            first_operand = i;
            break;
        }

        /* Parse option characters */
        for (const char *p = arg + 1; *p; p++)
        {
            switch (*p)
            {
            case 'l':
                list_signals = true;
                break;
            case 'p':
                print_traps = true;
                break;
            default:
                /* reported through the frame: an error of a special built-in */
                frame_set_error_printf(frame,
                                       "trap: -%c: invalid option; usage: trap [action condition ...]",
                                       *p);
                return 2;
            }
        }

        first_operand = i + 1;
    }

    /* Handle -l option: list signal names */
    if (list_signals)
    {
        /* Print common signal names */
        printf("EXIT\n");
#ifdef SIGHUP
        printf("HUP\n");
#endif
#ifdef SIGINT
        printf("INT\n");
#endif
#ifdef SIGQUIT
        printf("QUIT\n");
#endif
#ifdef SIGILL
        printf("ILL\n");
#endif
#ifdef SIGTRAP
        printf("TRAP\n");
#endif
#ifdef SIGABRT
        printf("ABRT\n");
#endif
#ifdef SIGFPE
        printf("FPE\n");
#endif
#ifdef SIGKILL
        printf("KILL\n");
#endif
#ifdef SIGBUS
        printf("BUS\n");
#endif
#ifdef SIGSEGV
        printf("SEGV\n");
#endif
#ifdef SIGSYS
        printf("SYS\n");
#endif
#ifdef SIGPIPE
        printf("PIPE\n");
#endif
#ifdef SIGALRM
        printf("ALRM\n");
#endif
#ifdef SIGTERM
        printf("TERM\n");
#endif
#ifdef SIGUSR1
        printf("USR1\n");
#endif
#ifdef SIGUSR2
        printf("USR2\n");
#endif
#ifdef SIGCHLD
        printf("CHLD\n");
#endif
#ifdef SIGCONT
        printf("CONT\n");
#endif
#ifdef SIGSTOP
        printf("STOP\n");
#endif
#ifdef SIGTSTP
        printf("TSTP\n");
#endif
#ifdef SIGTTIN
        printf("TTIN\n");
#endif
#ifdef SIGTTOU
        printf("TTOU\n");
#endif
        return 0;
    }

    /* No arguments: print all traps */
    if (first_operand >= argc)
    {
        frame_for_each_set_trap(frame, trap_print_callback, NULL);
        return 0;
    }

    /* Handle -p option: print traps for specific signals */
    if (print_traps)
    {
        int exit_status = 0;

        for (int i = first_operand; i < argc; i++)
        {
            const char *spec = string_cstr(strlist_at(args, i));
            int signo = trap_parse_signal_spec(spec);

            if (signo < 0)
            {
                fprintf(stderr, "trap: %s: invalid signal specification\n", spec);
                exit_status = 1;
                continue;
            }

            if (signo == 0)
            {
                /* EXIT trap */
                const string_t *exit_action = frame_get_exit_trap(frame);
                if (exit_action)
                {
                    printf("trap -- '");
                    const char *action = string_cstr(exit_action);
                    for (const char *p = action; *p; p++)
                    {
                        if (*p == '\'')
                            printf("'\\''");
                        else
                            putchar(*p);
                    }
                    printf("' EXIT\n");
                }
            }
            else
            {
                bool is_ignored;
                const string_t *trap_action = frame_get_trap(frame, signo, &is_ignored);
                if (trap_action || is_ignored)
                {
                    trap_print_callback(signo, trap_action, is_ignored, NULL);
                }
            }
        }
        return exit_status;
    }

    /* Parse action and signals */
    const char *action_str = string_cstr(strlist_at(args, first_operand));
    bool is_reset = false;
    bool is_ignore = false;
    string_t *action = NULL;
    int signal_start = first_operand + 1;

    /* Check for special action values */
    if (strcmp(action_str, "-") == 0)
    {
        /* Reset to default */
        is_reset = true;
    }
    else if (action_str[0] == '\0')
    {
        /* Empty string = ignore signal */
        is_ignore = true;
    }
    else
    {
        /* Check if first argument looks like a signal name/number */
        /* If there's only one operand, it could be a signal (print trap) */
        /* If first operand is a valid signal and there are more operands, first is action */

        int test_signo = trap_parse_signal_spec(action_str);

        if (test_signo >= 0 && signal_start >= argc)
        {
            /* Single argument that's a valid signal - print that trap */
            if (test_signo == 0)
            {
                const string_t *exit_action = frame_get_exit_trap(frame);
                if (exit_action)
                {
                    printf("trap -- '");
                    const char *act = string_cstr(exit_action);
                    for (const char *p = act; *p; p++)
                    {
                        if (*p == '\'')
                            printf("'\\''");
                        else
                            putchar(*p);
                    }
                    printf("' EXIT\n");
                }
            }
            else
            {
                bool is_ignored;
                const string_t *trap_action = frame_get_trap(frame, test_signo, &is_ignored);
                if (trap_action || is_ignored)
                {
                    trap_print_callback(test_signo, trap_action, is_ignored, NULL);
                }
            }
            return 0;
        }

        /* First argument is the action command */
        action = string_create_from_cstr(action_str);
    }

    /* Process each signal specification */
    if (signal_start >= argc)
    {
        frame_set_error_printf(frame, "trap: usage: trap [action condition ...]");
        if (action)
            string_destroy(&action);
        return 2;
    }

    int exit_status = 0;

    for (int i = signal_start; i < argc; i++)
    {
        const char *spec = string_cstr(strlist_at(args, i));
        int signo = trap_parse_signal_spec(spec);

        if (signo < 0)
        {
            fprintf(stderr, "trap: %s: invalid signal specification\n", spec);
            exit_status = 1;
            continue;
        }

        /* Check if signal is valid but unsupported */
        if (signo > 0 && frame_trap_name_is_unsupported(frame_trap_number_to_name(signo)))
        {
            fprintf(stderr, "trap: %s: signal not supported on this platform\n", spec);
            exit_status = 1;
            continue;
        }

        bool success;
        if (signo == 0)
        {
            /* EXIT trap */
            success = frame_set_exit_trap(frame, action, is_ignore, is_reset);
        }
        else
        {
            success = frame_set_trap(frame, signo, action, is_ignore, is_reset);
        }

        if (!success)
        {
            fprintf(stderr, "trap: failed to set trap for %s\n", spec);
            exit_status = 1;
        }
    }

    if (action)
        string_destroy(&action);

    return exit_status;
}

/* ============================================================================
 * read - read a line from standard input into variables
 *
 *   read [-r] var...
 *
 * The logic is portable; only the byte source differs by configuration:
 *   - POSIX: read(2) on descriptor 0, one byte at a time, so that a loop such
 *     as "while read line; do ...; done < file" or a pipeline feeding several
 *     reads consumes exactly one line per call;
 *   - otherwise: getc() on the builtin's standard input stream (the stream a
 *     redirection installed, or stdin). main() makes stdin unbuffered in
 *     those configurations so that the shell does not swallow input that a
 *     later command should see.
 *
 * Without -r a backslash escapes the next character (which then cannot act as
 * an IFS separator) and backslash-newline continues the line. The line is
 * split with IFS: leading IFS whitespace is dropped, each variable but the
 * last gets one field, the last gets the rest with trailing IFS whitespace
 * removed. An empty IFS means no splitting. Status: 0, 1 at end of file (what
 * was read is still assigned), 2 for a usage error, an invalid name or a
 * read-only variable.
 * ============================================================================
 */

/* A byte source: returns the byte (0..255), READ_BYTE_EOF or READ_BYTE_ERROR. */
#define READ_BYTE_EOF (-1)
#define READ_BYTE_ERROR (-2)
typedef int (*read_byte_fn)(void *ctx);

#ifdef MIGA_POSIX_API
static int read_byte_from_fd(void *ctx)
{
    int fd = *(int *)ctx;
    unsigned char c;
    ssize_t n;
    do
        n = read(fd, &c, 1);
    while (n < 0 && errno == EINTR);
    if (n == 1)
        return c;
    return n == 0 ? READ_BYTE_EOF : READ_BYTE_ERROR;
}
#else
static int read_byte_from_stream(void *ctx)
{
    FILE *fp = ctx;
    int c = getc(fp);
    if (c != EOF)
        return c;
    if (ferror(fp))
    {
        clearerr(fp);
        return READ_BYTE_ERROR;
    }
    clearerr(fp); /* a terminal may deliver more input after an end-of-file */
    return READ_BYTE_EOF;
}
#endif

static bool read_char_is_ifs(char c, const char *ifs)
{
    return c != '\0' && strchr(ifs, c) != NULL;
}

static bool read_char_is_ifs_white(char c, const char *ifs)
{
    return (c == ' ' || c == '\t' || c == '\n') && read_char_is_ifs(c, ifs);
}

/* Collect one line from the byte source. literal gets '1' for each byte that a
 * backslash protected, '0' otherwise. Returns 0, 1 at end of file, 2 on a read
 * error (reported). */
static int read_collect_line(read_byte_fn get_byte, void *ctx, bool raw, string_t *line,
                             string_t *literal)
{
    for (;;)
    {
        int b = get_byte(ctx);
        if (b == READ_BYTE_ERROR)
        {
            fprintf(stderr, "read: read error\n");
            return 2;
        }
        if (b == READ_BYTE_EOF)
            return 1;
        if (!raw && b == '\\')
        {
            b = get_byte(ctx);
            if (b < 0)
                return 1; /* a trailing backslash at end of file is dropped */
            if (b == '\n')
                continue; /* line continuation */
            string_append_char(line, (char)b);
            string_append_char(literal, '1');
            continue;
        }
        if (b == '\n')
            return 0;
        string_append_char(line, (char)b);
        string_append_char(literal, '0');
    }
}

/* Split the line with IFS and assign the fields to the variables. Returns 0,
 * or 2 if a variable could not be assigned (reported). */
static int read_assign_fields(miga_frame_t *frame, const strlist_t *args, int first_name,
                              const string_t *line, const string_t *literal)
{
    string_t *ifs_var = frame_has_variable_cstr(frame, "IFS") ? frame_get_variable_cstr(frame, "IFS")
                                                               : string_create_from_cstr(" \t\n");
    const char *ifs = string_cstr(ifs_var);
    const char *text = string_cstr(line);
    const char *lit = string_cstr(literal);
    int len = string_length(line);
    int nvars = strlist_size(args) - first_name;
    bool allexport = frame->opt_flags && frame->opt_flags->allexport;
    int status = 0;

    int pos = 0;
    if (*ifs)
        while (pos < len && lit[pos] == '0' && read_char_is_ifs_white(text[pos], ifs))
            pos++;

    for (int k = 0; k < nvars; k++)
    {
        const string_t *name = strlist_at(args, first_name + k);
        string_t *value = string_create();

        if (k == nvars - 1)
        {
            /* the rest of the line, minus trailing IFS whitespace */
            int end = len;
            if (*ifs)
                while (end > pos && lit[end - 1] == '0' && read_char_is_ifs_white(text[end - 1], ifs))
                    end--;
            /* If what remains is a single field followed by one non-whitespace
             * IFS delimiter ("2:" or "2 :"), the delimiter is not part of the
             * value (POSIX.1-2024 read). */
            if (*ifs && end > pos && lit[end - 1] == '0' && read_char_is_ifs(text[end - 1], ifs) &&
                !read_char_is_ifs_white(text[end - 1], ifs))
            {
                int field_end = end - 1;
                while (field_end > pos && lit[field_end - 1] == '0' &&
                       read_char_is_ifs_white(text[field_end - 1], ifs))
                    field_end--;
                bool single = true;
                for (int j = pos; j < field_end; j++)
                    if (lit[j] == '0' && read_char_is_ifs(text[j], ifs))
                        single = false;
                if (single)
                    end = field_end;
            }
            for (int j = pos; j < end; j++)
                string_append_char(value, text[j]);
            pos = len;
        }
        else if (*ifs)
        {
            /* one field, then the delimiter: an IFS whitespace run, optionally
             * followed by one non-whitespace IFS character and more whitespace */
            while (pos < len && !(lit[pos] == '0' && read_char_is_ifs(text[pos], ifs)))
                string_append_char(value, text[pos++]);
            if (pos < len)
            {
                if (read_char_is_ifs_white(text[pos], ifs))
                    while (pos < len && lit[pos] == '0' && read_char_is_ifs_white(text[pos], ifs))
                        pos++;
                if (pos < len && lit[pos] == '0' && read_char_is_ifs(text[pos], ifs) &&
                    !read_char_is_ifs_white(text[pos], ifs))
                {
                    pos++;
                    while (pos < len && lit[pos] == '0' && read_char_is_ifs_white(text[pos], ifs))
                        pos++;
                }
            }
        }
        else if (k == 0)
        {
            string_append_cstr(value, text);
            pos = len;
        }

        bool export_it = allexport || variable_store_is_exported(frame->variables, name);
        var_store_error_t err = variable_store_add(frame->variables, name, value, export_it, false);
        string_destroy(&value);
        if (err == VAR_STORE_ERROR_READ_ONLY)
        {
            fprintf(stderr, "read: %s: is read only\n", string_cstr(name));
            status = 2;
        }
        else if (err != VAR_STORE_ERROR_NONE)
        {
            fprintf(stderr, "read: %s: not a valid identifier\n", string_cstr(name));
            status = 2;
        }
    }

    string_destroy(&ifs_var);
    return status;
}

int builtin_read(miga_frame_t *frame, const strlist_t *args)
{
    Expects_not_null(frame);
    Expects_not_null(args);

    int argc = strlist_size(args);
    bool raw = false;
    int first_name = 1;

    for (int i = 1; i < argc; i++)
    {
        const char *arg = string_cstr(strlist_at(args, i));
        if (strcmp(arg, "--") == 0)
        {
            first_name = i + 1;
            break;
        }
        if (arg[0] != '-' || arg[1] == '\0')
        {
            first_name = i;
            break;
        }
        for (const char *p = arg + 1; *p; p++)
        {
            if (*p == 'r')
                raw = true;
            else
            {
                fprintf(stderr, "read: -%c: invalid option\n", *p);
                fprintf(stderr, "read: usage: read [-r] var...\n");
                return 2;
            }
        }
        first_name = i + 1;
    }

    if (first_name >= argc)
    {
        fprintf(stderr, "read: usage: read [-r] var...\n");
        return 2;
    }

    fflush(stdout); /* a prompt written just before read must appear first */

#ifdef MIGA_POSIX_API
    int fd = STDIN_FILENO;
    read_byte_fn get_byte = read_byte_from_fd;
    void *ctx = &fd;
#else
    FILE *in = builtin_stdin(frame);
    if (!in)
    {
        fprintf(stderr, "read: standard input is not available\n");
        return 1;
    }
    read_byte_fn get_byte = read_byte_from_stream;
    void *ctx = in;
#endif

    string_t *line = string_create();
    string_t *literal = string_create(); /* '1' or '0' per byte of line */
    int read_status = read_collect_line(get_byte, ctx, raw, line, literal);
    int assign_status = read_assign_fields(frame, args, first_name, line, literal);
    string_destroy(&line);
    string_destroy(&literal);

    if (assign_status != 0)
        return assign_status;
    return read_status; /* 0, or 1 at end of file */
}

#ifdef MIGA_POSIX_API
/* ============================================================================
 * umask - get or set the file mode creation mask (POSIX)
 *
 *   umask [-S] [mask]
 *
 * Without an operand the mask is written in octal, or with -S as the
 * permissions it allows ("u=rwx,g=rx,o=rx"). The operand is an octal number
 * or a symbolic mode of the chmod kind, applied to the permissions the
 * current mask allows: clauses separated by commas, each a who list (u, g,
 * o, a; empty means all) followed by one or more actions, where an action
 * is =, + or - and a list of r, w, x (X is accepted as x). The new mask is
 * the complement of the resulting permissions. Status 1 for a bad operand.
 * ============================================================================
 */
static bool umask_parse_symbolic(const char *spec, mode_t current_mask, mode_t *out_mask)
{
    unsigned perms = (~(unsigned)current_mask) & 0777u;
    const char *p = spec;
    while (*p)
    {
        unsigned who = 0;
        while (*p == 'u' || *p == 'g' || *p == 'o' || *p == 'a')
        {
            if (*p == 'u') who |= 0700u;
            else if (*p == 'g') who |= 0070u;
            else if (*p == 'o') who |= 0007u;
            else who |= 0777u;
            p++;
        }
        if (who == 0)
            who = 0777u;
        if (*p != '=' && *p != '+' && *p != '-')
            return false;
        while (*p == '=' || *p == '+' || *p == '-')
        {
            char op = *p++;
            unsigned bits = 0;
            while (*p == 'r' || *p == 'w' || *p == 'x' || *p == 'X')
            {
                if (*p == 'r') bits |= 0444u;
                else if (*p == 'w') bits |= 0222u;
                else bits |= 0111u;
                p++;
            }
            bits &= who;
            if (op == '=')
                perms = (perms & ~who) | bits;
            else if (op == '+')
                perms |= bits;
            else
                perms &= ~bits;
        }
        if (*p == ',')
        {
            p++;
            if (*p == '\0')
                return false;
        }
        else if (*p != '\0')
            return false;
    }
    *out_mask = (mode_t)((~perms) & 0777u);
    return true;
}

static void umask_print_symbolic(FILE *out, mode_t mask)
{
    unsigned perms = (~(unsigned)mask) & 0777u;
    const char *names = "ugo";
    for (int i = 0; i < 3; i++)
    {
        unsigned shift = (unsigned)(6 - 3 * i);
        fprintf(out, "%s%c=", i ? "," : "", names[i]);
        if (perms & (04u << shift)) fputc('r', out);
        if (perms & (02u << shift)) fputc('w', out);
        if (perms & (01u << shift)) fputc('x', out);
    }
    fputc('\n', out);
}

int builtin_umask(miga_frame_t *frame, const strlist_t *args)
{
    Expects_not_null(frame);
    Expects_not_null(args);
    FILE *out = builtin_stdout(frame);

    int argc = strlist_size(args);
    bool symbolic = false;
    int first_operand = 1;
    for (int i = 1; i < argc; i++)
    {
        const char *arg = string_cstr(strlist_at(args, i));
        if (strcmp(arg, "--") == 0)
        {
            first_operand = i + 1;
            break;
        }
        if (arg[0] != '-' || arg[1] == '\0' || isdigit((unsigned char)arg[1]))
        {
            first_operand = i;
            break;
        }
        for (const char *p = arg + 1; *p; p++)
        {
            if (*p == 'S')
                symbolic = true;
            else
            {
                fprintf(stderr, "umask: -%c: invalid option\n", *p);
                fprintf(stderr, "umask: usage: umask [-S] [mask]\n");
                return 2;
            }
        }
        first_operand = i + 1;
    }

    /* The process mask is authoritative; the frame keeps a copy for $-style
     * bookkeeping and for subshell policies. */
    mode_t current = umask(0);
    umask(current);

    if (first_operand >= argc)
    {
        if (symbolic)
            umask_print_symbolic(out, current);
        else
            fprintf(out, "%04o\n", (unsigned)current);
        return 0;
    }
    if (first_operand + 1 < argc)
    {
        fprintf(stderr, "umask: too many arguments\n");
        return 2;
    }

    const char *spec = string_cstr(strlist_at(args, first_operand));
    mode_t new_mask;
    bool all_octal = *spec != '\0';
    for (const char *p = spec; *p; p++)
        if (*p < '0' || *p > '7')
            all_octal = false;
    if (all_octal)
    {
        unsigned long v = strtoul(spec, NULL, 8);
        if (v > 0777)
        {
            fprintf(stderr, "umask: %s: octal number out of range\n", spec);
            return 1;
        }
        new_mask = (mode_t)v;
    }
    else if (!umask_parse_symbolic(spec, current, &new_mask))
    {
        fprintf(stderr, "umask: %s: invalid symbolic mode\n", spec);
        return 1;
    }

    umask(new_mask);
    if (frame->umask)
        *frame->umask = new_mask;
    return 0;
}
#endif /* MIGA_POSIX_API */

/* ============================================================================
 * command / type - how a name would be interpreted
 *
 *   command [-p] [-v | -V] name...     (XCU command)
 *   type name...                       (XCU type)
 *
 * "command name args" (no -v/-V) is handled by the simple-command executor,
 * which runs name without function lookup and with special built-ins treated
 * as regular ones; this builtin receives the -v / -V forms and a bare
 * "command". Search order: reserved word, alias, special built-in, function,
 * regular built-in, then PATH (the default path with -p).
 * ============================================================================
 */
typedef enum
{
    CMD_KIND_NONE,
    CMD_KIND_KEYWORD,
    CMD_KIND_ALIAS,
    CMD_KIND_SPECIAL_BUILTIN,
    CMD_KIND_FUNCTION,
    CMD_KIND_BUILTIN,
    CMD_KIND_FILE
} command_kind_t;

static bool command_file_is_executable(const char *path)
{
#ifdef MIGA_POSIX_API
    struct stat st;
    return access(path, X_OK) == 0 && stat(path, &st) == 0 && S_ISREG(st.st_mode);
#else
    /* No permission test in ISO C: an existing readable file counts */
    FILE *fp = fopen(path, "r");
    if (!fp)
        return false;
    fclose(fp);
    return true;
#endif
}

static string_t *command_search_path(miga_frame_t *frame, const char *name, bool default_path)
{
    if (strchr(name, '/'))
        return command_file_is_executable(name) ? string_create_from_cstr(name) : NULL;

    char buf[1024];
    string_t *path_var = NULL;
    const char *path;
    if (!default_path && frame_has_variable_cstr(frame, "PATH"))
    {
        path_var = frame_get_variable_cstr(frame, "PATH");
        path = string_cstr(path_var);
    }
    else
        path = lib_default_path(buf, sizeof buf);

    string_t *found = NULL;
    const char *p = path;
    for (;;)
    {
        const char *colon = strchr(p, ':');
        size_t len = colon ? (size_t)(colon - p) : strlen(p);
        string_t *candidate = string_create();
        if (len == 0)
            string_append_cstr(candidate, "."); /* an empty entry is the current directory */
        else
            for (size_t i = 0; i < len; i++)
                string_append_char(candidate, p[i]);
        string_append_char(candidate, '/');
        string_append_cstr(candidate, name);
        if (command_file_is_executable(string_cstr(candidate)))
        {
            found = candidate;
            break;
        }
        string_destroy(&candidate);
        if (!colon)
            break;
        p = colon + 1;
    }
    if (path_var)
        string_destroy(&path_var);
    return found;
}

static command_kind_t command_classify(miga_frame_t *frame, const char *name, bool default_path,
                                       string_t **detail)
{
    *detail = NULL;
    if (token_is_reserved_word(name))
        return CMD_KIND_KEYWORD;
    const char *alias = frame_get_alias_cstr(frame, name);
    if (alias)
    {
        *detail = string_create_from_cstr(alias);
        return CMD_KIND_ALIAS;
    }
    miga_builtin_fn_t fn = NULL;
    miga_builtin_category_t category;
    bool is_builtin = builtin_store_lookup(frame->executor->builtins, name, &fn, &category);
    if (is_builtin && category == MIGA_BUILTIN_CATEGORY_SPECIAL)
        return CMD_KIND_SPECIAL_BUILTIN;
    if (frame->functions && func_store_get_def_cstr(frame->functions, name))
        return CMD_KIND_FUNCTION;
    if (is_builtin)
        return CMD_KIND_BUILTIN;
    string_t *path = command_search_path(frame, name, default_path);
    if (path)
    {
        *detail = path;
        return CMD_KIND_FILE;
    }
    return CMD_KIND_NONE;
}

/* Write the -v (terse) or -V / type (verbose) description. Returns true when
 * the name was found. */
static bool command_describe(miga_frame_t *frame, const char *name, bool verbose, bool default_path,
                             FILE *out)
{
    string_t *detail = NULL;
    command_kind_t kind = command_classify(frame, name, default_path, &detail);
    switch (kind)
    {
    case CMD_KIND_NONE:
        if (verbose)
            fprintf(stderr, "%s: not found\n", name);
        return false;
    case CMD_KIND_KEYWORD:
        fprintf(out, verbose ? "%s is a shell keyword\n" : "%s\n", name);
        break;
    case CMD_KIND_ALIAS:
        if (verbose)
            fprintf(out, "%s is an alias for %s\n", name, string_cstr(detail));
        else
        {
            fprintf(out, "alias %s='", name);
            for (const char *p = string_cstr(detail); *p; p++)
            {
                if (*p == '\'')
                    fputs("'\\''", out);
                else
                    fputc(*p, out);
            }
            fputs("'\n", out);
        }
        break;
    case CMD_KIND_SPECIAL_BUILTIN:
        fprintf(out, verbose ? "%s is a special shell builtin\n" : "%s\n", name);
        break;
    case CMD_KIND_FUNCTION:
        fprintf(out, verbose ? "%s is a shell function\n" : "%s\n", name);
        break;
    case CMD_KIND_BUILTIN:
        fprintf(out, verbose ? "%s is a shell builtin\n" : "%s\n", name);
        break;
    case CMD_KIND_FILE:
        if (verbose)
            fprintf(out, "%s is %s\n", name, string_cstr(detail));
        else
            fprintf(out, "%s\n", string_cstr(detail));
        break;
    }
    if (detail)
        string_destroy(&detail);
    return true;
}

int builtin_command(miga_frame_t *frame, const strlist_t *args)
{
    Expects_not_null(frame);
    Expects_not_null(args);
    FILE *out = builtin_stdout(frame);

    int argc = strlist_size(args);
    bool default_path = false, terse = false, verbose = false;
    int first = 1;
    for (int i = 1; i < argc; i++)
    {
        const char *arg = string_cstr(strlist_at(args, i));
        if (strcmp(arg, "--") == 0)
        {
            first = i + 1;
            break;
        }
        if (arg[0] != '-' || arg[1] == '\0')
        {
            first = i;
            break;
        }
        for (const char *p = arg + 1; *p; p++)
        {
            if (*p == 'p')
                default_path = true;
            else if (*p == 'v')
                terse = true;
            else if (*p == 'V')
                verbose = true;
            else
            {
                fprintf(stderr, "command: -%c: invalid option\n", *p);
                fprintf(stderr, "command: usage: command [-p] [-v | -V] name [argument...]\n");
                return 2;
            }
        }
        first = i + 1;
    }

    if (!terse && !verbose)
    {
        /* "command" alone, or only options: nothing to run. (With a name the
         * executor intercepts the command before this builtin is reached.) */
        if (first < argc)
        {
            fprintf(stderr, "command: %s: cannot be run from here\n",
                    string_cstr(strlist_at(args, first)));
            return 1;
        }
        return 0;
    }

    int status = 0;
    for (int i = first; i < argc; i++)
        if (!command_describe(frame, string_cstr(strlist_at(args, i)), verbose, default_path, out))
            status = 1;
    return status;
}

int builtin_type(miga_frame_t *frame, const strlist_t *args)
{
    Expects_not_null(frame);
    Expects_not_null(args);
    FILE *out = builtin_stdout(frame);

    int argc = strlist_size(args);
    int first = 1;
    if (first < argc && strcmp(string_cstr(strlist_at(args, first)), "--") == 0)
        first++;
    int status = 0;
    for (int i = first; i < argc; i++)
        if (!command_describe(frame, string_cstr(strlist_at(args, i)), true, false, out))
            status = 127;
    return status;
}

/* ============================================================================
 * hash - remembered utility locations (XCU hash)
 *
 *   hash [utility...]
 *   hash -r
 *
 * hash adds each utility operand found through PATH to the list of remembered
 * locations (built-ins and functions are not remembered: POSIX says they are
 * not reported), reports the list when given no operands, and empties it
 * with -r. The shell still searches PATH for every command, so a location is
 * looked up again when it is reported and always reflects the current PATH.
 * A utility that is not found is a diagnosed error (status 1).
 * ============================================================================
 */
int builtin_hash(miga_frame_t *frame, const strlist_t *args)
{
    Expects_not_null(frame);
    Expects_not_null(args);

    int argc = strlist_size(args);
    int first = 1;
    bool forget = false;
    for (int i = 1; i < argc; i++)
    {
        const char *arg = string_cstr(strlist_at(args, i));
        if (strcmp(arg, "--") == 0)
        {
            first = i + 1;
            break;
        }
        if (arg[0] != '-' || arg[1] == '\0')
        {
            first = i;
            break;
        }
        for (const char *p = arg + 1; *p; p++)
        {
            if (*p == 'r')
                forget = true;
            else
            {
                fprintf(stderr, "hash: -%c: invalid option\n", *p);
                fprintf(stderr, "hash: usage: hash [-r] [utility...]\n");
                return 2;
            }
        }
        first = i + 1;
    }

    miga_exec_t *ex = frame->executor;
    if (forget && ex->hashed_names)
        strlist_destroy(&ex->hashed_names);

    if (first >= argc)
    {
        /* Report the remembered locations (none after -r) */
        if (!forget && ex->hashed_names)
        {
            FILE *out = builtin_stdout(frame);
            for (int i = 0; i < strlist_size(ex->hashed_names); i++)
            {
                string_t *path = command_search_path(
                    frame, string_cstr(strlist_at(ex->hashed_names, i)), false);
                if (path)
                {
                    fprintf(out, "%s\n", string_cstr(path));
                    string_destroy(&path);
                }
            }
        }
        return 0;
    }

    int status = 0;
    for (int i = first; i < argc; i++)
    {
        const string_t *name_str = strlist_at(args, i);
        const char *name = string_cstr(name_str);
        string_t *detail = NULL;
        command_kind_t kind = command_classify(frame, name, false, &detail);
        if (detail)
            string_destroy(&detail);
        if (kind == CMD_KIND_NONE)
        {
            fprintf(stderr, "hash: %s: not found\n", name);
            status = 1;
        }
        else if (kind == CMD_KIND_FILE)
        {
            if (!ex->hashed_names)
                ex->hashed_names = strlist_create();
            bool known = false;
            for (int j = 0; j < strlist_size(ex->hashed_names); j++)
                if (string_eq(strlist_at(ex->hashed_names, j), name_str))
                    known = true;
            if (!known)
                strlist_push_back(ex->hashed_names, name_str);
        }
    }
    return status;
}

#ifdef MIGA_POSIX_API
/* ============================================================================
 * ulimit - Set or report resource limits (POSIX.1-2024)
 *
 *   ulimit [-H|-S] -a
 *   ulimit [-H|-S] [-c|-d|-f|-n|-s|-t|-v] [newlimit]
 *
 * -c core file size and -f file size are in 512-byte blocks, -d data, -s
 * stack and -v address space in 1024-byte units, -n is the number of open
 * files and -t CPU seconds; -f is the default. -H and -S select the hard or
 * soft limit; setting a limit with neither sets both, and reporting reports
 * the soft limit. newlimit is a number or "unlimited". Status 1 for a value
 * the system refuses, 2 for a usage error.
 * ============================================================================
 */
typedef struct
{
    char option;
    int resource;
    rlim_t unit;
    const char *description;
} ulimit_resource_t;

static const ulimit_resource_t ulimit_resources[] = {
    {'c', RLIMIT_CORE, 512, "core file size (blocks)"},
    {'d', RLIMIT_DATA, 1024, "data segment size (kbytes)"},
    {'f', RLIMIT_FSIZE, 512, "file size (blocks)"},
    {'n', RLIMIT_NOFILE, 1, "open files"},
    {'s', RLIMIT_STACK, 1024, "stack size (kbytes)"},
    {'t', RLIMIT_CPU, 1, "cpu time (seconds)"},
#ifdef RLIMIT_AS
    {'v', RLIMIT_AS, 1024, "virtual memory (kbytes)"},
#endif
};
#define ULIMIT_NRESOURCES (sizeof ulimit_resources / sizeof ulimit_resources[0])

static void ulimit_print_value(FILE *out, rlim_t value, rlim_t unit)
{
    if (value == RLIM_INFINITY)
        fputs("unlimited\n", out);
    else
        fprintf(out, "%llu\n", (unsigned long long)(value / unit));
}

int builtin_ulimit(miga_frame_t *frame, const strlist_t *args)
{
    Expects_not_null(frame);
    Expects_not_null(args);
    FILE *out = builtin_stdout(frame);

    int argc = strlist_size(args);
    int first = argc;
    bool hard = false, soft = false, all = false;
    const ulimit_resource_t *res = NULL;
    for (int i = 1; i < argc; i++)
    {
        const char *arg = string_cstr(strlist_at(args, i));
        if (strcmp(arg, "--") == 0)
        {
            first = i + 1;
            break;
        }
        if (arg[0] != '-' || arg[1] == '\0' || isdigit((unsigned char)arg[1]))
        {
            first = i;
            break;
        }
        for (const char *p = arg + 1; *p; p++)
        {
            if (*p == 'H')
                hard = true;
            else if (*p == 'S')
                soft = true;
            else if (*p == 'a')
                all = true;
            else
            {
                const ulimit_resource_t *found = NULL;
                for (size_t r = 0; r < ULIMIT_NRESOURCES; r++)
                    if (ulimit_resources[r].option == *p)
                        found = &ulimit_resources[r];
                if (!found)
                {
                    fprintf(stderr, "ulimit: -%c: invalid option\n", *p);
                    fprintf(stderr, "ulimit: usage: ulimit [-H|-S] [-a|-c|-d|-f|-n|-s|-t|-v] "
                                    "[newlimit]\n");
                    return 2;
                }
                res = found;
            }
        }
    }
    if (first + 1 < argc || (all && first < argc))
    {
        fprintf(stderr, "ulimit: too many arguments\n");
        return 2;
    }

    struct rlimit rl;
    if (all)
    {
        for (size_t r = 0; r < ULIMIT_NRESOURCES; r++)
        {
            if (getrlimit(ulimit_resources[r].resource, &rl) != 0)
                continue;
            fprintf(out, "-%c: %-28s ", ulimit_resources[r].option,
                    ulimit_resources[r].description);
            ulimit_print_value(out, hard ? rl.rlim_max : rl.rlim_cur, ulimit_resources[r].unit);
        }
        return 0;
    }

    if (!res)
        res = &ulimit_resources[2]; /* -f */
    if (getrlimit(res->resource, &rl) != 0)
    {
        fprintf(stderr, "ulimit: %s\n", strerror(errno));
        return 1;
    }

    if (first >= argc)
    {
        ulimit_print_value(out, hard ? rl.rlim_max : rl.rlim_cur, res->unit);
        return 0;
    }

    const char *value = string_cstr(strlist_at(args, first));
    rlim_t limit;
    if (strcmp(value, "unlimited") == 0)
        limit = RLIM_INFINITY;
    else
    {
        char *end = NULL;
        errno = 0;
        unsigned long long n = strtoull(value, &end, 10);
        if (*value == '\0' || *end != '\0' || errno != 0 || *value == '-')
        {
            fprintf(stderr, "ulimit: %s: invalid number\n", value);
            return 2;
        }
        limit = (rlim_t)n * res->unit;
    }
    /* With neither -H nor -S both limits are set */
    if (hard || !soft)
        rl.rlim_max = limit;
    if (soft || !hard)
        rl.rlim_cur = limit;
    if (setrlimit(res->resource, &rl) != 0)
    {
        fprintf(stderr, "ulimit: %s\n", strerror(errno));
        return 1;
    }
    return 0;
}
#endif /* MIGA_POSIX_API */

/* ============================================================================
 * times - Print accumulated user and system times
 *
 * POSIX Synopsis:
 *   times
 *
 * The times utility shall write the accumulated user and system times for
 * the shell and for all of its child processes, in the following format:
 *   user_shell system_shell
 *   user_children system_children
 *
 * Times are printed in minutes and seconds, formatted as %dm%fs.
 *
 * Options:
 *   None
 *
 * Returns:
 *   0     Always succeeds
 * ============================================================================
 */

/**
 * Helper: Format time in minutes and seconds
 * Outputs format: "XmY.YYYYYYs" (minutes, seconds with six decimals)
 */
static void times_format_time(double seconds, char *buf, size_t buf_size)
{
    if (seconds < 0.0)
        seconds = 0.0;

    int minutes = (int)(seconds / 60.0);
    double secs = seconds - (minutes * 60.0);

    /* POSIX: "%dm%fs", and %f has six decimal places */
    snprintf(buf, buf_size, "%dm%fs", minutes, secs);
}

#ifdef MIGA_POSIX_API
#include <sys/times.h>

int builtin_times(miga_frame_t *frame, const strlist_t *args)
{
    (void)frame;
    (void)args;

    struct tms time_buf;
    char user_buf[32], sys_buf[32];

    /* Get clock ticks per second for conversion */
    long ticks_per_sec = sysconf(_SC_CLK_TCK);
    if (ticks_per_sec <= 0)
    {
        ticks_per_sec = 100; /* Fallback to common default */
    }

    /* Get accumulated times */
    if (times(&time_buf) == (clock_t)-1)
    {
        /* Error, but POSIX says times always returns 0 */
        fprintf(stderr, "times: failed to get process times\n");
        return 0;
    }

    /* Shell user and system time */
    double shell_user = (double)time_buf.tms_utime / ticks_per_sec;
    double shell_sys = (double)time_buf.tms_stime / ticks_per_sec;

    /* Children user and system time */
    double child_user = (double)time_buf.tms_cutime / ticks_per_sec;
    double child_sys = (double)time_buf.tms_cstime / ticks_per_sec;

    /* Print shell times */
    times_format_time(shell_user, user_buf, sizeof(user_buf));
    times_format_time(shell_sys, sys_buf, sizeof(sys_buf));
    printf("%s %s\n", user_buf, sys_buf);

    /* Print children times */
    times_format_time(child_user, user_buf, sizeof(user_buf));
    times_format_time(child_sys, sys_buf, sizeof(sys_buf));
    printf("%s %s\n", user_buf, sys_buf);

    return 0;
}

#elifdef MIGA_UCRT_API

int builtin_times(miga_frame_t *frame, const strlist_t *args)
{
    (void)frame;
    (void)args;

    char time_buf[32];

    /*
     * UCRT doesn't provide POSIX times() or easy access to user/system time
     * separation. We use clock() to get an approximation of CPU time used.
     *
     * Note: clock() returns processor time, which may not accurately reflect
     * real user/system breakdown. Child process times are not available
     * through standard UCRT.
     */

    clock_t cpu_time = clock();
    double cpu_seconds = 0.0;

    if (cpu_time != (clock_t)-1)
    {
        cpu_seconds = (double)cpu_time / CLOCKS_PER_SEC;
    }

    /* Print shell times (all attributed to user time, no system time available) */
    times_format_time(cpu_seconds, time_buf, sizeof(time_buf));
    printf("%s 0m0.000000s\n", time_buf);

    /* Print children times (not available via standard UCRT) */
    printf("0m0.000000s 0m0.000000s\n");

    return 0;
}

#else
/* ISO C fallback - minimal implementation using clock() */

int builtin_times(miga_frame_t *frame, const strlist_t *args)
{
    (void)frame;
    (void)args;

    char time_buf[32];

    /*
     * ISO C provides only clock() for processor time approximation.
     * We cannot separate user/system time or get child process times.
     */

    clock_t cpu_time = clock();
    double cpu_seconds = 0.0;

    if (cpu_time != (clock_t)-1)
    {
        cpu_seconds = (double)cpu_time / CLOCKS_PER_SEC;
    }

    /* Print shell times (best effort with available data) */
    times_format_time(cpu_seconds, time_buf, sizeof(time_buf));
    printf("%s 0m0.000000s\n", time_buf);

    /* Print children times (not available in ISO C) */
    printf("0m0.000000s 0m0.000000s\n");

    return 0;
}

#endif

/* ============================================================================
 * set - Set or unset shell options and positional parameters
 * ============================================================================
 */

static void builtin_set_print_options(miga_frame_t *frame, bool reusable_format);

/* Valid -o/+o option arguments for the set builtin */
static const char *builtin_set_valid_o_args[] = {
    "allexport", "errexit",  "ignoreeof", "monitor", "noclobber", "noglob", "noexec",
    "nounset",   "pipefail", "verbose",   "vi",      "xtrace",    NULL};

/* Check if an -o argument is valid */
static bool builtin_set_is_valid_o_arg(const char *arg)
{
    if (!arg)
        return false;

    for (int i = 0; builtin_set_valid_o_args[i]; i++)
    {
        if (strcmp(arg, builtin_set_valid_o_args[i]) == 0)
            return true;
    }
    return false;
}

/* Print all shell options (set -o) */
static bool builtin_set_option_value(const miga_frame_t *frame, const char *name)
{
    const exec_opt_flags_t *o = frame->opt_flags;
    if (!o)
        return false;
    if (strcmp(name, "allexport") == 0) return o->allexport;
    if (strcmp(name, "errexit") == 0) return o->errexit;
    if (strcmp(name, "ignoreeof") == 0) return o->ignoreeof;
    if (strcmp(name, "noclobber") == 0) return o->noclobber;
    if (strcmp(name, "noglob") == 0) return o->noglob;
    if (strcmp(name, "noexec") == 0) return o->noexec;
    if (strcmp(name, "nounset") == 0) return o->nounset;
    if (strcmp(name, "pipefail") == 0) return o->pipefail;
    if (strcmp(name, "verbose") == 0) return o->verbose;
    if (strcmp(name, "vi") == 0) return o->vi;
    if (strcmp(name, "xtrace") == 0) return o->xtrace;
    return false; /* monitor: not implemented */
}

/* Print the shell options: "set -o" as a table, "set +o" as set commands
 * that restore the current settings when re-read by the shell. */
static void builtin_set_print_options(miga_frame_t *frame, bool reusable_format)
{
    Expects_not_null(frame);
    FILE *out = builtin_stdout(frame);
    for (int i = 0; builtin_set_valid_o_args[i]; i++)
    {
        const char *name = builtin_set_valid_o_args[i];
        bool on = builtin_set_option_value(frame, name);
        if (reusable_format)
            fprintf(out, "set %co %s\n", on ? '-' : '+', name);
        else
            fprintf(out, "%-15s %s\n", name, on ? "on" : "off");
    }
}

int builtin_set(miga_frame_t *frame, const strlist_t *args)
{
    Expects_not_null(frame);
    Expects_not_null(args);

    // Shell option flags - initialized to -1 so we can detect "not mentioned"
    int flag_a = -1; /* allexport */
    int flag_b = -1; /* notify (job control) - not yet implemented */
    int flag_C = -1; /* noclobber */
    int flag_e = -1; /* errexit */
    int flag_f = -1; /* noglob */
    int flag_h = -1; /* remember command locations - not yet implemented */
    int flag_m = -1; /* monitor (job control) - not yet implemented */
    int flag_n = -1; /* noexec */
    int flag_u = -1; /* nounset */
    int flag_v = -1; /* verbose */
    int flag_x = -1; /* xtrace */

    /* Configure option_ex array for getopt_long_plus */
    struct option_ex long_options[] = {
        /* Short options that support both - and + with automatic flag handling */
        {.name = NULL, .has_arg = no_argument, .allow_plus = 1, .flag = &flag_a, .val = 'a'},
        {.name = NULL, .has_arg = no_argument, .allow_plus = 1, .flag = &flag_b, .val = 'b'},
        {.name = NULL, .has_arg = no_argument, .allow_plus = 1, .flag = &flag_C, .val = 'C'},
        {.name = NULL, .has_arg = no_argument, .allow_plus = 1, .flag = &flag_e, .val = 'e'},
        {.name = NULL, .has_arg = no_argument, .allow_plus = 1, .flag = &flag_f, .val = 'f'},
        {.name = NULL, .has_arg = no_argument, .allow_plus = 1, .flag = &flag_h, .val = 'h'},
        {.name = NULL, .has_arg = no_argument, .allow_plus = 1, .flag = &flag_m, .val = 'm'},
        {.name = NULL, .has_arg = no_argument, .allow_plus = 1, .flag = &flag_n, .val = 'n'},
        {.name = NULL, .has_arg = no_argument, .allow_plus = 1, .flag = &flag_u, .val = 'u'},
        {.name = NULL, .has_arg = no_argument, .allow_plus = 1, .flag = &flag_v, .val = 'v'},
        {.name = NULL, .has_arg = no_argument, .allow_plus = 1, .flag = &flag_x, .val = 'x'},

        /* 'o' needs special handling - it takes an argument */
        {.name = NULL, .has_arg = required_argument, .allow_plus = 1, .flag = NULL, .val = 'o'},

        /* Terminator */
        {0}};

    int argc = strlist_size(args);
    string_t *optstring_str = string_create_from_cstr("abCefhmnuvxo:");

    /* Track whether the user supplied "--" so we know to clear positional params */
    bool saw_double_dash = false;
    for (int i = 1; i < argc; i++)
    {
        if (string_eq_cstr(strlist_at(args, i), "--"))
        {
            saw_double_dash = true;
            break;
        }
    }

    int c;
    int longind = 0;
    bool print_o_options = false;
    bool reusable_format = false;
    bool options_changed = false;

    /* "set -o" / "set +o" with no option name print the settings. getopt
     * would demand an argument, so handle these forms first. */
    if (argc == 2 && (string_eq_cstr(strlist_at(args, 1), "-o") ||
                      string_eq_cstr(strlist_at(args, 1), "+o")))
    {
        string_destroy(&optstring_str);
        builtin_set_print_options(frame, string_eq_cstr(strlist_at(args, 1), "+o"));
        return 0;
    }

    /* Initialize getopt state for re-entrant parsing */
    struct getopt_state state;
    getopt_state_init(&state);
    /* Usage errors are reported through the frame, so that the shell treats
     * them as errors of a special built-in */
    state.opterr = 0;

    /* Use getopt_long_plus_r_string to parse options */
    while ((c = getopt_long_plus_r_string(args, optstring_str, long_options, &longind, &state)) != -1)
    {
        switch (c)
        {
        case 0:
            /* Long option set a flag, nothing else to do */
            break;

        case 'a':
        case 'b':
        case 'C':
        case 'e':
        case 'f':
        case 'h':
        case 'm':
        case 'n':
        case 'u':
        case 'v':
        case 'x':
            /* These are already handled by option_ex - flags are automatically set/unset */
            /* getopt validated allow_plus for us */
            break;

        case 'o':
            /* -o/+o option handling */
            if (!state.optarg)
            {
                /* "set -o" or "set +o" with no argument - print options */
                print_o_options = true;
                reusable_format = state.opt_plus_prefix; /* +o uses reusable format */
                break;
            }

            if (!builtin_set_is_valid_o_arg(state.optarg))
            {
                frame_set_error_printf(frame, "set: invalid -o option: %s", state.optarg);
                string_destroy(&optstring_str);
                return 2;
            }

            /* Set or unset the named option based on prefix */
            /* state.opt_plus_prefix = true means +o (unset), false means -o (set) */
            bool value = !state.opt_plus_prefix;
            /* Turning off an option that is not supported changes nothing
             * (so "set +o" output can be read back); turning it on fails */
            if (!frame_set_named_option_cstr(frame, state.optarg, value, state.opt_plus_prefix) &&
                value)
            {
                frame_set_error_printf(frame, "set: option '%s' not supported yet", state.optarg);
                string_destroy(&optstring_str);
                return 1;
            }
            options_changed = true;
            break;

        case '?':
            frame_set_error_printf(frame, "set: invalid option: %c%c",
                                   state.opt_plus_prefix ? '+' : '-', state.optopt);
            string_destroy(&optstring_str);
            return 2;

        default:
            frame_set_error_printf(frame, "set: internal error in option parsing");
            string_destroy(&optstring_str);
            return 2;
        }
    }

    string_destroy(&optstring_str);

    /* Handle special cases: set -o or set +o */
    if (print_o_options)
    {
        builtin_set_print_options(frame, reusable_format);
        return 0;
    }

    /* Remaining args start at state.optind */
    int new_param_count = argc - state.optind;
    bool have_positional_request = (new_param_count > 0) || saw_double_dash;

    /* Handle "set" with no options or arguments - print all variables */
    if (!have_positional_request)
    {
        /* No remaining arguments after options */
        bool any_flags = (flag_a != -1 || flag_b != -1 || flag_C != -1 || flag_e != -1 ||
                          flag_f != -1 || flag_h != -1 || flag_m != -1 || flag_n != -1 ||
                          flag_u != -1 || flag_v != -1 || flag_x != -1 || options_changed);

        if (!any_flags)
        {
            /* Pure "set" with no arguments - print all variables */
            frame_print_variables(frame, true, builtin_stdout(frame));
            return 0;
        }
    }

    /* Apply collected short options using frame API */
    if (flag_a != -1)
    {
        frame_set_named_option_cstr(frame, "allexport", (flag_a != 0), false);
        options_changed = true;
    }
    if (flag_C != -1)
    {
        frame_set_named_option_cstr(frame, "noclobber", (flag_C != 0), false);
        options_changed = true;
    }
    if (flag_e != -1)
    {
        frame_set_named_option_cstr(frame, "errexit", (flag_e != 0), false);
        options_changed = true;
    }
    if (flag_f != -1)
    {
        frame_set_named_option_cstr(frame, "noglob", (flag_f != 0), false);
        options_changed = true;
    }
    if (flag_n != -1)
    {
        frame_set_named_option_cstr(frame, "noexec", (flag_n != 0), false);
        options_changed = true;
    }
    if (flag_u != -1)
    {
        frame_set_named_option_cstr(frame, "nounset", (flag_u != 0), false);
        options_changed = true;
    }
    if (flag_v != -1)
    {
        frame_set_named_option_cstr(frame, "verbose", (flag_v != 0), false);
        options_changed = true;
    }
    if (flag_x != -1)
    {
        frame_set_named_option_cstr(frame, "xtrace", (flag_x != 0), false);
        options_changed = true;
    }

    /* Flags not yet implemented: b (notify), h (hashall), m (monitor) */

    /* Replace positional parameters if requested (includes explicit "set --") */
    if (have_positional_request)
    {
        /* Use strlist_create_slice to get remaining args directly */
        strlist_t *new_params = strlist_create_slice(args, state.optind, -1);

        /* Use frame API to replace positional parameters */
        frame_replace_positional_params(frame, new_params);
        strlist_destroy(&new_params);
    }

    return 0;
}

/* ============================================================================
 * unset - unset values and attributes of variables and functions
 * ============================================================================
 */
int builtin_unset(miga_frame_t *frame, const strlist_t *args)
{
    Expects_not_null(frame);
    Expects_not_null(args);

    int flag_f = 0;
    int flag_v = 0;
    int flag_err = 0;
    int err_count = 0;
    int c;
    string_t *opts = string_create_from_cstr("fv");
    struct getopt_state state;
    getopt_state_init(&state);

    while ((c = getopt_r_string(args, opts, &state)) != -1)
    {
        switch (c)
        {
        case 'f':
            if (flag_v)
                flag_err++;
            else
                flag_f++;
            break;
        case 'v':
            if (flag_f)
                flag_err++;
            else
                flag_v++;
            break;
        case '?':
            flag_err++;
            break;
        }
    }
    string_destroy(&opts);
    /* Errors are reported through the frame, so that the shell treats them
     * as errors of a special built-in (a non-interactive shell exits) */
    if (flag_err)
    {
        frame_set_error_printf(frame, "unset: usage: unset [-f|-v] name ...");
        return 2;
    }
    for (int i = state.optind; i < strlist_size(args); i++)
    {
        if (flag_f)
        {
            /* Unset function using frame API */
            /* POSIX: unsetting a function that is not defined is not an
             * error */
            miga_func_status_t err = frame_unset_function(frame, strlist_at(args, i));
            if (err == MIGA_FUNC_STATUS_EMPTY_NAME || err == MIGA_FUNC_STATUS_INVALID_NAME)
            {
                frame_set_error_printf(frame, "unset: %s: invalid function name",
                                       string_cstr(strlist_at(args, i)));
                err_count++;
            }
        }
        else
        {
            /* Unset variable using frame API. A variable that is not set
             * may still have the export or readonly attribute: unset removes
             * the former and fails for the latter. Unsetting a name that does
             * not exist at all is not an error. */
            if (frame_variable_is_readonly(frame, strlist_at(args, i)))
            {
                frame_set_error_printf(frame, "unset: %s: is read only",
                                       string_cstr(strlist_at(args, i)));
                err_count++;
            }
            else
            {
                const string_t *name = strlist_at(args, i);
                frame_unset_variable(frame, name);
                if (string_eq_cstr(name, "LINENO"))
                {
                    /* It is unspecified in the standard if LINENO can be unset.
                     * We'll allow it to be unset here, but, it will just come back when
                     * we parse another AST node. */
                    fprintf(stderr, "unset: variable 'LINENO' cannot be permanently unset\n");
                }
            }
        }
    }
    if (err_count > 0)
        return 1;
    return 0;
}

/* ============================================================================
 * alias - Define or display aliases
 *
 * POSIX Synopsis:
 *   alias [alias-name[=string] ...]
 *
 * Without arguments, alias writes a list of aliases in the form:
 *   alias name='value'
 *
 * With arguments, aliases are defined:
 *   alias name         - Prints the alias definition for name
 *   alias name=value   - Defines an alias for name
 *
 * Options:
 *   -p    Print all aliases in a reusable format (extension, same as no args)
 *
 * Returns:
 *   0     Success
 *   >0    One or more alias names not found (for lookup) or invalid
 * ============================================================================
 */

/**
 * Callback for printing aliases in the POSIX "name='value'" format
 */
static void alias_print_callback(const string_t *name, const string_t *value, void *context)
{
    (void)context;

    /* Escape single quotes in the value string */
    const char *val_str = string_cstr(value);
    printf("%s='", string_cstr(name));
    for (const char *p = val_str; *p; p++)
    {
        if (*p == '\'')
        {
            /* End single quote, add escaped quote, start new single quote */
            printf("'\\''");
        }
        else
        {
            putchar(*p);
        }
    }
    printf("'\n");
}

int builtin_alias(miga_frame_t *frame, const strlist_t *args)
{
    Expects_not_null(frame);
    Expects_not_null(args);


    int argc = strlist_size(args);
    bool print_all = false;
    int first_operand = 1;

    /* Parse options */
    for (int i = 1; i < argc; i++)
    {
        const char *arg = string_cstr(strlist_at(args, i));

        if (arg[0] != '-')
        {
            first_operand = i;
            break;
        }

        if (strcmp(arg, "--") == 0)
        {
            first_operand = i + 1;
            break;
        }

        /* Parse option characters */
        for (const char *p = arg + 1; *p; p++)
        {
            switch (*p)
            {
            case 'p':
                print_all = true;
                break;
            default:
                fprintf(stderr, "alias: -%c: invalid option\n", *p);
                fprintf(stderr, "alias: usage: alias [-p] [name[=value] ...]\n");
                return 2;
            }
        }

        first_operand = i + 1;
    }

    /* No arguments or -p: print all aliases */
    if (first_operand >= argc || print_all)
    {
        frame_for_each_alias(frame, alias_print_callback, NULL);

        /* If -p was given without other args, we're done */
        if (first_operand >= argc)
            return 0;
    }

    int exit_status = 0;

    /* Process each argument */
    for (int i = first_operand; i < argc; i++)
    {
        const string_t *arg = strlist_at(args, i);
        const char *arg_str = string_cstr(arg);

        /* Check if this is a definition (contains '=') */
        int eq_pos = string_find_cstr(arg, "=");

        if (eq_pos > 0)
        {
            /* This is a definition: name=value */
            string_t *name = string_substring(arg, 0, eq_pos);
            string_t *value = string_substring(arg, eq_pos + 1, string_length(arg));

            /* Validate alias name */
            if (!frame_alias_name_is_valid(string_cstr(name)))
            {
                fprintf(stderr, "alias: '%s': invalid alias name\n", string_cstr(name));
                string_destroy(&name);
                string_destroy(&value);
                exit_status = 1;
                continue;
            }

            /* Set the alias */
            if (!frame_set_alias(frame, name, value))
            {
                fprintf(stderr, "alias: failed to set alias '%s'\n", string_cstr(name));
                exit_status = 1;
            }

            string_destroy(&name);
            string_destroy(&value);
        }
        else if (eq_pos == 0)
        {
            /* '=' at start - invalid */
            fprintf(stderr, "alias: '=': invalid alias name\n");
            exit_status = 1;
        }
        else
        {
            /* No '=' - print the alias if it exists */
            if (!frame_alias_name_is_valid(arg_str))
            {
                fprintf(stderr, "alias: '%s': invalid alias name\n", arg_str);
                exit_status = 1;
                continue;
            }

            const string_t *value = frame_get_alias(frame, arg);
            if (value)
            {
                alias_print_callback(arg, value, NULL);
            }
            else
            {
                fprintf(stderr, "alias: %s: not found\n", arg_str);
                exit_status = 1;
            }
        }
    }

    return exit_status;
}

/* ============================================================================
 * unalias - Remove alias definitions
 *
 * POSIX Synopsis:
 *   unalias alias-name...
 *   unalias -a
 *
 * Removes the specified aliases. The -a option removes all aliases.
 *
 * Options:
 *   -a    Remove all aliases
 *
 * Returns:
 *   0     Success
 *   >0    One or more alias names not found
 * ============================================================================
 */

int builtin_unalias(miga_frame_t *frame, const strlist_t *args)
{
    Expects_not_null(frame);
    Expects_not_null(args);


    int argc = strlist_size(args);
    bool remove_all = false;
    int first_operand = 1;

    /* Parse options */
    for (int i = 1; i < argc; i++)
    {
        const char *arg = string_cstr(strlist_at(args, i));

        if (arg[0] != '-')
        {
            first_operand = i;
            break;
        }

        if (strcmp(arg, "--") == 0)
        {
            first_operand = i + 1;
            break;
        }

        /* Parse option characters */
        for (const char *p = arg + 1; *p; p++)
        {
            switch (*p)
            {
            case 'a':
                remove_all = true;
                break;
            default:
                fprintf(stderr, "unalias: -%c: invalid option\n", *p);
                fprintf(stderr, "unalias: usage: unalias [-a] name...\n");
                return 2;
            }
        }

        first_operand = i + 1;
    }

    /* Handle -a: remove all aliases */
    if (remove_all)
    {
        frame_clear_all_aliases(frame);
        return 0;
    }

    /* Need at least one alias name */
    if (first_operand >= argc)
    {
        fprintf(stderr, "unalias: usage: unalias [-a] name...\n");
        return 2;
    }

    int exit_status = 0;

    /* Remove each specified alias */
    for (int i = first_operand; i < argc; i++)
    {
        const string_t *name = strlist_at(args, i);

        if (!frame_remove_alias(frame, name))
        {
            fprintf(stderr, "unalias: %s: not found\n", string_cstr(name));
            exit_status = 1;
        }
    }

    return exit_status;
}

/* ============================================================================
 * getopts - Parse shell options
 *
 * POSIX Synopsis:
 *   getopts optstring name [args ...]
 *
 * Parses options from the shell positional parameters (or provided args),
 * sets the variable named by 'name' to the found option, and sets OPTARG/OPTIND.
 * Returns 0 if an option was found, 1 if no more options, 2 on error.
 * ============================================================================
 */
int builtin_getopts(miga_frame_t *frame, const strlist_t *args)
{
    Expects_not_null(frame);
    Expects_not_null(args);

    int argc = strlist_size(args);
    if (argc < 3)
    {
        frame_set_error_printf(frame, "getopts: usage: getopts optstring name [args ...]");
        return 2;
    }

    const string_t *optstring = strlist_at(args, 1);
    const string_t *name = strlist_at(args, 2);
    if (!optstring || string_empty(optstring) || !name || string_empty(name))
    {
        frame_set_error_printf(frame, "getopts: invalid optstring or name");
        return 2;
    }

    /* The operands: the arguments after name, else the positional params */
    strlist_t *operands = NULL;
    if (argc > 3)
        operands = strlist_create_slice(args, 3, -1);
    else
        operands = frame_get_all_positional_params(frame);
    int n = strlist_size(operands);

    /* A leading ':' selects silent error reporting */
    const char *opts = string_cstr(optstring);
    bool silent = opts[0] == ':';
    if (silent)
        opts++;

    /* OPTIND is the 1-based index of the next operand to look at. Within a
     * group such as -ab, the position of the next letter is remembered on
     * the executor for as long as OPTIND keeps its value. */
    int optind = 1;
    if (frame_has_variable_cstr(frame, "OPTIND"))
    {
        string_t *optind_var = frame_get_variable_cstr(frame, "OPTIND");
        optind = string_atoi(optind_var);
        string_destroy(&optind_var);
        if (optind < 1)
            optind = 1;
    }
    miga_exec_t *ex = frame->executor;
    int charpos = ex->getopts_optind == optind ? ex->getopts_charpos : 0;

    const char *arg = optind <= n ? string_cstr(strlist_at(operands, optind - 1)) : NULL;
    int status = 0;
    char optbuf[2] = {0, 0};

    if (charpos == 0 && arg && strcmp(arg, "--") == 0)
    {
        optind++;
        arg = NULL;
    }
    if (charpos == 0 && (!arg || arg[0] != '-' || arg[1] == '\0'))
    {
        /* End of options: name is set to ?, OPTIND to the first operand */
        frame_set_variable_cstr(frame, string_cstr(name), "?");
        frame_unset_variable_cstr(frame, "OPTARG");
        status = 1;
    }
    else
    {
        if (charpos == 0)
            charpos = 1;
        char c = arg[charpos++];
        const char *spec = c != ':' ? strchr(opts, c) : NULL;
        optbuf[0] = c;

        if (!spec)
        {
            /* Unknown option */
            if (silent)
                frame_set_variable_cstr(frame, "OPTARG", optbuf);
            else
            {
                fprintf(stderr, "getopts: illegal option -- %c\n", c);
                frame_unset_variable_cstr(frame, "OPTARG");
            }
            frame_set_variable_cstr(frame, string_cstr(name), "?");
        }
        else if (spec[1] == ':')
        {
            /* The option takes an argument: the rest of this operand, or the
             * next operand */
            if (arg[charpos] != '\0')
            {
                frame_set_variable_cstr(frame, "OPTARG", arg + charpos);
                frame_set_variable_cstr(frame, string_cstr(name), optbuf);
                optind++;
            }
            else if (optind < n)
            {
                frame_set_variable_cstr(frame, "OPTARG", string_cstr(strlist_at(operands, optind)));
                frame_set_variable_cstr(frame, string_cstr(name), optbuf);
                optind += 2;
            }
            else
            {
                /* Missing argument */
                if (silent)
                {
                    frame_set_variable_cstr(frame, "OPTARG", optbuf);
                    frame_set_variable_cstr(frame, string_cstr(name), ":");
                }
                else
                {
                    fprintf(stderr, "getopts: option requires an argument -- %c\n", c);
                    frame_unset_variable_cstr(frame, "OPTARG");
                    frame_set_variable_cstr(frame, string_cstr(name), "?");
                }
                optind++;
            }
            charpos = 0;
        }
        else
        {
            frame_set_variable_cstr(frame, string_cstr(name), optbuf);
            frame_unset_variable_cstr(frame, "OPTARG");
        }
        if (charpos > 0 && arg[charpos] == '\0')
        {
            optind++;
            charpos = 0;
        }
    }

    ex->getopts_optind = optind;
    ex->getopts_charpos = charpos;
    char indbuf[16];
    snprintf(indbuf, sizeof(indbuf), "%d", optind);
    frame_set_variable_cstr(frame, "OPTIND", indbuf);
    strlist_destroy(&operands);
    return status;
}

/* ============================================================================
 * cd - Change the shell working directory
 * ============================================================================
 */
#ifdef MIGA_UCRT_API
#define SECOND_HOME_VAR "USERPROFILE"
#else
#define SECOND_HOME_VAR NULL
#endif

static string_t *resolve_home(miga_frame_t *frame)
{
    const char *vars[] = {"HOME", SECOND_HOME_VAR};
    for (int i = 0; i < 2; i++)
    {
        if (!vars[i])
            continue;
        if (frame_has_variable_cstr(frame, vars[i]))
        {
            return frame_get_variable_cstr(frame, vars[i]);
        }
        const char *env = getenv(vars[i]);
        if (env && env[0] != '\0')
            return string_create_from_cstr(env);
    }
    return NULL;
}

#if defined(MIGA_POSIX_API) || defined(MIGA_UCRT_API)

/**
 * Canonicalize a path using string_t and strlist_t.
 * Removes dot components, resolves dot-dot, normalizes slashes.
 * Returns a new string_t* (caller must destroy).
 */
#define SLASHES "/\\"
string_t *cd_canonicalize_string(const string_t *path)
{
    if (!path || string_empty(path))
        return string_create_from_cstr(".");

    bool rooted = (string_front(path) == '/' || string_front(path) == '\\');

    strlist_t *raw = strlist_create_from_string_split_cstr(path, SLASHES);
    strlist_t *parts = strlist_create();

    for (int i = 0; i < strlist_size(raw); i++)
    {
        const string_t *comp = strlist_at(raw, i);

        if (string_empty(comp) || string_eq_cstr(comp, "."))
        {
            // skip
        }
        else if (string_eq_cstr(comp, ".."))
        {
            int size = strlist_size(parts);
            if (size > 0 && !string_eq_cstr(strlist_at(parts, size - 1), ".."))
                strlist_erase(parts, size - 1);
            else if (!rooted)
            {
                string_t *dotdot = string_create_from_cstr("..");
                strlist_move_push_back(parts, &dotdot);
            }
            // else: at rooted root, silently discard
        }
        else
        {
            string_t *copy = string_create_from(comp);
            strlist_move_push_back(parts, &copy);
        }
    }

    string_t *out = strlist_join(parts, "/");
    if (rooted)
        string_insert_cstr(out, 0, "/");
    if (string_empty(out))
        string_set_cstr(out, rooted ? "/" : ".");

    strlist_destroy(&raw);
    strlist_destroy(&parts);
    return out;
}

/**
 * Perform the actual chdir + PWD/OLDPWD update.
 * target    - the resolved path to cd into
 * print_dir - if true, print the new directory to stdout (cd - case)
 * flag_P    - if true, set PWD via getcwd (physical), else use logical curpath
 * flag_e    - if true and -P and getcwd fails, return 1 instead of 0
 */
static int cd_do_chdir(miga_frame_t *frame,
                       const string_t *logical_path, // for -L PWD
                       const string_t *chdir_target, // what we actually chdir()
                       bool print_dir, bool flag_P, bool flag_e)
{
    char *old_cwd = GETCWD(NULL, 0);
    if (!old_cwd)
    {
        fprintf(stderr, "cd: cannot determine current directory: %s\n", strerror(errno));
        return 1;
    }

    if (CHDIR(string_cstr(chdir_target)) != 0)
    {
        int saved_errno = errno;
        free(old_cwd);
        switch (saved_errno)
        {
        case ENOENT:
            fprintf(stderr, "cd: %s: No such file or directory\n", string_cstr(chdir_target));
            break;
        case EACCES:
            fprintf(stderr, "cd: %s: Permission denied\n", string_cstr(chdir_target));
            break;
        case ENOTDIR:
            fprintf(stderr, "cd: %s: Not a directory\n", string_cstr(chdir_target));
            break;
        default:
            fprintf(stderr, "cd: %s: %s\n", string_cstr(chdir_target), strerror(saved_errno));
            break;
        }
        return 1;
    }

    // Determine new PWD
    char *new_cwd = NULL;
    int exit_status = 0;

    if (flag_P)
    {
        /* Keep every new_cwd path in arena memory (xstrdup) so one xfree fits */
        char *sys_cwd = GETCWD(NULL, 0);
        new_cwd = sys_cwd ? xstrdup(sys_cwd) : NULL;
        free(sys_cwd);
        if (!new_cwd)
        {
            fprintf(stderr, "cd: warning: cannot determine new directory: %s\n", strerror(errno));
            if (flag_e)
            {
                free(old_cwd);
                return 1;
            }
            exit_status = 0; // -P without -e: succeed anyway
            new_cwd = xstrdup(string_cstr(chdir_target));
        }
    }
    else
    {
        // -L (default): use the logical curpath (target as we computed it)
        new_cwd = xstrdup(string_cstr(logical_path));
    }

    if (print_dir)
        printf("%s\n", new_cwd);

    /* OLDPWD is the value PWD had (the logical directory), falling back to
     * the physical one when PWD is unset or empty */
    string_t *old_pwd = frame_has_variable_cstr(frame, "PWD") ? frame_get_variable_cstr(frame, "PWD")
                                                              : NULL;
    if (old_pwd && !string_empty(old_pwd))
        frame_set_persistent_variable_cstr(frame, "OLDPWD", string_cstr(old_pwd));
    else
        frame_set_persistent_variable_cstr(frame, "OLDPWD", old_cwd);
    if (old_pwd)
        string_destroy(&old_pwd);
    frame_set_persistent_variable_cstr(frame, "PWD", new_cwd);
    free(old_cwd); /* from getcwd(3) */
    xfree(new_cwd);
    return exit_status;
}

#endif // MIGA_POSIX_API || MIGA_UCRT_API

int builtin_cd(miga_frame_t *frame, const strlist_t *args)
{
    Expects_not_null(frame);
    Expects_not_null(args);


    bool flag_L = true;
    bool flag_P = false;
    bool flag_e = false;
    int flag_err = 0;
    int c;

    string_t *opts = string_create_from_cstr("LPe");
    struct getopt_state state;
    getopt_state_init(&state);
    state.opterr = 0; /* the message is printed below */
    while ((c = getopt_r_string(args, opts, &state)) != -1)
    {
        switch (c)
        {
        case 'L':
            flag_L = true;
            flag_P = false;
            break;
        case 'P':
            flag_P = true;
            flag_L = false;
            break;
        case 'e':
            flag_e = true;
            break;
        case '?':
            fprintf(stderr, "cd: -%c: invalid option\n", state.optopt);
            flag_err++;
            break;
        }
    }
    string_destroy(&opts);

    if (!flag_P)
        flag_e = false;

    if (flag_err)
    {
        fprintf(stderr, "usage: cd [-L|-P [-e]] [directory]\n");
        return 2;
    }

#if !defined(MIGA_POSIX_API) && !defined(MIGA_UCRT_API)
    fprintf(stderr, "cd: directory change not supported on this platform\n");
    return 1;
#else

    int remaining = strlist_size(args) - state.optind;
    if (remaining > 1)
    {
        fprintf(stderr, "cd: too many arguments\n");
        return 1;
    }

    string_t *curpath = NULL;
    bool print_dir = false;

    if (remaining == 0)
    {
        curpath = resolve_home(frame);
        if (!curpath)
        {
            fprintf(stderr, "cd: HOME not set\n");
            return 1;
        }
    }
    else
    {
        const string_t *arg = strlist_at(args, state.optind);

        if (string_empty(arg))
        {
            fprintf(stderr, "cd: empty directory argument\n");
            return 1;
        }

        if (string_eq_cstr(arg, "-"))
        {
            if (!frame_has_variable_cstr(frame, "OLDPWD"))
            {
                fprintf(stderr, "cd: OLDPWD not set\n");
                return 1;
            }
            curpath = frame_get_variable_cstr(frame, "OLDPWD");
            if (string_empty(curpath))
            {
                string_destroy(&curpath);
                fprintf(stderr, "cd: OLDPWD is empty\n");
                return 1;
            }
            print_dir = true;
        }
        else if (string_starts_with_cstr(arg, "/")
#ifdef MIGA_UCRT_API
                 || string_starts_with_cstr(arg, "\\")
#endif
                 || string_starts_with_cstr(arg, ".") || string_contains_cstr(arg, "/"))
        {
            // Absolute, or explicitly relative (./ or ../), or contains /: skip CDPATH
            curpath = string_create_from(arg);
        }
        else
        {
            // Search CDPATH
            bool found = false;
            if (frame_has_variable_cstr(frame, "CDPATH"))
            {
#ifdef MIGA_UCRT_API
                const char sep = ';';
#else
                const char sep = ':';
#endif
                string_t *cdpath = frame_get_variable_cstr(frame, "CDPATH");
                strlist_t *cdpath_entries =
                    strlist_create_from_string_split_char(cdpath, sep);
                string_destroy(&cdpath);

                for (int i = 0; i < strlist_size(cdpath_entries); i++)
                {
                    const string_t *entry = strlist_at(cdpath_entries, i);
                    string_t *candidate;
                    if (string_empty(entry))
                    {
                        candidate = string_create_from_cstr("./");
                        string_append(candidate, arg);
                    }
                    else
                    {
                        candidate = string_create_from(entry);
                        string_append_cstr(candidate, "/");
                        string_append(candidate, arg);
                    }
                    STAT_T st;
                    if (STAT(string_cstr(candidate), &st) == 0 && S_ISDIR(st.st_mode))
                    {
                        found = true;
                        curpath = candidate;
                        print_dir = !string_empty(entry);
                        break;
                    }
                    string_destroy(&candidate);
                }
                strlist_destroy(&cdpath_entries);
            }

            if (!found)
                curpath = string_create_from(arg);
        }
    }

    // Steps 7-8: prepend PWD if curpath is not absolute, to get a full
    // logical path for canonicalization
    if (!flag_P && !string_starts_with_cstr(curpath, "/")
#ifdef MIGA_UCRT_API
        && !string_starts_with_cstr(curpath, "\\")
#endif
    )
    {
        string_t *pwd;
        if (frame_has_variable_cstr(frame, "PWD"))
        {
            pwd = frame_get_variable_cstr(frame, "PWD");
            if (string_empty(pwd))
                string_set_cstr(pwd, ".");
        }
        else
        {
            pwd = string_create_from_cstr(".");
        }
        string_t *abs = string_create_from(pwd);
        string_destroy(&pwd);
        string_append_cstr(abs, "/");
        string_append(abs, curpath);
        string_consume(curpath, &abs);
    }

    string_t *target;
    int result;
    if (flag_P)
    {
        char *physical = NULL;
#ifdef MIGA_POSIX_API
        physical = realpath(string_cstr(curpath), NULL);
#elifdef MIGA_UCRT_API
        physical = _fullpath(NULL, string_cstr(curpath), 0);
#endif
        if (!physical)
        {
            fprintf(stderr, "cd: cannot resolve path '%s': %s\n", string_cstr(curpath),
                    strerror(errno));
            string_destroy(&curpath);
            return 1;
        }
        target = string_create_from_cstr(physical);
        free(physical);
        result = cd_do_chdir(frame, curpath, target, print_dir, flag_P, flag_e);
    }
    else
    {
        target = cd_canonicalize_string(curpath);
        if (!target)
        {
            string_destroy(&curpath);
            return 1;
        }
        result = cd_do_chdir(frame, target, target, print_dir, flag_P, flag_e);
    }

    string_destroy(&curpath);
    string_destroy(&target);
    return result;
#endif // MIGA_POSIX_API || MIGA_UCRT_API
}

/* ============================================================================
 * pwd - Print working directory
 * ============================================================================ */
static int builtin_finish_output(FILE *out, const char *name);

int builtin_pwd(miga_frame_t *frame, const strlist_t *args)
{
    Expects_not_null(frame);
    Expects_not_null(args);
    FILE *out = builtin_stdout(frame); /* honours redirections in every configuration */


    bool flag_L = true;
    bool flag_P = false;
    int flag_err = 0;
    int c;

    string_t *opts = string_create_from_cstr("LP");
    struct getopt_state state;
    getopt_state_init(&state);
    state.opterr = 0; /* the message is printed below */
    while ((c = getopt_r_string(args, opts, &state)) != -1)
    {
        switch (c)
        {
        case 'L':
            flag_L = true;
            flag_P = false;
            break;
        case 'P':
            flag_P = true;
            flag_L = false;
            break;
        case '?':
            fprintf(stderr, "pwd: -%c: invalid option\n", state.optopt);
            flag_err++;
            break;
        }
    }
    string_destroy(&opts);

    if (flag_err)
    {
        fprintf(stderr, "usage: pwd [-L|-P]\n");
        return 2;
    }

    if (state.optind < strlist_size(args))
    {
        fprintf(stderr, "pwd: too many arguments\n");
        return 1;
    }

    // -L (or default): try PWD first — works on all platforms
    if (flag_L)
    {
        if (frame_has_variable_cstr(frame, "PWD"))
        {
            string_t *pwd_var = frame_get_variable_cstr(frame, "PWD");
            bool usable = !string_empty(pwd_var);
#ifdef MIGA_POSIX_API
            /* POSIX: PWD is used only if it is an absolute pathname of the
             * current directory with no . or .. components; otherwise pwd
             * behaves as with -P */
            if (usable)
            {
                const char *pw = string_cstr(pwd_var);
                struct stat st_pwd, st_dot;
                usable = pw[0] == '/' && strstr(pw, "/./") == NULL && strstr(pw, "/../") == NULL;
                size_t n = strlen(pw);
                if (usable && ((n >= 2 && strcmp(pw + n - 2, "/.") == 0) ||
                               (n >= 3 && strcmp(pw + n - 3, "/..") == 0)))
                    usable = false;
                if (usable)
                    usable = stat(pw, &st_pwd) == 0 && stat(".", &st_dot) == 0 &&
                             st_pwd.st_dev == st_dot.st_dev && st_pwd.st_ino == st_dot.st_ino;
            }
#endif
            if (usable)
            {
                fprintf(out, "%s\n", string_cstr(pwd_var));
                string_destroy(&pwd_var);
                return builtin_finish_output(out, "pwd");
            }
            string_destroy(&pwd_var);
        }
        // PWD not set or empty: fall through
    }

#if !defined(MIGA_POSIX_API) && !defined(MIGA_UCRT_API)
    // No getcwd available — if we get here, PWD was unset/empty or -P was requested
    fprintf(stderr, "pwd: cannot determine current directory: platform not supported\n");
    return 1;
#else
    char *cwd = GETCWD(NULL, 0);
    if (!cwd)
    {
        fprintf(stderr, "pwd: cannot determine current directory: %s\n", strerror(errno));
        return 1;
    }
    fprintf(out, "%s\n", cwd);
    free(cwd);
    return builtin_finish_output(out, "pwd");
#endif
}

#if defined(MIGA_POSIX_API) || defined(MIGA_UCRT_API)
#undef CHDIR
#undef GETCWD
#undef STAT
#undef STAT_T
#endif

/* ============================================================================
 * jobs - Job control builtins
 * ============================================================================
 */

static void wait_forget_completed_jobs(miga_frame_t *frame, int only_job_id);

int builtin_jobs(miga_frame_t *frame, const strlist_t *args)
{

    if (!frame)
        return 1;

    /* Collect the background jobs that have finished, so that they are not
     * reported as still running (the reaper otherwise only runs between
     * commands). */
    if (frame->executor)
        exec_reap_background_jobs(frame->executor, false);

    /* Check if there are any jobs */
    if (!exec_has_jobs(frame->executor))
    {
        /* No jobs - nothing to show */
        return 0;
    }

    exec_jobs_format_t format = EXEC_JOBS_FORMAT_DEFAULT;
    int first_operand = 1; /* Index of first non-option argument */
    int exit_status = 0;

    /* Parse options */
    int argc = strlist_size(args);
    for (int i = 1; i < argc; i++)
    {
        const char *arg = string_cstr(strlist_at(args, i));

        if (arg[0] != '-')
        {
            first_operand = i;
            break;
        }

        if (strcmp(arg, "--") == 0)
        {
            first_operand = i + 1;
            break;
        }

        /* Parse option characters */
        for (const char *p = arg + 1; *p; p++)
        {
            switch (*p)
            {
            case 'l':
                format = EXEC_JOBS_FORMAT_LONG;
                break;
            case 'p':
                format = EXEC_JOBS_FORMAT_PID_ONLY;
                break;
            default:
                fprintf(stderr, "jobs: -%c: invalid option\n", *p);
                fprintf(stderr, "jobs: usage: jobs [-lp] [job_id ...]\n");
                return 2;
            }
        }

        first_operand = i + 1;
    }

    /* If specific job_ids are given, show only those */
    if (first_operand < argc)
    {
        for (int i = first_operand; i < argc; i++)
        {
            const string_t *arg_str = strlist_at(args, i);
            int job_id = exec_parse_job_id(frame->executor, arg_str);

            if (job_id < 0)
            {
                fprintf(stderr, "jobs: %s: no such job\n", string_cstr(arg_str));
                exit_status = 1;
                continue;
            }

            if (!exec_print_job_by_id(frame->executor, job_id, format, builtin_stdout(frame)))
            {
                fprintf(stderr, "jobs: %s: no such job\n", string_cstr(arg_str));
                exit_status = 1;
            }
            /* A finished job whose status was reported is forgotten (POSIX) */
            else if (format != EXEC_JOBS_FORMAT_PID_ONLY)
                wait_forget_completed_jobs(frame, job_id);
        }
    }
    else
    {
        /* No job_ids specified - show all jobs */
        exec_print_all_jobs(frame->executor, format, builtin_stdout(frame));
        /* Finished jobs whose status was reported are forgotten (POSIX) */
        if (format != EXEC_JOBS_FORMAT_PID_ONLY)
            wait_forget_completed_jobs(frame, 0);
    }

    return exit_status;
}

/* ============================================================================
 * kill - Send a signal to a job or process
 *
 * POSIX Synopsis:
 *   kill -s signal_name pid ...
 *   kill -l [exit_status]
 *   kill [-signal_name] pid ...
 *   kill [-signal_number] pid ...
 *
 * Options:
 *   -l           List signal names
 *   -s signame   Specify signal by name (e.g., TERM, KILL)
 *   -signal      Specify signal by name or number (e.g., -TERM, -9)
 *
 * Arguments:
 *   pid          Process ID or job specification (%n, %%, etc.)
 *
 * Default signal is SIGTERM.
 * ============================================================================
 */

/* Signal name to number mapping */
typedef struct kill_signal_map_t
{
    const char *name;
    int number;
} kill_signal_map_t;

/* Standard POSIX signals */
static const kill_signal_map_t kill_signal_table[] = {
#ifdef SIGHUP
    {"HUP", SIGHUP},
    {"SIGHUP", SIGHUP},
#endif
#ifdef SIGINT
    {"INT", SIGINT},
    {"SIGINT", SIGINT},
#endif
#ifdef SIGQUIT
    {"QUIT", SIGQUIT},
    {"SIGQUIT", SIGQUIT},
#endif
#ifdef SIGILL
    {"ILL", SIGILL},
    {"SIGILL", SIGILL},
#endif
#ifdef SIGTRAP
    {"TRAP", SIGTRAP},
    {"SIGTRAP", SIGTRAP},
#endif
#ifdef SIGABRT
    {"ABRT", SIGABRT},
    {"SIGABRT", SIGABRT},
#endif
#ifdef SIGFPE
    {"FPE", SIGFPE},
    {"SIGFPE", SIGFPE},
#endif
#ifdef SIGKILL
    {"KILL", SIGKILL},
    {"SIGKILL", SIGKILL},
#endif
#ifdef SIGBUS
    {"BUS", SIGBUS},
    {"SIGBUS", SIGBUS},
#endif
#ifdef SIGSEGV
    {"SEGV", SIGSEGV},
    {"SIGSEGV", SIGSEGV},
#endif
#ifdef SIGSYS
    {"SYS", SIGSYS},
    {"SIGSYS", SIGSYS},
#endif
#ifdef SIGPIPE
    {"PIPE", SIGPIPE},
    {"SIGPIPE", SIGPIPE},
#endif
#ifdef SIGALRM
    {"ALRM", SIGALRM},
    {"SIGALRM", SIGALRM},
#endif
#ifdef SIGTERM
    {"TERM", SIGTERM},
    {"SIGTERM", SIGTERM},
#endif
#ifdef SIGUSR1
    {"USR1", SIGUSR1},
    {"SIGUSR1", SIGUSR1},
#endif
#ifdef SIGUSR2
    {"USR2", SIGUSR2},
    {"SIGUSR2", SIGUSR2},
#endif
#ifdef SIGCHLD
    {"CHLD", SIGCHLD},
    {"SIGCHLD", SIGCHLD},
#endif
#ifdef SIGCONT
    {"CONT", SIGCONT},
    {"SIGCONT", SIGCONT},
#endif
#ifdef SIGSTOP
    {"STOP", SIGSTOP},
    {"SIGSTOP", SIGSTOP},
#endif
#ifdef SIGTSTP
    {"TSTP", SIGTSTP},
    {"SIGTSTP", SIGTSTP},
#endif
#ifdef SIGTTIN
    {"TTIN", SIGTTIN},
    {"SIGTTIN", SIGTTIN},
#endif
#ifdef SIGTTOU
    {"TTOU", SIGTTOU},
    {"SIGTTOU", SIGTTOU},
#endif
#ifdef SIGURG
    {"URG", SIGURG},
    {"SIGURG", SIGURG},
#endif
#ifdef SIGXCPU
    {"XCPU", SIGXCPU},
    {"SIGXCPU", SIGXCPU},
#endif
#ifdef SIGXFSZ
    {"XFSZ", SIGXFSZ},
    {"SIGXFSZ", SIGXFSZ},
#endif
#ifdef SIGVTALRM
    {"VTALRM", SIGVTALRM},
    {"SIGVTALRM", SIGVTALRM},
#endif
#ifdef SIGPROF
    {"PROF", SIGPROF},
    {"SIGPROF", SIGPROF},
#endif
#ifdef SIGWINCH
    {"WINCH", SIGWINCH},
    {"SIGWINCH", SIGWINCH},
#endif
#ifdef SIGIO
    {"IO", SIGIO},
    {"SIGIO", SIGIO},
#endif
    {NULL, 0}};

/**
 * Convert signal name to number.
 * Returns -1 if not found.
 */
static int kill_signal_name_to_number(const char *name)
{
    /* Check for numeric signal */
    char *endptr;
    long val = strtol(name, &endptr, 10);
    if (*endptr == '\0' && val >= 0 && val < NSIG)
    {
        return (int)val;
    }

    /* Look up by name */
    for (const kill_signal_map_t *p = kill_signal_table; p->name != NULL; p++)
    {
        if (ascii_strcasecmp(name, p->name) == 0)
        {
            return p->number;
        }
    }

    return -1;
}

/**
 * Convert signal number to name (without SIG prefix).
 * Returns NULL if not found.
 */
static const char *kill_signal_number_to_name(int signum)
{
    for (const kill_signal_map_t *p = kill_signal_table; p->name != NULL; p++)
    {
        if (p->number == signum && strncmp(p->name, "SIG", 3) != 0)
        {
            return p->name;
        }
    }
    return NULL;
}

/**
 * Print list of signal names.
 */
static void kill_list_signals(void)
{
    int col = 0;
    for (const kill_signal_map_t *p = kill_signal_table; p->name != NULL; p++)
    {
        /* Only print short names (without SIG prefix) */
        if (strncmp(p->name, "SIG", 3) != 0)
        {
            printf("%2d) %-10s", p->number, p->name);
            col++;
            if (col >= 5)
            {
                printf("\n");
                col = 0;
            }
        }
    }
    if (col > 0)
    {
        printf("\n");
    }
}

/**
 * Convert exit status to signal name (for -l option with argument).
 */
static void kill_list_signal_for_status(int status)
{
    /* If status > 128, it's 128 + signal_number */
    int signum = (status > 128) ? (status - 128) : status;
    const char *name = kill_signal_number_to_name(signum);
    if (name)
    {
        printf("%s\n", name);
    }
    else
    {
        printf("%d\n", signum);
    }
}

/**
 * Send a signal to a process.
 * Returns 0 on success, non-zero on failure.
 */
static int kill_send_signal(miga_frame_t *frame, int signum, intptr_t pid, const char *target_str)
{
#ifdef MIGA_POSIX_API
    (void)frame;
    if (kill((pid_t)pid, signum) != 0)
    {
        fprintf(stderr, "kill: (%ld) - %s\n", (long)pid, strerror(errno));
        return 1;
    }
    return 0;
#elifdef MIGA_UCRT_API
    /* On Windows, we can only terminate processes, not send arbitrary signals */
    if (signum == SIGTERM
#ifdef SIGKILL
        || signum == SIGKILL
#endif
#ifdef SIGINT
        || signum == SIGINT
#endif
    )
    {
        /* Search for process handle in job store using iterator */
        if (frame && frame->executor && frame->executor->jobs)
        {
            job_process_iterator_t iter = job_store_active_processes_begin(frame->executor->jobs);
            while (job_store_active_processes_next(&iter))
            {
                if (job_store_iter_get_pid(&iter) == pid)
                {
                    uintptr_t handle = (uintptr_t)job_store_iter_get_handle(&iter);
                    if (handle != 0)
                    {
                        if (TerminateProcess((HANDLE)handle, 1))
                        {
                            /* Update job state */
                            job_store_iter_set_state(&iter, JOB_TERMINATED, 128 + signum);
                            return 0;
                        }
                        else
                        {
                            fprintf(stderr, "kill: (%ld) - failed to terminate process\n",
                                    (long)pid);
                            return 1;
                        }
                    }
                }
            }
        }

        /* Process not found in job store - try to open it directly */
        HANDLE hProcess = OpenProcess(PROCESS_TERMINATE, FALSE, (DWORD)pid);
        if (hProcess != NULL)
        {
            BOOL result = TerminateProcess(hProcess, 1);
            CloseHandle(hProcess);
            if (result)
            {
                return 0;
            }
        }

        fprintf(stderr, "kill: (%ld) - No such process or access denied\n", (long)pid);
        return 1;
    }
    else
    {
        fprintf(stderr, "kill: signal %d not supported on this platform\n", signum);
        return 1;
    }
#else
    (void)frame;
    (void)signum;
    (void)pid;
    (void)target_str;
    fprintf(stderr, "kill: not supported on this platform\n");
    return 1;
#endif
}

/**
 * Send a signal to all processes in a job.
 * Returns 0 on success, non-zero on failure.
 */
static int kill_send_to_job(miga_frame_t *frame, int signum, int job_id, const char *target_str)
{
    if (!frame || !frame->executor || !frame->executor->jobs)
    {
        fprintf(stderr, "kill: %s: no such job\n", target_str);
        return 1;
    }

    job_t *job = job_store_find(frame->executor->jobs, job_id);
    if (!job)
    {
        fprintf(stderr, "kill: %s: no such job\n", target_str);
        return 1;
    }

#ifdef MIGA_POSIX_API
    if (frame->executor->job_control_disabled)
    {
        /* Without job control a job is not a process group of its own:
         * signal each of its processes that is still running. */
        int errors = 0;
        for (process_t *proc = job->processes; proc; proc = proc->next)
        {
            if (proc->state == JOB_DONE || proc->state == JOB_TERMINATED)
                continue;
            if (kill(proc->pid, signum) != 0 && errno != ESRCH)
            {
                fprintf(stderr, "kill: %s - %s\n", target_str, strerror(errno));
                errors++;
            }
        }
        return errors ? 1 : 0;
    }

    /* Send signal to the process group */
    if (kill(-job->pgid, signum) != 0)
    {
        fprintf(stderr, "kill: %s - %s\n", target_str, strerror(errno));
        return 1;
    }
    return 0;
#elifdef MIGA_UCRT_API
    /* On Windows, iterate through processes in the job using the iterator */
    if (signum != SIGTERM
#ifdef SIGKILL
        && signum != SIGKILL
#endif
#ifdef SIGINT
        && signum != SIGINT
#endif
    )
    {
        fprintf(stderr, "kill: signal %d not supported on this platform\n", signum);
        return 1;
    }

    int errors = 0;
    int terminated = 0;

    /* Use iterator to find processes belonging to this job */
    job_process_iterator_t iter = job_store_active_processes_begin(frame->executor->jobs);
    while (job_store_active_processes_next(&iter))
    {
        if (job_store_iter_get_job_id(&iter) == job_id)
        {
            uintptr_t handle = (uintptr_t)job_store_iter_get_handle(&iter);
            intptr_t pid = job_store_iter_get_pid(&iter);

            if (handle != 0)
            {
                if (TerminateProcess((HANDLE)handle, 1))
                {
                    job_store_iter_set_state(&iter, JOB_TERMINATED, 128 + signum);
                    terminated++;
                }
                else
                {
                    fprintf(stderr, "kill: %s (pid %ld) - failed to terminate process\n",
                            target_str, (long)pid);
                    errors++;
                }
            }
            else
            {
                fprintf(stderr, "kill: %s (pid %ld) - no handle available\n", target_str,
                        (long)pid);
                errors++;
            }
        }
    }

    if (terminated == 0 && errors == 0)
    {
        fprintf(stderr, "kill: %s: no active processes in job\n", target_str);
        return 1;
    }

    return errors > 0 ? 1 : 0;
#else
    /* Send to each process in the job */
    int errors = 0;
    size_t proc_count = job_process_count(job);
    for (size_t i = 0; i < proc_count; i++)
    {
        intptr_t pid = job_get_process_pid(job, i);
        if (pid > 0)
        {
            errors += kill_send_signal(frame, signum, pid, target_str);
        }
    }
    return errors > 0 ? 1 : 0;
#endif
}

int builtin_kill(miga_frame_t *frame, const strlist_t *args)
{
    Expects_not_null(frame);
    Expects_not_null(args);


    int argc = strlist_size(args);

    if (argc < 2)
    {
        fprintf(stderr, "kill: usage: kill [-s sigspec | -sigspec] pid | jobspec ...\n");
        fprintf(stderr, "       kill -l [sigspec]\n");
        return 2;
    }

    int signal_num = SIGTERM; /* Default signal */
    int first_operand = 1;
    bool list_signals = false;
    int exit_status = 0;

    /* Parse options */
    for (int i = 1; i < argc; i++)
    {
        const char *arg = string_cstr(strlist_at(args, i));

        /* Check for -l (list signals) */
        if (strcmp(arg, "-l") == 0 || strcmp(arg, "-L") == 0)
        {
            list_signals = true;
            first_operand = i + 1;
            break;
        }

        /* Check for -s signame */
        if (strcmp(arg, "-s") == 0)
        {
            if (i + 1 >= argc)
            {
                fprintf(stderr, "kill: -s requires an argument\n");
                return 2;
            }
            const char *signame = string_cstr(strlist_at(args, i + 1));
            signal_num = kill_signal_name_to_number(signame);
            if (signal_num < 0)
            {
                fprintf(stderr, "kill: %s: invalid signal specification\n", signame);
                return 2;
            }
            i++; /* Skip the signal name */
            first_operand = i + 1;
            continue;
        }

        /* Check for -- (end of options) */
        if (strcmp(arg, "--") == 0)
        {
            first_operand = i + 1;
            break;
        }

        /* Check for -SIGNAL or -NUMBER */
        if (arg[0] == '-' && arg[1] != '\0')
        {
            /* Could be -9, -TERM, -SIGTERM, etc. */
            const char *sigspec = arg + 1;
            int sig = kill_signal_name_to_number(sigspec);
            if (sig >= 0)
            {
                signal_num = sig;
                first_operand = i + 1;
                continue;
            }
            else
            {
                /* Not a valid signal, treat as start of operands */
                first_operand = i;
                break;
            }
        }

        /* Not an option, start of operands */
        first_operand = i;
        break;
    }

    /* Handle -l option */
    if (list_signals)
    {
        if (first_operand < argc)
        {
            /* -l with argument: convert exit status to signal name */
            for (int i = first_operand; i < argc; i++)
            {
                const string_t *arg_str = strlist_at(args, i);
                int endpos = 0;
                long val = string_atol_at(arg_str, 0, &endpos);
                if (endpos != string_length(arg_str))
                {
                    /* Try as signal name */
                    int sig = kill_signal_name_to_number(string_cstr(arg_str));
                    if (sig >= 0)
                    {
                        printf("%d\n", sig);
                    }
                    else
                    {
                        fprintf(stderr, "kill: %s: invalid signal specification\n",
                                string_cstr(arg_str));
                        exit_status = 1;
                    }
                }
                else
                {
                    kill_list_signal_for_status((int)val);
                }
            }
        }
        else
        {
            /* -l without argument: list all signals */
            kill_list_signals();
        }
        return exit_status;
    }

    /* Need at least one pid/jobspec */
    if (first_operand >= argc)
    {
        fprintf(stderr, "kill: usage: kill [-s sigspec | -sigspec] pid | jobspec ...\n");
        return 2;
    }

    /* Process each target */
    for (int i = first_operand; i < argc; i++)
    {
        const string_t *arg_str = strlist_at(args, i);
        const char *target = string_cstr(arg_str);

        /* Check if it's a job specification */
        if (target[0] == '%')
        {
            int job_id = exec_parse_job_id(frame->executor, arg_str);
            if (job_id < 0)
            {
                fprintf(stderr, "kill: %s: no such job\n", target);
                exit_status = 1;
                continue;
            }
            exit_status |= kill_send_to_job(frame, signal_num, job_id, target);
        }
        else
        {
            /* Parse as PID */
            int endpos = 0;
            long pid = string_atol_at(arg_str, 0, &endpos);
            if (endpos != string_length(arg_str))
            {
                fprintf(stderr, "kill: %s: arguments must be process or job IDs\n", target);
                exit_status = 1;
                continue;
            }
            exit_status |= kill_send_signal(frame, signal_num, (intptr_t)pid, target);
        }
    }

    return exit_status;
}

/* ============================================================================
 * wait - Wait for background jobs to complete
 *
 * POSIX Synopsis:
 *   wait [job_id...]
 *   wait [pid...]
 *
 * If no operands are given, waits for all currently active child processes.
 * If one or more job_id or pid operands are given, waits for those specific
 * jobs/processes.
 *
 * Returns:
 *   - Exit status of the last process waited for
 *   - 0 if no children to wait for
 *   - 127 if a specified job/pid doesn't exist
 * ============================================================================
 */

/**
 * Wait for a specific job to complete.
 * Returns the exit status of the job, or -1 on error.
 */
/*
 * POSIX (XCU "wait"): once wait has obtained a job's exit status, the shell
 * forgets that job. Mark the completed jobs this wait collected as reported
 * and drop them from the job table; otherwise, with job control on, each
 * background job stayed in the table (and in memory) until the shell exited,
 * since the reaper had nothing left to collect for it. ONLY_JOB_ID limits
 * this to one job; 0 means every completed job.
 */
static void wait_forget_completed_jobs(miga_frame_t *frame, int only_job_id)
{
    if (!frame || !frame->executor || !frame->executor->jobs)
        return;
    job_store_t *jobs = frame->executor->jobs;
    for (job_t *job = jobs->jobs; job; job = job->next)
    {
        if ((only_job_id == 0 || job->job_id == only_job_id) && job_is_completed(job))
            job->is_notified = true;
    }
    job_store_remove_completed(jobs);
}

#ifdef MIGA_POSIX_API
/* The job a process belongs to, or 0 if the job table does not know it. */
static int wait_job_id_for_pid(miga_frame_t *frame, intptr_t pid)
{
    if (!frame || !frame->executor || !frame->executor->jobs)
        return 0;
    for (job_t *job = frame->executor->jobs->jobs; job; job = job->next)
        for (process_t *proc = job->processes; proc; proc = proc->next)
            if ((intptr_t)proc->pid == pid)
                return job->job_id;
    return 0;
}
#endif

/* A job's exit status: that of its last process (the last command of the
 * pipeline), as the job table records it (128 + signal when killed). */
static int wait_job_status(const job_t *job)
{
    const process_t *last = job->processes;
    if (!last)
        return 0;
    while (last->next)
        last = last->next;
    return last->exit_status;
}

/* The trapped signal that interrupted the wait utility, or 0 (XCU wait: when
 * a trapped signal arrives, wait returns at once with a status above 128 and
 * the trap action runs). */
static int g_wait_signal = 0;

#ifdef MIGA_POSIX_API
/* waitpid() failed with EINTR: true to retry, false if a trapped signal
 * arrived and the wait must end. */
static bool wait_retry_after_eintr(void)
{
    int sig = trap_store_first_pending();
    if (sig > 0)
    {
        g_wait_signal = sig;
        return false;
    }
    return true;
}

/* Wait for one process of a job and record how it ended. A process the
 * reaper collected already has its status recorded; one that is no longer
 * our child for another reason is recorded as status 127. */
static void wait_for_job_process(job_store_t *jobs, process_t *proc)
{
    if (proc->state == JOB_DONE || proc->state == JOB_TERMINATED || g_wait_signal)
        return;
    int status;
    pid_t result;
    do
        result = waitpid(proc->pid, &status, 0);
    while (result == -1 && errno == EINTR && wait_retry_after_eintr());
    if (g_wait_signal)
        return;

    if (result == proc->pid && WIFEXITED(status))
        job_store_set_process_state(jobs, proc->pid, JOB_DONE, WEXITSTATUS(status));
    else if (result == proc->pid && WIFSIGNALED(status))
        job_store_set_process_state(jobs, proc->pid, JOB_TERMINATED, 128 + WTERMSIG(status));
    else if (proc->state != JOB_DONE && proc->state != JOB_TERMINATED)
        job_store_set_process_state(jobs, proc->pid, JOB_DONE, 127);
}
#endif

static int wait_for_job(miga_frame_t *frame, int job_id, const char *target_str)
{
    if (!frame || !frame->executor || !frame->executor->jobs)
    {
        fprintf(stderr, "wait: %s: no such job\n", target_str);
        return 127;
    }

    job_t *job = job_store_find(frame->executor->jobs, job_id);
    if (!job)
    {
        fprintf(stderr, "wait: %s: no such job\n", target_str);
        return 127;
    }

    /* If job is already completed, return its exit status */
    if (job_is_completed(job))
    {
        int done_status = wait_job_status(job);
        wait_forget_completed_jobs(frame, job_id);
        return done_status;
    }

#ifdef MIGA_POSIX_API
    if (frame->executor->job_control_disabled)
    {
        /* Without job control the job is not a process group of its own:
         * wait for each of its processes. */
        for (process_t *proc = job->processes; proc; proc = proc->next)
            wait_for_job_process(frame->executor->jobs, proc);
    }
    else
    {
        /* Wait for any process in the job's process group */
        int status;
        pid_t result;
        while ((result = waitpid(-job->pgid, &status, 0)) > 0 ||
               (result == -1 && errno == EINTR && wait_retry_after_eintr()))
        {
            if (result > 0)
            {
                if (WIFEXITED(status))
                    job_store_set_process_state(frame->executor->jobs, result, JOB_DONE,
                                                WEXITSTATUS(status));
                else if (WIFSIGNALED(status))
                    job_store_set_process_state(frame->executor->jobs, result, JOB_TERMINATED,
                                                128 + WTERMSIG(status));
            }
            if (job_is_completed(job))
                break;
        }
        /* Processes outside the group (or already reaped) */
        for (process_t *proc = job->processes; proc; proc = proc->next)
            wait_for_job_process(frame->executor->jobs, proc);
    }

    int job_status = wait_job_status(job);
    wait_forget_completed_jobs(frame, job_id);
    return job_status;

#elifdef MIGA_UCRT_API
    /* On Windows, wait for all processes in the job using their handles */
    int last_exit_status = 0;

    /* Use iterator to find and wait for processes belonging to this job */
    job_process_iterator_t iter = job_store_active_processes_begin(frame->executor->jobs);
    while (job_store_active_processes_next(&iter))
    {
        if (job_store_iter_get_job_id(&iter) == job_id)
        {
            uintptr_t handle = (uintptr_t)job_store_iter_get_handle(&iter);

            if (handle != 0)
            {
                /* Wait for this process */
                DWORD wait_result = WaitForSingleObject((HANDLE)handle, INFINITE);

                if (wait_result == WAIT_OBJECT_0)
                {
                    /* Process completed, get exit code */
                    DWORD exit_code = 0;
                    if (GetExitCodeProcess((HANDLE)handle, &exit_code))
                    {
                        last_exit_status = (int)exit_code;
                        job_store_iter_set_state(&iter, JOB_DONE, (int)exit_code);
                    }
                    else
                    {
                        job_store_iter_set_state(&iter, JOB_DONE, 0);
                    }
                }
                else
                {
                    /* Wait failed */
                    job_store_iter_set_state(&iter, JOB_TERMINATED, 1);
                    last_exit_status = 1;
                }
            }
        }
    }

    wait_forget_completed_jobs(frame, job_id);
    return last_exit_status;

#else
    (void)target_str;
    fprintf(stderr, "wait: not supported on this platform\n");
    return 127;
#endif
}

/**
 * Wait for a specific PID.
 * Returns the exit status, or 127 if PID not found.
 */
static int wait_for_pid(miga_frame_t *frame, intptr_t pid, const char *target_str)
{
#ifdef MIGA_POSIX_API
    /* A process of a known job: wait for it through the job table, which
     * also has its status if the reaper collected it already. */
    int pid_job_id = wait_job_id_for_pid(frame, pid);
    if (pid_job_id != 0)
    {
        job_t *pid_job = job_store_find(frame->executor->jobs, pid_job_id);
        int pid_status = 0;
        for (process_t *proc = pid_job->processes; proc; proc = proc->next)
        {
            if ((intptr_t)proc->pid == pid)
            {
                wait_for_job_process(frame->executor->jobs, proc);
                pid_status = proc->exit_status;
                break;
            }
        }
        wait_forget_completed_jobs(frame, pid_job_id);
        return pid_status;
    }

    int status;
    pid_t result;
    do
        result = waitpid((pid_t)pid, &status, 0);
    while (result == -1 && errno == EINTR && wait_retry_after_eintr());

    if (result == -1 && g_wait_signal)
        return 128 + g_wait_signal;
    if (result == -1)
    {
        if (errno == ECHILD)
        {
            fprintf(stderr, "wait: pid %ld is not a child of this shell\n", (long)pid);
        }
        else
        {
            fprintf(stderr, "wait: %s: %s\n", target_str, strerror(errno));
        }
        return 127;
    }

    /* A child the job table does not know */
    if (WIFEXITED(status))
        return WEXITSTATUS(status);
    if (WIFSIGNALED(status))
        return 128 + WTERMSIG(status);
    return 0;

#elifdef MIGA_UCRT_API
    /* Search for the PID in the job store to get its handle */
    if (frame && frame->executor && frame->executor->jobs)
    {
        job_process_iterator_t iter = job_store_active_processes_begin(frame->executor->jobs);
        while (job_store_active_processes_next(&iter))
        {
            if (job_store_iter_get_pid(&iter) == pid)
            {
                uintptr_t handle = (uintptr_t)job_store_iter_get_handle(&iter);

                if (handle != 0)
                {
                    DWORD wait_result = WaitForSingleObject((HANDLE)handle, INFINITE);

                    int pid_job_id = job_store_iter_get_job_id(&iter);
                    int pid_status;
                    if (wait_result == WAIT_OBJECT_0)
                    {
                        DWORD exit_code = 0;
                        GetExitCodeProcess((HANDLE)handle, &exit_code);
                        job_store_iter_set_state(&iter, JOB_DONE, (int)exit_code);
                        pid_status = (int)exit_code;
                    }
                    else
                    {
                        job_store_iter_set_state(&iter, JOB_TERMINATED, 1);
                        pid_status = 1;
                    }
                    wait_forget_completed_jobs(frame, pid_job_id);
                    return pid_status;
                }
            }
        }
    }

    fprintf(stderr, "wait: pid %ld is not a child of this shell\n", (long)pid);
    return 127;

#else
    (void)frame;
    (void)pid;
    (void)target_str;
    fprintf(stderr, "wait: not supported on this platform\n");
    return 127;
#endif
}

/**
 * Wait for all background jobs.
 * Returns 0, as POSIX specifies for wait without operands.
 */
static int wait_for_all(miga_frame_t *frame)
{
    /* Wait for every child, whether or not the job table knows about it */
    if (!frame || !frame->executor)
        return 0;
    job_store_t *jobs = frame->executor->jobs;
    (void)jobs; /* only the POSIX implementation records job states */

#ifdef MIGA_POSIX_API
    int status;
    pid_t result;

    /* Wait for all child processes */
    while ((result = waitpid(-1, &status, 0)) > 0 ||
           (result == -1 && errno == EINTR && wait_retry_after_eintr()))
    {
        if (result > 0)
        {
            if (WIFEXITED(status))
            {
                if (jobs)
                    job_store_set_process_state(jobs, result, JOB_DONE, WEXITSTATUS(status));
            }
            else if (WIFSIGNALED(status))
            {
                if (jobs)
                    job_store_set_process_state(jobs, result, JOB_TERMINATED, 128 + WTERMSIG(status));
            }
        }
    }

#elifdef MIGA_UCRT_API
/* Collect all active process handles and wait for them */
#define MAX_WAIT_HANDLES 64
    HANDLE handles[MAX_WAIT_HANDLES];
    job_process_iterator_t iters[MAX_WAIT_HANDLES];
    int handle_count = 0;

    /* First pass: collect handles */
    job_process_iterator_t iter = job_store_active_processes_begin(frame->executor->jobs);
    while (job_store_active_processes_next(&iter) && handle_count < MAX_WAIT_HANDLES)
    {
        uintptr_t handle = (uintptr_t)job_store_iter_get_handle(&iter);
        if (handle != 0)
        {
            handles[handle_count] = (HANDLE)handle;
            iters[handle_count] = iter;
            handle_count++;
        }
    }

    /* Wait for each process */
    for (int i = 0; i < handle_count; i++)
    {
        DWORD wait_result = WaitForSingleObject(handles[i], INFINITE);

        if (wait_result == WAIT_OBJECT_0)
        {
            DWORD exit_code = 0;
            GetExitCodeProcess(handles[i], &exit_code);
            job_store_iter_set_state(&iters[i], JOB_DONE, (int)exit_code);
        }
        else
        {
            job_store_iter_set_state(&iters[i], JOB_TERMINATED, 1);
        }
    }
#undef MAX_WAIT_HANDLES
#endif

    wait_forget_completed_jobs(frame, 0);
    /* POSIX: with no operands, wait returns 0 once every child is done */
    return 0;
}

static int builtin_wait_impl(miga_frame_t *frame, const strlist_t *args);

int builtin_wait(miga_frame_t *frame, const strlist_t *args)
{
    g_wait_signal = 0;
    trap_store_set_interruptible(true);
    int status = builtin_wait_impl(frame, args);
    trap_store_set_interruptible(false);
    if (g_wait_signal)
        status = 128 + g_wait_signal;
    g_wait_signal = 0;
    return status;
}

static int builtin_wait_impl(miga_frame_t *frame, const strlist_t *args)
{
    Expects_not_null(frame);
    Expects_not_null(args);


    int argc = strlist_size(args);
    int exit_status = 0;

    /* No arguments: wait for all background jobs */
    if (argc == 1)
    {
        return wait_for_all(frame);
    }

    /* Parse options (wait has no standard options, but handle -- for consistency) */
    int first_operand = 1;
    for (int i = 1; i < argc; i++)
    {
        const char *arg = string_cstr(strlist_at(args, i));

        if (strcmp(arg, "--") == 0)
        {
            first_operand = i + 1;
            break;
        }

        /* If it starts with - but isn't --, it might be an invalid option or a negative number
         */
        if (arg[0] == '-' && arg[1] != '\0' && arg[1] != '-')
        {
            /* Check if it's a valid negative number (unlikely for PIDs, but possible) */
            char *endptr;
            strtol(arg, &endptr, 10);
            if (*endptr != '\0')
            {
                fprintf(stderr, "wait: %s: invalid option\n", arg);
                return 2;
            }
        }

        first_operand = i;
        break;
    }

    /* Process each job_id or pid */
    for (int i = first_operand; i < argc; i++)
    {
        const string_t *arg_str = strlist_at(args, i);
        const char *target = string_cstr(arg_str);

        /* Check if it's a job specification */
        if (target[0] == '%')
        {
            int job_id = exec_parse_job_id(frame->executor, arg_str);
            if (job_id < 0)
            {
                fprintf(stderr, "wait: %s: no such job\n", target);
                exit_status = 127;
                continue;
            }
            int result = wait_for_job(frame, job_id, target);
            exit_status = result;
            if (g_wait_signal)
                break; /* interrupted by a trapped signal */
        }
        else
        {
            /* Parse as PID */
            int endpos = 0;
            long pid = string_atol_at(arg_str, 0, &endpos);
            if (endpos != string_length(arg_str))
            {
                fprintf(stderr, "wait: %s: not a valid pid or job specification\n", target);
                exit_status = 127;
                continue;
            }
            int result = wait_for_pid(frame, (intptr_t)pid, target);
            exit_status = result;
            if (g_wait_signal)
                break; /* interrupted by a trapped signal */
        }
    }

    return exit_status;
}

/* ============================================================================
 * fg - Bring job to foreground
 *
 * POSIX Synopsis:
 *   fg [job_id]
 *
 * Moves the specified job (or current job if none specified) to the foreground,
 * making it the current job. The job is continued if it was stopped.
 *
 * Returns:
 *   - Exit status of the foreground job
 *   - 1 if job_id does not exist
 * ============================================================================
 */

int builtin_fg(miga_frame_t *frame, const strlist_t *args)
{
    Expects_not_null(frame);
    Expects_not_null(args);


    if (!frame->executor || !frame->executor->jobs || frame->executor->job_control_disabled)
    {
        fprintf(stderr, "fg: no job control\n");
        return 1;
    }

    /* Check if there are any jobs */
    if (!exec_has_jobs(frame->executor))
    {
        fprintf(stderr, "fg: no current job\n");
        return 1;
    }

    int argc = strlist_size(args);
    int job_id = -1;

    /* Parse optional job_id argument */
    if (argc > 2)
    {
        fprintf(stderr, "fg: too many arguments\n");
        return 2;
    }

    if (argc == 2)
    {
        const string_t *arg_str = strlist_at(args, 1);
        job_id = exec_parse_job_id(frame->executor, arg_str);
        if (job_id < 0)
        {
            fprintf(stderr, "fg: %s: no such job\n", string_cstr(arg_str));
            return 1;
        }
    }
    else
    {
        /* No argument: use current job */
        job_t *current = job_store_get_current(frame->executor->jobs);
        if (!current)
        {
            fprintf(stderr, "fg: no current job\n");
            return 1;
        }
        job_id = current->job_id;
    }

    job_t *job = job_store_find(frame->executor->jobs, job_id);
    if (!job)
    {
        fprintf(stderr, "fg: job %d not found\n", job_id);
        return 1;
    }

    /* Print the job's command line */
    if (job->command_line)
    {
        printf("%s\n", string_cstr(job->command_line));
    }

#ifdef MIGA_POSIX_API
    /* Give the job's process group control of the terminal */
    if (isatty(STDIN_FILENO))
    {
        tcsetpgrp(STDIN_FILENO, job->pgid);
    }

    /* Send SIGCONT if the job was stopped */
    if (job->state == JOB_STOPPED)
    {
        if (kill(-job->pgid, SIGCONT) < 0)
        {
            fprintf(stderr, "fg: failed to continue job: %s\n", strerror(errno));
            return 1;
        }
        job_store_set_state(frame->executor->jobs, job_id, JOB_RUNNING);
    }

    /* Wait for the job to complete or stop */
    int status;
    pid_t result;
    int exit_status = 0;

    while ((result = waitpid(-job->pgid, &status, WUNTRACED)) > 0 ||
           (result == -1 && errno == EINTR))
    {
        if (result > 0)
        {
            if (WIFEXITED(status))
            {
                job_store_set_process_state(frame->executor->jobs, result, JOB_DONE,
                                            WEXITSTATUS(status));
                exit_status = WEXITSTATUS(status);
            }
            else if (WIFSIGNALED(status))
            {
                job_store_set_process_state(frame->executor->jobs, result, JOB_TERMINATED,
                                            128 + WTERMSIG(status));
                exit_status = 128 + WTERMSIG(status);
            }
            else if (WIFSTOPPED(status))
            {
                job_store_set_process_state(frame->executor->jobs, result, JOB_STOPPED,
                                            WSTOPSIG(status));
                /* Job was stopped, print notification */
                fprintf(stderr, "\n[%d]+  Stopped                 %s\n", job_id,
                        job->command_line ? string_cstr(job->command_line) : "");
                exit_status = 128 + WSTOPSIG(status);
                break;
            }
        }

        /* Check if job is complete */
        if (job_is_completed(job))
        {
            break;
        }
    }

    /* Return terminal control to the shell */
    if (isatty(STDIN_FILENO) && frame->executor->pgid_valid)
    {
        tcsetpgrp(STDIN_FILENO, frame->executor->pgid);
    }

    return exit_status;

#elifdef MIGA_UCRT_API
    /* Windows doesn't have true foreground/background job control */
    /* We can wait for the job, but can't give it terminal control */

    if (job->state == JOB_STOPPED)
    {
        fprintf(stderr, "fg: resuming stopped jobs not supported on this platform\n");
        return 1;
    }

    /* Wait for the job to complete */
    int last_exit_status = 0;
    job_process_iterator_t iter = job_store_active_processes_begin(frame->executor->jobs);
    while (job_store_active_processes_next(&iter))
    {
        if (job_store_iter_get_job_id(&iter) == job_id)
        {
            uintptr_t handle = (uintptr_t)job_store_iter_get_handle(&iter);
            if (handle != 0)
            {
                DWORD wait_result = WaitForSingleObject((HANDLE)handle, INFINITE);
                if (wait_result == WAIT_OBJECT_0)
                {
                    DWORD exit_code = 0;
                    GetExitCodeProcess((HANDLE)handle, &exit_code);
                    job_store_iter_set_state(&iter, JOB_DONE, (int)exit_code);
                    last_exit_status = (int)exit_code;
                }
                else
                {
                    job_store_iter_set_state(&iter, JOB_TERMINATED, 1);
                    last_exit_status = 1;
                }
            }
        }
    }

    return last_exit_status;

#else
    fprintf(stderr, "fg: job control not supported on this platform\n");
    return 1;
#endif
}

/* ============================================================================
 * bg - Resume job in background
 *
 * POSIX Synopsis:
 *   bg [job_id ...]
 *
 * Resumes the specified stopped job(s) in the background. If no job is
 * specified, the current job is resumed.
 *
 * Returns:
 *   - 0 on success
 *   - 1 if job_id does not exist or job is not stopped
 * ============================================================================
 */

int builtin_bg(miga_frame_t *frame, const strlist_t *args)
{
    Expects_not_null(frame);
    Expects_not_null(args);


    if (!frame->executor || !frame->executor->jobs || frame->executor->job_control_disabled)
    {
        fprintf(stderr, "bg: no job control\n");
        return 1;
    }

    /* Check if there are any jobs */
    if (!exec_has_jobs(frame->executor))
    {
        fprintf(stderr, "bg: no current job\n");
        return 1;
    }

    int argc = strlist_size(args);
    int exit_status = 0;

    if (argc == 1)
    {
        /* No arguments: use current job */
        job_t *current = job_store_get_current(frame->executor->jobs);
        if (!current)
        {
            fprintf(stderr, "bg: no current job\n");
            return 1;
        }

        if (current->state != JOB_STOPPED)
        {
            fprintf(stderr, "bg: job %d is not stopped\n", current->job_id);
            return 1;
        }

#ifdef MIGA_POSIX_API
        /* Send SIGCONT to resume the job */
        if (kill(-current->pgid, SIGCONT) < 0)
        {
            fprintf(stderr, "bg: failed to continue job: %s\n", strerror(errno));
            return 1;
        }
        job_store_set_state(frame->executor->jobs, current->job_id, JOB_RUNNING);

        /* Print the job info */
        printf("[%d]+ %s &\n", current->job_id,
               current->command_line ? string_cstr(current->command_line) : "");
#elifdef MIGA_UCRT_API
        fprintf(stderr, "bg: resuming stopped jobs not supported on this platform\n");
        return 1;
#else
        fprintf(stderr, "bg: job control not supported on this platform\n");
        return 1;
#endif
    }
    else
    {
        /* Process each job_id argument */
        for (int i = 1; i < argc; i++)
        {
            const string_t *arg_str = strlist_at(args, i);
            int job_id = exec_parse_job_id(frame->executor, arg_str);

            if (job_id < 0)
            {
                fprintf(stderr, "bg: %s: no such job\n", string_cstr(arg_str));
                exit_status = 1;
                continue;
            }

            job_t *job = job_store_find(frame->executor->jobs, job_id);
            if (!job)
            {
                fprintf(stderr, "bg: %s: no such job\n", string_cstr(arg_str));
                exit_status = 1;
                continue;
            }

            if (job->state != JOB_STOPPED)
            {
                fprintf(stderr, "bg: job %d is not stopped\n", job_id);
                exit_status = 1;
                continue;
            }

#ifdef MIGA_POSIX_API
            /* Send SIGCONT to resume the job */
            if (kill(-job->pgid, SIGCONT) < 0)
            {
                fprintf(stderr, "bg: %s: failed to continue job: %s\n", string_cstr(arg_str),
                        strerror(errno));
                exit_status = 1;
                continue;
            }
            job_store_set_state(frame->executor->jobs, job_id, JOB_RUNNING);

            /* Print the job info */
            printf("[%d]%c %s &\n", job_id,
                   (job == job_store_get_current(frame->executor->jobs)) ? '+' : '-',
                   job->command_line ? string_cstr(job->command_line) : "");
#elifdef MIGA_UCRT_API
            fprintf(stderr, "bg: resuming stopped jobs not supported on this platform\n");
            exit_status = 1;
#else
            fprintf(stderr, "bg: job control not supported on this platform\n");
            exit_status = 1;
#endif
        }
    }

    return exit_status;
}

/* ===========================================================================
 * ls - list files
 * ===========================================================================
 */
#ifdef MIGA_UCRT_API
/**
 * builtin_ls - List directory contents (Windows UCRT implementation)
 *
 * Implements a basic 'ls' command for Windows since there's no standard
 * external 'ls' command available. Uses only UCRT functions, no Windows API.
 *
 * Options:
 *   -a    Include hidden files and directories (those starting with '.')
 *   -A    Like -a, but exclude '.' and '..'
 *   -l    Long listing format (size and name; limited metadata available)
 *   -1    One entry per line (default if output is not a terminal)
 *   -F    Append indicator (/ for directories, * for executables)
 *   -h    Human-readable sizes (with -l)
 *
 * @param ex   Execution context
 * @param args Command arguments (including "ls" as args[0])
 * @return 0 on success, 1 on minor errors, 2 on usage errors
 */

/**
 * Entry structure for collecting and sorting
 */
typedef struct ls_entry_t
{
    char *name;
    unsigned attrib;
    uint64_t size;
    time_t mtime;
} ls_entry_t;

/**
 * Format a file size in human-readable form (K, M, G, T)
 */
static void ls_format_size_human(uint64_t size, char *buf, size_t buf_size)
{
    const char *units[] = {"", "K", "M", "G", "T", "P"};
    int unit_index = 0;
    double display_size = (double)size;

    while (display_size >= 1024.0 && unit_index < 5)
    {
        display_size /= 1024.0;
        unit_index++;
    }

    if (unit_index == 0)
    {
        snprintf(buf, buf_size, "%7llu", (unsigned long long)size);
    }
    else
    {
        snprintf(buf, buf_size, "%6.1f%s", display_size, units[unit_index]);
    }
}

/**
 * Format time_t to a readable date string
 */
static void ls_format_time(time_t t, char *buf, size_t buf_size)
{
    static const char *month_names[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

    struct tm *tm_info = localtime(&t);
    if (!tm_info)
    {
        snprintf(buf, buf_size, "            ");
        return;
    }

    time_t now = time(NULL);
    struct tm *now_info = localtime(&now);

    /* Show time if within the last 6 months, otherwise show year */
    int months_diff = 12; /* Default to showing year */
    if (now_info)
    {
        months_diff =
            (now_info->tm_year - tm_info->tm_year) * 12 + (now_info->tm_mon - tm_info->tm_mon);
    }

    if (months_diff < 6 && months_diff >= 0)
    {
        snprintf(buf, buf_size, "%s %2d %02d:%02d", month_names[tm_info->tm_mon], tm_info->tm_mday,
                 tm_info->tm_hour, tm_info->tm_min);
    }
    else
    {
        snprintf(buf, buf_size, "%s %2d  %4d", month_names[tm_info->tm_mon], tm_info->tm_mday,
                 tm_info->tm_year + 1900);
    }
}

/**
 * Check if a file should be shown based on flags
 */
static bool ls_should_show_entry(const char *name, unsigned attrib, int flag_a, int flag_A)
{
    bool is_dot = (strcmp(name, ".") == 0 || strcmp(name, "..") == 0);
    bool starts_with_dot = (name[0] == '.');
    bool is_hidden = (attrib & _A_HIDDEN) != 0;

    if (flag_a)
    {
        return true;
    }

    if (flag_A)
    {
        return !is_dot;
    }

    return !starts_with_dot && !is_hidden;
}

/**
 * Get type indicator character for -F option
 */
static char ls_get_type_indicator(unsigned attrib, const char *name)
{
    if (attrib & _A_SUBDIR)
    {
        return '/';
    }

    /* Check for executable extensions */
    const char *ext = strrchr(name, '.');
    if (ext)
    {
        if (_stricmp(ext, ".exe") == 0 || _stricmp(ext, ".cmd") == 0 ||
            _stricmp(ext, ".bat") == 0 || _stricmp(ext, ".com") == 0)
        {
            return '*';
        }
    }

    return '\0';
}

/**
 * Comparison function for sorting entries by name
 */
static int ls_compare_entries(const void *a, const void *b)
{
    const ls_entry_t *ea = (const ls_entry_t *)a;
    const ls_entry_t *eb = (const ls_entry_t *)b;
    return lib_strcoll(ea->name, eb->name);
}

/**
 * List a single directory's contents
 */
static int ls_list_directory(const string_t *dir_path, int flag_a, int flag_A, int flag_l,
                             int flag_1, int flag_F, int flag_h)
{
    struct _finddata_t find_data; // _finddata64i32_t
    intptr_t find_handle;

    // Build search pattern: "dir_path/*" or "dir_path\*"
    string_t *pattern = string_create_from(dir_path);
    int len = string_length(pattern);
    if (len > 0)
    {
        char last = string_cstr(pattern)[len - 1];
        if (last != '/' && last != '\\')
        {
            string_append_cstr(pattern, "/");
        }
    }
    string_append_cstr(pattern, "*");

    find_handle = _findfirst(string_cstr(pattern), &find_data);
    string_destroy(&pattern);

    if (find_handle == -1)
    {
        if (errno == ENOENT)
        {
            fprintf(stderr, "ls: cannot access '%s': No such file or directory\n",
                    string_cstr(dir_path));
        }
        else if (errno == EACCES)
        {
            fprintf(stderr, "ls: cannot open '%s': Permission denied\n", string_cstr(dir_path));
        }
        else
        {
            fprintf(stderr, "ls: cannot access '%s': %s\n", string_cstr(dir_path), strerror(errno));
        }
        return 1;
    }

    /* Collect entries */
    int capacity = 64;
    int count = 0;
    ls_entry_t *entries = xmalloc(capacity * sizeof(ls_entry_t));

    do
    {
        if (!ls_should_show_entry(find_data.name, find_data.attrib, flag_a, flag_A))
        {
            continue;
        }

        if (count >= capacity)
        {
            capacity *= 2;
            entries = xrealloc(entries, capacity * sizeof(ls_entry_t));
        }

        entries[count].name = xstrdup(find_data.name);
        entries[count].attrib = find_data.attrib;
        entries[count].size = (uint64_t)find_data.size;
        entries[count].mtime = find_data.time_write;
        count++;

    } while (_findnext(find_handle, &find_data) == 0);

    _findclose(find_handle);

    /* Sort entries by name */
    if (count > 1)
    {
        qsort(entries, count, sizeof(ls_entry_t), ls_compare_entries);
    }

    /* Calculate column width for non-long format */
    int max_name_len = 0;
    if (!flag_1 && !flag_l)
    {
        for (int i = 0; i < count; i++)
        {
            int name_len = (int)strlen(entries[i].name);
            if (flag_F && ls_get_type_indicator(entries[i].attrib, entries[i].name))
            {
                name_len++;
            }
            if (name_len > max_name_len)
            {
                max_name_len = name_len;
            }
        }
    }

    /* Output entries */
    int col = 0;
    int term_width = 80; /* Default; no portable way to detect without Windows API */
    int col_width = max_name_len + 2;
    int cols_per_row = (col_width > 0) ? (term_width / col_width) : 1;
    if (cols_per_row < 1)
    {
        cols_per_row = 1;
    }

    for (int i = 0; i < count; i++)
    {
        ls_entry_t *entry = &entries[i];
        bool is_dir = (entry->attrib & _A_SUBDIR) != 0;
        char indicator = flag_F ? ls_get_type_indicator(entry->attrib, entry->name) : '\0';

        if (flag_l)
        {
            char size_buf[16];
            char date_buf[16];

            ls_format_time(entry->mtime, date_buf, sizeof(date_buf));

            if (is_dir)
            {
                snprintf(size_buf, sizeof(size_buf), "      -");
            }
            else if (flag_h)
            {
                ls_format_size_human(entry->size, size_buf, sizeof(size_buf));
            }
            else
            {
                snprintf(size_buf, sizeof(size_buf), "%7llu", (unsigned long long)entry->size);
            }

            printf("%s %s %s", size_buf, date_buf, entry->name);
            if (indicator)
            {
                putchar(indicator);
            }
            putchar('\n');
        }
        else if (flag_1)
        {
            printf("%s", entry->name);
            if (indicator)
            {
                putchar(indicator);
            }
            putchar('\n');
        }
        else
        {
            /* Columnar output */
            int printed;
            if (indicator)
            {
                printed = printf("%s%c", entry->name, indicator);
            }
            else
            {
                printed = printf("%s", entry->name);
            }
            /* Pad to column width */
            for (int p = printed; p < col_width; p++)
            {
                putchar(' ');
            }

            col++;
            if (col >= cols_per_row)
            {
                putchar('\n');
                col = 0;
            }
        }
    }

    /* Final newline for columnar output if needed */
    if (!flag_1 && !flag_l && col > 0)
    {
        putchar('\n');
    }

    /* Cleanup */
    for (int i = 0; i < count; i++)
    {
        xfree(entries[i].name);
    }
    xfree(entries);

    return 0;
}

int builtin_ls(miga_frame_t *frame, const strlist_t *args)
{
    Expects_not_null(frame);
    Expects_not_null(args);

    (void)frame; /* Unused, but kept for consistent builtin signature */


    int flag_a = 0;
    int flag_A = 0;
    int flag_l = 0;
    int flag_1 = 0;
    int flag_F = 0;
    int flag_h = 0;
    int flag_err = 0;
    int err_count = 0;
    int c;

    string_t *opts = string_create_from_cstr("aAlFh1");
    struct getopt_state state;
    getopt_state_init(&state);

    while ((c = getopt_r_string(args, opts, &state)) != -1)
    {
        switch (c)
        {
        case 'a':
            flag_a = 1;
            break;
        case 'A':
            flag_A = 1;
            break;
        case 'l':
            flag_l = 1;
            break;
        case '1':
            flag_1 = 1;
            break;
        case 'F':
            flag_F = 1;
            break;
        case 'h':
            flag_h = 1;
            break;
        case '?':
            fprintf(stderr, "ls: unrecognized option: '-%c'\n", state.optopt);
            flag_err++;
            break;
        }
    }
    string_destroy(&opts);

    if (flag_err)
    {
        fprintf(stderr, "usage: ls [-aAlFh1] [directory...]\n");
        return 2;
    }

    /* Default to one-per-line if not a terminal or if -l is set */
    int is_tty = _isatty(_fileno(stdout));
    if (!is_tty || flag_l)
    {
        flag_1 = 1;
    }

    /* Collect directories to list */
    int dir_count = strlist_size(args) - state.optind;
    int start_index = state.optind;

    /* Default to current directory if none specified */
    string_t *default_dir = NULL;
    if (dir_count == 0)
    {
        default_dir = string_create_from_cstr(".");
        dir_count = 1;
    }

    /* Process each directory */
    for (int i = 0; i < dir_count; i++)
    {
        const string_t *dir_path;
        if (default_dir)
        {
            dir_path = default_dir;
        }
        else
        {
            dir_path = strlist_at(args, start_index + i);
        }

        /* Print directory name if listing multiple directories */
        if (dir_count > 1)
        {
            if (i > 0)
            {
                printf("\n");
            }
            printf("%s:\n", string_cstr(dir_path));
        }

        int result = ls_list_directory(dir_path, flag_a, flag_A, flag_l, flag_1, flag_F, flag_h);
        if (result != 0)
        {
            err_count++;
        }
    }

    if (default_dir)
    {
        string_destroy(&default_dir);
    }

    return err_count > 0 ? 1 : 0;
}
#else
int builtin_ls(miga_frame_t *frame, const strlist_t *args)
{
    (void)frame;
    (void)args;
    fprintf(stderr, "ls: not supported on this platform\n");
    return -2;
}
#endif

/* Flush a builtin's output stream and report a write error (for example
 * to a closed standard output). Returns 1 on error, 0 otherwise. */
static int builtin_finish_output(FILE *out, const char *name)
{
    if (fflush(out) != 0 || ferror(out))
    {
        fprintf(stderr, "%s: write error: %s\n", name, strerror(errno ? errno : EIO));
        clearerr(out);
        return 1;
    }
    return 0;
}

/* ============================================================================
 * echo - Display a line of text
 * ============================================================================
 */

int builtin_echo(miga_frame_t *frame, const strlist_t *args)
{
    Expects_not_null(frame);
    Expects_not_null(args);
    FILE *out = builtin_stdout(frame); /* honours redirections in every configuration */


    int flag_n = 0; /* suppress newline */
    int flag_e = 0; /* interpret escapes */

    /* POSIX echo takes no options; like most shells, accept -n, -e and -E,
     * but only when an argument consists solely of those letters. Any other
     * argument, including "--" or "-x", ends option parsing and is printed. */
    int argc = strlist_size(args);
    int first = 1;
    for (; first < argc; first++)
    {
        const char *a = string_cstr(strlist_at(args, first));
        if (a[0] != '-' || a[1] == '\0' || a[strspn(a + 1, "neE") + 1] != '\0')
            break;
        for (const char *p = a + 1; *p; p++)
        {
            if (*p == 'n')
                flag_n = 1;
            else
                flag_e = (*p == 'e');
        }
    }

    /* Print the remaining arguments, separated by spaces */
    for (int i = first; i < argc; i++)
    {
        if (i > first)
        {
            fputc(' ', out);
        }

        const char *arg = string_cstr(strlist_at(args, i));

        if (flag_e)
        {
            /* Interpret escape sequences */
            for (const char *p = arg; *p; p++)
            {
                if (*p == '\\' && *(p + 1))
                {
                    p++;
                    switch (*p)
                    {
                    case 'a':
                        fputc('\a', out);
                        break;
                    case 'b':
                        fputc('\b', out);
                        break;
                    case 'c':
                        return builtin_finish_output(out, "echo"); /* Stop printing */
                    case 'e':
                        fputc('\033', out);
                        break; /* ESC */
                    case 'f':
                        fputc('\f', out);
                        break;
                    case 'n':
                        fputc('\n', out);
                        break;
                    case 'r':
                        fputc('\r', out);
                        break;
                    case 't':
                        fputc('\t', out);
                        break;
                    case 'v':
                        fputc('\v', out);
                        break;
                    case '\\':
                        fputc('\\', out);
                        break;
                    case '0': /* Octal */
                    {
                        int val = 0;
                        for (int j = 0; j < 3 && p[1] >= '0' && p[1] <= '7'; j++)
                        {
                            p++;
                            val = val * 8 + (*p - '0');
                        }
                        fputc(val, out);
                        break;
                    }
                    default:
                        /* Unknown escape - print literally */
                        fputc('\\', out);
                        fputc(*p, out);
                        break;
                    }
                }
                else
                {
                    fputc(*p, out);
                }
            }
        }
        else
        {
            /* No escape interpretation - print as-is */
            fputs(arg, out);
        }
    }

    if (!flag_n)
    {
        fputc('\n', out);
    }

    return builtin_finish_output(out, "echo");
}

/* ============================================================================
 * printf - Format and print data
 *
 * POSIX printf utility with format specifiers:
 *   %b    - Print with backslash escapes interpreted
 *   %c    - Print as character
 *   %d, %i - Print as signed decimal integer
 *   %u    - Print as unsigned decimal integer
 *   %o    - Print as unsigned octal integer
 *   %x    - Print as unsigned hexadecimal (lowercase)
 *   %X    - Print as unsigned hexadecimal (uppercase)
 *   %s    - Print as string
 *   %%    - Print literal %
 *
 * Width and precision modifiers supported.
 * If more arguments than format specifiers, format is reused.
 * ============================================================================
 */

/* Helper: Parse and process escape sequences for %b format
 * Returns a string_t that must be freed by the caller.
 */
/* Expand the backslash escapes of a %b operand into a new byte buffer (which
 * the caller frees with xfree) and store its length in *out_len. The result
 * may hold NUL bytes (\\0), so it is not a C string, though it is terminated
 * by an extra NUL. It is never longer than the operand. */
static char *printf_process_escapes(const char *str, int *stop_output, size_t *out_len)
{
    char *result = xmalloc(strlen(str) + 1);
    size_t n = 0;
    const char *p = str;

    *stop_output = 0;

    while (*p)
    {
        if (*p == '\\' && *(p + 1))
        {
            p++;
            switch (*p)
            {
            case 'a':
                result[n++] = '\a';
                break;
            case 'b':
                result[n++] = '\b';
                break;
            case 'c':
                *stop_output = 1;
                result[n] = '\0';
                *out_len = n;
                return result; /* Stop */
            case 'e':          /* Extension: ESC */
            case 'E':
                result[n++] = '\033';
                break;
            case 'f':
                result[n++] = '\f';
                break;
            case 'n':
                result[n++] = '\n';
                break;
            case 'r':
                result[n++] = '\r';
                break;
            case 't':
                result[n++] = '\t';
                break;
            case 'v':
                result[n++] = '\v';
                break;
            case '\\':
                result[n++] = '\\';
                break;
            case '0': /* Octal */
            case '1':
            case '2':
            case '3':
            case '4':
            case '5':
            case '6':
            case '7': {
                /* %b: \0ddd is a 0 followed by up to three octal digits;
                 * \ddd (no leading 0) is also accepted, like other shells */
                int val = 0;
                int count = 0;
                if (*p == '0')
                    p++;
                while (count < 3 && *p >= '0' && *p <= '7')
                {
                    val = val * 8 + (*p - '0');
                    p++;
                    count++;
                }
                p--; /* Back up for loop increment */
                result[n++] = (char)val;
                break;
            }
            default:
                /* Unknown escape - print literally */
                result[n++] = '\\';
                result[n++] = *p;
                break;
            }
            p++;
        }
        else
        {
            result[n++] = *p++;
        }
    }
    result[n] = '\0';
    *out_len = n;
    return result;
}

/* Helper: Parse width or precision number */
static int printf_parse_number(const char **fmt)
{
    int num = 0;
    while (**fmt >= '0' && **fmt <= '9')
    {
        num = num * 10 + (**fmt - '0');
        (*fmt)++;
    }
    return num;
}

/* Convert a numeric printf operand: a C integer constant (decimal, octal or
 * hexadecimal), or a quote followed by a character, whose value is used.
 * Returns false (after storing what could be converted) for an operand that
 * is not entirely a number. */
static bool printf_int_arg(const char *arg, intmax_t *value)
{
    if (arg[0] == '\'' || arg[0] == '"')
    {
        *value = (unsigned char)arg[1];
        return true;
    }
    if (arg[0] == '\0')
    {
        *value = 0;
        return true;
    }
    char *end = NULL;
    errno = 0;
    *value = strtoimax(arg, &end, 0);
    return end != arg && *end == '\0' && errno == 0;
}

static bool printf_float_arg(const char *arg, double *value)
{
    if (arg[0] == '\'' || arg[0] == '"')
    {
        *value = (unsigned char)arg[1];
        return true;
    }
    if (arg[0] == '\0')
    {
        *value = 0;
        return true;
    }
    char *end = NULL;
    errno = 0;
    *value = strtod(arg, &end);
    return end != arg && *end == '\0' && errno == 0;
}

/* Helper: Parse and print a single format specifier. The flags, field width
 * and precision are passed on to fprintf() with the operand converted to the
 * type the conversion needs. Returns 1 for an unknown conversion; sets
 * *bad_operand for a numeric operand that is not a valid number. */
#if defined(__GNUC__)
#pragma GCC diagnostic push
/* The format is built from a validated conversion specification. */
#pragma GCC diagnostic ignored "-Wformat-nonliteral"
#endif
static int printf_process_format(FILE *out, const char **fmt, const char *arg, int *stop_output,
                                 bool *bad_operand)
{
    const char *f = *fmt;
    *stop_output = 0;

    /* "%" flags width .precision, copied into a C format */
    string_t *spec = string_create_from_cstr("%");
    f++;
    while (*f && strchr("-+ #0", *f))
        string_append_char(spec, *f++);
    while (*f >= '0' && *f <= '9')
        string_append_char(spec, *f++);
    if (*f == '.')
    {
        string_append_char(spec, *f++);
        while (*f >= '0' && *f <= '9')
            string_append_char(spec, *f++);
    }
    char conv = *f;
    if (conv)
        f++;
    *fmt = f;

    int err = 0;
    switch (conv)
    {
    case 'b': /* String with backslash escapes */
    case 's': /* String */
    case 'c': /* Character */
    {
        size_t len;
        char *text;
        if (conv == 'b')
            text = printf_process_escapes(arg, stop_output, &len);
        else
        {
            /* %c writes the first byte, a NUL for an empty operand (as dash
             * and bash do) */
            len = conv == 'c' ? 1 : strlen(arg);
            text = xstrdup(arg);
        }
        /* Pad and truncate by hand: the text may hold NUL bytes (%b '\\0'),
         * which a C "%s" conversion would stop at. */
        const char *sp = string_cstr(spec) + 1;
        bool left = false;
        while (*sp && strchr("-+ #0", *sp))
            if (*sp++ == '-')
                left = true;
        char *end;
        unsigned long width = strtoul(sp, &end, 10);
        if (*end == '.')
        {
            unsigned long prec = strtoul(end + 1, NULL, 10);
            if (prec < len)
                len = prec;
        }
        for (size_t i = len; !left && i < width; i++)
            fputc(' ', out);
        fwrite(text, 1, len, out);
        for (size_t i = len; left && i < width; i++)
            fputc(' ', out);
        xfree(text);
        break;
    }

    case 'd':
    case 'i': /* Signed decimal */
    case 'o':
    case 'u':
    case 'x':
    case 'X': /* Unsigned */
    {
        intmax_t val = 0;
        if (!printf_int_arg(arg, &val))
            *bad_operand = true;
        string_append_char(spec, 'j');
        string_append_char(spec, conv);
        if (conv == 'd' || conv == 'i')
            fprintf(out, string_cstr(spec), val);
        else
            fprintf(out, string_cstr(spec), (uintmax_t)val);
        break;
    }

    case 'a':
    case 'A':
    case 'e':
    case 'E':
    case 'f':
    case 'F':
    case 'g':
    case 'G': /* Floating point */
    {
        double val = 0;
        if (!printf_float_arg(arg, &val))
            *bad_operand = true;
        string_append_char(spec, conv);
        fprintf(out, string_cstr(spec), val);
        break;
    }

    case '%': /* Literal % */
        fputc('%', out);
        break;

    default:
        /* Unknown specifier - print as-is */
        fputc('%', out);
        if (conv)
            fputc(conv, out);
        err = 1;
        break;
    }

    string_destroy(&spec);
    return err;
}
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

int builtin_printf(miga_frame_t *frame, const strlist_t *args)
{
    Expects_not_null(frame);
    Expects_not_null(args);
    FILE *out = builtin_stdout(frame); /* honours redirections in every configuration */

    int argc = strlist_size(args);

    // for (int i = 0; i < strlist_size(args); i++)
    //     log_debug(string_cstr(strlist_at(args, i)));

    /* Need at least format string */
    if (argc < 2)
    {
        frame_set_error_printf(frame, "printf: usage: printf format [arguments...]");
        return 2;
    }

    /* printf takes no options, but must discard a leading "--" (XCU 1.4) */
    int fmt_index = 1;
    if (strcmp(string_cstr(strlist_at(args, 1)), "--") == 0)
    {
        fmt_index = 2;
        if (argc < 3)
        {
            frame_set_error_printf(frame, "printf: usage: printf format [arguments...]");
            return 2;
        }
    }

    const char *format = string_cstr(strlist_at(args, fmt_index));
    int arg_index = fmt_index + 1; /* Start of actual arguments */
    int stop_output = 0;
    int exit_status = 0;

    /* Process format string */
    while (!stop_output)
    {
        const char *f = format;
        int format_used = 0;

        while (*f && !stop_output)
        {
            if (*f == '%' && *(f + 1) == '%')
            {
                /* %% prints a percent sign and uses no argument */
                fputc('%', out);
                f += 2;
            }
            else if (*f == '%' && *(f + 1))
            {
                /* A '*' width or precision takes its value from the next
                 * argument (as in C, dash and bash); substitute the number
                 * into a copy of the conversion specification */
                string_t *star_spec = NULL;
                const char *spec_end = f + 1;
                while (*spec_end && strchr("-+ #0", *spec_end))
                    spec_end++;
                for (int part = 0; part < 2; part++)
                {
                    if (part == 1)
                    {
                        if (*spec_end != '.')
                            break;
                        spec_end++;
                    }
                    if (*spec_end == '*')
                    {
                        if (!star_spec)
                            star_spec = string_create_from_cstr_len(f, (int)(spec_end - f));
                        else
                            string_append_cstr(star_spec, part == 1 ? "." : "");
                        intmax_t n = 0;
                        if (arg_index < argc)
                        {
                            const char *na = string_cstr(strlist_at(args, arg_index++));
                            format_used = 1;
                            if (!printf_int_arg(na, &n))
                            {
                                fprintf(stderr, "printf: %s: invalid number\n", na);
                                exit_status = 1;
                            }
                        }
                        if (n > INT_MAX)
                            n = INT_MAX;
                        if (n < -INT_MAX)
                            n = -INT_MAX;
                        if (part == 0 && n < 0) /* negative width: '-' flag */
                        {
                            string_append_char(star_spec, '-');
                            n = -n;
                        }
                        if (part == 1 && n < 0) /* negative precision: none */
                            string_resize(star_spec, string_length(star_spec) - 1);
                        else
                        {
                            char num[24];
                            snprintf(num, sizeof num, "%d", (int)n);
                            string_append_cstr(star_spec, num);
                        }
                        spec_end++;
                    }
                    else
                    {
                        const char *d = spec_end;
                        while (*spec_end >= '0' && *spec_end <= '9')
                            spec_end++;
                        if (star_spec)
                        {
                            if (part == 1)
                                string_append_char(star_spec, '.');
                            while (d < spec_end)
                                string_append_char(star_spec, *d++);
                        }
                    }
                }
                const char *resume = NULL;
                if (star_spec)
                {
                    if (*spec_end)
                        string_append_char(star_spec, *spec_end++);
                    resume = spec_end;
                    f = string_cstr(star_spec);
                }

                /* Get next argument (or empty string if no more args) */
                const char *arg = "";
                if (arg_index < argc)
                {
                    arg = string_cstr(strlist_at(args, arg_index));
                    arg_index++;
                    format_used = 1;
                }
                else if (format_used)
                {
                    /* No more arguments, use empty/zero defaults */
                    arg = "";
                }
                else
                {
                    /* First pass through format, no arguments yet */
                    arg = "";
                }

                bool bad_operand = false;
                int err = printf_process_format(out, &f, arg, &stop_output, &bad_operand);
                if (star_spec)
                {
                    f = resume;
                    string_destroy(&star_spec);
                }
                if (err)
                {
                    frame_set_error_printf(frame, "printf: invalid format");
                    return 1;
                }
                if (bad_operand)
                {
                    fprintf(stderr, "printf: %s: invalid number\n", arg);
                    exit_status = 1;
                }
            }
            else if (*f == '\\' && *(f + 1))
            {
                /* Process escape sequences in format string */
                f++;
                switch (*f)
                {
                case 'a':
                    fputc('\a', out);
                    break;
                case 'b':
                    fputc('\b', out);
                    break;
                case 'c':
                    stop_output = 1;
                    break;
                case 'e':
                    fputc('\033', out);
                    break;
                case 'f':
                    fputc('\f', out);
                    break;
                case 'n':
                    fputc('\n', out);
                    break;
                case 'r':
                    fputc('\r', out);
                    break;
                case 't':
                    fputc('\t', out);
                    break;
                case 'v':
                    fputc('\v', out);
                    break;
                case '\\':
                    fputc('\\', out);
                    break;
                case '0':
                case '1':
                case '2':
                case '3':
                case '4':
                case '5':
                case '6':
                case '7': /* \ddd: one to three octal digits */
                {
                    int val = 0;
                    int count = 0;
                    while (count < 3 && *f >= '0' && *f <= '7')
                    {
                        val = val * 8 + (*f - '0');
                        f++;
                        count++;
                    }
                    f--;
                    fputc(val, out);
                    break;
                }
                default:
                    /* Unknown escape: unspecified; keep it as written, as
                     * dash and bash do */
                    fputc('\\', out);
                    fputc(*f, out);
                    break;
                }
                f++;
            }
            else
            {
                fputc(*f, out);
                f++;
            }
        }

        /* If we used arguments, check if there are more to process */
        if (format_used && arg_index < argc)
        {
            /* Reuse format string with remaining arguments */
            continue;
        }
        else
        {
            /* Done */
            break;
        }
    }

    if (builtin_finish_output(out, "printf"))
        exit_status = 1;
    return exit_status;
}

/* ============================================================================
 * bracket (test) - Conditional expression evaluation
 * Implements: [ expression ]
 * Focuses on ISO C compatible tests
 * ============================================================================
 */

/* ----------------------------------------------------------------------------
 * test / [ : POSIX conditional expression evaluator
 *
 * Grammar (POSIX test, XSI parts included where cheap):
 *   expr    : or
 *   or      : and ( '-o' and )*
 *   and     : not ( '-a' not )*
 *   not     : '!' not | primary
 *   primary : '(' expr ')' | unary-op WORD | WORD binary-op WORD | WORD
 *
 * The 0-4 argument cases are resolved exactly as POSIX specifies, which keeps
 * strings that look like operators (e.g. [ "$x" = "-n" ]) unambiguous.
 * ------------------------------------------------------------------------- */

typedef struct
{
    const strlist_t *args;
    int pos;
    int end;
    bool error;
    const char *error_msg;
} test_parser_t;

static const char *test_arg(test_parser_t *p, int i)
{
    return string_cstr(strlist_at(p->args, i));
}

static bool test_is_unary_op(const char *s)
{
    return s[0] == '-' && s[1] != '\0' && s[2] == '\0' && strchr("bcdefghkLprsSuwxznt", s[1]) != NULL;
}

static bool test_is_binary_op(const char *s)
{
    return strcmp(s, "=") == 0 || strcmp(s, "!=") == 0 || strcmp(s, "<") == 0 ||
           strcmp(s, ">") == 0 || strcmp(s, "-ef") == 0 || strcmp(s, "-nt") == 0 ||
           strcmp(s, "-ot") == 0 || strcmp(s, "-eq") == 0 ||
           strcmp(s, "-ne") == 0 || strcmp(s, "-gt") == 0 || strcmp(s, "-ge") == 0 ||
           strcmp(s, "-lt") == 0 || strcmp(s, "-le") == 0;
}

static bool test_parse_int(const char *s, long *out)
{
    if (!s || *s == '\0')
        return false;
    char *endp = NULL;
    errno = 0;
    long v = strtol(s, &endp, 10);
    if (errno != 0 || endp == s)
        return false;
    while (*endp == ' ' || *endp == '\t')
        endp++;
    if (*endp != '\0')
        return false;
    *out = v;
    return true;
}

static bool test_unary(test_parser_t *p, const char *op, const char *arg)
{
#if defined(MIGA_POSIX_API) || defined(MIGA_UCRT_API)
    struct stat st;
#endif
    switch (op[1])
    {
    case 'z':
        return arg[0] == '\0';
    case 'n':
        return arg[0] != '\0';
    case 't': {
        long fd;
        if (!test_parse_int(arg, &fd) || fd < 0)
            return false;
#ifdef MIGA_POSIX_API
        return isatty((int)fd) != 0;
#elif defined(MIGA_UCRT_API)
        return _isatty((int)fd) != 0;
#else
        return false;
#endif
    }
#ifdef MIGA_POSIX_API
    case 'e':
        return stat(arg, &st) == 0;
    case 'f':
        return stat(arg, &st) == 0 && S_ISREG(st.st_mode);
    case 'd':
        return stat(arg, &st) == 0 && S_ISDIR(st.st_mode);
    case 'b':
        return stat(arg, &st) == 0 && S_ISBLK(st.st_mode);
    case 'c':
        return stat(arg, &st) == 0 && S_ISCHR(st.st_mode);
    case 'p':
        return stat(arg, &st) == 0 && S_ISFIFO(st.st_mode);
    case 'S':
        return stat(arg, &st) == 0 && S_ISSOCK(st.st_mode);
    case 'h':
    case 'L':
        return lstat(arg, &st) == 0 && S_ISLNK(st.st_mode);
    case 'g':
        return stat(arg, &st) == 0 && (st.st_mode & S_ISGID);
    case 'u':
        return stat(arg, &st) == 0 && (st.st_mode & S_ISUID);
    case 'k': /* sticky bit: not in POSIX test, but in every shell's */
        return stat(arg, &st) == 0 && (st.st_mode & S_ISVTX);
    case 's':
        return stat(arg, &st) == 0 && st.st_size > 0;
    case 'r':
        return access(arg, R_OK) == 0;
    case 'w':
        return access(arg, W_OK) == 0;
    case 'x':
        return access(arg, X_OK) == 0;
#elif defined(MIGA_UCRT_API)
    case 'e':
        return stat(arg, &st) == 0;
    case 'f':
        return stat(arg, &st) == 0 && (st.st_mode & _S_IFREG);
    case 'd':
        return stat(arg, &st) == 0 && (st.st_mode & _S_IFDIR);
    case 's':
        return stat(arg, &st) == 0 && st.st_size > 0;
    case 'r':
        return _access(arg, 4) == 0;
    case 'w':
        return _access(arg, 2) == 0;
    case 'x':
        return _access(arg, 0) == 0;
    case 'b': case 'c': case 'p': case 'S': case 'h': case 'L': case 'g': case 'u': case 'k':
        return false;
#else
    case 'e': case 'f': case 'r': {
        FILE *f = fopen(arg, "r");
        if (f) { fclose(f); return true; }
        return false;
    }
    case 'd': case 'b': case 'c': case 'p': case 'S': case 'h': case 'L':
    case 'g': case 'u': case 'k': case 's': case 'w': case 'x':
        return false;
#endif
    default:
        p->error = true;
        p->error_msg = "unknown unary operator";
        return false;
    }
}

static bool test_binary(test_parser_t *p, const char *a, const char *op, const char *b)
{
    if (strcmp(op, "=") == 0)
        return strcmp(a, b) == 0;
    if (strcmp(op, "!=") == 0)
        return strcmp(a, b) != 0;
    /* POSIX.1-2024: string order in the collation sequence of the locale */
    if (strcmp(op, "<") == 0)
        return strcoll(a, b) < 0;
    if (strcmp(op, ">") == 0)
        return strcoll(a, b) > 0;
    if (strcmp(op, "-ef") == 0 || strcmp(op, "-nt") == 0 || strcmp(op, "-ot") == 0)
    {
#if defined(MIGA_POSIX_API) || defined(MIGA_UCRT_API)
        struct stat sa, sb;
        bool has_a = stat(a, &sa) == 0;
        bool has_b = stat(b, &sb) == 0;
        if (op[1] == 'e') /* same file: same device and file serial number */
            return has_a && has_b && sa.st_dev == sb.st_dev && sa.st_ino == sb.st_ino;
        /* Compare modification times to the full resolution available */
        int cmp = 0;
        if (has_a && has_b)
        {
            cmp = (sa.st_mtime > sb.st_mtime) - (sa.st_mtime < sb.st_mtime);
#ifdef MIGA_POSIX_API
            if (cmp == 0)
                cmp = (sa.st_mtim.tv_nsec > sb.st_mtim.tv_nsec) -
                      (sa.st_mtim.tv_nsec < sb.st_mtim.tv_nsec);
#endif
        }
        if (op[1] == 'n') /* newer: a exists and b does not, or a is newer */
            return has_a && (!has_b || cmp > 0);
        /* older: b exists and a does not, or a is older */
        return has_b && (!has_a || cmp < 0);
#else
        return false;
#endif
    }

    long x, y;
    if (!test_parse_int(a, &x) || !test_parse_int(b, &y))
    {
        p->error = true;
        p->error_msg = "integer expression expected";
        return false;
    }
    if (strcmp(op, "-eq") == 0) return x == y;
    if (strcmp(op, "-ne") == 0) return x != y;
    if (strcmp(op, "-gt") == 0) return x > y;
    if (strcmp(op, "-ge") == 0) return x >= y;
    if (strcmp(op, "-lt") == 0) return x < y;
    if (strcmp(op, "-le") == 0) return x <= y;
    p->error = true;
    p->error_msg = "unknown binary operator";
    return false;
}

static bool test_expr(test_parser_t *p);

static bool test_primary(test_parser_t *p)
{
    int remaining = p->end - p->pos;
    if (remaining <= 0)
    {
        p->error = true;
        p->error_msg = "argument expected";
        return false;
    }
    const char *a = test_arg(p, p->pos);

    /* Parenthesised sub-expression */
    if (strcmp(a, "(") == 0 && remaining >= 3)
    {
        int save = p->pos;
        p->pos++;
        bool v = test_expr(p);
        if (!p->error && p->pos < p->end && strcmp(test_arg(p, p->pos), ")") == 0)
        {
            p->pos++;
            return v;
        }
        /* not a group after all: treat "(" as a plain string */
        p->pos = save;
        p->error = false;
    }

    /* WORD binary-op WORD */
    if (remaining >= 3 && test_is_binary_op(test_arg(p, p->pos + 1)))
    {
        bool v = test_binary(p, a, test_arg(p, p->pos + 1), test_arg(p, p->pos + 2));
        p->pos += 3;
        return v;
    }

    /* unary-op WORD */
    if (remaining >= 2 && test_is_unary_op(a))
    {
        bool v = test_unary(p, a, test_arg(p, p->pos + 1));
        p->pos += 2;
        return v;
    }

    /* "!" primary */
    if (strcmp(a, "!") == 0 && remaining >= 2)
    {
        p->pos++;
        return !test_primary(p);
    }

    /* single WORD: true if non-empty */
    p->pos++;
    return a[0] != '\0';
}

static bool test_and(test_parser_t *p)
{
    bool v = test_primary(p);
    while (!p->error && p->pos < p->end && strcmp(test_arg(p, p->pos), "-a") == 0)
    {
        p->pos++;
        bool r = test_primary(p);
        v = v && r;
    }
    return v;
}

static bool test_expr(test_parser_t *p)
{
    bool v = test_and(p);
    while (!p->error && p->pos < p->end && strcmp(test_arg(p, p->pos), "-o") == 0)
    {
        p->pos++;
        bool r = test_and(p);
        v = v || r;
    }
    return v;
}

/**
 * Evaluate test/[ arguments args[first..end). Returns 0 (true), 1 (false)
 * or 2 (error, with a diagnostic recorded on the frame).
 */
static int test_evaluate(miga_frame_t *frame, const char *name, const strlist_t *args, int first,
                         int end)
{
    test_parser_t p = {.args = args, .pos = first, .end = end, .error = false, .error_msg = NULL};
    int n = end - first;
    bool result;

    /* POSIX: the small argument counts are defined explicitly. */
    if (n == 0)
        result = false;
    else if (n == 1)
        result = test_arg(&p, first)[0] != '\0';
    else if (n == 2 && strcmp(test_arg(&p, first), "!") == 0)
        result = test_arg(&p, first + 1)[0] == '\0';
    else if (n == 2 && test_is_unary_op(test_arg(&p, first)))
        result = test_unary(&p, test_arg(&p, first), test_arg(&p, first + 1));
    else if (n == 3 && test_is_binary_op(test_arg(&p, first + 1)))
        result = test_binary(&p, test_arg(&p, first), test_arg(&p, first + 1),
                             test_arg(&p, first + 2));
    else if (n == 3 && strcmp(test_arg(&p, first), "!") == 0 &&
             test_is_unary_op(test_arg(&p, first + 1)))
        result = !test_unary(&p, test_arg(&p, first + 1), test_arg(&p, first + 2));
    else if (n == 4 && strcmp(test_arg(&p, first), "!") == 0 &&
             test_is_binary_op(test_arg(&p, first + 2)))
        result = !test_binary(&p, test_arg(&p, first + 1), test_arg(&p, first + 2),
                              test_arg(&p, first + 3));
    else
    {
        result = test_expr(&p);
        if (!p.error && p.pos < p.end)
        {
            p.error = true;
            p.error_msg = "too many arguments";
        }
    }

    if (p.error)
    {
        frame_set_error_printf(frame, "%s: %s", name, p.error_msg ? p.error_msg : "syntax error");
        return 2;
    }
    return result ? 0 : 1;
}

int builtin_test(miga_frame_t *frame, const strlist_t *args)
{
    Expects_not_null(frame);
    Expects_not_null(args);
    return test_evaluate(frame, "test", args, 1, strlist_size(args));
}

int builtin_bracket(miga_frame_t *frame, const strlist_t *args)
{
    Expects_not_null(frame);
    Expects_not_null(args);

    int argc = strlist_size(args);
    if (argc < 2 || string_length(strlist_at(args, argc - 1)) != 1 ||
        string_cstr(strlist_at(args, argc - 1))[0] != ']')
    {
        frame_set_error_printf(frame, "[: missing ']'");
        return 2;
    }
    return test_evaluate(frame, "[", args, 1, argc - 1);
}

/* ============================================================================
 * return - Return from a function or dot script
 * ============================================================================
 */

int builtin_return(miga_frame_t *frame, const strlist_t *args)
{
    Expects_not_null(frame);
    Expects_not_null(args);


    /* Check if return is valid (must be in a function or dot script) */
    miga_frame_t *return_target = frame_find_return_target(frame);
    if (!return_target)
    {
        frame_set_error_printf(frame, "return: can only be used in a function or sourced script");
        return 2;
    }

    /* Parse optional exit status argument */
    int exit_status = frame_get_last_exit_status(frame);

    if (strlist_size(args) > 1)
    {
        const string_t *arg_str = strlist_at(args, 1);
        int endpos = 0;
        long val = string_atol_at(arg_str, 0, &endpos);

        if (endpos != string_length(arg_str))
        {
            frame_set_error_printf(frame, "return: numeric argument required");
            return 2;
        }

        exit_status = (int)(val & 0xFF);
    }

    if (strlist_size(args) > 2)
    {
        frame_set_error_printf(frame, "return: too many arguments");
        return 1;
    }

    frame_set_pending_control_flow(frame, MIGA_FRAME_FLOW_RETURN, 0);

    return exit_status;
}

/* ============================================================================
 * basename - Return the filename portion of a pathname
 *
 * Usage: basename string [suffix]
 *
 * The basename utility shall remove any prefix from string that ends with
 * the last '/' and an optional suffix.
 *
 * Examples:
 *   basename /usr/bin/sort          -> "sort"
 *   basename /usr/bin/              -> "bin"
 *   basename stdio.h .h             -> "stdio"
 *   basename /home/user/file.txt .txt -> "file"
 * ============================================================================
 */

/* Pathname component separator: only '/' on POSIX; Windows also accepts
 * '\\'. (On POSIX a backslash is an ordinary character in a file name.) */
#ifdef MIGA_UCRT_API
#define PATH_BACKSLASH_IS_SEPARATOR 1
#else
#define PATH_BACKSLASH_IS_SEPARATOR 0
#endif
static bool is_path_separator(char c)
{
    return c == '/' || (PATH_BACKSLASH_IS_SEPARATOR && c == '\\');
}

int builtin_basename(miga_frame_t *frame, const strlist_t *args)
{
    Expects_not_null(frame);
    Expects_not_null(args);

    int argc = strlist_size(args);

    /* basename has no options; "--" ends them (XCU 12.2 guideline 10) */
    int opnd = 1;
    if (argc > 1)
    {
        const char *a1 = string_cstr(strlist_at(args, 1));
        if (strcmp(a1, "--") == 0)
            opnd = 2;
        else if (a1[0] == '-' && a1[1] != '\0')
        {
            frame_set_error_printf(frame, "basename: %s: invalid option", a1);
            return 2;
        }
    }

    /* Usage check */
    int nops = argc - opnd;
    if (nops < 1 || nops > 2)
    {
        frame_set_error_printf(frame, "basename: usage: basename string [suffix]");
        return 2;
    }

    const string_t *path_arg = strlist_at(args, opnd);
    const string_t *suffix = (nops == 2) ? strlist_at(args, opnd + 1) : NULL;

    /* Handle empty string */
    if (!path_arg || string_empty(path_arg))
    {
        printf(".\n");
        return 0;
    }

    /* Make a working copy */
    string_t *work = string_create_from(path_arg);
    int len = string_length(work);

    /* Remove trailing slashes (except if the whole string is slashes) */
    while (len > 1)
    {
        char last = string_at(work, len - 1);
        if (is_path_separator(last))
        {
            string_pop_back(work);
            len--;
        }
        else
        {
            break;
        }
    }

    /* If only slashes remain, return "/" */
    if (len == 1)
    {
        char first = string_at(work, 0);
        if (is_path_separator(first))
        {
            printf("/\n");
            string_destroy(&work);
            return 0;
        }
    }

    /* Find last slash */
    int last_slash_pos = string_rfind_cstr(work, "/");
    int last_backslash_pos = PATH_BACKSLASH_IS_SEPARATOR ? string_rfind_cstr(work, "\\") : -1;

    /* Use whichever is later */
    int last_sep_pos = -1;
    if (last_slash_pos > last_backslash_pos)
        last_sep_pos = last_slash_pos;
    else if (last_backslash_pos > last_slash_pos)
        last_sep_pos = last_backslash_pos;
    else
        last_sep_pos = last_slash_pos; /* Both are -1 or equal */

    /* Extract basename */
    string_t *base;
    if (last_sep_pos >= 0 && last_sep_pos < len - 1)
    {
        /* There's a separator, take everything after it */
        base = string_create_from_range(work, last_sep_pos + 1, -1);
    }
    else
    {
        /* No separator or separator at end, use whole string */
        base = string_create_from(work);
    }

    /* Remove suffix if specified and matches */
    if (suffix && !string_empty(suffix))
    {
        int base_len = string_length(base);
        int suffix_len = string_length(suffix);

        /* Only remove if suffix is shorter and matches end of basename */
        if (suffix_len < base_len)
        {
            /* Check if the end of base matches suffix */
            string_t *base_end = string_create_from_range(base, base_len - suffix_len, -1);
            if (string_eq(base_end, suffix))
            {
                /* Remove the suffix */
                string_resize(base, base_len - suffix_len);
            }
            string_destroy(&base_end);
        }
    }

    /* Print the basename */
    printf("%s\n", string_cstr(base));

    string_destroy(&base);
    string_destroy(&work);
    return 0;
}

/* ============================================================================
 * dirname - Return the directory portion of a pathname
 *
 * Usage: dirname string
 *
 * The dirname utility shall remove the last component from string,
 * leaving the directory path.
 *
 * Examples:
 *   dirname /usr/bin/sort           -> "/usr/bin"
 *   dirname /usr/bin/               -> "/usr"
 *   dirname stdio.h                 -> "."
 *   dirname /                       -> "/"
 *   dirname //                      -> "/"
 *   dirname ///                     -> "/"
 * ============================================================================
 */

int builtin_dirname(miga_frame_t *frame, const strlist_t *args)
{
    Expects_not_null(frame);
    Expects_not_null(args);

    int argc = strlist_size(args);

    /* dirname has no options; "--" ends them (XCU 12.2 guideline 10) */
    int opnd = 1;
    if (argc > 1)
    {
        const char *a1 = string_cstr(strlist_at(args, 1));
        if (strcmp(a1, "--") == 0)
            opnd = 2;
        else if (a1[0] == '-' && a1[1] != '\0')
        {
            fprintf(stderr, "dirname: %s: invalid option\n", a1);
            return 2;
        }
    }

    /* Usage check */
    if (argc - opnd != 1)
    {
        fprintf(stderr, "dirname: usage: dirname string\n");
        return 2;
    }

    const string_t *path_arg = strlist_at(args, opnd);

    log_debug("dirname: path_arg %s", string_cstr(path_arg));

    /* Handle empty string */
    if (!path_arg || string_empty(path_arg))
    {
        printf(".\n");
        return 0;
    }

    /* Make a working copy */
    string_t *work = string_create_from(path_arg);
    int len = string_length(work);

    /* Remove trailing slashes */
    while (len > 1)
    {
        char last = string_at(work, len - 1);
        if (is_path_separator(last))
        {
            string_pop_back(work);
            len--;
        }
        else
        {
            break;
        }
    }

    /* If only slashes remain, return "/" */
    if (len == 1)
    {
        char first = string_at(work, 0);
        if (is_path_separator(first))
        {
            printf("/\n");
            string_destroy(&work);
            return 0;
        }
    }

    /* If no slashes, return "." */
    int has_slash_pos = string_find_first_of_cstr(work, PATH_BACKSLASH_IS_SEPARATOR ? "/\\" : "/");
    if (has_slash_pos < 0)
    {
        printf(".\n");
        string_destroy(&work);
        return 0;
    }

    /* Find last slash */
    int last_slash_pos = string_rfind_cstr(work, "/");
    int last_backslash_pos = PATH_BACKSLASH_IS_SEPARATOR ? string_rfind_cstr(work, "\\") : -1;

    /* Use whichever is later */
    int last_sep_pos = -1;
    if (last_slash_pos > last_backslash_pos)
        last_sep_pos = last_slash_pos;
    else if (last_backslash_pos > last_slash_pos)
        last_sep_pos = last_backslash_pos;
    else
        last_sep_pos = last_slash_pos; /* Both are -1 or equal */

    /* Remove everything after the last slash */
    if (last_sep_pos >= 0)
    {
        string_resize(work, last_sep_pos);
        len = last_sep_pos;
    }

    /* Remove trailing slashes again */
    while (len > 1)
    {
        char last = string_at(work, len - 1);
        if (is_path_separator(last))
        {
            string_pop_back(work);
            len--;
        }
        else
        {
            break;
        }
    }

    /* If we ended up with empty string or only slashes, return "/" */
    if (len == 0 || (len == 1 && is_path_separator(string_at(work, 0))))
    {
        printf("/\n");
    }
    else
    {
        printf("%s\n", string_cstr(work));
    }

    string_destroy(&work);
    return 0;
}

/* ============================================================================
 * miga_dirnamevar - Compute dirname and assign to a variable
 *
 * Usage: miga_dirnamevar varname string
 *
 * This is a workaround for platforms where command substitution doesn't work
 * reliably (like UCRT). Instead of:
 *   SCRIPT_DIR=$(dirname "$0")
 * Use:
 *   miga_dirnamevar SCRIPT_DIR "$0"
 *
 * Examples:
 *   miga_dirnamevar mydir /usr/bin/sort    -> sets mydir="/usr/bin"
 *   miga_dirnamevar mydir stdio.h          -> sets mydir="."
 *   miga_dirnamevar mydir /                -> sets mydir="/"
 * ============================================================================
 */

int builtin_miga_dirnamevar(miga_frame_t *frame, const strlist_t *args)
{
    Expects_not_null(frame);
    Expects_not_null(args);

    int argc = strlist_size(args);

    /* Usage check */
    if (argc != 3)
    {
        fprintf(stderr, "miga_dirnamevar: usage: miga_dirnamevar varname string\n");
        return 2;
    }

    const string_t *varname_arg = strlist_at(args, 1);
    const string_t *path_arg = strlist_at(args, 2);
    log_debug("miga_dirnamevar: (%s, %s)", string_cstr(varname_arg), string_cstr(path_arg));

    /* Validate variable name is not empty */
    if (!varname_arg || string_empty(varname_arg))
    {
        fprintf(stderr, "miga_dirnamevar: variable name cannot be empty\n");
        return 2;
    }

    /* Handle empty path string - dirname of empty is "." */
    if (!path_arg || string_empty(path_arg))
    {
        frame_set_persistent_variable_cstr(frame, string_cstr(varname_arg), ".");
        return 0;
    }

    /* Make a working copy */
    string_t *work = string_create_from(path_arg);
    int len = string_length(work);

    /* Remove trailing slashes */
    while (len > 1)
    {
        char last = string_at(work, len - 1);
        if (last == '/' || last == '\\')
        {
            string_pop_back(work);
            len--;
        }
        else
        {
            break;
        }
    }

    /* If only slashes remain, result is "/" */
    if (len == 1)
    {
        char first = string_at(work, 0);
        if (first == '/' || first == '\\')
        {
            frame_set_persistent_variable_cstr(frame, string_cstr(varname_arg), "/");
            string_destroy(&work);
            return 0;
        }
    }

    /* If no slashes, result is "." */
    int has_slash_pos = string_find_first_of_cstr(work, "/\\");
    if (has_slash_pos < 0)
    {
        frame_set_persistent_variable_cstr(frame, string_cstr(varname_arg), ".");
        string_destroy(&work);
        return 0;
    }

    /* Find last slash */
    int last_slash_pos = string_rfind_cstr(work, "/");
    int last_backslash_pos = string_rfind_cstr(work, "\\");

    /* Use whichever is later */
    int last_sep_pos = -1;
    if (last_slash_pos > last_backslash_pos)
        last_sep_pos = last_slash_pos;
    else if (last_backslash_pos > last_slash_pos)
        last_sep_pos = last_backslash_pos;
    else
        last_sep_pos = last_slash_pos; /* Both are -1 or equal */

    /* Remove everything after the last slash */
    if (last_sep_pos >= 0)
    {
        string_resize(work, last_sep_pos);
        len = last_sep_pos;
    }

    /* Remove trailing slashes again */
    while (len > 1)
    {
        char last = string_at(work, len - 1);
        if (last == '/' || last == '\\')
        {
            string_pop_back(work);
            len--;
        }
        else
        {
            break;
        }
    }

    /* If we ended up with empty string or only slashes, result is "/" */
    if (len == 0 || (len == 1 && (string_at(work, 0) == '/' || string_at(work, 0) == '\\')))
    {
        frame_set_persistent_variable_cstr(frame, string_cstr(varname_arg), "/");
    }
    else
    {
        frame_set_persistent_variable_cstr(frame, string_cstr(varname_arg), string_cstr(work));
    }

    string_destroy(&work);
    return 0;
}

/* ============================================================================
 * miga_printfvar - Format data and assign to a variable
 *
 * Usage: miga_printfvar varname format [arguments...]
 *
 * This is a workaround for platforms where command substitution doesn't work
 * reliably (like UCRT). Instead of:
 *   RESULT=$(printf "%s-%d" "$name" "$count")
 * Use:
 *   miga_printfvar RESULT "%s-%d" "$name" "$count"
 *
 * Supports the same format specifiers as printf:
 *   %b    - String with backslash escapes interpreted
 *   %c    - Character
 *   %d, %i - Signed decimal integer
 *   %u    - Unsigned decimal integer
 *   %o    - Unsigned octal integer
 *   %x    - Unsigned hexadecimal (lowercase)
 *   %X    - Unsigned hexadecimal (uppercase)
 *   %s    - String
 *   %%    - Literal %
 * ============================================================================
 */

/* Helper: Process a single format specifier and append to output string */
static int printfvar_process_format(string_t *output, const char **fmt, const char *arg,
                                    int *stop_output)
{
    const char *f = *fmt;
    int width = 0;
    int precision = -1;
    int left_justify = 0;
    int zero_pad = 0;
    int has_precision = 0;
    char buf[256];

    *stop_output = 0;

    /* Skip % */
    f++;

    /* Parse flags */
    while (*f == '-' || *f == '0' || *f == ' ' || *f == '+' || *f == '#')
    {
        if (*f == '-')
            left_justify = 1;
        if (*f == '0')
            zero_pad = 1;
        f++;
    }

    /* Parse width */
    if (*f >= '0' && *f <= '9')
    {
        width = printf_parse_number(&f);
    }

    /* Parse precision */
    if (*f == '.')
    {
        f++;
        has_precision = 1;
        precision = printf_parse_number(&f);
    }

    /* Get conversion specifier */
    char spec = *f;
    if (spec)
        f++;

    *fmt = f;

    /* Process conversion */
    switch (spec)
    {
    case 'b': /* String with backslash escapes */
    {
        /* A variable cannot hold a NUL byte, so the value ends at the first */
        size_t processed_len;
        char *processed_buf = printf_process_escapes(arg, stop_output, &processed_len);
        string_t *processed = string_create_from_cstr(processed_buf);
        xfree(processed_buf);
        const char *processed_str = string_cstr(processed);
        if (width > 0)
        {
            int len = (int)strlen(processed_str);
            int pad = width - len;
            if (pad > 0)
            {
                if (left_justify)
                {
                    string_append_cstr(output, processed_str);
                    for (int i = 0; i < pad; i++)
                        string_append_char(output, ' ');
                }
                else
                {
                    for (int i = 0; i < pad; i++)
                        string_append_char(output, ' ');
                    string_append_cstr(output, processed_str);
                }
            }
            else
            {
                string_append_cstr(output, processed_str);
            }
        }
        else
        {
            string_append_cstr(output, processed_str);
        }
        string_destroy(&processed);
        break;
    }

    case 'c': /* Character */
    {
        int c = arg && *arg ? (unsigned char)*arg : 0;
        if (width > 0)
        {
            if (left_justify)
                snprintf(buf, sizeof(buf), "%-*c", width, c);
            else
                snprintf(buf, sizeof(buf), "%*c", width, c);
            string_append_cstr(output, buf);
        }
        else
        {
            string_append_char(output, (char)c);
        }
        break;
    }

    case 'd':
    case 'i': /* Signed decimal */
    {
        long val = arg && *arg ? strtol(arg, NULL, 0) : 0;
        if (has_precision)
        {
            if (left_justify)
                snprintf(buf, sizeof(buf), "%-*.*ld", width, precision, val);
            else
                snprintf(buf, sizeof(buf), "%*.*ld", width, precision, val);
        }
        else if (zero_pad && !left_justify && width > 0)
        {
            snprintf(buf, sizeof(buf), "%0*ld", width, val);
        }
        else if (width > 0)
        {
            if (left_justify)
                snprintf(buf, sizeof(buf), "%-*ld", width, val);
            else
                snprintf(buf, sizeof(buf), "%*ld", width, val);
        }
        else
        {
            snprintf(buf, sizeof(buf), "%ld", val);
        }
        string_append_cstr(output, buf);
        break;
    }

    case 'u': /* Unsigned decimal */
    {
        unsigned long val = arg && *arg ? strtoul(arg, NULL, 0) : 0;
        if (has_precision)
        {
            if (left_justify)
                snprintf(buf, sizeof(buf), "%-*.*lu", width, precision, val);
            else
                snprintf(buf, sizeof(buf), "%*.*lu", width, precision, val);
        }
        else if (zero_pad && !left_justify && width > 0)
        {
            snprintf(buf, sizeof(buf), "%0*lu", width, val);
        }
        else if (width > 0)
        {
            if (left_justify)
                snprintf(buf, sizeof(buf), "%-*lu", width, val);
            else
                snprintf(buf, sizeof(buf), "%*lu", width, val);
        }
        else
        {
            snprintf(buf, sizeof(buf), "%lu", val);
        }
        string_append_cstr(output, buf);
        break;
    }

    case 'o': /* Octal */
    {
        unsigned long val = arg && *arg ? strtoul(arg, NULL, 0) : 0;
        if (has_precision)
        {
            if (left_justify)
                snprintf(buf, sizeof(buf), "%-*.*lo", width, precision, val);
            else
                snprintf(buf, sizeof(buf), "%*.*lo", width, precision, val);
        }
        else if (zero_pad && !left_justify && width > 0)
        {
            snprintf(buf, sizeof(buf), "%0*lo", width, val);
        }
        else if (width > 0)
        {
            if (left_justify)
                snprintf(buf, sizeof(buf), "%-*lo", width, val);
            else
                snprintf(buf, sizeof(buf), "%*lo", width, val);
        }
        else
        {
            snprintf(buf, sizeof(buf), "%lo", val);
        }
        string_append_cstr(output, buf);
        break;
    }

    case 'x': /* Hexadecimal lowercase */
    {
        unsigned long val = arg && *arg ? strtoul(arg, NULL, 0) : 0;
        if (has_precision)
        {
            if (left_justify)
                snprintf(buf, sizeof(buf), "%-*.*lx", width, precision, val);
            else
                snprintf(buf, sizeof(buf), "%*.*lx", width, precision, val);
        }
        else if (zero_pad && !left_justify && width > 0)
        {
            snprintf(buf, sizeof(buf), "%0*lx", width, val);
        }
        else if (width > 0)
        {
            if (left_justify)
                snprintf(buf, sizeof(buf), "%-*lx", width, val);
            else
                snprintf(buf, sizeof(buf), "%*lx", width, val);
        }
        else
        {
            snprintf(buf, sizeof(buf), "%lx", val);
        }
        string_append_cstr(output, buf);
        break;
    }

    case 'X': /* Hexadecimal uppercase */
    {
        unsigned long val = arg && *arg ? strtoul(arg, NULL, 0) : 0;
        if (has_precision)
        {
            if (left_justify)
                snprintf(buf, sizeof(buf), "%-*.*lX", width, precision, val);
            else
                snprintf(buf, sizeof(buf), "%*.*lX", width, precision, val);
        }
        else if (zero_pad && !left_justify && width > 0)
        {
            snprintf(buf, sizeof(buf), "%0*lX", width, val);
        }
        else if (width > 0)
        {
            if (left_justify)
                snprintf(buf, sizeof(buf), "%-*lX", width, val);
            else
                snprintf(buf, sizeof(buf), "%*lX", width, val);
        }
        else
        {
            snprintf(buf, sizeof(buf), "%lX", val);
        }
        string_append_cstr(output, buf);
        break;
    }

    case 's': /* String */
    {
        const char *str = arg ? arg : "";
        int len = (int)strlen(str);

        /* Apply precision (max chars) */
        if (has_precision && precision < len)
        {
            len = precision;
        }

        if (width > 0)
        {
            int pad = width - len;
            if (left_justify)
            {
                for (int i = 0; i < len; i++)
                    string_append_char(output, str[i]);
                for (int i = 0; i < pad; i++)
                    string_append_char(output, ' ');
            }
            else
            {
                for (int i = 0; i < pad; i++)
                    string_append_char(output, ' ');
                for (int i = 0; i < len; i++)
                    string_append_char(output, str[i]);
            }
        }
        else
        {
            for (int i = 0; i < len; i++)
                string_append_char(output, str[i]);
        }
        break;
    }

    case '%': /* Literal % */
        string_append_char(output, '%');
        break;

    default:
        /* Unknown specifier - append as-is */
        string_append_char(output, '%');
        if (spec)
            string_append_char(output, spec);
        return 1; /* Error */
    }

    return 0;
}

int builtin_miga_printfvar(miga_frame_t *frame, const strlist_t *args)
{
    Expects_not_null(frame);
    Expects_not_null(args);

    int argc = strlist_size(args);

    /* Need at least variable name and format string */
    if (argc < 3)
    {
        fprintf(stderr, "miga_printfvar: usage: miga_printfvar varname format [arguments...]\n");
        return 2;
    }

    const string_t *varname_arg = strlist_at(args, 1);

    /* Validate variable name is not empty */
    if (!varname_arg || string_empty(varname_arg))
    {
        fprintf(stderr, "miga_printfvar: variable name cannot be empty\n");
        return 2;
    }

    const char *format = string_cstr(strlist_at(args, 2));
    int arg_index = 3; /* Start of actual arguments */
    int stop_output = 0;

    /* Create output buffer */
    string_t *output = string_create();

    /* Process format string */
    while (!stop_output)
    {
        const char *f = format;
        int format_used = 0;

        while (*f && !stop_output)
        {
            if (*f == '%' && *(f + 1))
            {
                /* Get next argument (or empty string if no more args) */
                const char *arg = "";
                if (arg_index < argc)
                {
                    arg = string_cstr(strlist_at(args, arg_index));
                    arg_index++;
                    format_used = 1;
                }
                else if (format_used)
                {
                    /* No more arguments, use empty/zero defaults */
                    arg = "";
                }
                else
                {
                    /* First pass through format, no arguments yet */
                    arg = "";
                }

                int err = printfvar_process_format(output, &f, arg, &stop_output);
                if (err)
                {
                    frame_set_error_printf(frame, "miga_printfvar: invalid format");
                    string_destroy(&output);
                    return 1;
                }
            }
            else if (*f == '\\' && *(f + 1))
            {
                /* Process escape sequences in format string */
                f++;
                switch (*f)
                {
                case 'a':
                    string_append_char(output, '\a');
                    break;
                case 'b':
                    string_append_char(output, '\b');
                    break;
                case 'c':
                    stop_output = 1;
                    break;
                case 'e':
                    string_append_char(output, '\033');
                    break;
                case 'f':
                    string_append_char(output, '\f');
                    break;
                case 'n':
                    string_append_char(output, '\n');
                    break;
                case 'r':
                    string_append_char(output, '\r');
                    break;
                case 't':
                    string_append_char(output, '\t');
                    break;
                case 'v':
                    string_append_char(output, '\v');
                    break;
                case '\\':
                    string_append_char(output, '\\');
                    break;
                case '0': /* Octal */
                {
                    int val = 0;
                    int count = 0;
                    f++;
                    while (count < 3 && *f >= '0' && *f <= '7')
                    {
                        val = val * 8 + (*f - '0');
                        f++;
                        count++;
                    }
                    f--;
                    string_append_char(output, (char)val);
                    break;
                }
                default:
                    string_append_char(output, *f);
                    break;
                }
                f++;
            }
            else
            {
                string_append_char(output, *f);
                f++;
            }
        }

        /* If we used arguments, check if there are more to process */
        if (format_used && arg_index < argc)
        {
            /* Reuse format string with remaining arguments */
            continue;
        }
        else
        {
            /* Done */
            break;
        }
    }

    /* Assign result to variable */
    frame_set_persistent_variable(frame, varname_arg, output);

    string_destroy(&output);
    return 0;
}

/* ==========================================================================
 * miga_cat - Print contents of a file line by line
 * Usage: miga_cat filename
 * ==========================================================================
 */
int builtin_miga_cat(miga_frame_t *frame, const strlist_t *args)
{
    Expects_not_null(frame);
    Expects_not_null(args);


    int argc = strlist_size(args);
    if (argc != 2)
    {
        fprintf(stderr, "miga_cat: usage: miga_cat filename\n");
        return 2;
    }

    const string_t *filename_arg = strlist_at(args, 1);
    const char *filename = string_cstr(filename_arg);

    FILE *fp = fopen(filename, "r");
    if (!fp)
    {
        fprintf(stderr, "miga_cat: cannot open '%s': %s\n", filename, strerror(errno));
        return 1;
    }

    char buf[4096];
    while (fgets(buf, sizeof(buf), fp))
    {
        fputs(buf, stdout);
    }
    fclose(fp);
    return 0;
}

/* ============================================================================
 * true / false - Return success or failure
 * ============================================================================
 */

int builtin_true(miga_frame_t *frame, const strlist_t *args)
{
    (void)frame;
    (void)args;
    return 0;
}

int builtin_false(miga_frame_t *frame, const strlist_t *args)
{
    (void)frame;
    (void)args;
    return 1;
}
