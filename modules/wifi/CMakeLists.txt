# Wi-Fi setup for the softphone (softphone/SPEC.md §7c).
find_package(Threads REQUIRED)
find_package(OpenSSL REQUIRED)

add_library(wifi src/wifi_helper.cpp)
target_include_directories(wifi PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/inc)
target_link_libraries(wifi PRIVATE framework sip_control OpenSSL::Crypto)

add_executable(wifi-helper src/main.cpp)
target_link_libraries(wifi-helper PRIVATE wifi)

add_executable(wifi-helper-test test/wifi_helper_test.cpp)
target_link_libraries(wifi-helper-test PRIVATE wifi framework Threads::Threads)
add_test(NAME wifi-helper COMMAND wifi-helper-test)
