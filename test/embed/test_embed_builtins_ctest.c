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

/* The null device, for redirections in the commands the tests run */
#ifdef _WIN32
#define NULL_DEVICE "NUL"
#else
#define NULL_DEVICE "/dev/null"
#endif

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

static int host_greet(miga_frame_t *frame, strlist_t *args)
{
    fprintf(frame_stdout(frame), "greetings, %s\n",
            strlist_size(args) > 1 ? string_cstr(strlist_at(args, 1)) : "all");
    fprintf(frame_stderr(frame), "greet: done\n");
    return 0;
}

typedef struct counter_t
{
    int calls;
    int freed;
} counter_t;

static int host_count(miga_frame_t *frame, strlist_t *args, void *user_data)
{
    (void)frame;
    counter_t *c = user_data;
    c->calls += strlist_size(args);
    return 0;
}

static void host_count_free(void *user_data)
{
    ((counter_t *)user_data)->freed++;
}

static miga_builtin_def_t count_def(const char *name, counter_t *c, unsigned flags)
{
    miga_builtin_def_t d = {.struct_size = sizeof(miga_builtin_def_t),
                            .name = name,
                            .fn = host_count,
                            .user_data = c,
                            .free_user_data = host_count_free,
                            .flags = flags};
    return d;
}

/* Run COMMAND with its standard output in a temporary file; return that
 * output in BUF. */
static void run_output(miga_exec_t *ex, const char *command, char *buf, size_t size)
{
    char file[64], cmd[512];
    snprintf(file, sizeof file, "embed_run_%d.txt", (int)rand());
    snprintf(cmd, sizeof cmd, "{ %s\n} >%s", command, file);
    exec_execute_command_string(ex, cmd);
    buf[0] = '\0';
    FILE *fp = fopen(file, "r");
    if (fp)
    {
        size_t n = fread(buf, 1, size - 1, fp);
        buf[n] = '\0';
        fclose(fp);
    }
    remove(file);
}

/* An override of basename that runs the migash basename and counts the
 * successful calls (basename works in every build, unlike cd in ISO C). */
static int host_basename(miga_frame_t *frame, strlist_t *args, void *user_data)
{
    int status = exec_call_default_builtin(frame, args);
    if (status == 0)
        ((counter_t *)user_data)->calls++;
    return status;
}

typedef struct listing_t
{
    char names[4096];
    int count;
    int sorted;
    char last[64];
    char hello_info[128];
} listing_t;

