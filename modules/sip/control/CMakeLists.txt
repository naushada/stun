# Line protocol between the softphone UI and the SIP client (softphone/SPEC.md).

add_library(sip_control src/control_protocol.cpp)
target_include_directories(sip_control PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/inc)

add_executable(control-test test/control_test.cpp)
target_link_libraries(control-test PRIVATE sip_control)
add_test(NAME control-protocol COMMAND control-test)

# char is unsigned on ARM and signed on x86: run the same tests as on x86 too.
add_executable(control-test-signed-char test/control_test.cpp src/control_protocol.cpp)
target_include_directories(control-test-signed-char PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/inc)
target_compile_options(control-test-signed-char PRIVATE -fsigned-char)
add_test(NAME control-protocol-signed-char COMMAND control-test-signed-char)
