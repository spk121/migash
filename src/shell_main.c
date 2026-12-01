#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>

/* migash's start-up (option parsing, -c, script files, interactive mode),
 * offered to embedding programs as exec_shell_main(). It uses only the public
 * API, plus the shell_t layer in shell.c. */
#include "libmigash.h"

/* These must come after libmigash.h where MIGA_*_API is defined.*/
#ifdef MIGA_POSIX_API
#include <unistd.h>
#include <sys/types.h>
extern char **environ;
#endif
#ifdef MIGA_UCRT_API
#include <io.h>
#include <process.h>
#include <stdlib.h>
#endif

/* Only use non-library headers */
#include "shell.h"

#define log_debug(...) while(false) {} // FIXME: figure out logging

typedef enum
{
    SH_EXIT_SUCCESS = 0,
    // A non-interactive shell can return 1 to 125 on all errors
    // except command_file not found, command_file not executable,
    // or unrecoverable read error while reading commands.
    // 1 to 126 explicitly includes non-interactive syntax errors,
    // non-interactive redirection errors, and non-interactive
    // variable assignment errors.
    SH_EXIT_GENERAL_ERROR = 1,
    SH_EXIT_OUT_OF_MEMORY = 2,
    SH_EXIT_COMMAND_FILE_ENOEXEC = 126,
    SH_EXIT_COMMAND_FILE_NOT_FOUND = 127,
    SH_EXIT_COMMAND_FILE_READ_ERROR = 128
} sh_exit_code_t;

/* Valid -o/+o option arguments */
static const char *valid_o_args[] = {"allexport", "errexit", "ignoreeof", "monitor", "noclobber",
                                     "noglob",    "noexec",  "notify",    "nounset", "pipefail",
                                     "verbose",   "vi",      "xtrace",    NULL};

/* Shell option flags - these will be set/unset by option_ex.flag mechanism */
static int flag_a = 0; /* allexport */
static int flag_b = 0;
static int flag_C = 0; /* noclobber */
static int flag_e = 0; /* errexit */
static int flag_f = 0; /* noglob */
static int flag_i = 0; /* interactive */
static int flag_m = 0; /* monitor */
static int flag_n = 0; /* noexec */
static int flag_u = 0; /* nounset */
static int flag_v = 0; /* verbose */
static int flag_x = 0; /* xtrace */
static int flag_c = 0; /* command string mode */
static int flag_s = 0; /* stdin mode */

static int is_valid_o_arg(const char *arg)
{
    for (int i = 0; valid_o_args[i]; i++)
    {
        if (strcmp(arg, valid_o_args[i]) == 0)
            return 1;
    }
    return 0;
}

static void add_o_option(strlist_t *o_opts, const char *value, int is_plus)
{
    string_t *entry = string_create();
    string_printf(entry, "%c%s", is_plus ? '+' : '-', value);
    strlist_move_push_back(o_opts, &entry);
}

static int check_command_file_readable(const char *command_file)
{
#ifdef MIGA_POSIX_API
    // Check if file exists
    if (access(command_file, F_OK) != 0)
    {
        return SH_EXIT_COMMAND_FILE_NOT_FOUND;
    }
    // Check if file is readable
    if (access(command_file, R_OK) != 0)
    {
        return SH_EXIT_COMMAND_FILE_READ_ERROR;
    }
#elifdef MIGA_UCRT_API
    // Check if file exists
    if (_access(command_file, 0) != 0)
    {
        return SH_EXIT_COMMAND_FILE_NOT_FOUND;
    }
    // Check if file is readable
    if ((_access(command_file, 4) != 0))
    {
        return SH_EXIT_COMMAND_FILE_READ_ERROR;
    }
#else
    // Check readability of command file
    FILE *cf = fopen(command_file, "r");
    if (cf == NULL)
    {
        return SH_EXIT_COMMAND_FILE_NOT_FOUND;
    }
    fclose(cf);
    return SH_EXIT_SUCCESS;
#endif
    return SH_EXIT_SUCCESS;
}

