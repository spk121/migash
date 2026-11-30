#!/bin/sh
# Test: a built-in utility whose output cannot be written (standard output
# closed) reports the error and exits with a non-zero status, and the shell
# carries on, as in dash and bash (XCU 1.4, "CONSEQUENCES OF ERRORS").
#
# Notes:
#   - Each case runs in its own shell so that state such as traps and aliases
#     does not leak between cases.

. "$(dirname "$0")/test_helpers.sh"

printf "  Testing write errors in built-in utilities...\n"

SH="${TEST_SHELL:-sh}"

check() {
    # $1: setup commands, $2: the command whose output is discarded
    result=$($SH -c "$1
$2 >&-
st=\$?
echo after
exit \$st" 2>/dev/null)
    st=$?
    [ "$st" -ne 0 ] && st=nonzero
    assert_eq "after nonzero" "$result $st" "$2 fails when standard output is closed"
}

check ':' 'echo hi'
check ':' 'printf x'
check ':' 'pwd'
check "trap 'echo x' INT" 'trap'
check 'alias a=b' 'alias'
check ':' 'set'
check ':' 'export -p'
check ':' 'times'
check ':' 'umask'
check ':' 'type ls'
check 'hash ls' 'hash'
check 'cd /' 'cd -'

finish_tests
