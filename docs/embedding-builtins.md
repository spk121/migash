# Embedding migash: builtins written in C

A program can link libmigash.{so,dll} and be a customised migash: a shell
that behaves exactly like migash (scripts, `-c`, an interactive session) and
also has builtins written in C. This is the C counterpart of defining shell
functions in the shell language.

The complete example is [`examples/embed/myshell.c`](../examples/embed/myshell.c),
built and run by the test suite.

## Use cases

1. **C builtins for a normal shell** (this document; implemented). The
   program adds new regular builtins, overrides, wraps or disables regular
   migash builtins, and launches the shell, which reads its input and writes
   its output as migash does.
2. **A C API for input and output** (not designed yet; see the last section).
   The program would send commands and receive their output by function call,
   to use migash as an extension language or as the engine of a new REPL.

## Concept of operations

1. **Create** an executor and configure it.
2. **Define** builtins: new regular builtins in C, overrides or wrappers of
   regular migash builtins; disable the regular builtins you do not want.
3. **Launch** the shell, which then runs as migash does.
4. **Destroy** the executor when the shell has finished.

`exec_shell_main()` does all four with migash's own command-line handling;
the program supplies a callback for step 2:

```c
#include <libmigash.h>

static bool add_builtins(miga_exec_t *ex, void *context)
{
    static const miga_builtin_def_t defs[] = {
        {.struct_size = sizeof(miga_builtin_def_t), .name = "hello", .fn = hello_fn,
         .synopsis = "hello [name]"},
    };
    exec_set_builtin_provider_cstr(ex, "myshell");
    return exec_define_builtins(ex, defs, 1, NULL) == MIGA_BUILTIN_OK;
}

int main(int argc, char **argv)
{
    return exec_shell_main(argc, argv, add_builtins, NULL);
}
```

Builtins are defined **before the shell is launched**. Changes made later
take effect from the next command lookup, but definition before launch is the
supported way.

Everything in `include/libmigash.h` (and the headers under `src/`) is
reachable; a program that reaches into the interpreter's internals is not
prevented from doing so, but only what this document describes is supported.

## Rules

- **Special builtins are fixed.** The POSIX special builtins (`break : continue
  . eval exec exit export readonly return set shift times trap unset`) cannot
  be replaced, disabled, restored or removed, and no new special builtins can
  be added. Builtins defined by a program are regular builtins.
- **Regular builtins can be overridden and disabled**, the migash-only ones
  (`miga_cat`, `miga_printfvar`, `miga_dirnamevar`, `ls` on Windows) included.
- **Overriding needs `MIGA_BUILTIN_FLAG_REPLACE`**, so that an accidental
  clash with an existing name is reported instead of silently changing `cd`.
  This holds before setup too, for the migash builtins setup would install.
- **Names** that are empty, reserved words, or contain `/`, `=`, blanks,
  quotes, a backslash, `` ` `` or `$` are refused: they could never be invoked.
- **`nobuiltins`** (`exec_set_flag_nobuiltins()`) leaves out the regular
  migash builtins and keeps the special ones.
- **`type` and `command -V`** add the provider of a program's builtin:
  `hello is a shell builtin (myshell)`. `command -v` prints just the name.
- **One interpreter per process.** The memory arena and signal handling are
  global.
- **Memory the library returns** is the caller's when its documentation says
  so: free a `string_t *` with `string_destroy()`, a `strlist_t *` with
  `strlist_destroy()`, and a `char *` (a `_cstr` getter such as
  `exec_get_ps1_cstr()`, or `string_release()`) with `miga_free()`. The
  library allocates from its own arena, so `free()` must not be used on it.
  The other allocator and arena functions in `miga/xalloc.h` (and
  `miga/mutex.h`, which it includes) are for the shell itself, not part of
  this API.

## Reference

Declared in `include/miga/exec.h`, `include/miga/frame.h` and
`include/miga/type_pub.h`, all included by `libmigash.h`.

### Library and start-up

| Function | Purpose |
|---|---|
| `exec_shell_main(argc, argv, init, context)` | migash's start-up; calls `init(executor, context)` after configuring the executor from the command line and before running; `init` returning false ends start-up with status 2. Prints the migash greeting only when `init` is NULL. |
| `exec_library_init()`, `exec_library_shutdown()` | global set-up and tear-down (the memory arena), for a program that does not use `exec_shell_main()` |
| `exec_builtin_api_version()` | the builtin API version of the library; compare with `MIGA_BUILTIN_API_VERSION` |
| `exec_set_builtin_provider_cstr()`, `exec_get_builtin_provider_cstr()` | the provider name `type` shows for the program's builtins that name none of their own |

### Defining builtins

```c
typedef int (*miga_builtin_ex_fn_t)(miga_frame_t *frame, strlist_t *args, void *user_data);
typedef void (*miga_builtin_free_fn_t)(void *user_data);

