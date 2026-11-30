/* main.c - the migash program

  This file is part of Miga Shell.

  The shell's start-up lives in the library as exec_shell_main(), so that a
  program embedding libmigash can be a customised migash with the same
  command line (see docs/embedding-builtins.md).
*/
#include "libmigash.h"

int main(int argc, char **argv)
{
    return exec_shell_main(argc, argv, NULL, NULL);
}
