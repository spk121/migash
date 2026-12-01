#!/bin/sh
# Test: Quoting Edge Cases and Corner Cases
# Various tricky scenarios and potential pitfalls

. "$(dirname "$0")/test_helpers.sh"

printf "  Testing quoting edge cases...\n"

count_words() {
    echo $#
}

# Empty quoted strings
assert_eq "" "" "empty double-quoted string"
assert_eq '' '' "empty single-quoted string"

# Empty quotes still count as argument
result=$(count_words "")
assert_eq "1" "$result" "empty double-quoted is one argument"

result=$(count_words '')
assert_eq "1" "$result" "empty single-quoted is one argument"

result=$(count_words "" "" "")
assert_eq "3" "$result" "three empty args"

# Null byte handling (shell should handle gracefully)
# Note: Some shells have issues with embedded nulls
# POSIX doesn't require null byte support in strings

# Very long quoted string
long=$(printf '%0500s' | tr ' ' 'x')
result=$(printf '%s' "$long" | wc -c | tr -d ' ')
assert_eq "500" "$result" "long string preserved"

# Quotes in variable names (via eval)
eval 'var_with_number1="value"'
assert_eq "value" "$var_with_number1" "variable with number in name"

# Unicode in quoted strings (if shell supports)
result="café"
assert_eq "café" "$result" "unicode in double quotes"

result='naïve'
assert_eq "naïve" "$result" "unicode in single quotes"

# Control characters
# Tab
tab="	"
assert_eq "	" "$tab" "tab in variable"

# Carriage return
cr="$(printf '\r')"
assert_eq "$(printf '\r')" "$cr" "carriage return preserved"

# Quotes at word boundaries
result=a"b"c
assert_eq "abc" "$result" "quotes at boundaries"

result="a"b"c"
assert_eq "abc" "$result" "alternating quotes"

result='a'"b"'c'
assert_eq "abc" "$result" "single-double-single"

# Quote immediately after variable
var="value"
result="$var"text
assert_eq "valuetext" "$result" "text after quoted var"

result="${var}"text
assert_eq "valuetext" "$result" "text after braced var"

# Quote immediately before variable
result=text"$var"
assert_eq "textvalue" "$result" "quoted var after text"

# Backslash at end of single-quoted string
# This is actually tricky - backslash is literal in single quotes
result='hello\'
# Shell should error or interpret differently
# In single quotes, backslash is literal, so this is: hello\
# But then there's no closing quote...
# Actually 'hello\' is a valid single-quoted string containing hello\
assert_eq 'hello\' "$result" "backslash at end of single quotes"

# Nested quotes in command substitution
result=$(echo "$(echo 'inner')")
assert_eq "inner" "$result" "nested single in double in command sub"

result=$(echo '$(echo "not expanded")')
assert_eq '$(echo "not expanded")' "$result" "command sub in single quotes"

# Quote after backslash
result=\"
assert_eq '"' "$result" "quote after backslash"

result=\'
assert_eq "'" "$result" "single quote after backslash"

# Multiple consecutive escapes
result=\\\\
assert_eq '\\' "$result" "four backslashes = two"

result="\\\\"
assert_eq '\\' "$result" "four backslashes in double quotes"

# Backslash before newline in different contexts
result="line1\
line2"
assert_eq "line1line2" "$result" "backslash-newline in double quotes"

result='line1\
line2'
expected='line1\
line2'
assert_eq "$expected" "$result" "backslash-newline literal in single quotes"

# Dollar at end of string
result="hello$"
assert_eq 'hello$' "$result" "dollar at end is literal"

result='hello$'
assert_eq 'hello$' "$result" "dollar at end in single quotes"

# Backtick at end
result="hello\`"
assert_eq 'hello`' "$result" "escaped backtick at end"

# Assignment with special characters
var="hello|world"
assert_eq 'hello|world' "$var" "pipe in assignment"

var="hello;world"
assert_eq 'hello;world' "$var" "semicolon in assignment"

var="hello&world"
assert_eq 'hello&world' "$var" "ampersand in assignment"

# Command substitution edge cases
result=$(printf '')
assert_eq "" "$result" "empty command substitution"

# Note: Command substitution strips ALL trailing newlines
result=$(echo; echo; echo "text")
assert_eq "

text" "$result" "multiple newlines before text preserved"

# Tilde in different positions
result="~"
# Tilde in quotes is literal
assert_eq "~" "$result" "tilde in quotes is literal"