typedef struct miga_builtin_def_t
{
    size_t struct_size;                    /* sizeof(miga_builtin_def_t) */
    const char *name;
    miga_builtin_ex_fn_t fn;
    void *user_data;                       /* passed to fn */
    miga_builtin_free_fn_t free_user_data; /* may be NULL */
    const char *provider;                  /* shown by type; NULL: the executor's */
    const char *synopsis;                  /* e.g. "hello [name]"; may be NULL */
    unsigned flags;                        /* MIGA_BUILTIN_FLAG_REPLACE */
} miga_builtin_def_t;
```

| Function | Purpose |
|---|---|
| `exec_define_builtin(ex, &def)` | define one builtin |
| `exec_define_builtins(ex, defs, n, &failed)` | define a table, stopping at the first refused definition (its index in `failed`) |
| `exec_disable_builtin(ex, name)` | make a regular builtin not a builtin: the command name then runs a function or a utility found by the PATH search; works before setup too |
| `exec_restore_builtin(ex, name)` | undo a definition or a disable: the migash builtin again, if there is one |
| `exec_get_default_builtin(name, &category)` | the migash implementation of `name`, whatever has been defined |
| `exec_call_default_builtin(frame, args)` | run the migash implementation of `args[0]`: for an override that wraps the original |
| `exec_for_each_builtin(ex, fn, context)` | list the builtins in name order, with category, origin, provider and synopsis (before setup, including the migash builtins setup will install) |

These return a `miga_builtin_status_t`: `MIGA_BUILTIN_OK`, or
`MIGA_BUILTIN_INVALID_NAME`, `_RESERVED_WORD`, `_SPECIAL`, `_EXISTS` (taken,
without `MIGA_BUILTIN_FLAG_REPLACE`), `_NOT_FOUND` (nothing to disable or
restore), `_BAD_DEFINITION` (NULL definition or function, or a `struct_size`
other than `sizeof(miga_builtin_def_t)`) or `_NO_MEMORY`.

A definition's strings are copied. Its `free_user_data` is called when it is
replaced (unless the replacement has the same user data), disabled, restored
or removed, and when the executor is destroyed; never in forked children.

The older `exec_register_builtin_cstr()` (a function without user data) and
`exec_unregister_builtin_cstr()` keep working, under the same rules.

### Inside a builtin

| Function | Purpose |
|---|---|
| `frame_stdin(frame)`, `frame_stdout(frame)`, `frame_stderr(frame)` | the builtin's standard streams, which redirections switch in every build |
| `frame_get_variable_cstr`, `frame_set_variable_cstr`, ... | shell variables (see `frame.h` for positional parameters, options, functions, traps and aliases) |
| `frame_execute_string_cstr(frame, text)` | run shell code |
| `exec_request_exit(executor, status)` | end the shell |

## Contract for builtin implementations

- `args` holds the expanded words; `args[0]` is the name used to invoke the
  builtin. The list belongs to the shell.
- Write output to `frame_stdout(frame)` and diagnostics to
  `frame_stderr(frame)`. The executor flushes standard output afterwards and
  turns a write error into status 1 with a diagnostic.
- Return the exit status: 0 for success, 1 for failure, 2 for a usage error
  (`EXEC_EXIT_*` in `type_pub.h`). A program's builtins are regular builtins:
  an error never ends the shell by itself, prefix assignments do not persist
  after them, and a shell function of the same name is found first
  (XCU 2.9.1.1).
- End the shell with `exec_request_exit()`, never `exit()`, and never
  `longjmp` out of a builtin.
- A builtin may run shell code with `frame_execute_string_cstr()`.
- In a pipeline, a subshell or a background job, the builtin runs in a forked
  child: changes to the program's own memory are not seen by the parent.
- Do not replace, disable or remove a builtin from inside itself (its user
  data would be freed while it runs).
- Single-threaded: call into the interpreter only from the thread that runs
  it.

## Without `exec_shell_main()`

A program that needs a different start-up uses the executor directly:

```c
exec_library_init();
miga_exec_t *ex = exec_create();
exec_set_shell_name_cstr(ex, "myshell");
exec_set_args_cstr(ex, argc, argv);
exec_set_envp_cstr(ex, envp);
exec_define_builtins(ex, defs, n, NULL);
exec_setup_noninteractive(ex);          /* or exec_setup_interactive() */
exec_execute_stream(ex, script_fp);     /* the shell reads and runs its input */
int status = exec_get_last_exit_status(ex);
exec_destroy(&ex);                      /* calls the free callbacks */
exec_library_shutdown();
```

## TODO: a C API for input and output (use case 2)

Not designed yet. The host would send commands and receive their output and
exit status by function call instead of through the process's standard
streams. Questions to settle first:

- **Descriptors.** Who owns descriptors 0, 1 and 2 while the interpreter
  runs, and are they restored between calls? What happens to a host that
  uses its own stdout meanwhile?
- **Redirection.** How do the shell's own redirections (`>file`, `2>&1`,
  `exec >file`, which lasts beyond one command) combine with capture? Does
  `exec >file` in one call affect the next?
- **External commands.** They write to descriptors, not to the shell's
  `FILE *`s: capturing them needs descriptor-level redirection (POSIX, UCRT)
  and is impossible with `system()` in the ISO C build.
- **Jobs.** A background job started in one call outlives it: where does its
  output go after the call returns? Is job control (process groups, the
  terminal) disabled for a host without a terminal?
- **Signals.** Who handles SIGINT and SIGCHLD: the host or the interpreter?
- **Input.** What does a command that reads standard input (`read`, `cat`)
  get: a string from the host, the process's stdin, or nothing?
- **Whole result or streaming.** Is collecting a call's output at the end
  enough, or does a REPL need output delivered as it is written (pipes that
  the executor services while it waits for commands)?
- **Interactive features.** Prompts, `ignoreeof`, `PS2` continuation and
  history in a host-owned REPL.

#### A first idea (not adopted)

```c
typedef enum exec_capture_flags_t
{
    EXEC_CAPTURE_NONE   = 0,
    EXEC_CAPTURE_STDOUT = 1 << 0,
    EXEC_CAPTURE_STDERR = 1 << 1,
    EXEC_CAPTURE_BOTH   = EXEC_CAPTURE_STDOUT | EXEC_CAPTURE_STDERR,
} exec_capture_flags_t;

