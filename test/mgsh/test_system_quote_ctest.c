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

static void check_crt(CTest *ctest, const char *word, const char *expected, const char *name)
{
    string_t *line = string_create();
    string_t *w = string_create_from_cstr(word);
    lib_append_crt_argument(line, w);
    bool ok = strcmp(string_cstr(line), expected) == 0;
    if (!ok)
        printf("# %s: word=[%s] got=[%s] expected=[%s]\n", name, word, string_cstr(line), expected);
    CTEST_ASSERT(ctest, ok, name);
    string_destroy(&w);
    string_destroy(&line);
}

CTEST(test_crt_argument_quoting)
{
    check_crt(ctest, "abc", "abc", "a plain word is left alone");
    check_crt(ctest, "", "\"\"", "an empty word is quoted");
    check_crt(ctest, "a b", "\"a b\"", "a blank needs quotes");
    check_crt(ctest, "a\"b", "\"a\\\"b\"", "a quote is backslashed");
    check_crt(ctest, "a\\\"b", "\"a\\\\\\\"b\"", "a backslash before a quote is doubled plus one");
    check_crt(ctest, "a\\", "\"a\\\\\"", "a trailing backslash is doubled");
    check_crt(ctest, "a\\b", "\"a\\b\"", "a backslash elsewhere stays single");
    check_crt(ctest, "a & b", "\"a & b\"", "no carets: no cmd.exe in between");
    check_crt(ctest, "%PATH%", "\"%PATH%\"", "percent is quoted but not careted");
    (void)ctest;
}

CTEST(test_cmd_exe_metachar_and_batch)
{
    const char *bad[] = {"a&b", "a|b", "x<y", "x>y", "(x)", "%P%", "!v!", "c^d", "q\"q"};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++)
    {
        string_t *w = string_create_from_cstr(bad[i]);
        CTEST_ASSERT(ctest, lib_has_cmd_exe_metachar(w), "a cmd.exe metacharacter is detected");
        string_destroy(&w);
    }
    const char *good[] = {"abc", "a b", "C:\\dir\\file.txt", "a=b,c", "it's", "", "$x"};
    for (size_t i = 0; i < sizeof good / sizeof good[0]; i++)
    {
        string_t *w = string_create_from_cstr(good[i]);
        CTEST_ASSERT(ctest, !lib_has_cmd_exe_metachar(w), "a plain argument has none");
        string_destroy(&w);
    }
    CTEST_ASSERT(ctest, lib_is_batch_file("build.bat"), ".bat is a batch file");
    CTEST_ASSERT(ctest, lib_is_batch_file("C:\\tools\\RUN.CMD"), ".CMD is a batch file, case ignored");
    CTEST_ASSERT(ctest, lib_is_batch_file("x.Bat"), "mixed case");
    CTEST_ASSERT(ctest, !lib_is_batch_file("tool.exe"), ".exe is not");
    CTEST_ASSERT(ctest, !lib_is_batch_file("tool"), "no extension is not");
    CTEST_ASSERT(ctest, !lib_is_batch_file("dir.bat\\tool"), "a .bat directory is not");
    CTEST_ASSERT(ctest, !lib_is_batch_file("tool.batch"), ".batch is not");
    CTEST_ASSERT(ctest, !lib_is_batch_file(NULL), "NULL is not");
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
        CTEST_ENTRY(test_crt_argument_quoting),
        CTEST_ENTRY(test_cmd_exe_metachar_and_batch),
        NULL
    };

    int result = ctest_run_suite(suite);

    miga_arena_end();

    return result;
}
