# A smoke test of the shell language that every configuration (POSIX, UCRT,
# ISO C) can run: no command substitution, pipelines, external commands, job
# control or device paths such as /dev/null (NUL on Windows). Its output is
# compared with basic.expected.

# Parameters and expansions
x=hello
y="a b  c"
echo "1 $x ${x}world ${#x} ${unset_var:-default} ${x:+alt}"
echo "2 ${x#h} ${x%o} ${x##*l} ${x%%l*}"
set -- one two "three four"
echo "3 $# $1 $3"
shift
echo "4 $# $*"
for w in $y; do printf '[%s]' "$w"; done; echo
IFS=:
v=p:q:r
for w in $v; do printf '<%s>' "$w"; done; echo
unset IFS

# Arithmetic
i=7
echo "5 $((i * 6)) $((i / 2)) $((i % 4)) $((i << 2)) $((i > 3 ? 1 : 0)) $((010)) $((0x10))"
: $((i += 3))
echo "6 $i"

# Compound commands
if [ "$i" -eq 10 ]; then echo "7 if"; elif false; then echo no; else echo no; fi
n=0
while [ "$n" -lt 3 ]; do n=$((n + 1)); done
until [ "$n" -eq 0 ]; do n=$((n - 1)); done
echo "8 while/until $n"
for k in a b c; do
    case $k in
        a) printf 'A' ;;
        b) printf 'B' ;&
        c) printf 'C' ;;
    esac
done
echo
{ echo "9 group"; }
for k in 1 2 3 4; do
    [ "$k" -eq 2 ] && continue
    [ "$k" -eq 4 ] && break
    printf '%s' "$k"
done
echo

# Functions
f() {
    local_v=$1
    return 3
}
f arg
echo "10 $? $local_v"
g() { echo "11 in g: $#"; }
g a b c

# Lists and status
true && echo "12 and"
false || echo "13 or"
! false && echo "14 not"

# Builtins
printf '15 %s|%d|%5s|%-3s|\n' str 42 r l
read_var=unset
read -r r1 r2 <<EOF
first second third
EOF
echo "16 $r1 / $r2"
cat_like() { while read -r line; do echo "> $line"; done; }
cat_like <<'EOF'
literal $x
EOF
cat_like <<EOF
expanded $x
EOF
eval 'echo "17 eval $x"'
readonly ro=1
export ex=2
echo "18 ${ro} ${ex}"
set -f
echo "19 *"
set +f
getopts ab: opt -b val
echo "20 $opt $OPTARG"
alias say='echo 21'
eval 'say alias'
printf "22 "; command -v :
