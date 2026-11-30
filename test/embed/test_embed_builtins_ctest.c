/* test_embed_builtins_ctest.c - builtins defined by a program that embeds
 * libmigash.
 *
 * This test is a host program: it includes only the public header and links
 * against the library, as an embedding program would.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ctest.h"
#include "libmigash.h"

/* ---- Host builtins ------------------------------------------------------ */

static int echo_calls;
static int echo_argc;

static int host_echo(miga_frame_t *frame, strlist_t *args)
{
    (void)frame;
    echo_calls++;
    echo_argc = strlist_size(args);
    return 0;
}

static char hello_seen[64];

static int host_hello(miga_frame_t *frame, strlist_t *args)
{
    (void)args;
    string_t *who = frame_get_variable_cstr(frame, "WHO");
    strncpy(hello_seen, who ? string_cstr(who) : "", sizeof hello_seen - 1);
    if (who)
        string_destroy(&who);
    return 7;
}

static int host_exit(miga_frame_t *frame, strlist_t *args)
{
    (void)frame;
    (void)args;
    return 0;
}

static void reset(void)
{
    echo_calls = 0;
    echo_argc = 0;
    hello_seen[0] = '\0';
}

/* ---- Tests -------------------------------------------------------------- */

/* A regular builtin defined before setup keeps its definition: setup does
 * not install the migash builtin of the same name over it. */
CTEST(test_override_before_setup)
{
    reset();
    miga_exec_t *ex = exec_create();
    CTEST_ASSERT(ctest, exec_register_builtin_cstr(ex, "echo", host_echo, MIGA_BUILTIN_CATEGORY_REGULAR),
                 "registering echo succeeds");
    exec_setup_noninteractive(ex);

    miga_exec_result_t r = exec_execute_command_string(ex, "echo a b c");
    CTEST_ASSERT_EQ(ctest, r.exit_code, 0, "echo succeeds");
    CTEST_ASSERT_EQ(ctest, echo_calls, 1, "the host echo ran");
    CTEST_ASSERT_EQ(ctest, echo_argc, 4, "the host echo got its arguments");

    exec_destroy(&ex);
}

/* Overriding after setup works too. */
CTEST(test_override_after_setup)
{
    reset();
    miga_exec_t *ex = exec_create();
    exec_setup_noninteractive(ex);
    CTEST_ASSERT(ctest, exec_register_builtin_cstr(ex, "echo", host_echo, MIGA_BUILTIN_CATEGORY_REGULAR),
                 "registering echo succeeds");
    exec_execute_command_string(ex, "echo x");
    CTEST_ASSERT_EQ(ctest, echo_calls, 1, "the host echo ran");
    exec_destroy(&ex);
}

/* A new builtin is found, sees shell variables and returns its status. */
CTEST(test_new_builtin)
{
    reset();
    miga_exec_t *ex = exec_create();
    CTEST_ASSERT(ctest, exec_register_builtin_cstr(ex, "hello", host_hello, MIGA_BUILTIN_CATEGORY_REGULAR),
                 "registering hello succeeds");
    exec_setup_noninteractive(ex);

    miga_exec_result_t r = exec_execute_command_string(ex, "WHO=world; hello");
    CTEST_ASSERT_EQ(ctest, r.exit_code, 7, "hello's status is the command's status");
    CTEST_ASSERT_STR_EQ(ctest, hello_seen, "world", "hello saw $WHO");

    miga_builtin_category_t cat = MIGA_BUILTIN_CATEGORY_NONE;
    CTEST_ASSERT(ctest, exec_get_builtin_category_cstr(ex, "hello", &cat), "hello is a builtin");
    CTEST_ASSERT_EQ(ctest, cat, MIGA_BUILTIN_CATEGORY_REGULAR, "hello is a regular builtin");

    exec_destroy(&ex);
}

/* POSIX special builtins cannot be replaced or removed, and a host cannot
 * add a special builtin. */
