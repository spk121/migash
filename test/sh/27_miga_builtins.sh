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

# -----------------------------
# 1. miga_dirnamevar agrees with dirname
# -----------------------------
for p in "" / // /a /a/ a a/b/ /a/b//c// //a 'x\y' '/p/q\r'; do
    miga_dirnamevar v "$p"
    assert_eq "$(dirname "$p")" "$v" "miga_dirnamevar matches dirname for '$p'"
done

finish_tests
