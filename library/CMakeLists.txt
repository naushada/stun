# The SIP client as a library with a small C API (library/README.md).
add_library(sip_phone STATIC src/sip_phone.cpp)
target_include_directories(sip_phone PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/inc)
target_link_libraries(sip_phone PUBLIC sip_client PRIVATE framework stun_log)
target_compile_options(sip_phone PRIVATE -Wall -Wextra -Werror)

add_executable(sip-phone-test test/sip_phone_test.cpp)
target_link_libraries(sip-phone-test PRIVATE sip_phone)
target_compile_options(sip-phone-test PRIVATE -Wall -Wextra -Werror)
add_test(NAME sip-phone COMMAND sip-phone-test)
