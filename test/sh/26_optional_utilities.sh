#!/bin/sh
# Test: utilities POSIX does not require to be built in, but that this shell
# provides: basename, dirname, printf, test, echo, true, false, pwd.
# Expected values follow POSIX where it specifies the behaviour and the
# common convention of dash and bash where it leaves it open.

. "$(dirname "$0")/test_helpers.sh"

printf "  Testing the optional built-in utilities...\n"

# -----------------------------
# basename and dirname (the POSIX algorithms)
# -----------------------------
r=""
for p in /usr/lib /usr/lib/ usr lib/ / // /// . .. ./ a//b//; do r="$r[$(basename "$p")]"; done
assert_eq "[lib][lib][usr][lib][/][/][/][.][..][.][b]" "$r" "basename of assorted paths"
r=""
for p in /usr/lib /usr/lib/ usr lib/ / /// . .. ./ a//b// /a /a/; do r="$r[$(dirname "$p")]"; done
assert_eq "[/usr][/usr][.][.][/][/][.][.][.][a][/][/]" "$r" "dirname of assorted paths"
assert_eq "b" "$(basename /a/b.txt .txt)" "basename removes a suffix"
assert_eq "b.txt" "$(basename b.txt b.txt)" "basename keeps a name equal to the suffix"
assert_eq "-x" "$(basename -- -x)" "basename accepts -- before an operand that starts with -"
assert_eq "-x" "$(dirname -- -x/y)" "dirname accepts -- before an operand that starts with -"
assert_eq "-" "$(basename -)" "basename treats - as an operand"

# A backslash is an ordinary character in a POSIX pathname
assert_eq 'a\b' "$(basename 'a\b')" "basename does not treat backslash as a separator"
assert_eq '.' "$(dirname 'x\y')" "dirname does not treat backslash as a separator"
assert_eq '/p' "$(dirname '/p/q\r')" "dirname keeps a backslash inside the last component"

# printf: a leading -- is discarded (XCU 1.4: utilities with no options)
assert_eq 'x' "$(printf -- '%s\n' x)" "printf discards a leading --"
assert_eq '--' "$(printf -- --)" "printf -- -- prints --"
assert_eq '--|a' "$(printf '%s|%s' -- a)" "printf does not discard -- as an argument"

# printf: an unknown escape in the format is kept as written, as in dash and bash
assert_eq '\q' "$(printf '\q')" "printf keeps an unknown format escape"
assert_eq '\q' "$(printf '%b' '\q')" "printf %b keeps an unknown escape"

# printf %b: \0 produces a NUL byte, which counts toward the field width
assert_eq '3' "$(printf '%b' 'a\0b' | wc -c | tr -d ' ')" "printf %b writes a NUL byte for \\0"
assert_eq '5' "$(printf '[%3b]' '\0' | wc -c | tr -d ' ')" "printf pads a %b field that holds a NUL"
assert_eq '[x  ][p]' "$(printf '[%-3b][%.1b]' x pq)" "printf honours width and precision for %b"

# test -k: the sticky bit (not in POSIX test, but supported by dash and bash)
TW="${TMPDIR:-/tmp}/optutil_$$"
mkdir -p "$TW/sticky" "$TW/plain"
chmod 1777 "$TW/sticky"; chmod 755 "$TW/plain"
test -k "$TW/sticky"; assert_eq "0" "$?" "test -k is true for a directory with the sticky bit"
test -k "$TW/plain"; assert_eq "1" "$?" "test -k is false without the sticky bit"
test -k "$TW/nosuch"; assert_eq "1" "$?" "test -k is false for a missing file"

# test -nt / -ot compare modification times below one second where the
# file system records them (needs a touch that accepts fractional seconds)
if touch -d '2020-01-01 00:00:00.1' "$TW/older" 2>/dev/null &&
   touch -d '2020-01-01 00:00:00.6' "$TW/newer" 2>/dev/null; then
    test "$TW/newer" -nt "$TW/older"; assert_eq "0" "$?" "test -nt sees a sub-second difference"
    test "$TW/older" -ot "$TW/newer"; assert_eq "0" "$?" "test -ot sees a sub-second difference"
    test "$TW/older" -nt "$TW/newer"; assert_eq "1" "$?" "test -nt is false for the older file"
fi

# pwd reports a write error like the other utilities
SH="${TEST_SHELL:-sh}"
$SH -c 'pwd >&-' 2>/dev/null; r=$?
[ "$r" -ne 0 ] && r=nonzero
assert_eq "nonzero" "$r" "pwd fails when standard output is closed"
$SH -c 'pwd -P >&-' 2>/dev/null; r=$?
[ "$r" -ne 0 ] && r=nonzero
assert_eq "nonzero" "$r" "pwd -P fails when standard output is closed"

# printf %c with an empty operand writes a NUL byte, as dash and bash do
assert_eq '2' "$(printf '%c|' '' | wc -c | tr -d ' ')" "printf %c writes a NUL for an empty operand"

# printf: a '*' width or precision is taken from the next argument
assert_eq '[    1][ab][    ab]' "$(printf '[%*d][%.*s][%*.*s]' 5 1 2 abc 6 2 abc)" "printf takes * width and precision from arguments"
assert_eq '[1   ]' "$(printf '[%*d]' -4 1)" "printf treats a negative * width as left-justified"
assert_eq '[  1][   2]' "$(printf '[%*d]' 3 1 4 2)" "printf reuses the format with * arguments"

# basename and dirname report a write error
for cmd in 'basename /a/b' 'dirname /a/b'; do
    $SH -c "$cmd >&-" 2>/dev/null; r=$?
    [ "$r" -ne 0 ] && r=nonzero
    assert_eq "nonzero" "$r" "$cmd fails when standard output is closed"
done

rm -rf "$TW"

finish_tests
