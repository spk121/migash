# miga Build Guide

## Quick Start

### Development Build (Recommended for Linux)
```bash
# Best configuration for catching bugs during development
cmake -B build-debug -DAPI_TYPE=POSIX -DCMAKE_BUILD_TYPE=Debug
cmake --build build-debug
cd build-debug && ctest
```

This gives you:
- ✅ Shared libraries with strict layering validation (`--no-undefined`)
- ✅ All warnings enabled, treated as errors in CI
- ✅ Debug symbols (`-g3`)
- ✅ No optimization (`-O0`)
- ✅ Test symbols exported for unit testing

### Release Build
```bash
cmake -B build-release -DAPI_TYPE=POSIX -DCMAKE_BUILD_TYPE=Release
cmake --build build-release
```

This gives you:
- ✅ Static libraries (lean binary)
- ✅ All internal symbols hidden
- ✅ Optimized (`-O2`)
- ✅ No debug info

### Autotools (release tarballs and installing)

A release tarball builds with the usual GNU steps; installing is done this
way (the CMake build has no install rules):

```bash
./configure                          # --enable-configuration={posix,ucrt,iso_c}
make
make check                           # unit tests, embedding test, shell tests
make install                         # migash, libmigash, headers, migash.pc
```

From a git checkout, run `autoreconf -fi` first. `make distcheck` builds the
tarball and checks that it builds, tests and installs cleanly.

A program embedding libmigash builds against the installed library with
`pkg-config --cflags --libs migash` (see
[embedding-builtins.md](embedding-builtins.md)).

#### Making a release

1. Set the version in `configure.ac` (`AC_INIT`) and `CMakeLists.txt`
   (`project`), and the date in `NEWS.md` and the RPM changelog.
2. Tag the commit (`git tag v0.0.1 && git push origin v0.0.1`) and publish a
   GitHub release for the tag.
3. The `Release` workflow (`.github/workflows/release.yml`) then runs
   `make distcheck` on the tagged sources and attaches
   `migash-VERSION.tar.gz` to the release, with its checksums in
   `migash-VERSION.tar.gz.cksum` (POSIX `cksum` CRC and size) and
   `migash-VERSION.tar.gz.sha256`. It fails if the tag (`vVERSION` or
   `VERSION`) does not match the version in `configure.ac`. To redo the
   files of an existing release, run the workflow by hand with its tag.

### Portability Testing (ISO C)
```bash
cmake -B build-iso -DAPI_TYPE=ISO_C -DCMAKE_BUILD_TYPE=Debug
cmake --build build-iso
```

This gives you:
- ✅ Strict ISO C compliance (no compiler extensions)
- ✅ Static libraries (no layering validation available)
- ❌ No symbol visibility control
- ❌ No strict linking checks

## Build Configuration Options

### API_TYPE
Controls which platform API is used:

| Option | Use Case | Platforms |
|--------|----------|-----------|
| `POSIX` | Development & production on Unix-like systems | Linux, macOS, BSD |
| `UCRT` | Development & production on Windows | Windows 10+ |
| `ISO_C` | Portability verification | All (fallback mode) |

**Default:** `POSIX`

### CMAKE_BUILD_TYPE
Standard CMake build types:

| Type | Optimization | Debug Info | Use Case |
|------|--------------|------------|----------|
| `Debug` | `-O0` | `-g3` | Active development |
| `Release` | `-O2` | None | Production builds |
| `RelWithDebInfo` | `-O2` | `-g` | Profiling, debugging optimized code |
| `MinSizeRel` | `-Os` | None | Size-constrained environments |

**Default:** `Release`

### Special Options

```bash
# Enable code coverage (GCC/Clang only)
cmake -B build-cov -DENABLE_COVERAGE=ON
cmake --build build-cov
cd build-cov && ctest
cmake --build build-cov --target coverage
# Open build-cov/coverage_report/index.html

# Enable sanitizers (GCC/Clang only)
cmake -B build-san -DENABLE_SANITIZERS=ON
cmake --build build-san
cd build-san && ctest  # Will detect memory issues

# CI mode (treat warnings as errors)
cmake -B build-ci -DCI=ON
cmake --build build-ci
```

### Arena Memory-Usage Statistics

`-DENABLE_ARENA_STATS=ON` (autotools: `--enable-arena-stats`) makes the arena
allocator in `xalloc.c` count every allocation. It works in every `API_TYPE`,
ISO C included, and needs no external tools. It defines `MIGA_ARENA_STATS` in
the generated `miga/migaconf.h`, because it changes the layout of the public
`miga_arena_t`; code built against the library must use the same header.

```bash
cmake -B build-stats -DAPI_TYPE=ISO_C -DENABLE_ARENA_STATS=ON
cmake --build build-stats
MIGA_ARENA_STATS=1 build-stats/bin/migash script.sh
```

With `MIGA_ARENA_STATS` set in the environment, the shell prints a report to
stderr at exit:

```
arena: live 0 blocks, 0 bytes; peak 438 blocks, 25719 bytes
arena: 8634 allocs, 8 reallocs, 8634 frees; 353225 bytes allocated in total; largest block 2048 bytes
arena: 0 blocks, 0 bytes still allocated at teardown (1 resets)
arena: allocation sizes: <=16: 722 <=32: 5688 <=64: 1849 <=128: 271 <=256: 3 <=512: 104 <=1024: 3 <=2048: 2
```

