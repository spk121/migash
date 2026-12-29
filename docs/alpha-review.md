# Pre-alpha review: issue list

## Status (2026-11-13)

Work on this list is on branch `claude/funny-albattani-7jvldd`. Items are
marked **fixed** below where the branch addresses them; everything else is
still open.

- Build and tests (A): 1-6 **fixed**. All three build systems build; the 27
  unit tests pass under CMake, autotools (`make check`) and the GNUmakefile;
  the shell conformance scripts really run their assertions now.
- Core execution (B): 7-13 **fixed**; 14 **fixed** (exit status, silent
  errors, builtin diagnostics, leftover tokens); 15 **fixed**; 16 **fixed**;
  17 **fixed** (`test`/`[` implemented, `cd`/`pwd` registered, `read`,
  `command`, `type` and `hash` implemented in every configuration,
  `umask` and `ulimit` for POSIX);
  18 **fixed**; 19 **fixed**; 20 **fixed** (traps run); 21 **fixed**
  (non-interactive: trapped SIGINT runs the action, untrapped kills the
  shell with 130; interactive: Ctrl-C returns to the prompt with `$?` 130,
  see `test/interactive/sigint_pty.py`); 22 **fixed** (banner
  interactive-only; PS1/PS2 parameter expansion, `# ` for root, ENV,
  interactive shells survive shell errors, see
  `test/interactive/prompt_pty.py`).
- Crashes (C): 23-25 **fixed**; 26 open (contract aborts on user input).
- Conformance (D): 27 **fixed**; 28-36 open.
- Code health (E): 37 partly (all three build systems work and agree on
  file lists and macros; still three of them); 38 **fixed** (one owner for
  the option flags, see `src/executor.md`); 39-43 open.

The shell conformance suite (`test/sh`) passes completely as of
2026-11-14: 527 assertions, 0 failures, under all three build systems
(`ctest`, `make check`, the GNUmakefile). The last round was checked
against dash and bash first: of the 14 assertions that still failed, 7
were wrong expectations in the tests (also failing under dash and bash)
and were corrected; the rest were real bugs, now fixed:

- `#` inside a word aborted the lexer (contract violation);
- `${var:-word}` and friends treated an empty variable as set because
  `part_clone()` dropped the `has_colon` flag;
- backslash-escaped characters were field-split and globbed (`echo \*`);
- tilde expansion was never performed (the lexer never produced the
  tilde part); it is now done in the expander per XCU 2.6.1, including
  `~user`, assignment values (`PATH=~/bin:~/x`) and `$HOME` lookup;
- aliases never expanded in scripts: the parse session's tokenizer kept
  a pointer to an alias store that `exec_setup_core()` had already handed
  over to the top-level frame; reserved words at command position are now
  also exempt from alias substitution, as in dash and bash;
- quoted pattern characters in `case` patterns matched as wildcards;
- `&&`/`||` with a compound command on either side ran nothing at all
  (and reported nothing);
- redirections after a compound command were dropped by the lowering;
- redirections around a compound command were undone by the first
  simple command inside it, because restore undid every saved descriptor
  in the shared fd table rather than the ones that apply had saved
  (`exec_redirect.c` now keeps a stack of save sets);
- `! { ... }` and `! if ...` did not parse (the word after `!` was not at
  command position), and `!` was applied in every pipeline child as well
  as by the parent.

Known gaps noticed at the time, all addressed since: `${x:-~}` did not
tilde-expand the word (fixed 2026-11-17: the modifier word now goes
through the same path as any unquoted word, tilde expansion included,
with 15 assertions added to `13_edge_cases.sh`; inside double quotes the
word stays literal, as in dash and bash); the `read` builtin was missing
(item 17); `wait` with no operands returned at once (fixed with the shell
options).

Traps (2026-11-14): implemented; `test/sh/18_traps_signals.sh` (33
assertions checked against dash and bash) passes completely and is no
longer in `expected_failures.txt`. The signal handler only sets a pending
flag; the executor runs the action after the current simple command
(XCU 2.11) in a TRAP frame, preserving `$?`; `exit` inside an action
unwinds with the action's status. The EXIT trap runs once, at the end of
the input, on `exit`, and when a subshell or background job ends, with
`$?` set to the exit status and `exit` inside it replacing that status.
Subshells reset non-ignored traps (EXIT included); signals ignored on
entry cannot be trapped; `trap - EXIT` no longer aborts. Along the way:
an assignment-only command (`st=$?`) reset `$?` before expanding its
value, so `$?` read 0. Open: traps other than INT/QUIT/TERM are not
reset in command-substitution or pipeline children (they fork without a
frame).

Interactive SIGINT (2026-11-14): an interactive POSIX shell installs a
SIGINT handler (no `SA_RESTART`) that only sets `sigint_received`, and
ignores SIGQUIT and SIGTERM. A foreground wait that returns `EINTR` is
retried; after the interrupted simple command the frame stack unwinds to
the REPL, which discards the partial line, resets the parser, prints a
newline and prompts again with `$?` 130. Every forked child restores the
default dispositions (background jobs ignore INT and QUIT, as POSIX
requires when job control is off), so Ctrl-C ends `sleep` but not
`sleep 30 &`. The first `trap` on a signal remembers the disposition the
shell had, and `trap - SIG` restores it, so an interactive shell goes
back to its handler rather than to `SIG_DFL` (that was the bug that
killed the shell after `trap - INT`). `test/interactive/sigint_pty.py`
drives the shell on a pty with 9 checks; dash and bash pass the same
script. Item 21 is fixed.