static shell_mode_t compute_shell_mode(int c_flag, int s_flag, int i_flag, const char *command_file)
{
    shell_mode_t mode = SHELL_MODE_UNKNOWN;

    if (c_flag)
        mode = SHELL_MODE_COMMAND_STRING;
    else if (i_flag)
    {
#ifdef MIGA_POSIX_API
        if (getuid() != geteuid() || getgid() != getegid())
            return SHELL_MODE_INVALID_UID_GID;
#endif
        mode = SHELL_MODE_INTERACTIVE;
    }
    else if (s_flag || !command_file)
        mode = SHELL_MODE_STDIN;
    else
        mode = SHELL_MODE_SCRIPT_FILE;

    /* Upgrade non-interactive stdin to interactive if connected to a terminal */
    if (mode == SHELL_MODE_STDIN)
    {
        /* POSIX sh: interactive when standard input and standard error are
         * terminals (standard output may be redirected). */
#ifdef MIGA_POSIX_API
        if (isatty(STDIN_FILENO) && isatty(STDERR_FILENO))
            mode = SHELL_MODE_INTERACTIVE;
#elif defined(MIGA_UCRT_API)
        if (_isatty(_fileno(stdin)) && _isatty(_fileno(stderr)))
            mode = SHELL_MODE_INTERACTIVE;
#endif
        /* Else: in pure ISO C, remain SHELL_MODE_STDIN (conservative) */
    }

    return mode;
}

static void print_usage_to(FILE *out, const char *p)
{
    fprintf(out, "Usage: %s [options] [command_file [argument ...]]\n", p);
    fprintf(out, "       %s [options] -c command_string [command_name [argument ...]]\n", p);
    fprintf(out, "       %s [options] -s [argument ...]\n", p);
    fprintf(out, "       %s --version | --help\n", p);
    fprintf(out, "\nOptions (can use - or + prefix):\n");
    fprintf(out, "  -a/+a           allexport\n");
    fprintf(out, "  -b/+b           notify\n");
    fprintf(out, "  -C/+C           noclobber\n");
    fprintf(out, "  -e/+e           errexit\n");
    fprintf(out, "  -f/+f           noglob\n");
    fprintf(out, "  -i/+i           interactive\n");
    fprintf(out, "  -m/+m           monitor\n");
    fprintf(out, "  -n/+n           noexec\n");
    fprintf(out, "  -u/+u           nounset\n");
    fprintf(out, "  -v/+v           verbose\n");
    fprintf(out, "  -x/+x           xtrace\n");
    fprintf(out, "  -o/+o option    set/unset named option\n");
    fprintf(out, "\nOptions (- prefix only):\n");
    fprintf(out, "  -c command      command string mode\n");
    fprintf(out, "  -s              read from stdin\n");
}

static void print_usage(const string_t *prog)
{
    print_usage_to(stderr, string_cstr(prog));
}

