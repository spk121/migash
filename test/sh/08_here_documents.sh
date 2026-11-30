#!/bin/sh
# Test: Quoting and Here-Documents (POSIX 2.7.4)
# Verify quoting correctly controls here-document behavior

. "$(dirname "$0")/test_helpers.sh"

printf "  Testing quoting with here-documents...\n"

# Basic here-document (with expansion)
var="EXPANDED"
result=$(cat <<EOF
hello $var world
EOF
)
assert_eq "hello EXPANDED world" "$result" "here-doc expands variables"

# Command substitution in here-doc
result=$(cat <<EOF
value: $(echo computed)
EOF
)
assert_eq "value: computed" "$result" "here-doc expands command substitution"

# Arithmetic in here-doc
result=$(cat <<EOF
sum: $((2+2))
EOF
)
assert_eq "sum: 4" "$result" "here-doc expands arithmetic"

# Quoted delimiter prevents ALL expansion
var="SHOULD_NOT_EXPAND"
result=$(cat <<'EOF'
hello $var world
$(echo cmd)
$((1+1))
EOF
)
expected='hello $var world
$(echo cmd)
$((1+1))'
assert_eq "$expected" "$result" "single-quoted delimiter prevents expansion"

# Double-quoted delimiter also prevents expansion
result=$(cat <<"EOF"
hello $var world
EOF
)
assert_eq 'hello $var world' "$result" "double-quoted delimiter prevents expansion"

# Partially quoted delimiter prevents expansion
result=$(cat <<EO"F"
hello $var world
EOF
)
assert_eq 'hello $var world' "$result" "partially quoted delimiter prevents expansion"

# Backslash-quoted delimiter prevents expansion
result=$(cat <<\EOF
hello $var world
EOF
)
assert_eq 'hello $var world' "$result" "backslash-quoted delimiter prevents expansion"

# Tab stripping with <<- (real tabs before delimiter and content; <<- strips
# tabs only, so this file must keep them: do not run tools/clean_files.sh on it)
result=$(cat <<-EOF
	indented line
	EOF
)
assert_eq "indented line" "$result" "<<- strips leading tabs"

# <<- with quoted delimiter
result=$(cat <<-'EOF'
	$var not expanded
	EOF
)
assert_eq '$var not expanded' "$result" "<<- with quoted delimiter"

# Special characters preserved in here-doc
result=$(cat <<EOF
pipe: |
amp: &
semi: ;
lt: <
gt: >
EOF
)
expected='pipe: |
amp: &
semi: ;
lt: <
gt: >'
assert_eq "$expected" "$result" "special chars preserved in here-doc"

