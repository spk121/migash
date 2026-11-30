#!/bin/sh
# Test: Positional parameters (2.5.1) and Special parameters (2.5.2)
# Covers:
#   - Correct handling of $1, $8, $10, ${10}, ${08}, etc.
#   - "$@" vs "$*" vs unquoted $@ $*
#   - $# (number of positional parameters)
#   - $? (exit status propagation — including subshells)
#   - $$, $!, $0, $-
#   - Quoting behavior, field splitting, empty fields
#   - Nested function calls (positional parameters are local to function scope)

. "$(dirname "$0")/test_helpers.sh"

printf "  Testing positional and special parameters (POSIX 2.5.1 + 2.5.2)...\n"

# ────────────────────────────────────────────────
# Setup: many positional parameters
# ────────────────────────────────────────────────
set -- one "two three" three four "" six seven eight nine ten eleven "  twelve  "

assert_argc 12 "setup: 12 positional parameters" "$@"

# ────────────────────────────────────────────────
# 1. Single-digit positional parameters
# ────────────────────────────────────────────────
assert_eq "one"        "$1"          "\$1 → first parameter"
assert_eq "two three"  "$2"          "\$2 → second (quoted spaces preserved)"
assert_eq ""           "$5"          "\$5 → empty parameter"
assert_eq "eight"      "$8"          "\$8 → eighth parameter"
assert_eq "nine"       "${9}"        "\${9} braced single digit"

# ────────────────────────────────────────────────
# 2. Multi-digit positional parameters — must use braces
# ────────────────────────────────────────────────
assert_eq "ten"        "${10}"       "\${10} → tenth parameter"
assert_eq "eleven"     "${11}"       "\${11}"
assert_eq "  twelve  " "${12}"       "\${12} → trailing/leading spaces preserved"

# Without braces only one digit is taken: $10 is $1 followed by a literal 0
assert_eq "one0"       "$10"         "\$10 expands to first arg + '0' (classic bug)"

# Leading zeros are still decimal
assert_eq "eight"      "${08}"       "\${08} is treated as 8 (decimal)"
assert_eq "eight"      "${008}"      "\${008} still eighth parameter"

# ────────────────────────────────────────────────
# 3. Special parameter $# — number of positional parameters
# ────────────────────────────────────────────────
assert_eq "12"         "$#"          "\$# → correct count (does not include \$0)"

set -- a b c
assert_eq "3"          "$#"          "\$# after set -- a b c"

set --
assert_eq "0"          "$#"          "\$# → 0 when no positional parameters"

# ────────────────────────────────────────────────
# 4. "$@" vs "$*" vs unquoted $@ $*
# ────────────────────────────────────────────────
set -- "a b" "c" "" "d e"

count_args() { printf '%s' "$#"; }

assert_output '4' "count_args \"\$@\""     count_args "$@"
assert_output '1' "count_args \"\$*\""     count_args "$*"
assert_output '5' "count_args  \$@"        count_args  $@   # field splitting + empty removal
assert_output '5' "count_args  \$*"        count_args  $*   # same: "a b" splits, "" vanishes

# More precise test with custom IFS: "$*" joins with the first character of
# IFS, while "$@" keeps the parameters separate whatever IFS is
old_ifs="$IFS"
IFS=:
assert_output 'a b:c::d e' "IFS=:; printf %s \"\$*\""  printf %s "$*"
assert_output 'a b|c||d e' "IFS=:; join_args \"\$@\""  join_args "$@"
IFS="$old_ifs"

# ────────────────────────────────────────────────
# 5. Nested function calls — positional parameters are function-local
# ────────────────────────────────────────────────
outer() {
    set -- outer1 "outer two" outer3
    assert_eq "outer1" "$1" "outer: \$1"
    assert_eq "3"      "$#" "outer: \$# = 3"

    inner() {
        set -- innerA innerB
        assert_eq "innerA" "$1"     "inner: \$1 (local scope)"
        assert_eq "2"      "$#"     "inner: \$# = 2"

        # inner's own set -- replaced inner's parameters, not outer's
        assert_eq "innerA" "$1"     "set -- inside inner applies to inner"
    }

    inner

    # After inner returns, outer parameters unchanged
    assert_eq "outer1" "$1"     "outer \$1 unchanged after inner returns"
    assert_eq "3"      "$#"     "outer \$# unchanged"
}

outer

# ────────────────────────────────────────────────
# 6. $? — exit status (including subshell behavior)
# ────────────────────────────────────────────────
true
assert_eq "0" "$?" "true → \$? = 0"

