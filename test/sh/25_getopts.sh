#!/bin/sh
# Test: the getopts utility

. "$(dirname "$0")/test_helpers.sh"

printf "  Testing getopts...\n"

getopts ab: o -a
assert_eq "a 2" "$o $OPTIND" "first call finds the first option"

OPTIND=1
set -- -a -b val -cab -bx -- rest
result=""
while getopts ab:c o; do result="$result[$o:${OPTARG-}]"; done
assert_eq "[a:][b:val][c:][a:][b:-bx]" "$result" "options, grouped options and option-arguments"
assert_eq "? 7" "$o $OPTIND" "end of options sets name to ? and OPTIND to the first operand"
shift $((OPTIND - 1))
assert_eq "rest" "$*" "operands after --"

OPTIND=1
result=""
while getopts :ab: o -z -b; do result="$result[$o:$OPTARG]"; done
assert_eq "[?:z][::b]" "$result" "silent mode reports unknown options and missing arguments"

OPTIND=1
getopts a o -z 2>/dev/null
assert_eq "0 ?" "$? $o" "an unknown option returns 0 with name set to ?"

OPTIND=1
getopts a o x -a
assert_eq "1 1" "$? $OPTIND" "a non-option operand ends the options"

f() {
    OPTIND=1
    r=""
    while getopts xy o "$@"; do r="$r$o"; done
    echo "$r"
}
assert_eq "xyx" "$(f -xy -x)" "getopts over function arguments"

finish_tests