# Backslash in here-doc (unquoted delimiter)
# Backslash escapes: $ ` \ newline
result=$(cat <<EOF
dollar: \$var
backtick: \`echo\`
backslash: \\
newline-escape: hello\
world
EOF
)
expected='dollar: $var
backtick: `echo`
backslash: \
newline-escape: helloworld'
assert_eq "$expected" "$result" "backslash escapes in unquoted here-doc"

# Backslash in here-doc (quoted delimiter) - literal
result=$(cat <<'EOF'
dollar: \$var
backslash: \\
EOF
)
expected='dollar: \$var
backslash: \\'
assert_eq "$expected" "$result" "backslash literal in quoted here-doc"

# Empty here-document
result=$(cat <<EOF
EOF
)
assert_eq "" "$result" "empty here-doc"

# Multiple here-documents in sequence
result=$(cat <<EOF1; cat <<EOF2
first
EOF1
second
EOF2
)
expected="first
second"
assert_eq "$expected" "$result" "multiple here-docs in sequence"

# Here-doc as input to command with arguments
result=$(tr 'a-z' 'A-Z' <<EOF
hello world
EOF
)
assert_eq "HELLO WORLD" "$result" "here-doc as command input"

# Nested quotes inside here-doc content
result=$(cat <<EOF
He said "hello"
It's working
EOF
)
expected="He said \"hello\"
It's working"
assert_eq "$expected" "$result" "quotes inside here-doc content"

# Variable assignment from here-doc
var=$(cat <<EOF
assigned value
EOF
)
assert_eq "assigned value" "$var" "variable from here-doc"


# Only a whole line ends a here-document, not a line ending in the delimiter
result=$(cat <<EOF
line ending in EOF
EOF
)
assert_eq "line ending in EOF" "$result" "delimiter text at the end of a body line"
result=$(cat <<-EOF
	tabbed EOF
	EOF
)
assert_eq "tabbed EOF" "$result" "delimiter text at the end of a <<- body line"


# A here-document on a descriptor other than 0
result=$(cat 3<<EOF <&3
on fd 3
EOF
)
assert_eq "on fd 3" "$result" "here-document on fd 3 read through <&3"
result=$(sh -c 'cat <&3' 3<<EOF
child
EOF
)
assert_eq "child" "$result" "here-document on fd 3 passed to a child process"

# Words after a here-document operator on the same line are tokenized as
# usual even when the shell reads its input a line at a time (a script file):
# "a=$x" after the command name is an argument, not an assignment
SH="${TEST_SHELL:-sh}"
HD_SCRIPT="${TMPDIR:-/tmp}/hd_line_$$.sh"
printf '%s\n' 'x=1' 'cat <<EOF; echo a=$x st=$?' 'body' 'EOF' > "$HD_SCRIPT"
result=$($SH "$HD_SCRIPT" 2>&1)
assert_eq "body
a=1 st=0" "$result" "an assignment-like argument after a here-document on the same line"
# A here-document on its own line inside a compound command, closed on the
# next line (read from a script file and from -c)
printf '%s\n' 'f() {' 'cat <<EOF' 'fn body' 'EOF' '}' 'f' 'if true; then' 'cat <<EOF' 'if body' 'EOF' 'fi' > "$HD_SCRIPT"
result=$($SH "$HD_SCRIPT" 2>&1)
assert_eq "fn body
if body" "$result" "here-document as the last command of a compound command (script)"
result=$($SH -c "$(cat "$HD_SCRIPT")" 2>&1)
assert_eq "fn body
if body" "$result" "here-document as the last command of a compound command (-c)"
rm -f "$HD_SCRIPT"

# A quoted ")" inside a command substitution in a here-document body does
# not end the substitution
result=$(cat <<EOF
$(echo "a)b") $(echo 'c)d') "q"
EOF
)
assert_eq 'a)b c)d "q"' "$result" "quoted ) inside \$( ) in a here-document"

# With an unquoted delimiter a backslash-newline joins two body lines before
# the delimiter is looked for: the joined line "xEOF" is not the delimiter
result=$(cat <<EOF
x\
EOF
EOF
)
assert_eq "xEOF" "$result" "a line joined by backslash-newline is not the delimiter"
result=$(cat <<EOF
x\\
EOF
)
assert_eq 'x\' "$result" "an escaped backslash at the end of a line does not join it"

# A here-document that reaches the end of the input without its delimiter
# ends there, and its command runs (as in dash and bash, which also warns)
HD_EOF="${TMPDIR:-/tmp}/hd_eof_$$.sh"
printf '%s\n' 'cat <<EOF; echo after' 'body' > "$HD_EOF"
result=$($SH "$HD_EOF" 2>/dev/null; echo "st=$?")
assert_eq "body
after
st=0" "$result" "a here-document ended by end of file (script)"
result=$($SH -c 'cat <<EOF
c body' 2>/dev/null; echo "st=$?")
case $result in "c body"*"st=0") r=ok ;; *) r="$result" ;; esac
assert_eq "ok" "$r" "a here-document ended by end of file (-c)"
rm -f "$HD_EOF"

# A delimiter word continued on the next line by backslash-newline
printf '%s\n' 'cat <<E\' 'OF' 'continued delimiter' 'EOF' 'echo after' > "${TMPDIR:-/tmp}/hd_cont_$$.sh"
result=$($SH "${TMPDIR:-/tmp}/hd_cont_$$.sh" 2>&1)
assert_eq "continued delimiter
after" "$result" "a here-document delimiter continued by backslash-newline"
rm -f "${TMPDIR:-/tmp}/hd_cont_$$.sh"

# An unterminated ${ in a here-document body is an error, not literal text
result=$($SH -c 'cat <<EOF
${x
EOF
echo "st=$?"' 2>/dev/null)
case $result in *'${x'*|st=0) r=bad ;; *) r=ok ;; esac
assert_eq "ok" "$r" "an unterminated \${ in a here-document body is an error"

# The operator may follow a word with no blank between them
result=$(cat<<EOF
no blank
EOF
)
assert_eq "no blank" "$result" "a here-document operator right after the command name"
result=$(SH="${TEST_SHELL:-sh}"; printf 'cat "a"<<E 2>/dev/null; echo "st=$?"\nbody\nE\n' | $SH)
assert_eq "st=1" "$result" "a here-document operator right after a quoted word"

finish_tests
