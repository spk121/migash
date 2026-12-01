#ifndef EXEC_TYPES_INTERNAL_H
#define EXEC_TYPES_INTERNAL_H

/**
 * @file exec_internal.h
 * @brief Internal definitions for the shell executor.
 *
 * This header contains the concrete struct definitions for miga_exec_t and
 * miga_frame_t, as well as internal-only functions that are used by the
 * executor implementation and must NOT be used by library consumers or
 * builtin implementations.
 *
 * Library consumers should include only exec.h and frame.h.
 */


#include <signal.h>
#include <stdbool.h>
#include <stdint.h>

/* ── Public API headers (for the types they define) ──────────────────────── */
#include "miga/exec.h"

/* ── Internal module headers ─────────────────────────────────────────────── */
#include "alias_store.h"
#include "ast.h"
#include "builtin_store.h"
#include "exec_frame_policy.h"
#include "fd_table.h"
#include "func_store.h"
#include "job_store.h"
#include "positional_params.h"
#include "sig_act.h"
#include "miga/strlist.h"
#include "miga/string_t.h"
#include "trap_store.h"
#include "variable_store.h"

#ifdef MIGA_POSIX_API
#include <sys/resource.h>
#include <sys/types.h>
#endif

#if defined(MIGA_POSIX_API) || defined(MIGA_UCRT_API)
#include "fd_table.h"
#endif

/* ============================================================================
 * Platform Constants
 * ============================================================================ */

#ifndef NSIG
#ifdef _NSIG
#define NSIG _NSIG
#else
#define NSIG 64
#endif
#endif

#ifdef MIGA_POSIX_API
#define EXEC_SYSTEM_RC_PATH "/etc/migarc"
#define EXEC_USER_RC_NAME ".migarc"
#define EXEC_RC_IN_XDG_CONFIG_HOME
#elif defined(MIGA_UCRT_API)
#define EXEC_USER_RC_NAME "migarc"
#define EXEC_RC_IN_LOCAL_APP_DATA
#else
#define EXEC_USER_RC_NAME "MIGA.RC"
#define EXEC_RC_IN_CURRENT_DIRECTORY
#endif

#define EXEC_CFG_FALLBACK_ARGV0 "miga"

/* ============================================================================
 * Option Flags (concrete definition)
 * ============================================================================ */

struct exec_opt_flags_t
{
    bool allexport; /* set -a */
    bool errexit;   /* set -e */
    bool ignoreeof; /* set -I */
    bool noclobber; /* set -C */
    bool noglob;    /* set -f */
    bool noexec;    /* set -n */
    bool nounset;   /* set -u */
    bool pipefail;  /* set -o pipefail */
    bool verbose;   /* set -v */
    bool vi;        /* set -o vi */
    bool xtrace;    /* set -x */
};

typedef struct exec_opt_flags_t exec_opt_flags_t;

#define EXEC_OPT_FLAGS_INIT                                                                        \
    {                                                                                              \
        .allexport = false,                                                                        \
        .errexit = false,                                                                          \
        .ignoreeof = false,                                                                        \
        .noclobber = false,                                                                        \
        .noglob = false,                                                                           \
        .noexec = false,                                                                           \
        .nounset = false,                                                                          \
        .pipefail = false,                                                                         \
        .verbose = false,                                                                          \
        .vi = false,                                                                               \
        .xtrace = false,                                                                           \
    }

/* ============================================================================
 * Executor State (concrete definition of miga_exec_t)
 * ============================================================================ */

struct miga_exec_t
{
    /* ─── Singleton state ─────────────────────────────────────────────── */

    bool shell_pid_valid;
    bool shell_ppid_valid;
#ifdef MIGA_POSIX_API
    pid_t shell_pid;
    pid_t shell_ppid;
#else
    int shell_pid;
    int shell_ppid;
#endif

    bool is_interactive;
    bool is_login_shell;

    bool signals_installed;
    sig_act_store_t *original_signals;
    volatile sig_atomic_t sigint_received;
    volatile sig_atomic_t sigchld_received;
    volatile sig_atomic_t trap_pending[NSIG];