Command substitution lexing (2026-11-15): `$( ... )` is now lexed
recursively. The `$(` handler in `src/lexer_cmd_subst.c` saves the
enclosing word, pushes a here-document context and runs the normal-mode
lexer on the substitution's text; quotes, comments, parameter and
arithmetic expansions, backticks, here-documents and nested `$(` are
handled by the modules that own them, and the handler only counts the
parentheses the normal lexer hands it (a `)` that ends a `case` pattern
is recognised from the token stream: `case` and `esac` at a command
position). At the closing `)` the nested tokens are discarded and the
word keeps the source text, as before, so the expander and the child
shell are unchanged. The raw scanner with its own quote, comment,
`case` and here-document rules is gone. `test_lexer_cmd_subst_ctest`
grew six cases for the constructs that hide a parenthesis; the output
of a 13-probe set matches dash exactly, including `$(echo case)`, which
the old scanner mis-read as the start of a `case`.

UCRT command substitution (2026-12-29): `$( )` ran the substitution's
source text through `_popen()`, that is through cmd.exe: not an
injection of expanded data (nothing was expanded first) but the wrong
interpreter, where `$x`, functions, builtins and the shell's syntax
meant nothing. Without `fork()`, the text now runs in this process in a
subshell frame, which has its own copies of the variables, functions,
aliases and traps, with descriptor 1 sent to a temporary file
(`_O_TEMPORARY`) that is read back; `exit` inside the substitution ends
the subshell only, the executor's exit request and status being saved
around it. The code follows the POSIX child line for line and was
syntax-checked with the runtime functions declared by a shim header, but
it has not been run on Windows.

Windows argv quoting (2026-12-29): the UCRT configuration's
`_spawnvpe()` and the `exec` builtin's `_execvp()` passed the expanded
words as they were, and the Microsoft C runtime joins argv with blanks
without quoting: an argument with a blank was split by the child, one
with quotes changed how the child parsed its neighbours, and when the
command is a batch file (run by cmd.exe) an `&`, `|`, `>` or `%name%`
in an argument was interpreted by cmd.exe, the class of CVE-2024-24576.
`builtin_prepare_windows_argv()` now quotes every element for the
runtime's parser (`lib_append_crt_argument()`) and, when the command
resolves to a `.bat` or `.cmd` file (the name as given, or with those
extensions added, as the runtime would), refuses to run it with an
argument that holds a cmd.exe metacharacter, with a diagnostic and
status 126: the restrictive choice, as in Rust's standard library. The
lib functions are unit-tested on every platform; the Windows call sites
are not run here.

system() quoting on Windows (2026-12-29, from a security review,
CWE-78): the ISO C configuration runs external commands through
`system()`, and on Windows it quoted each expanded argument in double
quotes with embedded quotes as `\"`. cmd.exe knows nothing of
backslashes: it toggles quoting at every `"`, so an argument such as
`a" & calc` closed the quotes and ran a second command, and `%` being
treated as a plain character let cmd.exe expand `%PATH%`. The quoting
now lives in `lib_append_system_argument()` with the command processor
as a parameter: the POSIX form is unchanged; the cmd.exe form first
builds the string the C runtime's argv parser turns back into the word
(backslashes doubled before a quote or the end) and then puts a caret
before every character cmd.exe interprets, the quotes included, so cmd.exe
never enters its own quoted mode and never expands a variable.
`test_system_quote_ctest` checks both forms on every platform, the
injection case included.

echo (2026-11-17): by decision migash implements the XSI `echo` of POSIX
XCU: no options and no `--` (so `echo -n` prints `-n`), the backslash
escapes `\a \b \f \n \r \t \v \\ \0num` recognised in every argument, and
`\c` ending the output without the newline; an unknown escape is written
as it stands. Before, `-n`, `-e` and `-E` were options, escapes needed
`-e`, and another dash word was an "unrecognized option" error. dash
agrees on everything but `-n`; bash does not interpret escapes without
`xpg_echo`. `test/sh/28_echo.sh` (24 assertions) covers it. Item 35 is
settled. `log_init()` is called from `main()`
and reads `MIGASH_LOG_LEVEL` and `MIGASH_LOG_ABORT_LEVEL` (the `LOG_LEVEL`
name belongs to other programs the shell runs; POSIX reserves nothing of
the kind for the shell). The policy is in `docs/logging.md`: the log_*
functions are for the shell's developers, a user-visible problem is
always a shell diagnostic, and the levels mean fatal (invariant broken,
always printed, abort), error (a state the shell does not understand or
a failure it could not recover from), warn (unexpected but recovered)
and debug (a trace). The default is `none` in a release build and
`warn` in a debug build, so users never see developer output; fatal
messages are printed whatever the threshold. The log functions are
exported, so `main.c` and `shell.c` lost their stub macros that had
discarded their messages. `test_logging_ctest` covers the
configuration. The `log_init` leftover of item 22 is done. The call
sites were then audited against the policy: `return` and `break`
outside their contexts and the fork, pipe and popen failures of a
command substitution now reach the user as shell diagnostics (they were
`[ERROR]` log lines, invisible in a release build); the ISO C
redirection limits (descriptors above 2) are redirection errors instead
of silently skipped redirections, as is a UCRT background command with
redirections; a hand-written fatal became contract macros; the lexer's
mode-stack underflow and a lost temporary assignment are errors; the
`+` in a descriptor number and the ISO glob note are debug traces.

