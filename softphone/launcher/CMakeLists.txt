# The C program that spawns the softphone UI and the SIP client (softphone/SPEC.md).
enable_language(C)

add_executable(softphone-launcher src/launcher.c)
set_target_properties(softphone-launcher PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
target_compile_definitions(softphone-launcher PRIVATE _POSIX_C_SOURCE=200809L)
target_compile_options(softphone-launcher PRIVATE -Wall -Wextra -Werror)

add_test(NAME launcher
         COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/test/launcher_test.sh $<TARGET_FILE:softphone-launcher>)