    job_store_t *jobs;
    bool job_control_disabled;

    bool pgid_valid;
#ifdef MIGA_POSIX_API
    pid_t pgid;
#else
    int pgid;
#endif

    /* Pipeline status (pipefail / PIPESTATUS) */
    int *pipe_statuses;
    size_t pipe_status_count;
    size_t pipe_status_capacity;

    /* Error state */
    string_t *error_msg;

    /* Exit request (set by exec_request_exit, checked by the main loop) */
    bool exit_requested;

    /* Builtin registry */
    struct builtin_store_t *builtins;

    /* ─── Top-frame initialisation data ───────────────────────────────── */

    int argc;
    char *const *argv;
    char *const *envp;

    string_t *shell_name;
    string_t *builtin_provider; /* shown by type for host builtins with no provider of their own */
    strlist_t *shell_args;
    strlist_t *env_vars;

    exec_opt_flags_t opt;

    bool rc_loaded;
    bool rc_files_sourced;
    bool inhibit_rc_files;
    bool nobuiltins;
    string_t *system_rc_filename;
    string_t *user_rc_filename;

    /* Top-frame stores (owned until top frame is created) */
    variable_store_t *variables;
    variable_store_t *local_variables;
    positional_params_t *positional_params;
    func_store_t *functions;
    alias_store_t *aliases;
    trap_store_t *traps;

    /* Parse session (persistent across interactive commands) */
    parse_session_t *session;

#if defined(MIGA_POSIX_API) || defined(MIGA_UCRT_API)
    fd_table_t *open_fds;
    int next_fd;
#endif

    /* Interactive signal handling (POSIX): the shell catches SIGINT and
     * ignores SIGQUIT and SIGTERM; children get the defaults back, except
     * that background children ignore SIGINT and SIGQUIT. */
    bool interactive_signals;
    bool sigint_ignored_on_entry;
    bool sigquit_ignored_on_entry;
    bool sigterm_ignored_on_entry;
    bool in_background_job; /* this process is (inside) a background job */
    /* Set in a forked subshell whose body is one simple command: if that
     * command is external, it is exec'ed in place of the subshell instead of
     * in a further child, so that $! (and a signal sent to it) is the
     * command's own process. Taken (and cleared) by the next simple command. */
    bool exec_in_place_pending;

    /* set -e bookkeeping: > 0 while executing a context in which errexit is
     * ignored (if/while/until conditions, the left side of && and ||, a
     * pipeline beginning with !). */
    int errexit_ignore_depth;
    /* True when the last exit status came from a command run while set -e
     * was ignored (the left side of && or ||, a ! pipeline, a condition). A
     * compound command (other than a subshell) whose status came from such a
     * command is not subject to set -e either (XCU 2.14 "set -e"). */
    bool status_from_errexit_ignored;
    /* An expansion failed in a way that must stop the command (set -u on an
     * unset parameter, ${var:?word}). Set by the expander, consumed by the
     * simple-command executor. */
    bool expansion_error;

    /* Redirections in effect, innermost first: each exec_redirect_apply
     * pushes the descriptors it saved, and the matching restore or commit
     * pops them (exec_redirect.c). Nested redirections ({ cmd >a; } >b)
     * therefore undo only their own changes. */
    struct redir_save_set_t *redir_saves;

    string_t *working_directory;
#ifdef MIGA_POSIX_API
    mode_t umask;
    rlim_t file_size_limit;
#else
    int umask;
#endif

    int last_exit_status;
    bool last_exit_status_set;
    int last_background_pid;
    bool last_background_pid_set;
    string_t *last_argument;
    bool last_argument_set;

    /* getopts: position inside a group of options such as -ab, valid while
     * OPTIND still has the value getopts_optind */
    int getopts_optind;
    int getopts_charpos;

    /* hash: the utilities whose locations are remembered (created on first
     * use); each is looked up in the current PATH when reported */
    strlist_t *hashed_names;