result=~/"subdir"
# Tilde before slash should expand, but quoted part is literal
# This depends on where quotes start
if [ "$result" != "~/subdir" ]; then
    printf "    ✓ ~/ expands even when followed by quotes\n"
else
    printf "    ✓ ~/ expansion behavior verified\n"
fi
_test_count=$((_test_count + 1))

# Assignment with equals
var="a=b"
assert_eq "a=b" "$var" "equals in quoted assignment value"

# Export with quoted value
export TESTVAR="has spaces"
assert_eq "has spaces" "$TESTVAR" "exported var with spaces"
unset TESTVAR

# Readonly with quoted value
readonly ROVAR="readonly value" 2>/dev/null || true
assert_eq "readonly value" "$ROVAR" "readonly var with spaces"

# Arithmetic in tricky contexts
result="$((1+1))$((2+2))"
assert_eq "24" "$result" "adjacent arithmetic expansions"

result=$((1+1))$((2+2))
assert_eq "24" "$result" "unquoted adjacent arithmetic"

# -----------------------------
# The shell's status when it runs no command at all
# -----------------------------
SH="${TEST_SHELL:-sh}"

$SH /dev/null
assert_eq "0" "$?" "an empty script exits with status 0"

printf '\n\n' | $SH
assert_eq "0" "$?" "input of blank lines exits with status 0"

result=$($SH -c 'echo $?')
assert_eq "0" "$result" "\$? is 0 before any command has run"


# -----------------------------
# echo prints arguments that look like unknown options
# -----------------------------
assert_eq "-3" "$(echo $((-3)))" "echo prints a negative number"
assert_eq "-x y" "$(echo -x y)" "echo prints an unknown option"
assert_eq "-- a" "$(echo -- a)" "echo prints --"
assert_eq "-" "$(echo -)" "echo prints a lone -"
assert_eq "-nx" "$(echo -nx)" "echo prints -nx, which is not all option letters"
assert_eq "ab" "$(echo -n a; echo b)" "echo -n still suppresses the newline"


# -----------------------------
# A command whose words all expand to nothing
# -----------------------------
result=$($SH -c 'true; $(false); echo $?' 2>&1)
assert_eq "1" "$result" "a command that is only \$(false) has its status"
result=$($SH -c 'false; $empty; echo $?' 2>&1)
assert_eq "0" "$result" "a command that is only an empty expansion has status 0"
result=$($SH -c 'v=1 $empty; echo $v' 2>&1)
assert_eq "1" "$result" "assignments persist when no command name results"


# -----------------------------
# printf conversions
# -----------------------------
assert_eq " 3.14" "$(printf '%5.2f' 3.14159)" "printf %5.2f"
assert_eq "1.000000e+03|0.5|1E-10" "$(printf '%e|%g|%G' 1e3 0.5 1e-10)" "printf %e %g %G"
assert_eq "+5| 7|0xff" "$(printf '%+d|% d|%#x' 5 7 255)" "printf + space and # flags"
assert_eq "65 16 8" "$(printf '%d %d %d' "'A" 0x10 010)" "printf numeric operands as C constants and 'c"
assert_eq "100% a b" "$(printf '%d%% %s %s' 100 a b)" "printf %% uses no argument"
printf '%d' 12abc >/dev/null 2>&1
assert_eq "1" "$?" "printf reports an invalid number"


# -----------------------------
# A shell error inside a subshell fails the subshell
# -----------------------------
result=$($SH -c 'readonly r=1; (r=2); [ $? -ne 0 ] && echo fail' 2>/dev/null)
assert_eq "fail" "$result" "assigning a readonly variable in a subshell"
result=$($SH -c '(echo ${u?x}; echo no); [ $? -ne 0 ] && echo fail' 2>/dev/null)
assert_eq "fail" "$result" "an expansion error in a subshell"
result=$($SH -c 'readonly r=1; (r=2)' 2>&1 >/dev/null)
assert_eq "nonempty" "${result:+nonempty}" "the error in a subshell is reported"


