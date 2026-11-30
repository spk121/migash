#ifndef EXEC_COMMAND_H
#define EXEC_COMMAND_H

/**
 * exec_command.h - Simple command execution for miga
 *
 * This file declares the interface for executing simple commands within an
 * execution frame. It handles assignment-only commands, variable expansion,
 * redirection setup, command lookup, and external command execution.
 *
 * Simple commands are so complicated, they get their own module, lol.
 */

#include "ast.h"
#include "exec_types_internal.h"
#include "miga/type_pub.h"

/* Forward declarations */
struct ast_node_t;

/* ============================================================================
 * Simple Command Execution
 * ============================================================================ */

/**
 * Execute a simple command.
 *
 * Handles the complete simple command execution sequence:
 * - Assignment-only commands
 * - Variable expansion and assignment prefix handling
 * - Redirection setup and teardown
 * - Command lookup (special builtins, functions, regular builtins, external commands)
 * - External command execution (fork/exec, spawn, or system)
 */
exec_frame_execute_result_t exec_frame_execute_simple_command_impl(miga_frame_t *frame,
                                                                   const struct ast_node_t *node);

#ifdef MIGA_POSIX_API
/**
 * Replace the current process with cmd_name (searched in search_path when it
 * has no '/'; empty entries mean the current directory), running a file
 * without #! as a shell script. Returns only if the command could not be run:
 * 127 if it was not found, 126 if it was found but could not be executed
 * (a diagnostic has been written to stderr).
 */
int exec_command_replace(miga_frame_t *frame, const char *cmd_name, char *const argv[],
                         char *const *envp, const char *search_path);
#endif

#endif /* EXEC_COMMAND_H */