    /* Number of commands dispatched so far (lets . tell a file that ran no
     * command, whose exit status is 0) */
    unsigned long commands_dispatched;

    /* While a trap action runs: how deeply trap actions are nested, and the
     * value of $? when the innermost one started (exit with no operand in a
     * trap action exits with that status) */
    int trap_depth;
    int trap_entry_status;

    /* Runaway recursion (a function or eval that calls itself without end)
     * is stopped before it overflows the C stack: dispatch_depth counts the
     * nested calls of exec_frame_execute_dispatch(), stack_base is the
     * frame address of the outermost one, and stack_limit is how far the
     * stack may grow from there (both set when the outermost one starts). */
    int dispatch_depth;
    uintptr_t stack_base;
    size_t stack_limit;

    /* ─── Frame stack ─────────────────────────────────────────────────── */

    bool top_frame_initialized;
    struct miga_frame_t *top_frame;
    struct miga_frame_t *current_frame;
};

/**
 * Types of redirection operations.
 */

/* redirection_type_t is recycled from the one in ast.h */

/**
 * How the target of a redirection is specified.
 */

/* redir_target_kind_t is recycled from the one in ast.h */

/**
 * Runtime representation of a single redirection.
 */
typedef struct exec_redirection_t
{
    redirection_type_t type;
    int explicit_fd;     /* [n] prefix, or -1 for default */
    bool is_io_location; /* POSIX 2024 {varname} syntax */
    string_t *io_location_varname;
    redir_target_kind_t target_kind;

    union {
        /* REDIR_TARGET_FILE */
        struct
        {
            bool is_expanded;
            string_t *filename; /* Expanded filename */
            token_t *tok;       /* Original parts for expansion (if not yet expanded) */
        } file;

        /* REDIR_TARGET_FD */
        struct
        {
            int fixed_fd;            /* Literal fd number, or -1 */
            string_t *fd_expression; /* If fd comes from expansion */
            token_t *fd_token;       /* Full token for variable-derived FDs */
        } fd;

        /* REDIR_TARGET_HEREDOC */
        struct
        {
            string_t *content;    /* The heredoc content */
            bool needs_expansion; /* false if delimiter was quoted */
        } heredoc;

        /* REDIR_TARGET_IO_LOCATION */
        struct
        {
            string_t *raw_filename; /* For {var}>file */
            int fixed_fd;           /* For {var}>&N */
        } io_location;
    } target;

    int source_line; /* For error messages */
} exec_redirection_t;

/**
 * Dynamic array of runtime redirections.
 */

typedef struct exec_redirections_t
{
    exec_redirection_t *items;
    size_t count;
    size_t capacity;
} exec_redirections_t;

/* ============================================================================
 * Partial Execution State
 * ============================================================================
 *
 * The concrete definition lives in parse_session.h.
 *
 * ============================================================================ */

/* ============================================================================
 * Frame-Level Execution Result
 * ============================================================================ */

/**
 * Result of executing a frame or command.
 *
 * Combines the execution status (miga_exec_status_t) with control flow state
 * (miga_frame_flow_t), the shell exit status ($?), and loop depth
 * for break/continue.
 */
typedef struct exec_frame_execute_result_t
{
    miga_exec_status_t status;

    bool has_exit_status;
    int exit_status; /* valid if has_exit_status is true */

    miga_frame_flow_t flow; /* control flow: normal, break, continue, return, top */
    int flow_depth;            /* for break/continue: how many nested loops */
} exec_frame_execute_result_t;

/* ============================================================================
 * Execution Frame Structure
 * ============================================================================ */

/**
 * An execution frame represents a single execution context in the shell.
 * Frames form a stack, with each frame potentially sharing or owning
 * various pieces of state (variables, file descriptors, traps, etc.)
 * based on its policy.
 */
struct miga_frame_t
{
    /* Frame identity */
    exec_frame_type_t type;
    const exec_frame_policy_t *policy;