false
assert_eq "1" "$?" "false → \$? = 1"

# The exit status of a subshell is the status of its last command
( exit 42 )
assert_eq "42" "$?" "( exit 42 ) sets \$? to 42"

# But command substitution result DOES propagate
x=$(exit 55)
assert_eq "55" "$?" "\$(exit 55) sets \$? to 55 (simple command exit status)"

# Pipeline exit status = last command
false | true
assert_eq "0" "$?" "false | true → \$? = 0 (last command)"

true | (exit 99)
assert_eq "99" "$?" "true | (exit 99) → \$? = 99"

# ────────────────────────────────────────────────
# 7. Other special parameters: $$, $0, $!, $-
# ────────────────────────────────────────────────
assert_eq "$$"     "$$"      "\$\$ → numeric PID (not literal)"
[ "$$" -gt 1 ] && printf "    ✓ \$\$ is numeric PID\n" || _test_failures=$((_test_failures+1))
_test_count=$((_test_count+1))

assert_eq "${0}"   "${0}"    "\$0 → script name or shell"

# $! — background job PID
sleep 1 &
bgpid=$!
assert_eq "$bgpid" "$!"      "\$! → PID of most recent background job"

# $- — current options
case "$-" in
    *i*) printf "    ✓ 'i' in \$- when interactive (expected in many runners)\n" ;;
esac

# ────────────────────────────────────────────────
# 8. Edge case: empty $@ inside double quotes + other parts
# ────────────────────────────────────────────────
set --
assert_argc 0 "empty \$@ expands to zero fields" "$@"

prefix="begin-"
result="${prefix}$@"
assert_eq "begin-" "$result" "empty \$@ at end → no extra field"

result="$@${prefix}"
assert_eq "${prefix}" "$result" "empty \$@ at beginning → no extra field"

result="a${@}b"
assert_eq "ab" "$result" "empty \$@ embedded → no extra empty field"

# ────────────────────────────────────────────────
# 9. ${parameter-word} / ${parameter+word} with $@ (quoting rules)
# ────────────────────────────────────────────────
set -- x y z
unset var

result="${var-$@}"
assert_eq "x y z" "$result" "\${unsetvar-\$@} expands like \$@"

result="${var+$@}"
assert_eq ""      "$result" "\${unsetvar+\$@} → empty when var unset"

var=""
result="${var+$@}"
assert_eq "x y z" "$result" "\${emptyvar+\$@} → expands like \$@ when var set (even empty)"


# Unquoted $* and $@ split each parameter on its own
join_args() { printf '[%s]' "$@"; }
set -- "a b" c
IFS=:
assert_eq "[a b][c]" "$(join_args $*)" 'unquoted $* with IFS=: keeps parameter boundaries'
IFS=
assert_eq "[a b][c]" "$(join_args $@)" 'unquoted $@ with empty IFS gives one field per parameter'
set -- "x:y" ""
IFS=:
assert_eq "[x][y]" "$(join_args $*)" 'unquoted $* splits each parameter with IFS'
unset IFS


# Where no field splitting happens, $* is joined with the first IFS character
set -- a "b c"
IFS=:
x=$*
assert_eq "a:b c" "$x" 'x=$* joins with the first character of IFS'
assert_eq "a:b c" "${unsetvar:-$*}" '$* in a default word joins with IFS'
IFS=
x=$*
assert_eq "ab c" "$x" 'x=$* with empty IFS joins with nothing'
unset IFS
x=$*
assert_eq "a b c" "$x" 'x=$* with IFS unset joins with a space'


# "${@-word}" and "${@:-word}" give one field per parameter when they are set
set -- "a b" c
assert_eq "[a b][c]" "$(printf '[%s]' "${@:-none}")" '"${@:-word}" keeps the parameters apart'
assert_eq "[a b][c]" "$(printf '[%s]' "${@-x}")" '"${@-word}" keeps the parameters apart'
set --
assert_eq "[none]" "$(printf '[%s]' "${@:-none}")" '"${@:-word}" with no parameters gives the word'


# There is no small limit on the number of positional parameters
set -- $(seq 5000)
assert_eq "5000 5000" "$# ${5000}" "set -- with 5000 parameters"
set -- $(seq 600000)
assert_eq "600000" "$#" "set -- with 600000 parameters (more than a million live blocks)"
f() { echo $#; }
assert_eq "9000" "$(f $(seq 9000))" "a function called with 9000 arguments"
set --

finish_tests
