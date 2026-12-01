# Run a script with the shell and compare its output with the expected one.
#   cmake -DSHELL=<migash> -DSCRIPT=<file.sh> -DEXPECTED=<file.out> -P compare.cmake
# Line endings are normalized, so that the test also passes where standard
# output is a text stream that writes CR LF (Windows).
execute_process(
    COMMAND "${SHELL}" "${SCRIPT}"
    OUTPUT_VARIABLE actual
    ERROR_VARIABLE errors
    RESULT_VARIABLE status)
file(READ "${EXPECTED}" expected)
string(REPLACE "\r\n" "\n" actual "${actual}")
string(REPLACE "\r\n" "\n" expected "${expected}")
if(NOT status EQUAL 0)
    message(FATAL_ERROR "${SCRIPT} exited with status ${status}\n${errors}\n--- output:\n${actual}")
endif()
if(NOT actual STREQUAL expected)
    message(FATAL_ERROR "${SCRIPT}: output differs\n--- expected:\n${expected}--- actual:\n${actual}--- errors:\n${errors}")
endif()