    /* Parent frame (NULL for top-level) */
    struct miga_frame_t *parent;

    /* Back-reference to executor. Canonically, frames are owned by the executor. */
    miga_exec_t *executor;

    /* -------------------------------------------------------------------------
     * Scope-dependent storage
     * -------------------------------------------------------------------------
     * Ownership depends on the frame's policy:
     * - EXEC_SCOPE_SHARE: Points to parent's instance, must NOT be freed
     * - EXEC_SCOPE_OWN/COPY: Owned by this frame, must be freed on pop
     */
    variable_store_t *variables;
    variable_store_t *saved_variables;
    variable_store_t *local_variables; /* Only for frames with has_locals=true */
    positional_params_t *positional_params;
    positional_params_t *saved_positional_params; /* For dot script override restore */
    func_store_t *functions;
    alias_store_t *aliases;
    fd_table_t *open_fds;
    trap_store_t *traps;
    exec_opt_flags_t *opt_flags;
    string_t *working_directory;
#ifdef MIGA_POSIX_API
    mode_t *umask;
#else
    int *umask;
#endif

    /* -------------------------------------------------------------------------
     * Frame-local state (always owned by this frame)
     * -------------------------------------------------------------------------
     */
#if !defined(MIGA_POSIX_API) && !defined(MIGA_UCRT_API)
    /* For ISO C redirection support in builtins/functions, we need to track
     * FILE pointers. Each pointer refers to a slot: the frame's own slot
     * below (when the frame has its own redirected streams) or the parent's
     * slot (when the policy says to inherit the parent's redirections). */
    FILE **stdin_fp;
    FILE **stdout_fp;
    FILE **stderr_fp;
    FILE *redirected_stdin;  /* NULL: not redirected (use stdin) */
    FILE *redirected_stdout; /* NULL: not redirected (use stdout) */
    FILE *redirected_stderr; /* NULL: not redirected (use stderr) */
#endif
    int loop_depth;       /* 0 if not in loop, else depth of nested loops */
    int last_exit_status; /* $? */

    /* Control flow state (set by builtins like return, break, continue) */
    miga_frame_flow_t pending_control_flow;
    int pending_flow_depth; /* For 'break N' / 'continue N' */

    /* Source tracking */
    string_t *source_name; /* $BASH_SOURCE / script name */
    int source_line;       /* $LINENO */
    bool lineno_active;    /* false if user has unset/reset LINENO */

    /* Trap handler state */
    bool in_trap_handler; /* Prevents recursive trap handling */
    bool subst_status_valid; /* a command substitution ran since the flag was cleared */
};

/* ============================================================================
 * Execution Parameters
 * ============================================================================ */

/**
 * Parameters passed when creating/executing a frame.
 * Different fields are used depending on the frame type.
 */
typedef struct exec_params_t
{
    /* Body to execute */
    const ast_node_t *body;

    /* Redirections to apply */
    const exec_redirections_t *redirections;

    /* For functions and dot scripts: arguments to set $1, $2, ... */
    strlist_t *arguments;

    /* For dot scripts: the script path (for $0 and source tracking) */
    string_t *script_path;

    /* For loops */
    const ast_node_t *condition;    /* while/until condition */
    bool until_mode;                /* true for until, false for while */
    strlist_t *iteration_words; /* for loop word list */
    string_t *loop_var_name;        /* for loop variable */

    /* For pipelines (EXEC_FRAME_PIPELINE) */
    ast_node_list_t *pipeline_commands; /* List of commands in pipeline */
    bool pipeline_negated;              /* true for ! pipeline */

    /* For pipeline commands (EXEC_FRAME_PIPELINE_CMD) */
#ifdef MIGA_POSIX_API
    pid_t pipeline_pgid; /* Process group to join (0 = create new) */
#else
    int pipeline_pgid;
#endif

    /* For background jobs / debugging */
    strlist_t *command_args; /* Original command text for job display */

    /* Source location */
    int source_line;
} exec_params_t;

#endif /* EXEC_TYPES_INTERNAL_H */
