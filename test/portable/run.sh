#!/bin/sh
# Run the portable smoke test (basic.sh) under the shell in $MIGASH (or the
# first argument) and compare its output with basic.expected. Used by "make check";
# CMake runs the same comparison through compare.cmake.
dir=$(dirname "$0")
shell=${1:-${MIGASH:?set MIGASH or give the shell as an argument}}
out=${TMPDIR:-/tmp}/portable_basic.$$
trap 'rm -f "$out"' EXIT
"$shell" "$dir/basic.sh" >"$out" 2>&1
st=$?
if [ "$st" -ne 0 ]; then
    echo "FAIL basic.sh exited with status $st"
    cat "$out"
    exit 1
fi
if ! diff "$dir/basic.expected" "$out"; then
    echo "FAIL basic.sh output differs (- expected, + actual)"
    exit 1
fi
echo "PASS basic.sh"
