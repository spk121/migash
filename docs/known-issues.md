# Known issues

Status at release 0.0.1 (2026-12-01). This list began as a 43-item pre-alpha
review in November 2026; what has been fixed since is no longer listed (the
history is in git). Everything below was checked against the 0.0.1 sources.

## Conformance

- **Traps in pipeline children.** A command of a pipeline runs in a subshell,
  where traps other than ignored ones must be reset (XCU 2.11); migash keeps
  the parent's action there. In
  `trap 'echo caught' USR1; { sh -c 'kill -USR1 $PPID'; echo x; } | cat` the
  pipeline element prints `caught` and goes on, where dash and bash end it.
  Command substitutions and `( )` subshells reset their traps correctly.
- **`kill -l` order.** The list is printed in the order of the signal table,
  not by number (`6) ABRT  8) FPE  9) KILL  7) BUS`, and `31) SYS` before
  `13) PIPE`).
- **`case` fall-through.** `;&`, added by POSIX.1-2024, is a syntax error (as
  in dash).
- **`--help`.** `migash --help` is an unrecognized option; `--version` works.
- **Contract checks on user input.** Some `Expects_*` contract macros can
  still be reached from script input, which aborts the shell where a
  diagnosed error is wanted. No current reproduction is known; anything found
  is a bug.

## Configurations

- **UCRT and ISO C** are much less tested than POSIX: the shell conformance
  scripts and the interactive tests run only in the POSIX configuration.
- **ISO C limits, by design:** no pipelines, no `cd`, no captured command
  substitution; external commands run through `system()`, so they never see
  shell redirections or functions, and `<&-` cannot close a descriptor.

## Library and API

- **Unimplemented declarations.** 34 functions declared in `exec.h` and
  `frame.h` have no implementation and are hidden behind `#if 0`; they should
  be implemented or removed.
- **A C API for input and output** (sending commands and collecting their
  output by function call) is not designed yet; see the TODO section of
  [embedding-builtins.md](embedding-builtins.md).
- **Public surface.** `libmigash.h` also exports the allocator (`xalloc.h`)
  and mutex (`mutex.h`) headers. Decide what of them is meant to be public.
- **One interpreter per process:** the memory arena and signal handling are
  global.

## Code health

- **Dead code.** `shell_feed_line()` and `shell_run_script()` in `src/shell.c`
  are `TODO` stubs that return success without doing anything; nothing calls
  them.
- **Naming.** The GNUmakefile's coverage title and help text say `mgsh`, and
  the unit tests live in `test/mgsh/`.
- **Repository hygiene.** `.vscode/`, `.dir-locals.el` and the one-off
  `tools/add_config_h.py` are committed.
- **Flaky interactive test.** `interactive_prompts` (the end-of-file check
  under a `PS2` prompt) occasionally misses its 3-second waits, more often in
  the slower sanitizer build.