- **peak** is the most memory in use at once (sizes as requested, not counting
  the arena's own bookkeeping).
- **still allocated at teardown** counts the blocks that shell cleanup did not
  free before `miga_arena_end()` reclaimed them. These are leaks, so this line
  should read 0. A peak that grows with a script's loop count also points to a
  leak.
- **allocation sizes** is a histogram in power-of-two size classes.

Programs and tests can read the same data through `miga_arena_stats_get()`,
`miga_arena_stats_reset_peak()`, `miga_arena_stats_clear()`,
`miga_arena_stats_foreach_live()` and `miga_arena_stats_print()`, declared in
`miga/xalloc.h`.

## Library Structure

All the interpreter's code is compiled once into the library, `libmigash`;
the `migash` program (`src/main.c`) is only a call of `exec_shell_main()`.

- **CMake** builds the sources into an object library, then `libmigash` from
  it. In Debug, coverage and sanitizer builds on Linux in the POSIX
  configuration, `libmigash` is a shared library linked with
  `--no-undefined`, so that a symbol the program needs but the library hides
  is a link error; everywhere else it is static.
- **Autotools** builds a convenience library, `libmigash_internal.la`, and the
  installable `libmigash.la` (`libmigash.so.0`) from it.
- **The GNUmakefile** (Linux and GCC only) builds three static libraries,
  `libmigabase`, `libmigastore` and `libmigalogic`, and links them as one
  group.

## Symbol Visibility

The library is compiled with hidden visibility (except in the ISO C
configuration, which cannot rely on visibility attributes). What it exports
is what the public headers in `include/miga/` declare with `MIGA_API`, from
`include/miga/api.h`:

```c
#include "miga/api.h"

MIGA_API int exec_shell_main(int argc, char **argv, exec_init_fn_t init, void *context);
```

`MIGA_API` exports a symbol when the library is built shared
(`MIGA_BUILD_SHARED`), imports it on Windows when a program uses the shared
library (`MIGA_USE_SHARED`), and is empty for a static library. `MIGA_LOCAL`
hides a symbol explicitly.

### Verifying Symbol Export

```bash
# A Debug build on Linux makes the shared library
cmake -B build-debug -DAPI_TYPE=POSIX -DCMAKE_BUILD_TYPE=Debug
cmake --build build-debug

# The exported functions: the public API only
nm -D --defined-only build-debug/libmigash.so | grep ' T '
```

## Testing

### Run All Tests
```bash
cd build-debug
ctest                    # Brief output
ctest --output-on-failure  # Show failures
ctest -V                 # Verbose
```

### Run Specific Test
```bash
cd build-debug/test
./test_parser_ctest
```

### Test Organization

- **Unit tests** (`test/unit/*_ctest.c`) link the library's object files
  directly, so that they can reach internal functions the library hides.
- **Embedding tests** (`test/embed/`) are host programs: they use only
  `libmigash.h` and link the library as an embedding program would.
- **Shell conformance scripts** (`test/sh/`) run under the built `migash`
  (`sh test/sh/run_tests.sh path/to/migash`), as do the interactive tests in
  `test/interactive/`, which drive the shell through a pseudo-terminal.
  They need the POSIX configuration.
- **The portable smoke test** (`test/portable/basic.sh`, with its expected
  output in `basic.expected`) uses only what every configuration supports, so it
  runs under the UCRT and ISO C builds too (`sh test/portable/run.sh
  path/to/migash`).

## Common Workflows

### Daily Development (Linux)
```bash
cmake -B build -DAPI_TYPE=POSIX -DCMAKE_BUILD_TYPE=Debug
cmake --build build
cd build && ctest --output-on-failure
```

### Before Committing
```bash
# Test portability
cmake -B build-iso -DAPI_TYPE=ISO_C
cmake --build build-iso
cd build-iso && ctest

# Test release build
cmake -B build-rel -DCMAKE_BUILD_TYPE=Release
cmake --build build-rel
cd build-rel && ctest
```

### Deep Bug Hunting
```bash
# With sanitizers
cmake -B build-san -DENABLE_SANITIZERS=ON
cmake --build build-san
cd build-san && ctest

# With coverage
cmake -B build-cov -DENABLE_COVERAGE=ON
cmake --build build-cov
cd build-cov && ctest
cmake --build build-cov --target coverage
```

### Emergency Motivation 😅
```bash
cmake --build build --target wtf
```

## Troubleshooting

### "undefined reference" errors in Debug build
This is **intentional** - you've violated the layering architecture. The linker is catching a dependency that shouldn't exist. Fix the code to respect the layer boundaries.

### Warnings treated as errors
In CI mode (`-DCI=ON`), all warnings become errors. Fix the warnings or disable CI mode for local development.

### ISO_C mode build issues
ISO_C mode is intentionally restrictive. Some POSIX or UCRT features won't be available. This is for portability testing only - use POSIX/UCRT for actual development.

### Coverage report not generating
Requires `lcov` and `genhtml` installed:
```bash
# Ubuntu/Debian
sudo apt-get install lcov

# macOS
brew install lcov
```

### Sanitizer false positives
Sanitizers can be noisy. You can suppress specific warnings by setting `ASAN_OPTIONS` or `UBSAN_OPTIONS` environment variables. See the AddressSanitizer/UBSan documentation for details.

## Platform-Specific Notes

### Linux
- Best platform for development
- Full layering validation available
- All tools supported (coverage, sanitizers, static analysis)

### macOS
- Use POSIX mode
- No `--no-undefined` support (layering validation unavailable)
- Static libraries only

### Windows
- Use UCRT mode
- Use Visual Studio or MinGW
- Static libraries recommended
- Some warnings differ from GCC/Clang

### Other Unix (BSD, etc.)
- Use POSIX mode
- May need to adjust compiler flags
- Check if `--no-undefined` is supported
