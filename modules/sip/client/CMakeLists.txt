# SIP client: Sofia-SIP nua wrapper + CLI.
find_package(PkgConfig REQUIRED)
pkg_check_modules(SOFIA REQUIRED IMPORTED_TARGET sofia-sip-ua)
stun_sanitize_pc_target(PkgConfig::SOFIA)

add_library(sip_client src/sip_client.cpp src/control_mode.cpp src/local_addr.cpp src/config_loader.cpp)
target_include_directories(sip_client PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/inc)
target_link_libraries(sip_client PUBLIC PkgConfig::SOFIA sip_media_worker sip_media sip_sdp sip_control stun_client stun_log)
target_link_libraries(sip_client PRIVATE framework)

add_executable(sip-client src/main.cpp)
target_link_libraries(sip-client PRIVATE sip_client stun_log framework)

add_executable(sip-client-test test/sip_client_test.cpp)
target_link_libraries(sip-client-test PRIVATE sip_client framework)
add_test(NAME sip-client COMMAND sip-client-test)

add_executable(control-mode-test test/control_mode_test.cpp)
target_link_libraries(control-mode-test PRIVATE sip_client framework)
add_test(NAME control-mode COMMAND control-mode-test)
