#!/bin/sh
# Test: Quoting Prevents Reserved Word Recognition
# POSIX 2.2: "prevent reserved words from being recognized as such"
# Tests that reserved words work as reserved words when unquoted,
# and demonstrates various quoting contexts.

. "$(dirname "$0")/test_helpers.sh"

printf "  Testing reserved word recognition...\n"

# -----------------------------
# 1. Test unquoted reserved words work as expected
# -----------------------------

# if/then/else/fi
if true; then
    result="if_works"
else
    result="if_fails"
fi
assert_eq "if_works" "$result" "unquoted 'if' works as reserved word"

# for/do/done
result=""
for item in a b c; do
    result="${result}${item}"
done
assert_eq "abc" "$result" "unquoted 'for/do/done' works as reserved words"

# while/do/done
count=0
result=""
while [ "$count" -lt 3 ]; do
    result="${result}${count}"
    count=$((count + 1))
done
assert_eq "012" "$result" "unquoted 'while' works as reserved word"

# until/do/done
count=0
result=""
until [ "$count" -ge 3 ]; do
    result="${result}${count}"
    count=$((count + 1))
done
assert_eq "012" "$result" "unquoted 'until' works as reserved word"

# case/in/esac
value="match"
case "$value" in
    match)
        result="case_matched"
        ;;
    *)
        result="no_match"
        ;;
esac
assert_eq "case_matched" "$result" "unquoted 'case/in/esac' works as reserved words"

# elif
if false; then
    result="wrong"
elif true; then
    result="elif_works"
else
    result="else_ran"
fi
assert_eq "elif_works" "$result" "unquoted 'elif' works as reserved word"

# -----------------------------
# 2. Test quoted reserved words as variable values
# -----------------------------

# Double quotes
result="if"
assert_eq "if" "$result" "double-quoted 'if' is literal string"

result="then"
assert_eq "then" "$result" "double-quoted 'then' is literal string"

result="else"
assert_eq "else" "$result" "double-quoted 'else' is literal string"

result="fi"
assert_eq "fi" "$result" "double-quoted 'fi' is literal string"

result="for"
assert_eq "for" "$result" "double-quoted 'for' is literal string"

result="while"
assert_eq "while" "$result" "double-quoted 'while' is literal string"

result="case"
assert_eq "case" "$result" "double-quoted 'case' is literal string"

result="in"
assert_eq "in" "$result" "double-quoted 'in' is literal string"

# Single quotes
result='if'
assert_eq "if" "$result" "single-quoted 'if' is literal string"

result='for'
assert_eq "for" "$result" "single-quoted 'for' is literal string"

result='while'
assert_eq "while" "$result" "single-quoted 'while' is literal string"

# -----------------------------
# 3. Test case patterns can match reserved words
# -----------------------------

word="if"
case "$word" in
    if)
        result="matched_if"
        ;;
    *)
        result="no_match"
        ;;
esac
assert_eq "matched_if" "$result" "quoted 'if' matches in case pattern"

word="for"
case "$word" in
    for)
        result="matched_for"
        ;;
    *)
        result="no_match"
        ;;
esac
assert_eq "matched_for" "$result" "quoted 'for' matches in case pattern"

word="while"
case "$word" in
    while)
        result="matched_while"
        ;;
    *)
        result="no_match"
        ;;
esac
assert_eq "matched_while" "$result" "quoted 'while' matches in case pattern"

# -----------------------------
# 4. Test reserved words in variable expansion
# -----------------------------

if_var="if_value"
for_var="for_value"
while_var="while_value"

assert_eq "if_value" "$if_var" "variable named 'if_var' with reserved word prefix"
assert_eq "for_value" "$for_var" "variable named 'for_var' with reserved word prefix"
assert_eq "while_value" "$while_var" "variable named 'while_var' with reserved word prefix"

# -----------------------------
# 5. Test parameter expansion with reserved word values
# -----------------------------

word="if"
assert_eq "if" "$word" "variable containing reserved word 'if'"

word="for"
assert_eq "for" "$word" "variable containing reserved word 'for'"

word="case"
assert_eq "case" "$word" "variable containing reserved word 'case'"

# Default value containing reserved word
unset notset
result="${notset:-if}"
assert_eq "if" "$result" "parameter expansion default value 'if'"

