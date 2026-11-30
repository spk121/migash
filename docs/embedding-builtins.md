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
- a **customised shell**: the host overrides some migash builtins (a `cd` that
  also updates the host's state, an `echo` with extra behaviour), wraps them,
  or removes them (a sandbox without `exec` or `ulimit`).

All builtins are registered **before the interpreter is launched**: between
`exec_create()` and the first execution. Changes after that are allowed and
take effect from the next command lookup, but registration before launch is
the supported, documented path.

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
   Registering after setup works, but that contradicts the intended order.
2. **No per-builtin user data.** A binding layer (a Guile, Lua or Python
   host) registers many builtins through one C trampoline and needs a context
   pointer per builtin, plus a way to free it.
3. **No access to the original implementation.** An override that wants to
   add behaviour and then run the migash builtin (`cd` that also notifies the
   host) cannot reach it once it has been replaced.
4. **The redirection-aware streams are private.** `builtin_stdin/stdout/
   stderr(frame)` live in `src/builtin_store.h`. On POSIX they are just
   `stdin/stdout/stderr`, but in the ISO C build redirections are done by
   swapping `FILE *`s, and a host builtin that writes to `stdout` misses them.
5. **No way to disable a builtin** so that the name falls through to a
   function or a `PATH` search, distinct from "never registered".
6. **No listing or metadata** (for a host's `help`, or for `type` to say
   where a builtin came from).
7. **No versioning.** Nothing lets a host built against one libmigash detect
   an incompatible one.
8. **Process-wide state.** The global arena (`miga_arena_init()`), the signal
   handlers and pending-signal flags in `trap_store.c`, and a few statics
   (`g_wait_signal`) mean one interpreter per process. That is acceptable for
   the stated goals but must be documented.

## Proposed API

A new public header, `include/miga/builtin.h`, included by `libmigash.h`.
Existing functions stay; the new ones are additions.

### Version

```c
/* Bumped when the builtin ABI changes incompatibly. */
#define MIGA_BUILTIN_API_VERSION 1

/* The version the library was built with; a host compares it with the
 * macro it was compiled against before registering anything. */
MIGA_API int miga_builtin_api_version(void);
```

### Definitions

```c
/* A builtin with a context pointer. ARGS[0] is the name it was invoked by;
 * all words are fully expanded. Returns the exit status (0..255). */
typedef int (*miga_builtin_ex_fn_t)(miga_frame_t *frame, strlist_t *args, void *user_data);

/* Called when the definition is replaced, removed, or the executor is
 * destroyed (not in forked children, which _exit). */
typedef void (*miga_builtin_free_fn_t)(void *user_data);

typedef enum miga_builtin_flags_t
{
    MIGA_BUILTIN_FLAG_NONE    = 0,
    MIGA_BUILTIN_FLAG_REPLACE = 1 << 0, /* replacing an existing builtin is intended */
} miga_builtin_flags_t;

typedef struct miga_builtin_def_t
{
    size_t struct_size;               /* sizeof(miga_builtin_def_t): lets the struct grow */
    const char *name;
    miga_builtin_category_t category; /* MIGA_BUILTIN_CATEGORY_NONE: keep the category of
                                         the builtin being replaced (REGULAR if new) */
    miga_builtin_ex_fn_t fn;
    void *user_data;
    miga_builtin_free_fn_t free_user_data; /* may be NULL */
    const char *synopsis;             /* optional, e.g. "hello [-n] [name]" */
    unsigned flags;                   /* miga_builtin_flags_t */
} miga_builtin_def_t;

typedef enum miga_builtin_status_t
{
    MIGA_BUILTIN_OK = 0,
    MIGA_BUILTIN_INVALID_NAME,    /* empty, contains '/', '=', blanks or quoting characters */
    MIGA_BUILTIN_RESERVED_WORD,   /* "if", "{", ...: could never be invoked */
    MIGA_BUILTIN_EXISTS,          /* the name is taken and REPLACE was not given */
    MIGA_BUILTIN_BAD_DEFINITION,  /* NULL fn, unknown struct_size, ... */
    MIGA_BUILTIN_NO_MEMORY
} miga_builtin_status_t;
```

### Registration

```c
MIGA_API miga_builtin_status_t exec_define_builtin(miga_exec_t *executor,
                                                   const miga_builtin_def_t *def);

/* A table of definitions; stops at the first failure and reports its index. */
MIGA_API miga_builtin_status_t exec_define_builtins(miga_exec_t *executor,
                                                    const miga_builtin_def_t *defs, size_t count,
                                                    size_t *failed_index);

/* Make NAME not a builtin: lookups go on to functions and the PATH search.
 * Works for migash builtins before launch too (setup will not reinstate it). */
MIGA_API bool exec_disable_builtin(miga_exec_t *executor, const char *name);

/* Undo a definition or a disable: NAME is the migash builtin again, if there
 * is one, or not a builtin. */
MIGA_API bool exec_restore_builtin(miga_exec_t *executor, const char *name);
```

`exec_register_builtin()` remains, as a thin wrapper that defines a builtin
with no user data and `MIGA_BUILTIN_FLAG_REPLACE`.

### Reaching the migash implementations

The defaults become a constant table compiled into the library, available
at any time, independent of what the host registered:

```c
/* The migash implementation of NAME, whether or not it is currently
 * registered; NULL if migash has no builtin by that name. */
MIGA_API miga_builtin_fn_t exec_get_default_builtin(const char *name,
                                                    miga_builtin_category_t *category_out);

/* Run the migash implementation of ARGS[0] in FRAME: for an override that
 * adds behaviour around the original. Returns 127 if there is none. */
MIGA_API int exec_call_default_builtin(miga_frame_t *frame, strlist_t *args);
```

### Streams

Promote the existing accessors to the public frame API, unchanged in
behaviour:

```c
MIGA_API FILE *frame_stdin(miga_frame_t *frame);
MIGA_API FILE *frame_stdout(miga_frame_t *frame);
MIGA_API FILE *frame_stderr(miga_frame_t *frame);
```

### Listing

```c
typedef enum miga_builtin_origin_t
{
    MIGA_BUILTIN_ORIGIN_MIGASH,   /* a default, not overridden */
    MIGA_BUILTIN_ORIGIN_HOST,     /* defined by the host (new or an override) */
} miga_builtin_origin_t;

typedef void (*miga_builtin_iter_fn_t)(const char *name, miga_builtin_category_t category,
                                       miga_builtin_origin_t origin, const char *synopsis,
                                       void *context);

/* In name order, enabled builtins only. */
MIGA_API void exec_for_each_builtin(const miga_exec_t *executor, miga_builtin_iter_fn_t fn,
                                    void *context);
```

### Library lifetime

A convenience pair for hosts, so they need not know about the arena:

```c
MIGA_API void miga_library_init(void);     /* miga_arena_init() and any later global setup */
MIGA_API void miga_library_shutdown(void); /* miga_arena_end() */
```

## How it fits together

### Two layers with tombstones

The builtin store holds, per name, one of:

- a **host definition** (function, user data, free callback, category,
  synopsis);
- a **disabled marker**;
- nothing, in which case the **default table** answers.

Lookup: host definition, else (unless disabled) the default table, else not a
builtin. Setup no longer copies the defaults into the store at all, so the
order of registration and setup stops mattering, which fixes gap 1.
`nobuiltins` becomes "the default table does not answer".

The dispatcher calls a host definition as `fn(frame, args, user_data)` and a
default as `fn(frame, args)`, both through `builtin_run()`.

### Lifecycle for a host

```c
miga_library_init();
if (miga_builtin_api_version() != MIGA_BUILTIN_API_VERSION)
    die("libmigash builtin ABI mismatch");

miga_exec_t *ex = exec_create();
exec_set_shell_name_cstr(ex, "myapp");

static const miga_builtin_def_t defs[] = {
    {sizeof(miga_builtin_def_t), "hello", MIGA_BUILTIN_CATEGORY_REGULAR, hello_fn, &app, NULL,
     "hello [name]", 0},
    {sizeof(miga_builtin_def_t), "cd", MIGA_BUILTIN_CATEGORY_NONE, app_cd_fn, &app, NULL,
     NULL, MIGA_BUILTIN_FLAG_REPLACE},
};
size_t bad;
if (exec_define_builtins(ex, defs, 2, &bad) != MIGA_BUILTIN_OK)
    die("bad builtin definition %zu", bad);
exec_disable_builtin(ex, "exec");
exec_disable_builtin(ex, "ulimit");

exec_setup_noninteractive(ex);   /* or exec_setup_interactive() */

/* extension language: */
exec_execute_command_string(ex, script_text);
/* or a REPL: exec_execute_command_string_partial(ex, line, ...) in the host's loop */

exec_destroy(&ex);               /* calls the free callbacks */
miga_library_shutdown();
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
  (`EXEC_EXIT_*` in `type_pub.h`).
- For a **special** builtin, a usage error reported with
  `frame_set_error_printf()` is a shell error: a non-interactive shell exits
  (XCU 2.8.1), as for the POSIX special builtins. Prefix assignments to a
  special builtin persist after it. A special builtin is found before shell
  functions; a regular one after them (XCU 2.9.1.1).
- Use `frame_set_pending_control_flow()` for `return`, `break`-like effects
  and `exec_request_exit()` to end the shell. Never call `exit()` or `longjmp`
  out of a builtin.
- A builtin may run shell code with `frame_execute_string()`; the interpreter
  is re-entrant in that sense.
- In a pipeline, a subshell or a background job the builtin runs in a forked
  child: changes to the host's own memory are not seen by the parent, and the
  free callback is not called there.
- Single-threaded: call into the interpreter only from the thread that runs
  it.

## Rules and open questions

Decided in this sketch (open to change):

- A name that is a reserved word, or contains `/`, `=`, blanks or quoting
  characters, is rejected: it could never be invoked as a builtin.
- Replacing an existing builtin needs `MIGA_BUILTIN_FLAG_REPLACE`, so an
  accidental clash is reported instead of silently changing `cd`.
- `MIGA_BUILTIN_CATEGORY_NONE` in an override keeps the category of the
  builtin it replaces.

Open questions:

1. May a host **recategorize** a POSIX special builtin as regular (or the
   reverse)? It changes POSIX semantics (error handling, assignment
   persistence, lookup order). Options: forbid; allow with an explicit flag;
   allow silently.
2. Should the migash extension builtins (`miga_cat`, `miga_printfvar`,
   `miga_dirnamevar`, `ls`) be **left out by default** when embedding, and
   opted into?
3. Should `type` and `command -V` say where a builtin came from
   (`hello is a shell builtin (myapp)`)? POSIX leaves the wording open.
4. Is **one interpreter per process** acceptable, or should the arena and
   signal state move into the executor so that several can coexist (a much
   larger change)?
5. Naming: keep the `exec_` prefix for consistency with `exec.h`, or start a
   `miga_` prefix for the new embedding surface?

## Implementation plan

Each step is a separate, testable change.

1. **Defaults no longer overwrite host builtins.** Introduce the default
   table and the two-layer lookup with tombstones; setup stops copying
   defaults. Add a ctest that links a small host against the library, overrides
   `echo` before setup and checks that the override runs.
2. **Public streams:** `frame_stdin/stdout/stderr`.
3. **Extended definitions:** `miga_builtin_def_t`, `exec_define_builtin[s]`,
   status codes, name validation, user data and free callbacks (called on
   replace, remove and `exec_destroy`).
4. **Disable / restore** and `nobuiltins` in terms of the default table.
5. **Defaults for wrappers:** `exec_get_default_builtin`,
   `exec_call_default_builtin`.
6. **Listing and versioning:** `exec_for_each_builtin`,
   `miga_builtin_api_version`, `miga_library_init/shutdown`.
7. **An example host** under `examples/embed/` (an extension-language use
   and a minimal REPL), built and run by ctest, and this document turned into
   reference documentation.