static void collect(const char *name, miga_builtin_category_t category, miga_builtin_origin_t origin,
                    const char *provider, const char *synopsis, void *context)
{
    listing_t *l = context;
    if (l->count > 0 && strcmp(l->last, name) >= 0)
        l->sorted = 0;
    strncpy(l->last, name, sizeof l->last - 1);
    l->count++;
    strncat(l->names, name, sizeof l->names - strlen(l->names) - 2);
    strncat(l->names, " ", sizeof l->names - strlen(l->names) - 1);
    if (strcmp(name, "hello") == 0)
        snprintf(l->hello_info, sizeof l->hello_info, "%d %d %s %s", (int)category, (int)origin,
                 provider ? provider : "-", synopsis ? synopsis : "-");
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

/* A host builtin that writes through frame_stdout() and frame_stderr() is
 * redirected like any other builtin. */
CTEST(test_builtin_streams)
{
    char out[64], err[64];
    snprintf(out, sizeof out, "embed_out_%d.txt", (int)rand());
    snprintf(err, sizeof err, "embed_err_%d.txt", (int)rand());
    miga_exec_t *ex = exec_create();
    exec_register_builtin_cstr(ex, "greet", host_greet, MIGA_BUILTIN_CATEGORY_REGULAR);
    exec_setup_noninteractive(ex);

    char cmd[256];
    snprintf(cmd, sizeof cmd, "greet bob >%s 2>%s; greet >>%s 2>" NULL_DEVICE, out, err, out);
    miga_exec_result_t r = exec_execute_command_string(ex, cmd);
    CTEST_ASSERT_EQ(ctest, r.exit_code, 0, "greet succeeds");

    char buf[128] = {0};
    FILE *fp = fopen(out, "r");
    CTEST_ASSERT_NOT_NULL(ctest, fp, "the output file exists");
    if (fp)
    {
        size_t n = fread(buf, 1, sizeof buf - 1, fp);
        buf[n] = '\0';
        fclose(fp);
    }
    CTEST_ASSERT_STR_EQ(ctest, buf, "greetings, bob\ngreetings, all\n", "standard output was redirected");

    char ebuf[64] = {0};
    fp = fopen(err, "r");
    if (fp)
    {
        size_t n = fread(ebuf, 1, sizeof ebuf - 1, fp);
        ebuf[n] = '\0';
        fclose(fp);
    }
    CTEST_ASSERT_STR_EQ(ctest, ebuf, "greet: done\n", "standard error was redirected");

    remove(out);
    remove(err);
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

/* A definition's user data reaches the builtin; its free callback runs when
 * the definition is replaced and when the executor is destroyed. */
CTEST(test_define_user_data)
{
    counter_t a = {0, 0}, b = {0, 0};
    miga_exec_t *ex = exec_create();
    miga_builtin_def_t d = count_def("count", &a, 0);
    CTEST_ASSERT_EQ(ctest, exec_define_builtin(ex, &d), MIGA_BUILTIN_OK, "defining count succeeds");
    exec_setup_noninteractive(ex);
    exec_execute_command_string(ex, "count x y");
    CTEST_ASSERT_EQ(ctest, a.calls, 3, "count got its user data and arguments");

    d = count_def("count", &b, 0);
    CTEST_ASSERT_EQ(ctest, exec_define_builtin(ex, &d), MIGA_BUILTIN_EXISTS,
                    "redefining without REPLACE is refused");
    d.flags = MIGA_BUILTIN_FLAG_REPLACE;
    CTEST_ASSERT_EQ(ctest, exec_define_builtin(ex, &d), MIGA_BUILTIN_OK, "redefining with REPLACE succeeds");
    CTEST_ASSERT_EQ(ctest, a.freed, 1, "the replaced user data was freed");
    exec_execute_command_string(ex, "count");
    CTEST_ASSERT_EQ(ctest, b.calls, 1, "the new definition runs");

    exec_destroy(&ex);
    CTEST_ASSERT_EQ(ctest, b.freed, 1, "destroying the executor frees the user data");
    CTEST_ASSERT_EQ(ctest, a.freed, 1, "the old user data was freed only once");
}

/* Overriding a regular migash builtin needs REPLACE, before setup as after. */
CTEST(test_define_override_needs_replace)
{
    counter_t c = {0, 0};
    miga_exec_t *ex = exec_create();
    miga_builtin_def_t d = count_def("echo", &c, 0);
    CTEST_ASSERT_EQ(ctest, exec_define_builtin(ex, &d), MIGA_BUILTIN_EXISTS,
                    "overriding echo before setup without REPLACE is refused");
    d.flags = MIGA_BUILTIN_FLAG_REPLACE;
    CTEST_ASSERT_EQ(ctest, exec_define_builtin(ex, &d), MIGA_BUILTIN_OK, "overriding echo with REPLACE succeeds");
    exec_setup_noninteractive(ex);
    exec_execute_command_string(ex, "echo hi");
    CTEST_ASSERT_EQ(ctest, c.calls, 2, "the host echo ran");
    exec_destroy(&ex);
}

/* Names and definitions that are refused. */
CTEST(test_define_refused)
{
    counter_t c = {0, 0};
    miga_exec_t *ex = exec_create();
    const char *invalid[] = {"", "a/b", "a=b", "a b", "a'b", "a$b", "a`b"};
    for (size_t i = 0; i < sizeof invalid / sizeof invalid[0]; i++)
    {
        miga_builtin_def_t d = count_def(invalid[i], &c, MIGA_BUILTIN_FLAG_REPLACE);
        CTEST_ASSERT_EQ(ctest, exec_define_builtin(ex, &d), MIGA_BUILTIN_INVALID_NAME, "an invalid name is refused");
    }
    miga_builtin_def_t d = count_def("while", &c, MIGA_BUILTIN_FLAG_REPLACE);
    CTEST_ASSERT_EQ(ctest, exec_define_builtin(ex, &d), MIGA_BUILTIN_RESERVED_WORD, "a reserved word is refused");
    d = count_def("export", &c, MIGA_BUILTIN_FLAG_REPLACE);
    CTEST_ASSERT_EQ(ctest, exec_define_builtin(ex, &d), MIGA_BUILTIN_SPECIAL, "a special builtin is refused");
    d = count_def("ok_name", &c, 0);
    d.struct_size = sizeof(miga_builtin_def_t) - 1;
    CTEST_ASSERT_EQ(ctest, exec_define_builtin(ex, &d), MIGA_BUILTIN_BAD_DEFINITION, "a wrong struct_size is refused");
    d = count_def("ok_name", &c, 0);
    d.fn = NULL;
    CTEST_ASSERT_EQ(ctest, exec_define_builtin(ex, &d), MIGA_BUILTIN_BAD_DEFINITION, "a NULL function is refused");
    CTEST_ASSERT_EQ(ctest, exec_define_builtin(ex, NULL), MIGA_BUILTIN_BAD_DEFINITION, "a NULL definition is refused");
    CTEST_ASSERT_EQ(ctest, c.freed, 0, "refused definitions' user data is not freed");
    exec_destroy(&ex);
}

/* A table of definitions stops at the first refused one and reports it. */
CTEST(test_define_table)
{
    counter_t c = {0, 0};
    miga_exec_t *ex = exec_create();
    miga_builtin_def_t defs[3] = {count_def("one", &c, 0), count_def("trap", &c, 0), count_def("three", &c, 0)};
    defs[0].free_user_data = NULL;
    size_t bad = 99;
    CTEST_ASSERT_EQ(ctest, exec_define_builtins(ex, defs, 3, &bad), MIGA_BUILTIN_SPECIAL, "the table is refused");
    CTEST_ASSERT_EQ(ctest, bad, (size_t)1, "the refused definition is reported");
    CTEST_ASSERT(ctest, exec_has_builtin_cstr(ex, "one"), "the definition before it stays");
    CTEST_ASSERT(ctest, !exec_has_builtin_cstr(ex, "three"), "the definition after it was not made");
    exec_destroy(&ex);
}

/* A disabled regular builtin falls through to the PATH search; special
 * builtins and names that are not builtins cannot be disabled. */
CTEST(test_disable)
{
    counter_t c = {0, 0};
    miga_exec_t *ex = exec_create();
    CTEST_ASSERT_EQ(ctest, exec_disable_builtin(ex, "dirname"), MIGA_BUILTIN_OK, "disabling dirname before setup");
    CTEST_ASSERT_EQ(ctest, exec_disable_builtin(ex, "exit"), MIGA_BUILTIN_SPECIAL, "exit cannot be disabled");
    CTEST_ASSERT_EQ(ctest, exec_disable_builtin(ex, "no_such_builtin"), MIGA_BUILTIN_NOT_FOUND,
                    "a name that is not a builtin cannot be disabled");
    miga_builtin_def_t d = count_def("count", &c, 0);
    exec_define_builtin(ex, &d);
    exec_setup_noninteractive(ex);

    CTEST_ASSERT(ctest, !exec_has_builtin_cstr(ex, "dirname"), "setup did not reinstate dirname");
#ifdef MIGA_POSIX_API
    /* the name now falls through to the PATH search: a POSIX system has a
     * dirname utility (Windows has neither it nor /dev/null) */
    miga_exec_result_t res =
        exec_execute_command_string(ex, "case $(command -v dirname) in /*) true;; *) false;; esac");
    CTEST_ASSERT_EQ(ctest, res.exit_code, 0, "dirname is found by the PATH search");
    res = exec_execute_command_string(ex, "dirname /a/b >/dev/null");
    CTEST_ASSERT_EQ(ctest, res.exit_code, 0, "the dirname utility runs");
#endif

    CTEST_ASSERT_EQ(ctest, exec_disable_builtin(ex, "count"), MIGA_BUILTIN_OK, "disabling a host builtin");
    CTEST_ASSERT_EQ(ctest, c.freed, 1, "its user data was freed");
    CTEST_ASSERT(ctest, !exec_has_builtin_cstr(ex, "count"), "count is no longer a builtin");
    d = count_def("count", &c, 0);
    CTEST_ASSERT_EQ(ctest, exec_define_builtin(ex, &d), MIGA_BUILTIN_OK,
                    "a disabled name can be defined without REPLACE");
    exec_destroy(&ex);
}

/* Restoring brings back the migash builtin after a disable or an override. */
CTEST(test_restore)
{
    counter_t c = {0, 0};
    miga_exec_t *ex = exec_create();
    exec_disable_builtin(ex, "basename");
    miga_builtin_def_t d = count_def("echo", &c, MIGA_BUILTIN_FLAG_REPLACE);
    exec_define_builtin(ex, &d);
    exec_setup_noninteractive(ex);

    CTEST_ASSERT_EQ(ctest, exec_restore_builtin(ex, "basename"), MIGA_BUILTIN_OK, "restoring basename");
    CTEST_ASSERT(ctest, exec_has_builtin_cstr(ex, "basename"), "basename is a builtin again");
    CTEST_ASSERT_EQ(ctest, exec_restore_builtin(ex, "echo"), MIGA_BUILTIN_OK, "restoring echo");
    CTEST_ASSERT_EQ(ctest, c.freed, 1, "the host echo's user data was freed");
    c.calls = 0;
    exec_execute_command_string(ex, "echo restored >" NULL_DEVICE);
    CTEST_ASSERT_EQ(ctest, c.calls, 0, "echo is migash's echo again");
    CTEST_ASSERT_EQ(ctest, exec_restore_builtin(ex, "no_such_builtin"), MIGA_BUILTIN_NOT_FOUND,
                    "nothing to restore");
    CTEST_ASSERT_EQ(ctest, exec_restore_builtin(ex, "trap"), MIGA_BUILTIN_SPECIAL, "trap cannot be restored");
    exec_destroy(&ex);
}

/* nobuiltins keeps the POSIX special builtins and drops the regular ones. */
CTEST(test_nobuiltins_keeps_specials)
{
    miga_exec_t *ex = exec_create();
    exec_set_flag_nobuiltins(ex, true);
    exec_setup_noninteractive(ex);
    CTEST_ASSERT(ctest, exec_has_builtin_cstr(ex, "exit"), "exit is a builtin");
    CTEST_ASSERT(ctest, exec_has_builtin_cstr(ex, "set"), "set is a builtin");
    CTEST_ASSERT(ctest, !exec_has_builtin_cstr(ex, "cd"), "cd is not a builtin");
    CTEST_ASSERT(ctest, !exec_has_builtin_cstr(ex, "miga_cat"), "miga_cat is not a builtin");
    miga_exec_result_t r = exec_execute_command_string(ex, "set -- a b; shift; exit $#");
    CTEST_ASSERT_EQ(ctest, r.exit_code, 1, "the special builtins work");
    exec_destroy(&ex);
}

/* type and command -V report the provider of a host builtin: the one in its
 * definition, else the executor's; migash builtins are reported as before. */
CTEST(test_provider_in_type)
{
    counter_t c = {0, 0};
    char out[512];
    miga_exec_t *ex = exec_create();
    miga_builtin_def_t d = count_def("plug", &c, 0);
    d.free_user_data = NULL;
    d.provider = "myplugin";
    exec_define_builtin(ex, &d);
    d = count_def("app", &c, 0);
    d.free_user_data = NULL;
    exec_define_builtin(ex, &d);
    exec_setup_noninteractive(ex);

    run_output(ex, "type plug app cd; command -V app; command -v app", out, sizeof out);
    CTEST_ASSERT_STR_EQ(ctest, out,
                        "plug is a shell builtin (myplugin)\napp is a shell builtin\ncd is a shell builtin\n"
                        "app is a shell builtin\napp\n",
                        "no provider is shown until one is set");

    exec_set_builtin_provider_cstr(ex, "myapp");
    CTEST_ASSERT_STR_EQ(ctest, exec_get_builtin_provider_cstr(ex), "myapp", "the provider name is kept");
    run_output(ex, "type plug app cd; command -V app; command -v app", out, sizeof out);
    CTEST_ASSERT_STR_EQ(ctest, out,
                        "plug is a shell builtin (myplugin)\napp is a shell builtin (myapp)\n"
                        "cd is a shell builtin\napp is a shell builtin (myapp)\napp\n",
                        "host builtins show their provider");

    d = count_def("echo", &c, MIGA_BUILTIN_FLAG_REPLACE);
    d.free_user_data = NULL;
    exec_define_builtin(ex, &d);
    run_output(ex, "type echo", out, sizeof out);
    CTEST_ASSERT_STR_EQ(ctest, out, "echo is a shell builtin (myapp)\n", "an override shows the provider");
    exec_destroy(&ex);
}

/* An override can run the migash implementation it replaces. */
CTEST(test_call_default_builtin)
{
    counter_t c = {0, 0};
    char out[128];
    miga_exec_t *ex = exec_create();
    miga_builtin_def_t d = {.struct_size = sizeof(miga_builtin_def_t), .name = "basename", .fn = host_basename,
                            .user_data = &c, .flags = MIGA_BUILTIN_FLAG_REPLACE};
    CTEST_ASSERT_EQ(ctest, exec_define_builtin(ex, &d), MIGA_BUILTIN_OK, "overriding basename");
    exec_setup_noninteractive(ex);
    run_output(ex, "basename /usr/lib/libfoo.so .so", out, sizeof out);
    CTEST_ASSERT_STR_EQ(ctest, out, "libfoo\n", "the wrapped basename did its work");
    CTEST_ASSERT_EQ(ctest, c.calls, 1, "the wrapper saw the success");
    miga_exec_result_t r = exec_execute_command_string(ex, "basename 2>" NULL_DEVICE);
    CTEST_ASSERT(ctest, r.exit_code != 0, "the wrapped basename reports a usage error");
    CTEST_ASSERT_EQ(ctest, c.calls, 1, "the wrapper saw the failure");

    miga_builtin_category_t cat = MIGA_BUILTIN_CATEGORY_NONE;
    CTEST_ASSERT(ctest, exec_get_default_builtin("cd", &cat) != NULL, "migash has a cd");
    CTEST_ASSERT_EQ(ctest, cat, MIGA_BUILTIN_CATEGORY_REGULAR, "cd is regular");
    CTEST_ASSERT(ctest, exec_get_default_builtin("exit", &cat) != NULL, "migash has an exit");
    CTEST_ASSERT_EQ(ctest, cat, MIGA_BUILTIN_CATEGORY_SPECIAL, "exit is special");
    CTEST_ASSERT(ctest, exec_get_default_builtin("no_such_builtin", &cat) == NULL, "no such builtin");
    CTEST_ASSERT_EQ(ctest, cat, MIGA_BUILTIN_CATEGORY_NONE, "no category");
    exec_destroy(&ex);
}

/* The listing is complete before setup, sorted, without disabled builtins,
 * and describes host builtins. */
CTEST(test_for_each_builtin)
{
    counter_t c = {0, 0};
    miga_exec_t *ex = exec_create();
    exec_set_builtin_provider_cstr(ex, "myapp");
    miga_builtin_def_t d = count_def("hello", &c, 0);
    d.free_user_data = NULL;
    d.synopsis = "hello [name]";
    exec_define_builtin(ex, &d);
    exec_disable_builtin(ex, "dirname");

    listing_t l = {.sorted = 1};
    exec_for_each_builtin(ex, collect, &l);
    CTEST_ASSERT(ctest, l.sorted, "the listing is in name order");
    CTEST_ASSERT(ctest, strstr(l.names, " echo ") != NULL, "migash builtins are listed before setup");
    CTEST_ASSERT(ctest, strstr(l.names, " trap ") != NULL, "special builtins are listed");
    CTEST_ASSERT(ctest, strstr(l.names, " dirname ") == NULL, "a disabled builtin is not listed");
    CTEST_ASSERT_STR_EQ(ctest, l.hello_info, "2 1 myapp hello [name]", "hello is described");
    int before = l.count;

    exec_setup_noninteractive(ex);
    listing_t l2 = {.sorted = 1};
    exec_for_each_builtin(ex, collect, &l2);
    CTEST_ASSERT_EQ(ctest, l2.count, before, "the same builtins after setup");
    CTEST_ASSERT_STR_EQ(ctest, l2.names, l.names, "in the same order");
    exec_destroy(&ex);

    ex = exec_create();
    exec_set_flag_nobuiltins(ex, true);
    listing_t l3 = {.sorted = 1};
    exec_for_each_builtin(ex, collect, &l3);
    CTEST_ASSERT_EQ(ctest, l3.count, 15, "nobuiltins: the 15 special builtins");
    exec_destroy(&ex);
}

/* Memory the library hands to the caller is freed with miga_free(), which
 * keeps the arena's books right (a sanitizer build reports a mismatch). */
CTEST(test_miga_free)
{
    reset();
    miga_exec_t *ex = exec_create();
    exec_setup_noninteractive(ex);
    exec_execute_command_string(ex, "PS1='p> '");

    char *ps1 = exec_get_ps1_cstr(ex);
    CTEST_ASSERT(ctest, ps1 && strcmp(ps1, "p> ") == 0, "exec_get_ps1_cstr gives PS1");
    miga_free(ps1);

    string_t *s = string_create_from_cstr("abc");
    char *raw = string_release(&s);
    CTEST_ASSERT(ctest, raw && strcmp(raw, "abc") == 0 && s == NULL, "string_release hands over its text");
    miga_free(raw);
    miga_free(NULL);

    exec_destroy(&ex);
}

int main(void)
{
    exec_library_init();
    exec_library_init(); /* a second call does nothing */
    if (exec_builtin_api_version() != MIGA_BUILTIN_API_VERSION)
    {
        printf("Bail out! builtin API version %d, headers %d\n", exec_builtin_api_version(),
               MIGA_BUILTIN_API_VERSION);
        return 1;
    }

    CTestEntry *suite[] = {
        CTEST_ENTRY(test_override_before_setup),
        CTEST_ENTRY(test_override_after_setup),
        CTEST_ENTRY(test_new_builtin),
        CTEST_ENTRY(test_special_builtins_protected),
        CTEST_ENTRY(test_unregister_regular),
        CTEST_ENTRY(test_builtin_streams),
        CTEST_ENTRY(test_unflushed_host_output),
        CTEST_ENTRY(test_define_user_data),
        CTEST_ENTRY(test_define_override_needs_replace),
        CTEST_ENTRY(test_define_refused),
        CTEST_ENTRY(test_define_table),
        CTEST_ENTRY(test_disable),
        CTEST_ENTRY(test_restore),
        CTEST_ENTRY(test_nobuiltins_keeps_specials),
        CTEST_ENTRY(test_provider_in_type),
        CTEST_ENTRY(test_call_default_builtin),
        CTEST_ENTRY(test_for_each_builtin),
        CTEST_ENTRY(test_miga_free),
        NULL,
    };
    int result = ctest_run_suite(suite);

    exec_library_shutdown();
    return result;
}
