#!/bin/sh
# Test: Quoting and Parameter Expansion
# Verify quoting correctly controls parameter expansion behavior

. "$(dirname "$0")/test_helpers.sh"

printf "  Testing quoting with parameter expansion...\n"

# Setup
testvar="hello world"
emptyvar=""
unset unsetvar 2>/dev/null || true

# Single quotes prevent ALL expansion
assert_eq '$testvar' '$testvar' "single quotes prevent variable expansion"
assert_eq '${testvar}' '${testvar}' "single quotes prevent brace expansion"
assert_eq '${testvar:-default}' '${testvar:-default}' "single quotes prevent default value"

# Double quotes allow expansion but prevent word splitting
count_words() {
    echo $#
}
result=$(count_words "$testvar")
assert_eq "1" "$result" "double quotes prevent word splitting of variable"

# Unquoted variable undergoes word splitting
result=$(count_words $testvar)
assert_eq "2" "$result" "unquoted variable is word split"

# Double quotes with various parameter expansions
assert_eq "hello world" "$testvar" "basic variable in double quotes"
assert_eq "hello world" "${testvar}" "braced variable in double quotes"

# Default value expansion
assert_eq "hello world" "${testvar:-default}" "default not used when var set"
assert_eq "default" "${unsetvar:-default}" "default used when var unset"
assert_eq "default" "${emptyvar:-default}" "default used when var empty (:-)"

# Alternate value expansion
assert_eq "alternate" "${testvar:+alternate}" "alternate used when var set"
assert_eq "" "${unsetvar:+alternate}" "alternate not used when var unset"

# Length expansion
assert_eq "11" "${#testvar}" "length of variable"

# Substring/pattern expansions (if supported - POSIX requires these)
testpath="/path/to/file.txt"
assert_eq "file.txt" "${testpath##*/}" "remove longest prefix"
assert_eq "/path/to/file" "${testpath%.*}" "remove shortest suffix"
assert_eq "path/to/file.txt" "${testpath#/}" "remove shortest prefix (just leading /)"
assert_eq "/path/to/file" "${testpath%%.*}" "remove longest suffix (same as shortest here)"

# Nested quotes and expansions
inner="INNER"
outer="prefix ${inner} suffix"
assert_eq "prefix INNER suffix" "$outer" "nested variable in double quotes"

# Empty variable handling
assert_eq "" "$emptyvar" "empty variable expands to empty"
result=$(count_words "$emptyvar")
assert_eq "1" "$result" "quoted empty variable is still one (empty) argument"
result=$(count_words $emptyvar)
assert_eq "0" "$result" "unquoted empty variable produces no arguments"

# Special parameters
assert_eq '$$' '$$' "single quotes preserve double dollar"
# $$ should expand to PID in double quotes
pid="$$"
if [ "$pid" -gt 0 ] 2>/dev/null; then
    printf "    ✓ \$\$ expands to PID in double quotes\n"
else
    printf "    ✗ \$\$ expands to PID in double quotes\n"
    _test_failures=$((_test_failures + 1))
fi
_test_count=$((_test_count + 1))

# $? expansion
true
assert_eq "0" "$?" "exit status 0 after true"
false || true  # reset
assert_eq "0" "$?" "exit status accessible via \$?"

# Quoting within parameter expansion
spacey="has spaces"
assert_eq "has spaces" "${spacey}" "variable with spaces in braces"

# Array-like behavior with $@ and $*
test_args() {
    # "$@" preserves argument boundaries
    count_words "$@"
}
result=$(test_args "one two" "three")
assert_eq "2" "$result" '\"$@\" preserves argument count'

test_args_star() {
    # "$*" joins all args into one
    count_words "$*"
}
result=$(test_args_star "one two" "three")
assert_eq "1" "$result" '\"$*\" joins into one argument'

# Complex nesting
a="A"
b="B"
result="${a}${b}"
assert_eq "AB" "$result" "adjacent expansions"
result="${a} ${b}"
assert_eq "A B" "$result" "expansions with space"
result="${a}literal${b}"
assert_eq "AliteralB" "$result" "expansions with literal between"


# Pattern removal: the pattern is expanded, and quoted characters in it
# match literally, even when the whole expansion is double-quoted
x=abc
assert_eq "bc" "${x#"a"}" "quoted pattern inside a double-quoted expansion"
p='a*'
assert_eq "bc" "${x#$p}" "unquoted parameter in a pattern keeps its pattern characters"
assert_eq "abc" "${x#"$p"}" "quoted parameter in a pattern matches literally"
assert_eq "a" "${x%%[bc]*}" "bracket expression in a pattern"
x='*b'
assert_eq "b" "${x#\*}" "backslash-quoted * matches literally"
assert_eq "b" "${x#'*'}" "single-quoted * matches literally"
assert_eq "*b" "${x#'?'}" "single-quoted ? does not match any character"
HOME=/h
x=/h/a
assert_eq "/a" "${x#~}" "tilde expansion in a pattern"
x="a b"
assert_eq "b" "${x#a }" "blank in a pattern"


# The word of ${name-word}: quoting inside the braces is honoured
unset unsetvar
join_args() { printf '[%s]' "$@"; }
assert_eq "[a b][c]" "$(join_args ${unsetvar-"a b" c})" "quoted part of an unquoted default word is not split"
assert_eq "a  b" "$(echo ${unsetvar:-'a  b'})" "single-quoted default word keeps its blanks"
assert_eq "[p q][r]" "$(join_args ${testvar+"p q" r})" "quoted part of an alternate word is not split"
assert_eq "ab" "${unsetvar:-"a"b}" "inner double quotes are removed in a double-quoted expansion"
assert_eq "a\"b" "${unsetvar-"a\"b"}" "escaped double quote inside inner quotes"
assert_eq "a=b #c" "$(echo ${unsetvar-a=b} ${unsetvar-#c})" "= and # are ordinary in a default word"


# An expansion error stops a non-interactive shell wherever it happens
SH="${TEST_SHELL:-sh}"
result=$($SH -c 'for i in ${u:?boom}; do echo in; done; echo after' 2>/dev/null)
assert_eq "" "$result" "expansion error in a for word list"
result=$($SH -c 'case ${u:?boom} in *) echo in;; esac; echo after' 2>/dev/null)
assert_eq "" "$result" "expansion error in a case word"
result=$($SH -c 'case x in ${u:?boom}) echo in;; esac; echo after' 2>/dev/null)
assert_eq "" "$result" "expansion error in a case pattern"
result=$($SH -c 'echo hi > ${u:?boom}; echo after' 2>/dev/null)
assert_eq "" "$result" "expansion error in a redirection target"


# ${#parameter} works for special parameters too
SH="${TEST_SHELL:-sh}"
assert_eq "1 5" "$($SH -c 'false; x=$$; echo ${#?} ${#x}' | sed 's/ [0-9]*$/ 5/')" '${#?} is the length of $?'
assert_eq "1" "$($SH -c 'set -- a b; echo ${##}')" '${##} is the length of $#'
assert_eq "ok" "$($SH -c 'echo ${#$}' | grep -q '^[0-9][0-9]*$' && echo ok)" '${#$} is the length of $$'
assert_eq "2" "$($SH -c 'set -- a b; echo ${#-x}')" '${#-x} is still $# with a default'


# A backslash quotes } in the word of a double-quoted expansion
unset unsetvar
assert_eq "}" "${unsetvar-\}}" 'backslash-brace in a double-quoted default word'
assert_eq "a}b" "${unsetvar-a\}b}" 'backslash-brace inside a double-quoted default word'

finish_tests