int exec_shell_main(int argc, char **argv, exec_init_fn_t init, void *context)
{
    /* --version, as the first argument (as in other shells) */
    if (argc >= 2 && strcmp(argv[1], "--version") == 0)
    {
        printf("migash %s\n", MIGA_VERSION);
        return fflush(stdout) == 0 && !ferror(stdout) ? 0 : 1;
    }
    /* --help, likewise: the usage, on standard output */
    if (argc >= 2 && strcmp(argv[1], "--help") == 0)
    {
        print_usage_to(stdout, argv[0] ? argv[0] : "migash");
        return fflush(stdout) == 0 && !ferror(stdout) ? 0 : 1;
    }

    /* The process environment (ISO C offers no way to enumerate it) */
#if defined(MIGA_POSIX_API)
    char **envp = environ;
#elif defined(MIGA_UCRT_API)
    char **envp = _environ;
#else
    char **envp = NULL;
#endif

    /* the option flags are file statics: start from a clean slate */
    flag_a = flag_b = flag_C = flag_e = flag_f = flag_i = flag_m = 0;
    flag_n = flag_u = flag_v = flag_x = flag_c = flag_s = 0;

    exec_library_init();
    // FIXME: do I need to add a function to the library to set up
    // the logger?
    // log_init();
    setlocale(LC_ALL, "");
#ifndef MIGA_POSIX_API
    /* Without file descriptors the shell reads its input through stdio. An
     * unbuffered stdin keeps the shell (and the read builtin) from consuming
     * input beyond the current line, so that a later command still sees it.
     * ISO C requires setvbuf() before any other operation on the stream. */
    setvbuf(stdin, NULL, _IONBF, 0);
#endif

    /* Convert argv to strlist_t for the new getopt API */
    strlist_t *argv_list = strlist_create_from_cstr_array((const char **)argv, argc);
    string_t *optstring = string_create_from_cstr("abCefimno:uvxcs");

    strlist_t *o_opts = strlist_create();

    const char *command_string = NULL;
    const char *command_file = NULL;

    /* Define option_ex array with allow_plus settings.
       Options a, b, C, e, f, i, m, n, u, v, x allow both - and +
       Options c and s only allow - (not +)

       For short-only options: name = NULL, val = short character
       This allows the loop in getopt.c to match short options by val field.
    */
    struct option_ex long_options[] = {
        /* Short options that support both - and + with automatic flag handling */
        {.name = NULL, .has_arg = no_argument, .allow_plus = 1, .flag = &flag_a, .val = 'a'},
        {.name = NULL, .has_arg = no_argument, .allow_plus = 1, .flag = &flag_b, .val = 'b'},
        {.name = NULL, .has_arg = no_argument, .allow_plus = 1, .flag = &flag_C, .val = 'C'},
        {.name = NULL, .has_arg = no_argument, .allow_plus = 1, .flag = &flag_e, .val = 'e'},
        {.name = NULL, .has_arg = no_argument, .allow_plus = 1, .flag = &flag_f, .val = 'f'},
        {.name = NULL, .has_arg = no_argument, .allow_plus = 1, .flag = &flag_i, .val = 'i'},
        {.name = NULL, .has_arg = no_argument, .allow_plus = 1, .flag = &flag_m, .val = 'm'},
        {.name = NULL, .has_arg = no_argument, .allow_plus = 1, .flag = &flag_n, .val = 'n'},
        {.name = NULL, .has_arg = no_argument, .allow_plus = 1, .flag = &flag_u, .val = 'u'},
        {.name = NULL, .has_arg = no_argument, .allow_plus = 1, .flag = &flag_v, .val = 'v'},
        {.name = NULL, .has_arg = no_argument, .allow_plus = 1, .flag = &flag_x, .val = 'x'},

        /* Options that DON'T allow + prefix and need manual handling */
        {.name = NULL, .has_arg = no_argument, .allow_plus = 0, .flag = NULL, .val = 'c'},
        {.name = NULL, .has_arg = no_argument, .allow_plus = 0, .flag = NULL, .val = 's'},

        /* 'o' needs special handling - it takes an argument */
        {.name = NULL, .has_arg = required_argument, .allow_plus = 1, .flag = NULL, .val = 'o'},

        /* Terminator: both name and val are NULL/0 */
        {0}};

    int c;
    struct getopt_state state;
    getopt_state_init(&state);
    state.posix_hyphen = 1; /* Enable POSIX shell lone '-' handling */

    /* Use getopt_long_plus_r_string for re-entrant, strlist-based version.
       Note: -c and -s are flags, not options with arguments.
       The command_string comes from positional args after option processing. */
    while ((c = getopt_long_plus_r_string(argv_list, optstring, long_options, NULL, &state)) != -1)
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
        case 'i':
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
            if (!is_valid_o_arg(state.optarg))
            {
                fprintf(stderr, "%s: invalid -o option: %s\n", argv[0], state.optarg);
                print_usage(strlist_at(argv_list, 0));
                strlist_destroy(&o_opts);
                strlist_destroy(&argv_list);
                string_destroy(&optstring);
                return 2;
            }
            /* Check if + prefix was used */
            add_o_option(o_opts, state.optarg, state.opt_plus_prefix);
            break;

        case 'c':
            /* -c flag indicates command string mode */
            /* getopt already validated that + prefix wasn't used */
            /* command_string will be captured from first positional arg */
            flag_c = 1;
            break;

        case 's':
            /* -s stdin mode */
            /* getopt already validated that + prefix wasn't used */
            flag_s = 1;
            break;

        case '?':
            /* getopt_long_plus already printed an error message */
            print_usage(strlist_at(argv_list, 0));
            strlist_destroy(&o_opts);
            strlist_destroy(&argv_list);
            string_destroy(&optstring);
            return 2;

        default:
            fprintf(stderr, "%s: unexpected getopt return: %c\n", argv[0], c);
            strlist_destroy(&o_opts);
            strlist_destroy(&argv_list);
            string_destroy(&optstring);
            return 2;
        }
    }

    int optind_final = state.optind;

    /* Validate -c and -s mutual exclusion */
    if (flag_c && flag_s)
    {
        fprintf(stderr, "%s: cannot specify both -c and -s\n", argv[0]);
        print_usage(strlist_at(argv_list, 0));
        strlist_destroy(&o_opts);
        strlist_destroy(&argv_list);
        string_destroy(&optstring);
        return 2;
    }

    /* Parse positional arguments based on -c and -s.
       Use strlist_create_slice to capture the remaining args. */
    const char *command_name = NULL;
    strlist_t *arguments = NULL;

    if (flag_c)
    {
        /* -c mode: first positional arg is command_string (required)
           Remaining args are: [command_name [argument ...]] */
        if (optind_final >= argc)
        {
            fprintf(stderr, "%s: -c requires a command string\n", argv[0]);
            print_usage(strlist_at(argv_list, 0));
            strlist_destroy(&o_opts);
            strlist_destroy(&argv_list);
            string_destroy(&optstring);
            return 2;
        }
        command_string = string_cstr(strlist_at(argv_list, optind_final));
        optind_final++;

        if (optind_final < argc)
        {
            command_name = string_cstr(strlist_at(argv_list, optind_final));
            optind_final++;
        }

        if (optind_final < argc)
            arguments = strlist_create_slice(argv_list, optind_final, -1);
    }
    else if (flag_s)
    {
        /* -s mode: [argument ...] */
        if (optind_final < argc)
            arguments = strlist_create_slice(argv_list, optind_final, -1);
    }
    else
    {
        /* Normal mode: [command_file [argument ...]] */
        if (optind_final < argc)
        {
            command_file = string_cstr(strlist_at(argv_list, optind_final));
            optind_final++;

            if (optind_final < argc)
                arguments = strlist_create_slice(argv_list, optind_final, -1);
        }
    }

    int arg_count = arguments ? strlist_size(arguments) : 0;

    /* Convert arguments strlist to char** for shell_cfg_t */
    char **arg_array = NULL;
    if (arguments)
        arg_array = strlist_to_cstr_array(arguments, NULL);

    /* Print parsed results */
    log_debug("=== Parsed Shell Options ===\n");
    log_debug("Flags:\n");
    log_debug("  -a (allexport):  %s\n", flag_a ? "set" : "unset");
    log_debug("  -b:              %s\n", flag_b ? "set" : "unset");
    log_debug("  -C (noclobber):  %s\n", flag_C ? "set" : "unset");
    log_debug("  -e (errexit):    %s\n", flag_e ? "set" : "unset");
    log_debug("  -f (noglob):     %s\n", flag_f ? "set" : "unset");
    log_debug("  -i (interactive):%s\n", flag_i ? "set" : "unset");
    log_debug("  -m (monitor):    %s\n", flag_m ? "set" : "unset");
    log_debug("  -n (noexec):     %s\n", flag_n ? "set" : "unset");
    log_debug("  -u (nounset):    %s\n", flag_u ? "set" : "unset");
    log_debug("  -v (verbose):    %s\n", flag_v ? "set" : "unset");
    log_debug("  -x (xtrace):     %s\n", flag_x ? "set" : "unset");

    int o_count = strlist_size(o_opts);
    if (o_count > 0)
    {
        log_debug("\n-o options:\n");
        for (int j = 0; j < o_count; j++)
        {
            log_debug("  %s\n", string_cstr(strlist_at(o_opts, j)));
        }
    }

    log_debug("\nMode:\n");
    if (flag_c)
    {
        log_debug("  -c mode (command string)\n");
        log_debug("  Command string: %s\n", command_string);
        if (command_name)
            log_debug("  Command name: %s\n", command_name);
    }
    else if (flag_s)
    {
        log_debug("  -s mode (stdin)\n");
    }
    else
    {
        log_debug("  Normal mode\n");
        if (command_file)
            log_debug("  Command file: %s\n", command_file);
    }

    if (arg_count > 0)
    {
        log_debug("\nArguments:\n");
        for (int j = 0; j < arg_count; j++)
        {
            log_debug("  [%d]: %s\n", j, string_cstr(strlist_at(arguments, j)));
        }
    }

    if (command_file)
    {
        int ret = check_command_file_readable(command_file);
        if (ret == SH_EXIT_COMMAND_FILE_NOT_FOUND)
        {
            fprintf(stderr, "%s: command file '%s' not found\n", argv[0], command_file);
            strlist_destroy(&o_opts);
            strlist_destroy(&arguments);
            strlist_destroy(&argv_list);
            string_destroy(&optstring);
            return SH_EXIT_COMMAND_FILE_NOT_FOUND;
        }
        else if (ret == SH_EXIT_COMMAND_FILE_READ_ERROR)
        {
            fprintf(stderr, "%s: cannot read command file '%s'\n", argv[0], command_file);
            strlist_destroy(&o_opts);
            strlist_destroy(&arguments);
            strlist_destroy(&argv_list);
            string_destroy(&optstring);
            return SH_EXIT_COMMAND_FILE_READ_ERROR;
        }
    }

    shell_mode_t mode = compute_shell_mode(flag_c, flag_s, flag_i, command_file);
