/*
 * lib_append_system_argument(): one expanded word becomes exactly one
 * argument of the program that system(3) runs, for a POSIX sh and for
 * cmd.exe with the Microsoft C runtime's argv rules. The cmd.exe form is
 * what the ISO C configuration uses on Windows, where a quote escaped with
 * a backslash does not stop cmd.exe from reading an & or a %name% after it
 * (CWE-78).
 */
#include <string.h>

#include "ctest.h"
#include "lib.h"
#include "miga/string_t.h"
#include "miga/xalloc.h"

static void check(CTest *ctest, bool cmd_exe, const char *word, const char *expected, const char *name)
{
    string_t *line = string_create();
    string_t *w = string_create_from_cstr(word);
    lib_append_system_argument(line, w, cmd_exe);
    bool ok = strcmp(string_cstr(line), expected) == 0;
    if (!ok)
        printf("# %s: word=[%s] got=[%s] expected=[%s]\n", name, word, string_cstr(line), expected);
    CTEST_ASSERT(ctest, ok, name);
    string_destroy(&w);
    string_destroy(&line);
}

CTEST(test_posix_sh_quoting)
{
    check(ctest, false, "abc", "abc", "a plain word is left alone");
    check(ctest, false, "/usr/bin/x-y_z.1", "/usr/bin/x-y_z.1", "path characters are plain");
    check(ctest, false, "%d", "%d", "percent is plain for sh");
    check(ctest, false, "", "''", "an empty word is quoted");
    check(ctest, false, "a b", "'a b'", "a blank needs quotes");
    check(ctest, false, "it's", "'it'\\''s'", "a single quote is written '\\''");
    check(ctest, false, "a\"&b", "'a\"&b'", "double quote and ampersand are literal in single quotes");
    check(ctest, false, "$HOME", "'$HOME'", "no expansion inside single quotes");
    (void)ctest;
}

CTEST(test_cmd_exe_quoting)
{
    check(ctest, true, "abc", "abc", "a plain word is left alone");
    check(ctest, true, "", "^\"^\"", "an empty word is quoted, quotes escaped for cmd");
    check(ctest, true, "a b", "^\"a b^\"", "a blank needs quotes");
    check(ctest, true, "a\"b", "^\"a\\^\"b^\"", "a quote is backslashed for the runtime and careted for cmd");
    check(ctest, true, "a\" & calc", "^\"a\\^\" ^& calc^\"", "the injection case: the & is careted");
    check(ctest, true, "a|b>c<d", "^\"a^|b^>c^<d^\"", "pipe and redirection operators are careted");
    check(ctest, true, "%PATH%", "^\"^%PATH^%^\"", "percent is not plain for cmd and is careted");
    check(ctest, true, "!x!", "^\"^!x^!^\"", "exclamation marks are careted");
    check(ctest, true, "a\\b", "^\"a\\b^\"", "a backslash not before a quote stays single");
    check(ctest, true, "a\\\"b", "^\"a\\\\\\^\"b^\"", "a backslash before a quote is doubled plus one");
    check(ctest, true, "a\\", "^\"a\\\\^\"", "a trailing backslash is doubled");
    check(ctest, true, "(x)", "^\"^(x^)^\"", "parentheses are careted");
    check(ctest, true, "c^d", "^\"c^^d^\"", "a caret is careted");
    (void)ctest;
}

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;

    miga_setjmp();

    CTestEntry *suite[] = {
        CTEST_ENTRY(test_posix_sh_quoting),
        CTEST_ENTRY(test_cmd_exe_quoting),
        NULL
    };

    int result = ctest_run_suite(suite);

    miga_arena_end();

    return result;
}