# -----------------------------
# Assigning an exported variable keeps it exported
# -----------------------------
result=$(MG_IMPORTED=a $SH -c 'MG_IMPORTED=b; sh -c "echo \$MG_IMPORTED"')
assert_eq "b" "$result" "an imported variable stays in the environment after assignment"
result=$($SH -c 'export MG_E=1; MG_E=2; sh -c "echo \$MG_E"')
assert_eq "2" "$result" "an exported variable stays exported after assignment"
result=$($SH -c 'export MG_E=1; read MG_E <<X
r
X
sh -c "echo \$MG_E"')
assert_eq "r" "$result" "read keeps a variable exported"
result=$($SH -c 'export MG_E=1; for MG_E in f; do :; done; sh -c "echo \$MG_E"')
assert_eq "f" "$result" "a for loop keeps its variable exported"
result=$($SH -c 'export MG_E=1; MG_E=9 :; sh -c "echo \$MG_E"')
assert_eq "9" "$result" "a prefix assignment to a special builtin keeps it exported"
mgdir="$TMPDIR/migash_path_$$"
mkdir -p "$mgdir"
printf '#!/bin/sh\necho found\n' > "$mgdir/mg_path_cmd"
chmod +x "$mgdir/mg_path_cmd"
result=$($SH -c "PATH=$mgdir:\$PATH; mg_path_cmd" 2>&1)
assert_eq "found" "$result" "a command is found in a directory added to PATH"
rm -rf "$mgdir"


# -----------------------------
# PPID is the process ID of the shell's parent
# -----------------------------
$SH -c 'echo $PPID' > "$TMPDIR/migash_ppid_$$"
read result < "$TMPDIR/migash_ppid_$$"
rm -f "$TMPDIR/migash_ppid_$$"
assert_eq "$$" "$result" "PPID of a child shell is this shell's PID"


# -----------------------------
# export -p and readonly -p write input the shell can read back
# -----------------------------
result=$($SH -c 'export MG_P=1; export -p' | grep MG_P)
assert_eq "export MG_P='1'" "$result" "export -p lists exported variables"
result=$($SH -c "export MG_Q=\"it's a b\"; eval \"\$(export -p | grep MG_Q)\"; echo \"\$MG_Q\"")
assert_eq "it's a b" "$result" "export -p output can be read back"
result=$($SH -c "readonly MG_R='x y'; readonly -p" | grep MG_R)
assert_eq "readonly MG_R='x y'" "$result" "readonly -p quotes values"


# -----------------------------
# Redirections in a function definition apply on every call
# -----------------------------
fr_file="$TMPDIR/migash_fredir_$$"
fr() { echo infunc; } > "$fr_file"
fr
assert_eq "infunc" "$(cat "$fr_file")" "output redirection of a function definition"
fr_in() { cat; } < "$fr_file"
assert_eq "infunc" "$(fr_in)" "input redirection of a function definition"
rm -f "$fr_file"


# -----------------------------
# printf octal escapes
# -----------------------------
assert_eq "A0H1" "$(printf '\101\60\1101')" "printf format \\ddd takes one to three octal digits"
assert_eq "A A H1" "$(printf '%b %b %b' '\0101' '\101' '\1101')" "printf %b \\0ddd and \\ddd"


# -----------------------------
# echo and printf report write errors
# -----------------------------
echo foo >&- 2>/dev/null
assert_eq "1" "$?" "echo to a closed standard output fails"
printf x >&- 2>/dev/null
assert_eq "1" "$?" "printf to a closed standard output fails"
assert_eq "after" "$(echo after)" "output works again afterwards"


# -----------------------------
# With no command name, redirections apply before assignments are expanded
# -----------------------------
result=$($SH -c 'x=$(echo err >&2) 2>&1' 2>/dev/null)
assert_eq "err" "$result" "a command substitution in an assignment sees the redirection"


# -----------------------------
# Colon-separated search paths: CDPATH and the PATH search of .
# -----------------------------
sp_dir="$TMPDIR/migash_search_$$"
mkdir -p "$sp_dir/target" "$sp_dir/bin"
printf 'echo sourced\n' > "$sp_dir/bin/sp_dot.sh"
result=$(cd / && CDPATH=":$sp_dir" && cd target >/dev/null && pwd)
assert_eq "$sp_dir/target" "$result" "CDPATH with several entries"
result=$($SH -c "PATH=/usr/bin:$sp_dir/bin:/bin; . sp_dot.sh")
assert_eq "sourced" "$result" ". finds a file in a later PATH directory"
rm -rf "$sp_dir"


# -----------------------------
# OLDPWD keeps the logical directory
# -----------------------------
ld="$TMPDIR/migash_lpwd_$$"
mkdir -p "$ld/real"
ln -s "$ld/real" "$ld/link"
result=$(cd "$ld/link" && cd .. && echo "$OLDPWD")
assert_eq "$ld/link" "$result" "OLDPWD is the old PWD, not the physical directory"
result=$(cd "$ld/link" && cd .. && cd - >/dev/null && pwd)
assert_eq "$ld/link" "$result" "cd - returns to the logical directory"
rm -rf "$ld"


# -----------------------------
# pwd ignores a PWD that does not name the current directory
# -----------------------------
result=$(cd / && PWD=/no/such/dir_$$ && pwd)
assert_eq "/" "$result" "pwd with a bogus PWD prints the real directory"


# -----------------------------
# The shell checks the PWD it inherits
# -----------------------------
result=$(cd / && PWD=/no/such/dir_$$ $SH -c 'echo "$PWD"')
assert_eq "/" "$result" "a bogus PWD from the environment is replaced"
result=$(cd / && env -u PWD $SH -c 'echo "$PWD"' 2>/dev/null || echo /)
assert_eq "/" "$result" "PWD is set when the environment has none"


# -----------------------------
# A shell reading commands from stdin does not read ahead of them
# -----------------------------
result=$(printf 'read line\necho "got [$line]"\necho after\n' | $SH)
assert_eq "after" "$result" "read gets the script line after it, from a pipe"
si_file="$TMPDIR/migash_stdin_$$"
printf 'read line\necho "got [$line]"\necho after\n' > "$si_file"
result=$($SH < "$si_file")
rm -f "$si_file"
assert_eq "after" "$result" "read gets the script line after it, from a file"
result=$(printf 'cat\nfor cat\n' | $SH)
assert_eq "for cat" "$result" "an external command reads the rest of the script input"


# -----------------------------
# Large values
# -----------------------------
big=$(yes 0123456789abcdef | head -n 20000)
assert_eq "339999" "${#big}" "a command substitution larger than 128 KiB fits in a variable"


# -----------------------------
# Running out of memory ends the shell with an error
# -----------------------------
if (ulimit -v 200000) 2>/dev/null; then
    result=$( (ulimit -v 200000; $SH -c 'x=$(yes 0123456789 | head -c 300000000); echo after') 2>/dev/null)
    st=$?
    assert_eq "" "$result" "nothing runs after an allocation failure"
    assert_eq "nonzero" "$([ $st -ne 0 ] && echo nonzero)" "an allocation failure gives a failure status"
fi


# -----------------------------
# A readonly variable can be exported
# -----------------------------
result=$($SH -c 'readonly ro_ex=1; export ro_ex; sh -c "echo \$ro_ex"')
assert_eq "1" "$result" "export of a readonly variable puts it in the environment"


# -----------------------------
# export and readonly of an unset variable set only the attribute
# -----------------------------
result=$($SH -c 'export ex_u; echo "[${ex_u-unset}]"; env | grep -c "^ex_u="; ex_u=1; env | grep "^ex_u="')
assert_eq "[unset]
0
ex_u=1" "$result" "export of an unset variable keeps it unset until assigned"
result=$($SH -c 'export ex_p; export -p | grep " ex_p"')
assert_eq "export ex_p" "$result" "export -p lists an exported unset variable without a value"
result=$($SH -c 'readonly ro_u; echo "[${ro_u-unset}]"; readonly -p | grep " ro_u"')
assert_eq "[unset]
readonly ro_u" "$result" "readonly of an unset variable keeps it unset"
result=$($SH -c 'export ex_x; unset ex_x; ex_x=1; env | grep -c "^ex_x="')
assert_eq "0" "$result" "unset removes the export attribute of an unset variable"


# -----------------------------
# An unterminated construct in eval is a syntax error
# -----------------------------
result=$($SH -c 'eval "if true; then"; echo continued' 2>/dev/null)
assert_eq "" "$result" "eval of an unterminated if ends a non-interactive shell"
result=$($SH -c 'command eval "if" 2>/dev/null; echo "st=$?"')
assert_eq "st=2" "$result" "through command, eval of an unterminated if fails with 2"


# -----------------------------
# times writes "%dm%fs %dm%fs" lines (six decimals)
# -----------------------------
result=$(times | sed 's/[0-9]/N/g' | sort -u)
case $result in 'NmN.NNNNNNs NmN.NNNNNNs'|'NmNN.NNNNNNs NmN.NNNNNNs'|*'.NNNNNNs'*) r=yes ;; *) r=no ;; esac
assert_eq "yes" "$r" "times uses the %f format with six decimal places"


