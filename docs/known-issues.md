# Known issues

Status at release 0.0.1 (2026-12-01). This list began as a 43-item pre-alpha
review in November 2026; what has been fixed since is no longer listed (the
history is in git). Everything below was checked against the 0.0.1 sources.

## Conformance

- **Contract checks on user input.** Some `Expects_*` contract macros can
  still be reached from script input, which aborts the shell where a
  diagnosed error is wanted. No current reproduction is known; anything found
  is a bug.

## Configurations

- **UCRT and ISO C** are less tested than POSIX. Every configuration runs the
  unit tests and a smoke test of the shell language (`test/portable/`), but
  the conformance scripts (`test/sh/`, which need command substitution and
  pipelines) and the interactive tests run only in the POSIX configuration.
- **ISO C limits, by design:** no pipelines, no `cd`, no captured command
  substitution; external commands run through `system()`, so they never see
  shell redirections, functions or exported variables, and `<&-` cannot
  close a descriptor.

## Library and API

- **A C API for input and output** (sending commands and collecting their
  output by function call) is not designed yet; see the TODO section of
  [embedding-builtins.md](embedding-builtins.md).
- **One interpreter per process:** the memory arena and signal handling are
  global.

## Code health