typedef struct exec_capture_t
{
    miga_exec_status_t status; /* as from exec_execute_command_string() */
    int exit_status;           /* $? after the commands */
    string_t *out;             /* captured standard output, or NULL */
    string_t *err;             /* captured standard error, or NULL */
} exec_capture_t;

/* Run COMMAND in the shell's own environment (assignments, cd, functions and
 * traps persist, unlike a command substitution), with standard input read
 * from INPUT (NULL: an empty input) and the streams named by FLAGS collected
 * into RESULT. Streams not captured go where they would otherwise go. */
MIGA_API miga_exec_status_t exec_execute_command_string_captured(miga_exec_t *executor,
                                                                 const char *command,
                                                                 const char *input,
                                                                 unsigned flags,
                                                                 exec_capture_t *result);

/* The REPL form: one line, as exec_execute_command_string_partial_cstr(); a line
 * that leaves the command incomplete returns MIGA_EXEC_STATUS_INCOMPLETE and
 * captures nothing yet. */
MIGA_API miga_exec_status_t exec_execute_line_captured(miga_exec_t *executor, const char *line,
                                                       unsigned flags, exec_capture_t *result);

MIGA_API void exec_capture_clear(exec_capture_t *result);

/* For a host with its own event loop: descriptors (POSIX, UCRT) the
 * interpreter uses as its standard input, output and error for every
 * execution call (-1: leave that one alone). They are put in place for the
 * duration of each call and the originals restored afterwards. */
MIGA_API bool exec_set_standard_fds(miga_exec_t *executor, int in_fd, int out_fd, int err_fd);
```

How capture works:

- **POSIX and UCRT:** for the duration of the call, descriptors 0, 1 and 2
  are pointed at temporary files (`tmpfile()`; input written to one first),
  and restored afterwards; the captured files are read back into `out` and
  `err`. Files rather than pipes, so that a command producing a lot of output
  cannot block on a pipe nobody is reading. Builtins and external commands
  alike are captured.
- **ISO C:** the frame's `FILE *` slots are pointed at temporary files, so
  builtins (which write through `frame_stdout()`) are captured; an external
  command run with `system()` writes to the real stdout and is not.
- A background job started during the call keeps the temporary descriptors;
  what it writes after the call returns is not captured.
- Job control is off during a captured call: there is no terminal to give to
  a foreground job.
