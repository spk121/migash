/* myshell.c - a customised migash: builtins written in C, added to a shell
 * that otherwise behaves exactly like migash.
 *
 * It shows the supported way to embed libmigash (docs/embedding-builtins.md):
 *
 *   - a new builtin, "counter", with its own state passed as user data;
 *   - an override of the regular builtin "cd" that runs migash's cd and then
 *     does something extra;
 *   - a migash builtin, "miga_cat", disabled;
 *   - migash's own start-up (exec_shell_main) for the command line, so that
 *     "myshell -c ...", "myshell script" and "myshell" (interactive) all work.
 *
 * Build it against the library, e.g.
 *
 *     cc myshell.c -I<prefix>/include -L<prefix>/lib -lmigash -o myshell
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "libmigash.h"

/* ---- counter: a builtin with state ---------------------------------------- */

typedef struct counter_t
{
    long value;
} counter_t;

/* counter          print the counter
 * counter add N    add N to it
 * counter reset    set it to 0 */
static int counter_builtin(miga_frame_t *frame, strlist_t *args, void *user_data)
{
    counter_t *counter = user_data;
    int argc = strlist_size(args);
    const char *op = argc > 1 ? string_cstr(strlist_at(args, 1)) : NULL;

    if (!op)
    {
        fprintf(frame_stdout(frame), "%ld\n", counter->value);
        return 0;
    }
    if (strcmp(op, "reset") == 0 && argc == 2)
    {
        counter->value = 0;
        return 0;
    }
    if (strcmp(op, "add") == 0 && argc == 3)
    {
        char *end;
        long n = strtol(string_cstr(strlist_at(args, 2)), &end, 10);
        if (*end == '\0')
        {
            counter->value += n;
            return 0;
        }
    }
    fprintf(frame_stderr(frame), "usage: counter [add N | reset]\n");
    return 2;
}

static void counter_free(void *user_data)
{
    free(user_data);
}

/* ---- cd: an override that wraps migash's cd ------------------------------- */

/* Runs migash's cd; on success records the new directory in $MYSHELL_LASTDIR,
 * as a stand-in for whatever a real host would do (update a window title,
 * notify an IDE, ...). */
static int cd_builtin(miga_frame_t *frame, strlist_t *args, void *user_data)
{
    (void)user_data;
    int status = exec_call_default_builtin(frame, args);
    if (status == 0)
    {
        string_t *pwd = frame_get_variable_cstr(frame, "PWD");
        if (pwd)
        {
            frame_set_variable_cstr(frame, "MYSHELL_LASTDIR", string_cstr(pwd));
            string_destroy(&pwd);
        }
    }
    return status;
}

/* ---- start-up ------------------------------------------------------------- */

static bool add_builtins(miga_exec_t *executor, void *context)
{
    (void)context;

    if (exec_builtin_api_version() != MIGA_BUILTIN_API_VERSION)
    {
        fprintf(stderr, "myshell: libmigash builtin API %d, expected %d\n", exec_builtin_api_version(),
                MIGA_BUILTIN_API_VERSION);
        return false;
    }

    /* type reports our builtins as "... is a shell builtin (myshell)" */
    exec_set_builtin_provider_cstr(executor, "myshell");

    counter_t *counter = calloc(1, sizeof *counter);
    if (!counter)
        return false;

    const miga_builtin_def_t defs[] = {
        {.struct_size = sizeof(miga_builtin_def_t),
         .name = "counter",
         .fn = counter_builtin,
         .user_data = counter,
         .free_user_data = counter_free,
         .synopsis = "counter [add N | reset]"},
        {.struct_size = sizeof(miga_builtin_def_t),
         .name = "cd",
         .fn = cd_builtin,
         .synopsis = "cd [-L|-P] [directory]",
         .flags = MIGA_BUILTIN_FLAG_REPLACE}, /* overriding a regular builtin is deliberate */
    };
    size_t failed = 0;
    miga_builtin_status_t st = exec_define_builtins(executor, defs, sizeof defs / sizeof defs[0], &failed);
    if (st != MIGA_BUILTIN_OK)
    {
        fprintf(stderr, "myshell: cannot define builtin %s (status %d)\n", defs[failed].name, (int)st);
        if (failed == 0)
            free(counter); /* not owned by the shell yet */
        return false;
    }

    /* Special builtins (exit, set, trap, ...) cannot be disabled; regular ones can. */
    if (exec_disable_builtin(executor, "miga_cat") != MIGA_BUILTIN_OK)
        return false;

    return true;
}

int main(int argc, char **argv)
{
    return exec_shell_main(argc, argv, add_builtins, NULL);
}
