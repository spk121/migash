# Embedding migash: the builtins API (design sketch)

Status: **proposal**. Nothing here is implemented beyond what the section
"What exists today" lists.

## Goal

libmigash.{so,dll} can be linked into another program (or another library)
that supplies its own builtins, so that the migash interpreter serves as

- an **extension language**: the host registers builtins that expose its own
  functionality, then runs scripts or command strings;
- the **core of a new REPL**: the host owns the line editor and prompts and
  feeds input to the interpreter;
- a **customised shell**: the host overrides regular migash builtins (a `cd`
  that also updates the host's state, an `echo` with extra behaviour), wraps
  them, or removes them.

All builtins are registered **before the interpreter is launched**: between
`exec_create()` and the first execution. Changes after that are allowed and
take effect from the next command lookup, but registration before launch is
the supported, documented path.

## Concept of operations

The documented way to embed migash, and the only one the reference
documentation will describe:

1. **Create** an executor and configure it (shell name, provider name,
   options).
2. **Define** new regular builtins, override or disable regular migash
   builtins.
3. **Launch** the interpreter (`exec_setup_noninteractive()` or
   `exec_setup_interactive()`).
4. **Send input** by function call: a script or command string
   (`exec_execute_command_string()`), or, for a REPL, one line at a time
   (`exec_execute_command_string_partial()`).
5. **Gather output** by function call: the standard output, standard error
   and exit status of what ran come back to the host as data (see "Input and
   output by function call"), rather than through the process's stdin,
   stdout and stderr.
6. **Destroy** the executor.

The other public headers (and the headers under `src/`) stay reachable; an
embedding program that reaches into the interpreter's internals is not
prevented from doing so, but that is unsupported and undocumented.

## Decisions

1. **Special builtins cannot be overridden, and there are no new ones.**
   Defining, replacing, disabling or unregistering a POSIX special builtin
   (`break : continue . eval exec exit export readonly return set shift times
   trap unset`) is an error. A host can add new regular builtins and override
   or disable the regular migash builtins; it cannot define a special builtin.
   `nobuiltins` removes the regular migash builtins and keeps the special
   ones, since a shell without `exit`, `set` or `trap` is not a POSIX shell.
2. **The migash-only builtins stay in** (`miga_cat`, `miga_printfvar`,
   `miga_dirnamevar`, `ls`). A host that does not want one disables it like
   any other regular builtin.
3. **`type` and `command -V` say where a host builtin came from**
   (`hello is a shell builtin (myapp)`). The embedding API therefore lets the
   host name itself, and lets each definition name its provider.
4. **One interpreter per process.** The global arena, the signal handlers
   and pending-signal flags (`trap_store.c`) and a few statics stay global.
5. **Naming and headers.**
   - Public functions keep the `exec_` prefix and are declared in
     `include/miga/exec.h`; frame functions keep `frame_` in `frame.h`;
     shared types go in `type_pub.h`.
   - `include/libmigash.h` is the one header an embedding program includes;
     it re-exports the public headers.
   - A header is public unless its name contains `internal` or `priv`. No
     effort goes into sorting the rest: nothing stops an embedding program
     from using internals, but the documentation describes only the concept
     of operations above.
6. **Input and output go through function calls.** The host sends commands
   and receives their output and status as data.

## What exists today

From `include/miga/exec.h` and `include/miga/type_pub.h`:

| Facility | API |
|---|---|
| Builtin signature | `typedef int (*miga_builtin_fn_t)(miga_frame_t *frame, strlist_t *args);` |
| Category | `miga_builtin_category_t`: `MIGA_BUILTIN_CATEGORY_SPECIAL`, `..._REGULAR` |
| Register / replace | `exec_register_builtin[_cstr](executor, name, fn, category)` |
| Remove | `exec_unregister_builtin[_cstr]` |
| Query | `exec_has_builtin`, `exec_get_builtin`, `exec_get_builtin_category` |
| Start with no defaults | `exec_set_flag_nobuiltins(executor, true)` |
| Resolve a name like `command -v` | `exec_resolve_command` |
| Running input | `exec_execute_stream`, `exec_execute_command_string`, and for a REPL `exec_execute_command_string_partial` with `exec_get_rendered_ps1/ps2` |
| What a builtin can do | `include/miga/frame.h`: variables, positional parameters, options, functions, traps, aliases, `frame_expand_string`, `frame_execute_string[_as_eval]`, `frame_set_error_printf`, `frame_set_pending_control_flow` |
| Option parsing | `include/miga/getopt.h` |
| One include | `include/libmigash.h` already includes the `miga/` headers |

The executor already runs every builtin through `builtin_run()`, which flushes
its standard output and reports a write error, so host builtins get that for
free.

## Gaps

1. **Defaults overwrite overrides registered before launch.**
   `exec_setup_core()` calls `builtins_init_default()` after the host has had
   its chance to register, and that replaces entries with the same name. A
   host `echo` registered before `exec_setup_noninteractive()` is silently
   replaced by the migash `echo`; a new name such as `hello` survives.
   (Checked with a small host program linked against `libmigash.so`.)
2. **Special builtins can be replaced.** `exec_register_builtin()` and
   `exec_unregister_builtin()` accept any name, so a host can replace `exit`
   or remove `trap` today. Decision 1 makes that an error.
3. **No per-builtin user data.** A binding layer (a Guile, Lua or Python
   host) registers many builtins through one C trampoline and needs a context
   pointer per builtin, plus a way to free it.
4. **No access to the original implementation.** An override that wants to
   add behaviour and then run the migash builtin (`cd` that also notifies the
   host) cannot reach it once it has been replaced.
5. **The redirection-aware streams are not public API.** `builtin_stdin/
   stdout/stderr(frame)` are declared in `src/builtin_store.h`. On POSIX they
   are just `stdin/stdout/stderr`, but in the ISO C build redirections are done
   by swapping `FILE *`s, and a host builtin that writes to `stdout` misses
   them.
6. **No way to disable a builtin** so that the name falls through to a
   function or a `PATH` search, distinct from "never registered".
7. **No provider names, listing or metadata** (for decision 3, and for a
   host's `help`).
8. **No versioning.** Nothing lets a host built against one libmigash detect
   an incompatible one.
9. **No way to gather output by function call.** Commands write to the
   process's descriptors 1 and 2; a host gets the exit status from
   `exec_execute_command_string()` but must arrange redirections itself to see
   the output (decision 6).

## Proposed API

Additions to the existing public headers; existing functions stay.

### `type_pub.h`: types

```c
/* Bumped when the builtin ABI changes incompatibly. */
#define MIGA_BUILTIN_API_VERSION 1

/* A builtin with a context pointer. ARGS[0] is the name it was invoked by;
 * all words are fully expanded. Returns the exit status (0..255). */
typedef int (*miga_builtin_ex_fn_t)(miga_frame_t *frame, strlist_t *args, void *user_data);

/* Called when the definition is replaced, removed, or the executor is
 * destroyed (not in forked children, which _exit). */
typedef void (*miga_builtin_free_fn_t)(void *user_data);

typedef enum miga_builtin_flags_t
{
    MIGA_BUILTIN_FLAG_NONE    = 0,
    MIGA_BUILTIN_FLAG_REPLACE = 1 << 0, /* replacing an existing regular builtin is intended */
} miga_builtin_flags_t;

/* A host builtin. Host builtins are regular builtins (decision 1). */
typedef struct miga_builtin_def_t
{
    size_t struct_size;            /* sizeof(miga_builtin_def_t): lets the struct grow */
    const char *name;
    miga_builtin_ex_fn_t fn;
    void *user_data;
    miga_builtin_free_fn_t free_user_data; /* may be NULL */
    const char *provider;          /* shown by type, e.g. "myapp"; NULL: the
                                      executor's provider name (see below) */
    const char *synopsis;          /* optional, e.g. "hello [-n] [name]" */
    unsigned flags;                /* miga_builtin_flags_t */
} miga_builtin_def_t;

typedef enum miga_builtin_status_t
{
    MIGA_BUILTIN_OK = 0,
    MIGA_BUILTIN_INVALID_NAME,    /* empty, contains '/', '=', blanks or quoting characters */
    MIGA_BUILTIN_RESERVED_WORD,   /* "if", "{", ...: could never be invoked */
    MIGA_BUILTIN_SPECIAL,         /* a POSIX special builtin: cannot be overridden,
                                     disabled or removed */
    MIGA_BUILTIN_EXISTS,          /* the name is taken and REPLACE was not given */
    MIGA_BUILTIN_NOT_FOUND,       /* restore/remove of a name that is not a builtin */
    MIGA_BUILTIN_BAD_DEFINITION,  /* NULL fn, unknown struct_size, ... */
    MIGA_BUILTIN_NO_MEMORY
} miga_builtin_status_t;

typedef enum miga_builtin_origin_t
{
    MIGA_BUILTIN_ORIGIN_MIGASH,   /* a migash builtin, not overridden */
    MIGA_BUILTIN_ORIGIN_HOST,     /* defined by the host (new or an override) */
} miga_builtin_origin_t;

typedef void (*miga_builtin_iter_fn_t)(const char *name, miga_builtin_category_t category,
                                       miga_builtin_origin_t origin, const char *provider,
                                       const char *synopsis, void *context);
```

### `exec.h`: library, version and provider name

```c
/* Global setup and teardown for an embedding program (the arena today). */
MIGA_API void exec_library_init(void);
MIGA_API void exec_library_shutdown(void);

/* The builtin ABI version the library was built with; a host compares it
 * with MIGA_BUILTIN_API_VERSION before registering anything. */
MIGA_API int exec_builtin_api_version(void);

/* The name type reports for host builtins whose definition has no provider
 * ("hello is a shell builtin (myapp)"). Unset: no provider is shown. */
MIGA_API bool exec_set_builtin_provider_cstr(miga_exec_t *executor, const char *provider);
MIGA_API const char *exec_get_builtin_provider_cstr(const miga_exec_t *executor);
```

The provider name is separate from `exec_set_shell_name_cstr()` (which sets
`$0` and the prefix of diagnostics), because a host may want diagnostics to
say `myapp:` while builtins from a plug-in library say `(myplugin)`.

### `exec.h`: defining, disabling and restoring builtins

```c
MIGA_API miga_builtin_status_t exec_define_builtin(miga_exec_t *executor,
                                                   const miga_builtin_def_t *def);

/* A table of definitions; stops at the first failure and reports its index. */
MIGA_API miga_builtin_status_t exec_define_builtins(miga_exec_t *executor,
                                                    const miga_builtin_def_t *defs, size_t count,
                                                    size_t *failed_index);

/* Make the regular builtin NAME not a builtin: lookups go on to functions and
 * the PATH search. Works for migash builtins before launch too (setup will
 * not reinstate it). MIGA_BUILTIN_SPECIAL for a special builtin. */
MIGA_API miga_builtin_status_t exec_disable_builtin(miga_exec_t *executor, const char *name);

/* Undo a definition or a disable: NAME is the migash builtin again, if there
 * is one, or not a builtin. */
MIGA_API miga_builtin_status_t exec_restore_builtin(miga_exec_t *executor, const char *name);
```

The existing functions keep working, with decision 1 applied:

- `exec_register_builtin()` becomes a thin wrapper that defines a builtin with
  no user data and `MIGA_BUILTIN_FLAG_REPLACE`. It returns false for a
  special builtin's name, and for `MIGA_BUILTIN_CATEGORY_SPECIAL` (host
  builtins are regular).
- `exec_unregister_builtin()` returns false for a special builtin.

### `exec.h`: reaching the migash implementations

The migash builtins become a constant table compiled into the library,
available at any time, independent of what the host registered:

```c
/* The migash implementation of NAME, whether or not it is currently
 * registered; NULL if migash has no builtin by that name. */
MIGA_API miga_builtin_fn_t exec_get_default_builtin(const char *name,
                                                    miga_builtin_category_t *category_out);

/* Run the migash implementation of ARGS[0] in FRAME: for an override that
 * adds behaviour around the original. Returns 127 if there is none. */
MIGA_API int exec_call_default_builtin(miga_frame_t *frame, strlist_t *args);

/* In name order, enabled builtins only. */
MIGA_API void exec_for_each_builtin(const miga_exec_t *executor, miga_builtin_iter_fn_t fn,
                                    void *context);
```

### `frame.h`: streams

Promote the existing accessors, unchanged in behaviour:

```c
MIGA_API FILE *frame_stdin(miga_frame_t *frame);
MIGA_API FILE *frame_stdout(miga_frame_t *frame);
MIGA_API FILE *frame_stderr(miga_frame_t *frame);
```

`builtin_stdin/stdout/stderr()` become wrappers of these.

### `exec.h`: input and output by function call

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

/* The REPL form: one line, as exec_execute_command_string_partial(); a line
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

## How it fits together

### Two layers with tombstones

The builtin store holds, per name, one of:

- a **host definition** (function, user data, free callback, provider,
  synopsis);
- a **disabled marker**;
- nothing, in which case the **migash table** answers.

Lookup: host definition, else (unless disabled) the migash table, else not a
builtin. Setup no longer copies the migash builtins into the store, so the
order of registration and setup stops mattering (gap 1). `nobuiltins` becomes
"the migash table does not answer, except for the special builtins", since a
shell without `exit`, `set` or `trap` is not a POSIX shell.

Every operation that would change a special builtin checks the migash table
first and fails with `MIGA_BUILTIN_SPECIAL`.

The dispatcher calls a host definition as `fn(frame, args, user_data)` and a
migash builtin as `fn(frame, args)`, both through `builtin_run()`.

### `type` and `command -V`

| What NAME is | Output |
|---|---|
| a migash builtin | `cd is a shell builtin` (unchanged) |
| a host builtin with a provider | `hello is a shell builtin (myapp)` |
| a host builtin, no provider anywhere | `hello is a shell builtin` |
| a disabled builtin | whatever the name resolves to next (function, file, not found) |

`command -v NAME` prints just `NAME` for any builtin, as now.

### Lifecycle for a host

```c
#include <libmigash.h>

exec_library_init();
if (exec_builtin_api_version() != MIGA_BUILTIN_API_VERSION)
    die("libmigash builtin ABI mismatch");

miga_exec_t *ex = exec_create();
exec_set_shell_name_cstr(ex, "myapp");
exec_set_builtin_provider_cstr(ex, "myapp");

static const miga_builtin_def_t defs[] = {
    {.struct_size = sizeof(miga_builtin_def_t), .name = "hello", .fn = hello_fn,
     .user_data = &app, .synopsis = "hello [name]"},
    {.struct_size = sizeof(miga_builtin_def_t), .name = "cd", .fn = app_cd_fn,
     .user_data = &app, .flags = MIGA_BUILTIN_FLAG_REPLACE},
};
size_t bad;
if (exec_define_builtins(ex, defs, 2, &bad) != MIGA_BUILTIN_OK)
    die("bad builtin definition %zu", bad);
exec_disable_builtin(ex, "ulimit");      /* regular: allowed */
/* exec_disable_builtin(ex, "exec") would return MIGA_BUILTIN_SPECIAL */

exec_setup_noninteractive(ex);           /* or exec_setup_interactive() */

/* extension language: send a script, get its output and status back */
exec_capture_t r;
exec_execute_command_string_captured(ex, script_text, NULL, EXEC_CAPTURE_BOTH, &r);
app_show(string_cstr(r.out), string_cstr(r.err), r.exit_status);
exec_capture_clear(&r);

/* or a REPL: in the host's loop, one line at a time */
while (app_read_line(&line, prompt_for(ex)))
    if (exec_execute_line_captured(ex, line, EXEC_CAPTURE_BOTH, &r) != MIGA_EXEC_STATUS_INCOMPLETE)
    {
        app_show(string_cstr(r.out), string_cstr(r.err), r.exit_status);
        exec_capture_clear(&r);
    }

exec_destroy(&ex);                       /* calls the free callbacks */
exec_library_shutdown();
```

with an override that wraps the original:

```c
static int app_cd_fn(miga_frame_t *frame, strlist_t *args, void *user_data)
{
    int status = exec_call_default_builtin(frame, args);
    if (status == 0)
        app_notify_cwd_changed(user_data);
    return status;
}
```

## Contract for builtin implementations

- `args` holds the expanded words; `args[0]` is the name used to invoke it.
  The list belongs to the shell.
- Write output to `frame_stdout(frame)` and diagnostics to
  `frame_stderr(frame)`. The executor flushes standard output afterwards and
  turns a write error into status 1 with a diagnostic.
- Return the exit status: 0 for success, 1 for failure, 2 for a usage error
  (`EXEC_EXIT_*` in `type_pub.h`). Host builtins are regular builtins, so an
  error never ends the shell by itself, prefix assignments do not persist
  after them, and a shell function of the same name is found first
  (XCU 2.9.1.1).
- Use `exec_request_exit()` to end the shell. Never call `exit()` or
  `longjmp` out of a builtin.
- A builtin may run shell code with `frame_execute_string()`; the interpreter
  is re-entrant in that sense.
- In a pipeline, a subshell or a background job the builtin runs in a forked
  child: changes to the host's own memory are not seen by the parent, and the
  free callback is not called there.
- Single-threaded, one interpreter per process: call into the interpreter
  only from the thread that runs it.

## Name rules

- A name that is a reserved word, or contains `/`, `=`, blanks or quoting
  characters, is rejected: it could never be invoked as a builtin.
- A POSIX special builtin's name is rejected for every change.
- Replacing an existing regular builtin needs `MIGA_BUILTIN_FLAG_REPLACE`,
  so an accidental clash is reported instead of silently changing `cd`.

## Implementation plan

Each step is a separate, testable change.

1. **Defaults no longer overwrite host builtins; special builtins are
   protected.** Introduce the migash table and the two-layer lookup with
   tombstones; setup stops copying defaults; `exec_register_builtin()` and
   `exec_unregister_builtin()` refuse special builtins. Add a ctest that links
   a small host against the library, overrides `echo` before setup, checks
   that the override runs, and checks that replacing `exit` fails.
2. **Public streams:** `frame_stdin/stdout/stderr`.
3. **Extended definitions:** `miga_builtin_def_t`, `exec_define_builtin[s]`,
   status codes, name validation, user data and free callbacks (called on
   replace, remove and `exec_destroy`).
4. **Disable / restore**, and `nobuiltins` in terms of the migash table
   (keeping the special builtins).
5. **Provider names in `type` and `command -V`.**
6. **Wrappers and listing:** `exec_get_default_builtin`,
   `exec_call_default_builtin`, `exec_for_each_builtin`.
7. **Library and version:** `exec_library_init/shutdown`,
   `exec_builtin_api_version`.
8. **Input and output by function call:**
   `exec_execute_command_string_captured`, `exec_execute_line_captured`,
   `exec_set_standard_fds`.
9. **An example host** under `examples/embed/` (an extension-language use
   and a minimal REPL), built and run by ctest, and this document turned into
   reference documentation.

## Open questions

1. Is capture to temporary files acceptable, or should output also be
   delivered incrementally (a callback receiving data as it is written)? That
   needs pipes read while commands run, which the executor's waits would have
   to service; `exec_set_standard_fds()` covers a host that wants to read as
   output arrives.
2. Should standard input default to an empty input (as proposed) or to the
   process's standard input when INPUT is NULL?
