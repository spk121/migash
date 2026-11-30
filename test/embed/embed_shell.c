/* embed_shell.c - a customised migash for the embedding tests: migash's own
 * start-up (exec_shell_main) with one builtin added and one disabled.
 *
 * With EMBED_SHELL_FAIL_INIT set in the environment the start-up callback
 * reports a failure, to test that path.
 */
#include <stdio.h>
#include <stdlib.h>

#include "libmigash.h"

static int hello(miga_frame_t *frame, strlist_t *args, void *user_data)
{
    const char *greeting = user_data;
    fprintf(frame_stdout(frame), "%s, %s\n", greeting,
            strlist_size(args) > 1 ? string_cstr(strlist_at(args, 1)) : "world");
    return 0;
}

static bool add_builtins(miga_exec_t *executor, void *context)
{
    (void)context;
    if (getenv("EMBED_SHELL_FAIL_INIT"))
        return false;
    exec_set_builtin_provider_cstr(executor, "embed_shell");
    static const miga_builtin_def_t defs[] = {
        {.struct_size = sizeof(miga_builtin_def_t), .name = "hello", .fn = hello, .user_data = "hello",
         .synopsis = "hello [name]"},
    };
    if (exec_define_builtins(executor, defs, 1, NULL) != MIGA_BUILTIN_OK)
        return false;
    return exec_disable_builtin(executor, "miga_cat") == MIGA_BUILTIN_OK;
}

int main(int argc, char **argv)
{
    return exec_shell_main(argc, argv, add_builtins, NULL);
}