result="${notset:-for}"
assert_eq "for" "$result" "parameter expansion default value 'for'"

# -----------------------------
# 6. Test loop variable named after reserved word (should work)
# -----------------------------

result=""
for if in 1 2 3; do
    result="${result}${if}"
done
assert_eq "123" "$result" "loop variable named 'if' works"

result=""
for case in a b c; do
    result="${result}${case}"
done
assert_eq "abc" "$result" "loop variable named 'case' works"

# -----------------------------
# 7. Test that reserved words work in string contexts
# -----------------------------

# Reserved words as part of longer strings
result="prefix_if_suffix"
assert_eq "prefix_if_suffix" "$result" "reserved word 'if' within string"

result="start_for_end"
assert_eq "start_for_end" "$result" "reserved word 'for' within string"

# Reserved words after assignments
result="assigned"
var=if
assert_eq "if" "$var" "reserved word 'if' as assignment value"

var=for
assert_eq "for" "$var" "reserved word 'for' as assignment value"

var=while
assert_eq "while" "$var" "reserved word 'while' as assignment value"


# break N and continue N leave N enclosing loops
result=$(for i in 1 2; do for j in a b; do break 2; done; echo "no$i"; done; echo out)
assert_eq "out" "$result" "break 2 leaves both for loops"
result=$(for i in 1 2; do while :; do break 2; done; echo no; done; echo out)
assert_eq "out" "$result" "break 2 leaves a while loop and a for loop"
result=$(for i in 1 2; do for j in a b; do printf '%s' "$i$j "; continue 2; done; echo no; done; echo out)
assert_eq "1a 2a out" "$result" "continue 2 resumes the outer loop"
result=$(for i in 1 2; do for j in a; do for k in x; do break 3; done; done; done; echo out)
assert_eq "out" "$result" "break 3 leaves three loops"
result=$(for i in 1 2; do break 5; done; echo out)
assert_eq "out" "$result" "break with a count above the nesting leaves the outermost loop"
f() { for k in 1; do break 3; done; echo inf; }
result=$(for i in 1; do f; echo after; done)
assert_eq "inf
after" "$result" "break in a function does not leave the caller's loops"


# break, continue and return run through eval act on the enclosing context
result=$(for i in 1 2; do eval break; echo no; done; echo out)
assert_eq "out" "$result" "eval break leaves the loop"
result=$(for i in 1 2; do for j in a; do eval "break 2"; done; echo no; done; echo out)
assert_eq "out" "$result" "eval 'break 2' leaves two loops"
result=$(for i in 1 2; do eval 'printf %s $i; continue'; echo no; done)
assert_eq "12" "$result" "eval continue resumes the loop"
f() { eval "return 3"; echo no; }
result=$(f; echo $?)
assert_eq "3" "$result" "eval return returns from the function"


# A for loop cannot assign a readonly variable
SH="${TEST_SHELL:-sh}"
result=$($SH -c 'readonly ro=1; for ro in a; do echo body; done; echo continued' 2>/dev/null)
assert_eq "" "$result" "for over a readonly variable is a shell error"


# break and continue outside a loop do nothing (the script goes on)
result=$($SH -c 'break; echo after-break; continue; echo after-continue' 2>/dev/null)
assert_eq "after-break
after-continue" "$result" "break and continue outside a loop do not end the script"

# A reserved word is recognized right after the word that ends a compound
# command, so nested compound commands can close back to back
result=$({ { echo a; } }; if true; then { echo b; } fi; for i in c; do { echo $i; } done
case d in d) { echo d; } esac; f() { { echo e; } }; f)
assert_eq "a
b
c
d
e" "$result" "a reserved word may follow }, fi, done or esac"
result=$({ if true; then echo f; fi }; { while false; do :; done }; { case x in x) echo g;; esac })
assert_eq "f
g" "$result" "} may follow fi, done or esac"

# elif chains, with and without else
x=3
result=$(if false; then :; elif [ "$x" = 3 ]; then echo first; fi
if false; then :; elif false; then :; elif [ "$x" = 3 ]; then echo third; fi
if false; then :; elif false; then :; else echo else; fi)
assert_eq "first
third
else" "$result" "elif runs the branch whose condition holds"

finish_tests
