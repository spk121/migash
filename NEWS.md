# News

## 0.0.1 — 2026-12-01

The first release of the Miga Shell. It is **pre-alpha**: the API is not
settled, and the implementation is incomplete and certainly has defects.

### The shell

- `migash`, a shell aiming at the POSIX shell command language, buildable in
  three configurations: **POSIX** (largely complete), **UCRT** (Windows, with
  limited redirection and no job control) and **ISO C** (a subset portable to
  any platform with an ISO C compiler).
- Behaviour checked against dash and bash across quoting, expansions, field
  splitting, here-documents, redirections, compound commands, functions,
  `set -e`, traps and signals (including in subshells), `wait` and `$!`, and
  the required and common optional builtins; conformance scripts live in
  `test/sh/` and run in the test suite.

### The library

- `libmigash`, the interpreter as a shared library, with a C API for
  **builtins written in C**: a program can add regular builtins (with their
  own state), override, wrap or disable the regular migash builtins, and run
  as a customised migash through `exec_shell_main()`. POSIX special builtins
  cannot be replaced. See `docs/embedding-builtins.md` and
  `examples/embed/myshell.c`.
- Installs headers under `include/migash/` and a `migash.pc` for pkg-config;
  the library is `libmigash.so.0`, and `MIGA_VERSION` in `miga/migaconf.h`
  gives its version (`migash --version` prints it too).

### Known limitations

The full list is in `docs/known-issues.md`.

- A C API for supplying input and gathering output by function call (for a
  host-owned REPL or an extension language) is not designed yet.
- Functions declared in `exec.h` and `frame.h` without an implementation are
  hidden behind `#if 0` and are not part of this release.
- One interpreter per process.
- The UCRT and ISO C configurations are much less tested than POSIX.