#ifdef MIGA_POSIX_API
    /* XCU sh: a shell reading its commands from standard input must not read
     * ahead of the command it is running, so that a command that reads
     * standard input (read, cat, ...) gets the lines that follow it. Read the
     * commands unbuffered; no input has been read yet. */
    if (mode == SHELL_MODE_STDIN)
        setvbuf(stdin, NULL, _IONBF, 0);
#endif
    if (mode == SHELL_MODE_INVALID_UID_GID)
    {
        fprintf(stderr, "%s: cannot run interactive shell with differing real and effective UID/GID\n", argv[0]);
        strlist_destroy(&o_opts);
        strlist_destroy(&arguments);
        strlist_destroy(&argv_list);
        string_destroy(&optstring);
        return SH_EXIT_GENERAL_ERROR;
    }

    const char *name =
        command_name ? command_name : ((argc > 0 && argv[0][0]) ? argv[0] : "shell");

    /* The banner belongs to interactive sessions only; scripts, -c strings
     * and piped input must produce exactly the output of their commands. Like
     * the prompt, it goes to standard error, so that standard output carries
     * only what commands write. */
    if (mode == SHELL_MODE_INTERACTIVE && !init)
        fprintf(stderr, "Welcome to Miga Shell. This is pre-alpha software. Use at your own risk.\n");

    shell_cfg_t cfg = {0};
    cfg.mode = mode;
    cfg.command_name = name;
    cfg.command_string = command_string;
    cfg.command_file = command_file;
    cfg.arguments = arg_array;
    cfg.argument_count = arg_count;
    cfg.envp = envp;
    cfg.flags = (shell_flags_t){.allexport = flag_a,
                                .noclobber = flag_C,
                                .errexit = flag_e,
                                .noglob = flag_f,
                                .monitor = flag_m,
                                .noexec = flag_n,
                                .nounset = flag_u,
                                .verbose = flag_v,
                                .vi = false,
                                .xtrace = flag_x};

    if (flag_c && (command_string == NULL || command_string[0] == '\0'))
    {
        strlist_destroy(&o_opts);
        strlist_destroy(&arguments);
        strlist_destroy(&argv_list);
        string_destroy(&optstring);
        return SH_EXIT_SUCCESS;
    }

    /* On a memory allocation failure the allocator longjmps back here. All
     * arena memory, including the configuration built above, is gone by
     * then, and running the script again from the start would repeat its
     * side effects: report the failure and exit. */
    if (!miga_arena_get_global()->initialized)
        miga_arena_init();
    miga_arena_get_global()->setjmp_set = true;
    if (setjmp(miga_arena_get_global()->rollback_point) != 0)
    {
        fflush(stdout);
        fprintf(stderr, "%s: out of memory\n", argv[0]);
        _Exit(SH_EXIT_OUT_OF_MEMORY);
    }
    shell_t *sh = shell_create(&cfg);
    miga_set_out_of_memory_cleanup_cb(shell_cleanup, (void *)sh);
    sh_status_t status;
    int exit_code;
    /* The embedding program's start-up: define builtins and so on, after the
     * executor is configured from the command line and before it runs */
    if (init && !init(shell_get_executor(sh), context))
    {
        fprintf(stderr, "%s: start-up failed\n", argv[0]);
        status = SH_OK;
        exit_code = SH_EXIT_OUT_OF_MEMORY; /* 2 */
    }
    else
    {
        status = shell_execute(sh);
        exit_code = shell_get_exit_code(sh);
    }

    // Print any error message before exiting
    if (status != SH_OK)
    {
        const char *error = shell_last_error(sh);
        if (error && error[0])
        {
            fprintf(stderr, "%s: %s\n", argv[0], error);
        }
    }

    strlist_destroy(&o_opts);
    strlist_destroy(&arguments);
    strlist_destroy(&argv_list);
    string_destroy(&optstring);

    // Don't call shell_destroy here - miga_arena_end will call shell_cleanup.
    // arg_array is arena memory too and is released here.
    exec_library_shutdown();

#ifdef MIGA_ARENA_STATS
    /* Report memory usage on request. Printed after miga_arena_end() so the
     * teardown counters show what shell cleanup left allocated (leaks). */
    if (getenv("MIGA_ARENA_STATS") != NULL)
        miga_arena_stats_print(stderr);
#endif

    if (mode == SHELL_MODE_INTERACTIVE && !init)
        fprintf(stderr, "Goodbye!\n");
    return exit_code;
}
