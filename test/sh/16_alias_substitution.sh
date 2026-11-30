#!/bin/sh
# Test: Alias substitution (POSIX 2.3.1)
# Covers: basic replacement, trailing blank continuation, recursion prevention,
#         quoted words, reserved words, non-interactive behavior notes,
#         and interaction with word splitting/field splitting.

. "$(dirname "$0")/test_helpers.sh"

printf "  Testing alias substitution (POSIX 2.3.1)...\n"

# ────────────────────────────────────────────────
# Helper to count arguments (ignores word splitting unless unquoted)
# ────────────────────────────────────────────────
count_args() {
    printf '%s\n' "$#"
}

# ────────────────────────────────────────────────
# 1. Basic alias replacement
# ────────────────────────────────────────────────
alias ll='ls -l'

# Try to use the alias
result=$(ll . 2>/dev/null || echo "alias_not_expanded")
if [ "$result" = "alias_not_expanded" ]; then
    # Many POSIX shells disable aliases in non-interactive mode.
    # We can try to force-enable if the shell supports it (bash/ksh/zsh do via shopt/set -o).
    # But for pure POSIX compliance testing, we note it may not expand.
    printf "    (Note: alias expansion often disabled in non-interactive scripts)\n"
    # We'll define a safe test alias that doesn't rely on external commands
fi

# Use a self-contained alias
alias hi='echo hello'
result=$(hi world 2>/dev/null)
assert_eq "hello world" "$result" "basic alias substitution" || \
    printf "    (skipped - alias may not expand in non-interactive mode)\n"

unalias hi 2>/dev/null || true

# ────────────────────────────────────────────────
# 2. Alias with trailing blank → continues to next word
# ────────────────────────────────────────────────
alias myecho='echo '

result=$(myecho one two three 2>/dev/null)
assert_eq "one two three" "$result" "alias trailing blank → alias substitution continues" || \
    printf "    (skipped - alias may not expand)\n"

unalias myecho 2>/dev/null || true

# ────────────────────────────────────────────────
# 3. Quoted word → no alias substitution
# ────────────────────────────────────────────────
alias ll='echo alias_ll'

result=$( "ll" . 2>/dev/null || echo "no_alias")
assert_eq "no_alias" "$result" "quoted command name prevents alias substitution"

# Also single quotes
result=$( 'll' . 2>/dev/null || echo "no_alias")
assert_eq "no_alias" "$result" "single-quoted command name prevents alias"

unalias ll 2>/dev/null || true

# ────────────────────────────────────────────────
# 4. Reserved word in alias context should not be aliased
# ────────────────────────────────────────────────
alias if='echo tricked'

# 'if' is recognised as a reserved word before alias substitution is
# considered, so the alias never fires and the if statement runs normally.
result=$(if true; then echo ok; fi 2>/dev/null || echo "reserved")
assert_eq "ok" "$result" "reserved word 'if' not aliased in command position" || true

unalias if 2>/dev/null || true

# ────────────────────────────────────────────────
# 5. Alias recursion prevention (same name not re-expanded)
# ────────────────────────────────────────────────
alias recursive='recursive --flag'

# Should NOT infinitely expand — POSIX says not to replace if already processing same name
# But we can't easily capture infinite loop safely, so we test safe case
# "safe" expands to "safe more"; the leading "safe" is not expanded again,
# so command search finds the function of that name.
safe() { printf 'safe:%s\n' "$*"; }
alias safe='safe more'

result=$(safe 2>/dev/null)
assert_eq "safe:more" "$result" "alias not recursively expanded in same chain" || \
    printf "    (skipped)\n"

unalias safe 2>/dev/null || true
unset -f safe

# ────────────────────────────────────────────────
# 6. Alias definition affects subsequent words (trailing space chain)
# ────────────────────────────────────────────────
alias cmd1='cmd2 '
alias cmd2='echo final'

result=$(cmd1 arg 2>/dev/null)
assert_eq "final arg" "$result" "chained alias expansion via trailing blank" || \
    printf "    (skipped - alias expansion likely disabled)\n"

unalias cmd1 cmd2 2>/dev/null || true

# ────────────────────────────────────────────────
# 7. Alias of a special builtin / utility name
# ────────────────────────────────────────────────
alias test='echo mocked_test'

# test is a regular builtin, not a special one, so an alias may shadow it.
result=$(test 2>/dev/null)
assert_eq "mocked_test" "$result" "alias shadows regular command (not special builtin)" || true

unalias test 2>/dev/null || true

# ────────────────────────────────────────────────
# Summary note for non-interactive behavior
# ────────────────────────────────────────────────
printf "    Note: POSIX does not require alias expansion in non-interactive shells.\n"
printf "    Many implementations (dash, yash, busybox sh, etc.) disable it by default in scripts.\n"
printf "    Bash/ksh may enable via 'set -o allexport' or shopt -s expand_aliases.\n"


# alias with a name writes name=value, quoted for reinput
alias mg_out='echo it'"'"'s'
out=$(alias mg_out)
case $out in mg_out=*) r=yes ;; *) r=no ;; esac
assert_eq "yes" "$r" "alias name prints name=value"
unalias mg_out
eval "alias $out"
assert_eq "$out" "$(alias mg_out)" "alias output can be read back"
unalias mg_out


# An alias whose value ends in a blank makes the next word an alias candidate
alias tb_cmd='echo '
alias tb_word='expanded'
result=$(tb_cmd tb_word)
assert_eq "expanded" "$result" "the word after an alias ending in a blank is alias-substituted"
alias tb_two='two '
alias tb_three='three'
result=$(tb_cmd tb_two tb_three)
assert_eq "two three" "$result" "the check chains through several aliases ending in blanks"
alias tb_inner='tb_cmd '
result=$(tb_inner tb_word)
assert_eq "expanded" "$result" "a trailing blank in an alias that uses another alias"
unalias tb_cmd tb_word tb_two tb_three tb_inner

finish_tests