jobs (2026-11-17): every shell now keeps a job table (job control
proper, process groups and the terminal, stays interactive-only), so
`jobs` works in scripts and `-c` strings. A non-interactive shell keeps
a finished job in the table until `jobs` reports it or `wait` collects
it (an interactive shell reports it before the next prompt, as before);
`jobs` collects the children's states first so that an ended job shows
as `Done`. The output is the POSIX format: `[1] + Running  command`,
`Done(3)` for a non-zero status, `-l` with the process ID, `-p` the
process ID alone (it printed `PGID:` labels before). `test/sh/27_jobs.sh`
(13 assertions checked against dash and bash) covers it. With `$PPID`
and `$LINENO` done, item 30 is fixed.

LINENO (2026-11-17): the executor already set `LINENO` before each
command from the AST node's line, but no node ever had one: the
lowering never recorded token locations, and the lexer numbered every
command from 1. A simple command now carries the line and column of
its first word or assignment, and the string core numbers a command
that starts on a line from the stream's line count (a continued command
keeps its numbering), so `$LINENO` is the line within the script, a
`-c` string, a sourced file or standard input, also inside functions and
loop bodies and for a command spread over several lines (its first
line). `test/sh/26_lineno.sh` (12 assertions) is checked against bash
--posix only: this dash has no `LINENO`. Found by it: the parser keeps a
function's name as a token in a `G_FNAME` node whose payload the gnode
table declared a string, so every function definition was destroyed
through `string_destroy()`, which read the token's type and line as the
pointer to free; with line numbers of 1 the bogus pointer had slipped
past the allocator's check, with real line numbers it aborted. The node
is a token node now. With this the `$LINENO` part of item 30 is fixed;
`jobs` remains.

PPID (2026-11-17): set at initialization to the parent process ID in
the POSIX configuration (the executor already recorded it; the variable
was never created), whatever the environment holds, not exported; a
subshell inherits it like any variable. `test/sh/25_ppid.sh` (7
assertions checked against dash and bash) covers it. UCRT and ISO C have
no way to ask for the parent's ID, so `PPID` stays unset there. The
`$PPID` part of item 30 is fixed; `$LINENO` and `jobs` remain.

Arithmetic errors (2026-11-17): division or modulo by zero and a
malformed expression are now expansion errors like `${var?word}` (XCU
2.8.1): `arithmetic expression: division by zero: "1/0"` on standard
error with the shell's name, the command is not run, `$?` is 2, a
non-interactive shell exits and an interactive one goes on. Before, the
expander logged an `[ERROR]` line, substituted 0 and the shell went on
with status 0 (the division-by-zero part of item 27). Two general gaps
found by the test and fixed for every expansion error: the message was
lost when the error happened in a subshell (only the REPL printed it,
and a subshell exits before getting there; it is now reported where it
is detected), and a function body's shell error did not end the
calling shell. `test/sh/24_arithmetic_errors.sh` (18 assertions checked
against dash and bash) and a check in `prompt_pty.py` (25 checks) cover
it; `$(( ))` and a non-numeric variable differ between dash and bash
and are left alone.