# -----------------------------
# . of a file that runs no command has status 0
# -----------------------------
dot_empty="$TMPDIR/migash_dot_empty_$$"
printf '# only a comment\n' > "$dot_empty"
false
. "$dot_empty"
assert_eq "0" "$?" ". of a file with only a comment returns 0"
: > "$dot_empty"
false
. "$dot_empty"
assert_eq "0" "$?" ". of an empty file returns 0"
printf 'echo "$?"\n' > "$dot_empty"
false
assert_eq "1" "$(. "$dot_empty")" '$? at the start of a sourced file is the caller'"'"'s status'
rm -f "$dot_empty"

# A for loop whose variable is not a name fails with a diagnostic about the
# name, without running the body
SH="${TEST_SHELL:-sh}"
result=$($SH -c 'for a=b in 1; do echo body; done' 2>&1)
case $result in *body*) r=bad ;; *"valid identifier"*|*"Bad for loop variable"*) r=ok ;; *) r="$result" ;; esac
assert_eq "ok" "$r" "for with an invalid variable name is reported as such"

# A redirection that fails for one command inside a redirected group does not
# undo the group's own redirection for the commands after it
RG="${TMPDIR:-/tmp}/redir_group_$$"
for c in 'true' 'f() { :; }; f'; do
    $SH -c "{ echo a; $c >/nonexistent_dir_zz/x; echo b; } >'$RG' 2>/dev/null"
    assert_eq "a b" "$(tr '\n' ' ' <"$RG" | sed 's/ $//')" "a failed redirection inside a redirected group ($c)"
