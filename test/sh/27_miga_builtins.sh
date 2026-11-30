#!/bin/sh
# Test: the migash extension utilities miga_dirnamevar, miga_printfvar and
# miga_cat, which let scripts do without command substitution on platforms
# where it is unreliable.
#
# Notes:
#   - These utilities exist only in migash; with any other shell the script
#     checks nothing and passes.

. "$(dirname "$0")/test_helpers.sh"

printf "  Testing the miga_* extension utilities...\n"

if ! command -v miga_printfvar >/dev/null 2>&1; then
    printf "  (not migash: skipped)\n"
    finish_tests
    exit
fi

SH="${TEST_SHELL:-sh}"

# -----------------------------
# 1. miga_dirnamevar agrees with dirname
# -----------------------------
for p in "" / // /a /a/ a a/b/ /a/b//c// //a 'x\y' '/p/q\r'; do
    miga_dirnamevar v "$p"
    assert_eq "$(dirname "$p")" "$v" "miga_dirnamevar matches dirname for '$p'"
done

# -----------------------------
# 2. Assignment errors are reported
# -----------------------------
for util in miga_dirnamevar miga_printfvar; do
    result=$($SH -c "readonly R=old; $util R /x/y; echo \"st=\$? R=\$R\"" 2>/dev/null)
    assert_eq "st=1 R=old" "$result" "$util fails for a readonly variable"
    result=$($SH -c "$util 1bad /x/y; echo \"st=\$?\"" 2>/dev/null)
    assert_eq "st=2" "$result" "$util fails for an invalid variable name"
done

# -----------------------------
# 3. miga_printfvar formats as printf does
# -----------------------------
miga_printfvar v '%% %s' X
assert_eq "% X" "$v" "miga_printfvar: %% uses no argument"
miga_printfvar v '%d %d' "'A" '"B'
assert_eq "65 66" "$v" "miga_printfvar: a leading quote gives the character's value"
miga_printfvar v '%.2f|%e' 3.14159 1
assert_eq "3.14|1.000000e+00" "$v" "miga_printfvar supports floating-point conversions"
miga_printfvar v '[%*d][%.*s]' 4 1 2 abc
assert_eq "[   1][ab]" "$v" "miga_printfvar supports * width and precision"
miga_printfvar v '\q%s' a
assert_eq '\qa' "$v" "miga_printfvar keeps an unknown escape"
miga_printfvar v '%s,' a b c
assert_eq "a,b,c," "$v" "miga_printfvar reuses the format"
miga_printfvar v '%b' 'a\0b'
assert_eq "a" "$v" "miga_printfvar ends the value at a NUL byte"
miga_printfvar v '%d' 12abc 2>/dev/null
assert_eq "1 12" "$? $v" "miga_printfvar reports an invalid number"
v=old
miga_printfvar v '%z' 1 2>/dev/null
assert_eq "1 old" "$? $v" "miga_printfvar assigns nothing for an invalid format"

# -----------------------------
# 4. miga_cat copies a file exactly and reports errors
# -----------------------------
TW="${TMPDIR:-/tmp}/miga_test_$$"
mkdir -p "$TW"
printf 'a\0b\nlast line without newline' > "$TW/f"
miga_cat "$TW/f" > "$TW/copy"
cmp -s "$TW/f" "$TW/copy"
assert_eq "0" "$?" "miga_cat copies NUL bytes and a final partial line"
miga_cat "$TW" >/dev/null 2>&1
assert_eq "1" "$?" "miga_cat fails for a directory"
miga_cat "$TW/nosuch" 2>/dev/null
assert_eq "1" "$?" "miga_cat fails for a missing file"
result=$($SH -c "miga_cat '$TW/f' >&-; echo \"st=\$?\"" 2>/dev/null)
assert_eq "st=1" "$result" "miga_cat fails when standard output is closed"
rm -rf "$TW"

finish_tests