CTEST(test_special_builtins_protected)
{
    miga_exec_t *ex = exec_create();
    CTEST_ASSERT(ctest, !exec_register_builtin_cstr(ex, "exit", host_exit, MIGA_BUILTIN_CATEGORY_REGULAR),
                 "replacing exit before setup fails");
    exec_setup_noninteractive(ex);
    CTEST_ASSERT(ctest, !exec_register_builtin_cstr(ex, "trap", host_exit, MIGA_BUILTIN_CATEGORY_REGULAR),
                 "replacing trap after setup fails");
    CTEST_ASSERT(ctest, !exec_unregister_builtin_cstr(ex, "set"), "removing set fails");
    CTEST_ASSERT(ctest,
                 !exec_register_builtin_cstr(ex, "newspecial", host_exit, MIGA_BUILTIN_CATEGORY_SPECIAL),
                 "adding a special builtin fails");
    CTEST_ASSERT(ctest, !exec_has_builtin_cstr(ex, "newspecial"), "no newspecial builtin");

    CTEST_ASSERT(ctest, exec_get_builtin_cstr(ex, "exit") != host_exit, "exit is still migash's exit");
    miga_builtin_category_t cat = MIGA_BUILTIN_CATEGORY_NONE;
    CTEST_ASSERT(ctest, exec_get_builtin_category_cstr(ex, "set", &cat), "set is still a builtin");
    CTEST_ASSERT_EQ(ctest, cat, MIGA_BUILTIN_CATEGORY_SPECIAL, "set is still special");

    exec_destroy(&ex);
}

/* A host builtin can be removed again; a regular migash builtin too. */
CTEST(test_unregister_regular)
{
    reset();
    miga_exec_t *ex = exec_create();
    exec_register_builtin_cstr(ex, "hello", host_hello, MIGA_BUILTIN_CATEGORY_REGULAR);
    exec_setup_noninteractive(ex);
    CTEST_ASSERT(ctest, exec_unregister_builtin_cstr(ex, "hello"), "removing hello succeeds");
    CTEST_ASSERT(ctest, !exec_has_builtin_cstr(ex, "hello"), "hello is gone");
    CTEST_ASSERT(ctest, exec_unregister_builtin_cstr(ex, "dirname"), "removing dirname succeeds");
    CTEST_ASSERT(ctest, !exec_has_builtin_cstr(ex, "dirname"), "dirname is no longer a builtin");
    exec_destroy(&ex);
}

/* Output the host printed but did not flush before a command with a
 * redirection is not written into the redirected file. */
CTEST(test_unflushed_host_output)
{
    char out[64];
    snprintf(out, sizeof out, "embed_flush_%d.txt", (int)rand());
    miga_exec_t *ex = exec_create();
    exec_setup_noninteractive(ex);

    fputs("# host output before the command", stdout); /* no newline: stays buffered */
    char cmd[128];
    snprintf(cmd, sizeof cmd, "true >%s", out);
    exec_execute_command_string(ex, cmd);
    fputs("\n", stdout);

    long size = -1;
    FILE *fp = fopen(out, "r");
    if (fp)
    {
        fseek(fp, 0, SEEK_END);
        size = ftell(fp);
        fclose(fp);
    }
    CTEST_ASSERT_EQ(ctest, size, 0L, "the redirected file is empty");
    remove(out);
    exec_destroy(&ex);
}

int main(void)
{
    miga_arena_init();

    CTestEntry *suite[] = {
        CTEST_ENTRY(test_override_before_setup),
        CTEST_ENTRY(test_override_after_setup),
        CTEST_ENTRY(test_new_builtin),
        CTEST_ENTRY(test_special_builtins_protected),
        CTEST_ENTRY(test_unregister_regular),
        CTEST_ENTRY(test_unflushed_host_output),
        NULL,
    };
    int result = ctest_run_suite(suite);

    miga_arena_end();
    return result;
}