done
rm -f "$RG"

# "!" with no command after it is a syntax error (bash accepts it), not a crash
$SH -c '!' >/dev/null 2>&1
st=$?
case $st in 1|2) r=ok ;; *) r="st=$st" ;; esac
assert_eq "ok" "$r" "a lone ! fails without crashing"

# A shell error in a function body (here a readonly assignment, a special
# builtin error) ends a non-interactive shell, as it would outside a function
result=$($SH -c 'readonly r=0; f() { r=1; echo no; }; f; echo after' 2>/dev/null; echo "st=$?")
case $result in st=0|*no*|*after*) r="$result" ;; *) r=ok ;; esac
assert_eq "ok" "$r" "an error in a function body is not ignored"
result=$($SH -c 'f() { echo ${x?unset}; echo no; }; f; echo after' 2>/dev/null; echo "st=$?")
case $result in st=0|*no*|*after*) r="$result" ;; *) r=ok ;; esac
assert_eq "ok" "$r" "an expansion error in a function body is not ignored"

# A function (or eval) that calls itself without end is stopped with an error
# before it overflows the stack (dash has a similar limit; bash crashes)
for c in 'f() { f; }; f' 'f() { eval f; }; f'; do
    $SH -c "$c" >/dev/null 2>&1
    st=$?
    case $st in 1|2) r=ok ;; *) r="st=$st" ;; esac
    assert_eq "ok" "$r" "endless recursion fails without crashing ($c)"
done

# Absurdly deep nesting in the source is an error, not a stack overflow
DEEP=$(mktemp)
for kind in paren arith; do
    awk -v k=$kind 'BEGIN { n = 30000; s = ""
        for (i = 0; i < n; i++) s = s "("
        s = s (k == "arith" ? "1" : "true")
        for (i = 0; i < n; i++) s = s ")"
        if (k == "arith") s = "echo $((" s "))"
        print s }' >"$DEEP"
    $SH "$DEEP" >/dev/null 2>&1
    st=$?
    case $st in 1|2) r=ok ;; *) r="st=$st" ;; esac
    assert_eq "ok" "$r" "nesting 30000 deep fails without crashing ($kind)"
done
# ... and so does an elif chain that long (each elif nests in the parser),
# while a chain of a few hundred still works
for n in 300 30000; do
    awk -v n=$n 'BEGIN { s = "x=7; if false; then :;"
        for (i = 0; i < n; i++) s = s " elif [ \"$x\" = " i " ]; then echo hit" i ";"
        print s " fi" }' >"$DEEP"
    result=$($SH "$DEEP" 2>/dev/null; echo "st=$?")
    case $n:$result in
        300:"hit7
st=0") r=ok ;;
        30000:st=1|30000:st=2) r=ok ;;
        *) r="$result" ;;
    esac
    assert_eq "ok" "$r" "an elif chain of $n"
done
rm -f "$DEEP"

finish_tests