Interactive prompts (2026-11-15): `test/interactive/prompt_pty.py` (24
checks on a pty, validated against dash and bash, which each fail one
check where they depart from POSIX: dash exits on a failed `exec`, bash
exits at end of file under a PS2 prompt). PS1 and PS2 now go through the
shell's parameter expander (`${x:+y}`, `$?`, the full modifier set; the
backslash escapes stay as migash's extension; `$(` and `$((` are copied
literally, which POSIX leaves to the implementation). The default PS1 is
`# ` for the superuser. An empty PS1 is an empty prompt; only an unset
one gets the default. `ENV` is parameter-expanded and sourced before the
first prompt of an interactive shell (not when the real and effective
IDs differ). A shell is interactive when standard input and standard
error are terminals, as POSIX says (standard output may be redirected).
Found along the way and fixed: a line ending in backslash-newline was
not continued (`echo back\` then `slash` ran two commands; the lexer
treated "tokens produced" as "line complete"), `for` or `case` followed
by a newline was an incomplete command that swallowed everything up to a
`done`, a syntax error left `$?` at 0, and the non-interactive REPL
(piped stdin, script files) printed nothing and went on after a syntax,
expansion or special built-in error where POSIX 2.8.1 requires the shell
to exit; `-c` already did. Special built-in errors (a reported usage
error, a failed `exec name`) are now shell errors; `eval false` and
`return 1` are not.

hash and ulimit (2026-11-14): `test/sh/23_hash_ulimit.sh` (16
assertions checked against dash and bash) passes. The shell searches PATH
for every command and keeps no table of remembered locations, so `hash`
is a no-op that still does what POSIX requires of it: operands are looked
up and a utility that is not found is a diagnosed error (status 1),
built-ins and functions are accepted, `-r` has nothing to forget, and
unknown options are rejected. In an interactive shell a bare `hash` says
on stderr that nothing is remembered. `ulimit` implements what POSIX
defines, `-f` (the default) to report or set the file size limit in
512-byte blocks, and is POSIX-only. With this the builtin list of item 17
is complete.

command and type (2026-11-14): `test/sh/22_command_type.sh` (26
assertions checked against dash and bash) passes. `command name args` is
handled by the simple-command executor, which resolves the name without
function lookup and treats a special built-in as a regular one (its
errors no longer end the shell); `command -p` runs the external with the
default path from confstr(_CS_PATH), and the child now exports the
shell's PATH (a prefix assignment included) before exec, so `PATH=x cmd`
is honoured. `command -v`/`-V` and `type` share one classifier: reserved
word, alias, special built-in, function, regular built-in, then a PATH
search (an existence test in ISO C, which has no access(2)). Found by
the test: the word after `case` (the subject) and assignment-shaped case
patterns (`st=0)`) were tokenized as assignment words, which made
`case st=1 in st=0|"") ...` a syntax error; and a `(`-prefixed pattern
list kept the parenthesis as a pattern.

umask (2026-11-14): implemented for the POSIX configuration (ISO C has
no file mode creation mask, so it is not registered there);
`test/sh/21_umask.sh` (26 assertions checked against dash and bash)
passes: octal and `-S` output, octal operands, symbolic clauses of the
chmod kind applied to the permissions the current mask allows, the
effect on files created by utilities and by redirections, subshell
isolation, and the status for bad operands. `umask -S` with an operand is
not tested: POSIX leaves its output unspecified and dash and bash differ.

read, all configurations (2026-11-14): the builtin is a portable core
(line collection, backslash handling, IFS splitting, assignment) over a
byte source: read(2) on descriptor 0 for POSIX, getc() on the builtin's
standard-input stream otherwise, with stdin made unbuffered at startup in
the non-POSIX configurations so that the shell never consumes input a
later command should see. Exercising it in ISO mode found two ISO-only
bugs, both fixed: the ISO redirection restore closed every redirected
stream of the frame after any command (so the second iteration of
`while read line; do ...; done < file` read the terminal), and `echo` and
`printf` wrote to stdout directly instead of the frame's redirected
stream. ISO redirections now use the same save-set mechanism as the
POSIX ones. Still ISO-only limits: `<&-` cannot close a descriptor, and
externals run through system() never see shell redirections.

read (2026-11-14): implemented for the POSIX configuration;
`test/sh/20_read_builtin.sh` (37 assertions checked against dash and
bash) passes. It reads a byte at a time with read(2) so that a loop or a
pipeline consumes exactly one line per call, handles backslash escapes
and backslash-newline continuation unless `-r` is given, splits with IFS
(remainder in the last variable, trailing IFS whitespace removed, empty
IFS means no splitting), honours `set -a`, and returns 1 at end of file
with what was read still assigned, 2 for a usage error, an invalid name
or a read-only variable. Found by the test: `<&-` (and `<&n`) acted on
standard output, because the default descriptor of input duplication was
1; `read x <&-` therefore blocked on the terminal under ctest.

Shell options (2026-11-14): `test/sh/19_set_options.sh` (57 assertions
checked against dash and bash) passes completely. `set -e` with all the
contexts in which POSIX ignores it, `set -u` (fatal, status 2, with `$@`,
`$*` and `${var-word}` exempt), `set -C` (devices may be opened), `set -n`
per command, `set -x` with `PS4`, `set -v`, `set -a`, `set -o`/`+o`
listing with real values and the `set +o` round trip, `$-`, and `sh -e`
etc. from the command line now work; the option flags have one owner
(item 38). Found and fixed on the way: `wait` with no operands returned
at once because it required a job table that non-interactive shells do
not have; `2>&1 >file` was a syntax error because the tokenizer promoted
the `1` to an IO number without checking that it touches the operator;
and the `$( )` scanner counted parentheses inside quotes, comments and
here-document bodies and took a `case` pattern's `)` for the closing
parenthesis, so `$(... case x in a) ...; esac)` and `$(cat <<EOF
It's ... EOF
)` broke the parse (the latter silently, with exit status 2: an
unterminated input in a non-interactive shell prints nothing). The
runner loop used for local checks now also reports a test file that dies
without printing its summary.

Lowering (2026-11-14): `src/lowering_rules.md` was rewritten to describe
`lower.c` as it is. While checking it, one rule turned out to be wrong in
the code: inside a compound list (`{ }`, `if`, loops, ...) every separator
was lowered as sequential, so `{ cmd & other; }` ran `cmd` in the
foreground. Fixed; `&` is now honoured at every level.

ISO_C configuration (2026-11-14): builds again under CMake, autotools
(`--enable-configuration=iso_c`) and the GNUmakefile, and its 27 unit
tests pass. The build had broken on the redirection save-set helpers
being inside the POSIX-only section, and the arithmetic test crashed
because a frame's ISO C stream slots were never allocated (each frame now
owns `redirected_std{in,out,err}` slots unless it inherits the parent's).
The `system()` fallback for external commands now quotes each argument,
so `touch "has space.txt"` no longer creates two files. Every library
symbol the ISO_C objects reference was checked with `nm`: all are ISO C
(C23 `strdup`, C11 `mtx_*` from `<threads.h>`, which is optional in the
standard, and `setjmp`/`longjmp` included). The conformance suite is only
registered for the POSIX configuration, because ISO mode by design has no
pipelines, no `cd`, no captured command substitution, and runs external
commands through `system()` where shell functions are invisible.

Windows / ISO_C (from the GitHub Actions log of 2026-11-14): the C
sources compiled, but the shell failed to link with 49 unresolved
`__imp_*` symbols and 361 "inconsistent dll linkage" warnings. With a
static library `MIGA_BUILD_SHARED` is not defined, so `api.h` made
`MIGA_API` expand to `__declspec(dllimport)` everywhere. `api.h` now has
three states: export when building the shared library, import when
consuming it (`MIGA_USE_SHARED`, which CMake adds to the shared library's
interface), and nothing for a static library. The remaining MSVC
warnings were fixed at the source: `_CRT_SECURE_NO_WARNINGS` is defined
for MSVC (the `*_s` functions are not portable), `shell_cfg_t` takes
`const char *`, the tokenizer uses the const token getters, two tests
were missing declarations, and an unused variable, label and `size_t`
narrowing were cleaned up. The follow-up Windows / UCRT log showed the
shell itself building and linking; the leftovers were fixed too: the
per-file `_CRT_SECURE_NO_WARNINGS` defines (now redundant with the CMake
definition and warned about as redefinitions), the UCRT here-document path
calling `exec_expand_heredoc()` without a declaration (now
`expand_heredoc()` like the POSIX path), `_getcwd` needing `<direct.h>`,
and the job-store test calling `job_store_add_process()` with the POSIX
argument list where the UCRT signature takes a process handle. A scan of
the UCRT-only code for calls to undeclared project functions or with the
wrong argument count found nothing else. Still not verified on Windows
itself.

Item 29 (`${10}`) is **fixed**.

---


Review of `master` at commit `d7f0836` ("more faff"), POSIX configuration,
Linux/gcc 13. Everything below was reproduced on a locally built binary; file
and line references are to that commit.

Method: built with autotools (after a one-line typo fix so it would compile),
built a single static test binary with ASan/UBSan, ran the C unit tests, ran
`test/sh/run_tests.sh`, drove an interactive session through a pty, and ran
several hundred one-line conformance probes with `migash -c`.

Severity key: **P0** blocks an alpha (does not build, or basic scripts do not
run). **P1** crashes or clear POSIX violations. **P2** code health.

---

## A. Build, CI and tests (P0)

1. **HEAD does not compile.** `src/builtins.c:1778-1779` references
   `MIGA_FUNC_STATUS_NAME_TOO_LONG` (not in the enum), has a typo
   `MIGA_FUNC_STATUS_INVALID_NAMEs`, and is missing a closing `)`.
   Every build system fails on this file.

2. **CMake build (what CI runs) is broken.** `CMakeLists.txt` still lists
   `src/getopt.h`, `src/exec.h` and `src/exec_types_public.h`, which were moved
   to `include/miga/` or deleted. Configure fails before compiling anything.
   GitHub Actions on `master` has been red for every run since at least run 133
   (2026-03-14). The README badge shows this.

3. **GNUmakefile is stale.** It lists `src/getopt_string.c` and
   `src/exec_parse_session.c`, which do not exist, and its test lists do not
   match `test/mgsh/`.

4. **Autotools build cannot link the `migash` executable against the shared
   library.** `src/shell.c` (part of the executable, not the library) calls
   `xmalloc`/`xrealloc` in its `read_line` helper, and those symbols are hidden
   (`-fvisibility=hidden`, no `MIGA_API`). The unused `read_line` is already
   marked `FIXME: get rid of this`. Autotools also has no `make check`.

5. **C unit tests do not build against the current API.** All of them include
   `xalloc.h` with the old `src/` path. After fixing the include path, seven
   still fail to compile: `test_arithmetic_ctest`, `test_parser_ctest` (type
   `exec_t`), `test_fd_table_ctest` (`FD_REDIRECTED`), `test_func_store_ctest`
   (`ast_create_function_def` arity), `test_variable_store_ctest`
   (`variable_map_entry_t`), `test_expander_ctest` (`exec_expander.h`),
   `token_ctest` (link). Of the 22 that build: `test_lexer_arith_exp_ctest` has
   two failing cases (unclosed `((`), and `test_sig_act_ctest` segfaults
   because it passes `0x1` as a `struct sigaction *` on the POSIX build.

6. **The shell test suite passes vacuously.** `test/sh/*.sh` source
   `"$(dirname "$0")/../test_helpers.sh"`, but command substitution returns
   empty (item 12), so the helper is never loaded, every `assert_*` is
   "command not found", and the shell exits 0 anyway (item 14). The runner
   reports 14/17 passed; in reality nothing was asserted. Three tests abort the
   shell outright.

## B. Core execution: scripts cannot run (P0)

7. **Variable assignments never persist.** `x=foo; echo $x` prints an empty
   line, in `-c`, script and interactive modes. Root cause:
   `lower_simple_command` (`src/lower.c:610`) always allocates a redirection
   list, so the "assignment-only command" branch in
   `exec_frame_execute_simple_command_impl` (`src/exec_command.c:231`,
   `if (!has_words && !redirs)`) is never taken. The assignment is applied to
   the temporary variable store, which is destroyed at `out_restore_vars`.
   Fix: test `ast_node_list_size(redirs) == 0`.

8. **Special builtins mutate a throwaway variable store.** While a simple
   command with words runs, `frame->variables` is swapped for a temporary copy
   (`src/exec_command.c:261`). `export`, `readonly`, `unset`, `set`, `getopts`,
   `eval "y=7"`, `cd` (PWD/OLDPWD) and `${x=default}` all write to that copy.
   Observed: `unset PATH; echo "$PATH"` still prints PATH;
   `getopts "ab:" o -a` leaves `$o` empty; `echo ${x=default}; echo $x` prints
   `default` then nothing.

9. **Simple commands do not report an exit status in their result.**
   `src/exec_command.c:706` returns `{.status = status}` with
   `has_exit_status = false`. `if`, `while` and `until` therefore see "no
   status" and treat every condition as false:
   `if true; then echo yes; else echo no; fi` prints `no`. `$?` and `&&`/`||`
   happen to work because they read `frame->last_exit_status` directly.

10. **Control flow is dropped by command lists.**
    `exec_frame_execute_compound_list` (`src/exec_frame.c:1545-1690`) never
    copies `cmd_result.flow` into its result. Consequences:
    `f() { echo a; return 3; echo b; }; f; echo $?` prints `a`, `b`, `0`;
    `g() { exit 6; }; g; echo x` prints `x`; `{ echo a; exit 2; echo b; }`
    prints both; `break` in a `for` body does not stop the loop.

11. **The shell closes its own stdin at startup, so every pipeline fails.**
    `exec_params_t` is zero-initialised with designated initialisers, so
    `stdin_pipe_fd == 0` and `stdout_pipe_fd == 0` look like "pipe present"
    to `execute_frame_body` (`src/exec_frame.c:882-903`), which then does
    `dup2(0,0); close(0)`. strace confirms this on the first frame push. The
    next `pipe()` returns fd 0, which the child then closes. Every
    `a | b` prints `Bad file descriptor`; `read` from stdin is impossible.
    Fix: initialise both fields to -1 wherever `exec_params_t` is built, or
    use explicit flags.

12. **Command substitution is always empty.** The lexer stores the command
    text in `part->text` (`src/lexer_cmd_subst.c:53` and `:138`); the
    expander reads `part->nested` (`src/exec_frame_expander.c:950-965`), which
    is never populated. `echo "$(echo hi)"` and backticks print nothing.
    Separately, `expand_command_subst` uses `popen`, so when it is fixed the
    substituted command will run in `/bin/sh`, without migash functions,
    aliases, unexported variables or builtins, and `record_subst_status`
    stores the raw `pclose` wait status rather than `WEXITSTATUS`. It needs a
    real fork-and-run-subshell implementation.

13. **`while` and `until` loops abort the shell.** `while false; do :; done`
    dies with `Contract violation at exec_frame_execute_iteration_loop:2204 -
    params->loop_var_name is NULL`. The while clause is dispatched into the
    `for` iteration path (`execute_frame_body` tests `params->body` first, and
    the while params set `body`). `for` has its own problem: `for i in a b; do
    echo "[$i]"; done` runs once and prints `[]`.

14. **Process exit status is wrong and errors are swallowed.**
    - `main` returns the `sh_status_t` enum (`SH_OK` = 0), not the last
      command's status. `migash -c false` exits 0; `migash -c nonexistent`
      exits 0; a script's final status is lost. Only `exit N` works.
    - A runtime error stops execution silently and the shell still exits 0:
      `readonly r=1; r=2; echo after` prints nothing;
      `exec 3>/dev/null; echo x >&3; echo ok` prints nothing.
    - Builtin diagnostics set with `frame_set_error_printf` are never printed:
      `exit abc`, `return 1` at top level, `break 0`, `[` usage errors are all
      silent.
    - A syntax error inside a script file is skipped and execution continues
      (`if then fi` in a file: prints "after", exit 0). A stray `)` is
      dropped silently: `echo a; ) ; echo b` prints `a` only, exit 0.
    - `set -e` is a no-op: `builtin_set` writes `frame->opt_flags`, but the
      check at `src/exec.c:2031` reads `executor->opt.errexit`. `set -u`,
      `set -x` and `$-` are likewise never consulted (`$-` always empty).
    - `${x?msg}`, `$((1/0))`, `. missing-file` print a message but continue,
      and the shell exits 0. POSIX requires a non-interactive shell to exit.

15. **Any word shaped like `name=value` is treated as an assignment, even
    after the command name.** `try_promote_to_assignment` (`src/lexer.c:522`)
    runs on every word and the parser accepts `ASSIGNMENT_WORD` anywhere.
    `echo a=b c=d` prints an empty line; `export FOO=bar` is executed as
    `FOO=bar export` and dumps the whole environment. POSIX token rule 7(b)
    limits this to words before the command name.

16. **`cd` and `pwd` are missing from the POSIX build.** They are registered
    only inside `#ifdef MIGA_UCRT_API` (`src/builtin_store.c:430-436`).
    `cd /` gives `cd: command not found`; `pwd` works only because `/bin/pwd`
    exists.

17. **Other required builtins are missing.** `read`, `type`, `command`,
    `test`, `umask`, `hash`, `ulimit` (and optional `fc`, `newgrp`) are not
    implemented. `test` currently resolves to `/usr/bin/test` while `[` is a
    builtin, so the two behave differently. `[` handles only 0-3 operands and
    only `-t`, `-z`, `-n` as unary operators: `[ -d / ]` reports
    `too many arguments`; `[ ! -f x ]` returns 2; no `-a`/`-o`, no file tests.

18. **Stdio is not flushed before redirections are restored.** Builtins print
    with `printf` to `stdout`; `exec_redirect.c` flushes before applying
    (line 741) but the POSIX restore path does not. Output written while fd 1
    pointed at a file is flushed later, into whatever fd 1 points at then:
    `echo hi >f 2>&1; cat f` prints nothing, and a subsequent
    `{ echo a; echo b; } >g; cat g` printed `a b hi`.

19. **`exec` with only redirections does not persist them.** The special
    builtin path applies the redirections, calls `builtin_exec` (which
    returns 0 as a no-op for argc==1), then restores them
    (`src/exec_command.c:383-396`). `exec 3>/dev/null` has no effect.

20. **Traps never run.** `trap_handler` calls `execute_trap_action`, which is
    a stub that prints `Executing trap action for signal N: ...` and returns
    (`src/trap_store.c:239-249`). The EXIT trap likewise prints
    `Executing EXIT trap action: ...` without executing anything. The handler
    also does `printf` and store lookups directly in signal context (not
    async-signal-safe), while the executor has a separate `trap_pending[]`
    mechanism that nothing sets. `trap - EXIT; trap` aborts with
    `trap_store_run_exit_trap:961 - store->exit_action is NULL`.

21. **Interactive mode: Ctrl-C kills the shell.** (Fixed, see the status
    notes above.) No SIGINT handling was installed (`sig_act_store_install_default_signal_handlers` is commented
    out at `src/exec.c:998`); a pty session ended with signal 2 on `^C`.
    Also, when stdin is not a tty, `shell_execute` still calls
    `exec_setup_interactive` for `SHELL_MODE_STDIN` (`src/shell.c:138`), so
    `echo 'echo hi' | migash` prints `$ ` prompts into the output.

22. **Banner and farewell on stdout in every mode.** (Fixed, see the status
    notes above.) `Welcome to Miga Shell...`
    and `Goodbye!` are printed by `main` even for `-c` and script files. This
    corrupts `$(migash -c ...)`, breaks use as a `#!` interpreter, and should
    be interactive-only (or stderr, or removed). Also `log_init` is never
    called (`main.c` FIXME), so `LOG_LEVEL`/`LOG_ABORT_LEVEL` have no effect.

## C. Crashes and memory safety (P1)

23. **Double free at exit whenever positional arguments are given.**
    `main.c:528` calls `free(arg_array)` after `miga_arena_end()` has already
    freed every arena allocation (ASan: freed in `arena_reset_ex`). Every
    `migash script.sh arg` and `migash -c '...' name arg` aborts with
    `double free or corruption (fasttop)` after running.

24. **`exec_destroy` destroys a NULL string.** `src/exec.c:159`
    (`shell_name` or `error_msg`) triggers
    `[ERROR] Precondition failed at string_destroy:249 - *str is NULL` on
    stderr at every exit.

25. **Parse-error paths corrupt memory.** `echo a; fi` aborts in
    `arena_xfree` via `token_list_destroy` at `exec_frame_string_core`
    (`src/exec_frame.c:2814`). Test `17_positional_parameters.sh` aborts with
    `ast_node_list_clone:527 - other is NULL`. A here-document whose delimiter
    is the last line of the input with no trailing newline aborts with
    `lexer_advance:387 - lx->pos >= string_length` (the EOF branch in
    `lexer_heredoc.c:85-89` advances and falls through instead of returning
    true).

26. **`Expects_*` contracts abort on user input.** Several of the aborts above
    are contract macros reacting to ordinary scripts. Anything reachable from
    script input should be a diagnosed error, not `abort()`.

## D. POSIX conformance gaps (P1)

27. **Arithmetic expansion gives wrong answers for many operators.**
    Observed: `$((1<<4))`=4, `$((16>>2))`=2, `$((5&3))`=53, `$((5|3))`=53,
    `$(((1+2)*3))`=7, `$((3>2))`=2, `$((0||1))`=10. Parentheses, shifts,
    bitwise ops, relational ops and `||` are all mishandled in
    `parse_expression` (`src/arithmetic.c:396`); tokenisation looks right, so
    the bug is in operand/precedence handling. Division by zero prints
    `[ERROR] ...` and yields 0 instead of failing the command.

28. **Tilde expansion is not implemented.** `echo ~` prints `~`. The expander
    has `PART_TILDE`, but no lexer path produces it.

29. **`${10}` is rejected** (`bad substitution: unexpected character '0'`).

30. **Background jobs and special parameters.** `$!` is 0 after `cmd &` in a
    list; `jobs` prints nothing for a running background job; `$PPID` and
    `$LINENO` are empty.

31. **Redirection edge cases.** `echo x >&9` (fd 9 closed) silently succeeds
    with status 0; `cat <&0 </etc/hostname` hangs instead of reading the file
    (a second redirection of fd 0 is ignored).

32. **`alias` listing prints nothing** (`alias x=echo; alias`). Alias
    expansion is not applied in non-interactive mode, which is permitted, but
    the listing should still print.

33. **`kill -l` output is out of order with gaps** (8 before 7, 31 listed
    after 6). `kill -TERM $$` with a TERM trap set does not run the trap (see
    item 20).

34. **`case` fall-through `;&` is a parse error.** POSIX.1-2024 added `;&`.
    Low priority.

35. **`echo` accepts `-n`/`-e`/`-E` and prints "unrecognized option" for other
    dashes.** POSIX `echo` takes no options. Decide and document; low
    priority.

36. **No `--help` / `--version`.** Both produce "unrecognized option" and the
    usage text. Nice to have for an alpha.

## E. Code health (P2)

37. **Three build systems that disagree.** CMake (used by CI and
    `docs/build_guide.md`), GNUmakefile (Fedora-only, stale) and autotools
    (newest, no tests). Pick one as primary, make CI use it, and make the
    other two either track it or go away. README has no build instructions.

38. **Duplicated state.** Options live in both `executor->opt` and
    `frame->opt_flags`; the exit status lives in both
    `executor->last_exit_status` and `frame->last_exit_status`; variables in
    `executor->variables` and `frame->variables`. Items 9 and 14 are direct
    results. One owner per piece of state.

39. **Dead and stub code.** `shell_feed_line`, `shell_run_script` are
    `TODO` stubs returning `SH_OK`; `read_line` in `shell.c` is unused and
    causes item 4; `-Wall` flags unused statics `remove_quotes`,
    `is_parameter_set`, `is_ifs_char`, `chdir_stub`, unused label
    `out_cleanup_words`, and `-Wswitch` warnings for unhandled
    `MIGA_EXEC_STATUS_EXIT`/`NOT_IMPL` in `shell.c`. Ten files redefine
    `_POSIX_C_SOURCE` after `config.h`.

40. **Naming leftovers.** CMake targets are `sh23base`/`sh23store`/`sh23logic`;
    GNUmakefile and coverage title say `mgsh`; `docs/index.md` says "the sh23
    shell"; tests live in `test/mgsh/`. The version `0.0.1` exists only in
    `configure.ac` and is not exposed to the binary.

41. **Public API surface.** `libmigash.h` exports the allocator and mutex
    headers; `shell.c` depends on hidden symbols. Decide what is public and
    annotate it, or move `shell.c` into the library.

42. **Test wiring.** No build system runs `test/sh/run_tests.sh`; the runner
    hard-codes `SCRIPT_DIR='.'`; the tests should fail loudly when the helper
    cannot be sourced instead of passing on "command not found".

43. **Repository hygiene.** `.vscode/`, `.dir-locals.el` and the one-off
    `tools/add_config_h.py` are committed. CI only runs on pushes to
    `master`, so branch pushes get no signal.

---

## What works

For balance, these behaved correctly in the probes: single/double quoting and
backslash escapes, string concatenation, pathname expansion including `?`,
`[...]` and dot-files, `case` with alternation and bracket patterns, parameter
expansion modifiers (`:-`, `-`, `:+`, `:?`, `#`, `##`, `%`, `%%`, `${#x}`),
here-documents with and without `-` and quoting (given a trailing newline),
function definition and call with arguments, `&&`/`||` chains, subshells and
brace groups with redirections, `>`/`>>`/`<`/`2>&1`/`>&-`/noclobber,
background `&` plus `wait`, `printf` including `%b`, `basename`/`dirname`,
`shift`, `set --`, `"$@"` vs `"$*"`, and the ISO C configuration compiles and
runs `echo`.

## Suggested order of attack

1. Items 1-4 so the tree builds in CI again, then 5-6 so tests mean something.
2. Items 7, 9, 10, 11, 12, 13: each is a small, well-localised fix, and
   together they make ordinary scripts run.
3. Items 14, 15, 16, 18, 23, 24: exit status, assignment-word rule, `cd`,
   flushing, and the two exit-time memory bugs.
4. Items 17, 20, 21, 22, 27: missing builtins, traps, signals, banner,
   arithmetic.
5. Everything else.
