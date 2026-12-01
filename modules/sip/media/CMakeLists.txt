# RTP/RTCP media session (oRTP).
find_package(PkgConfig REQUIRED)
pkg_check_modules(ORTP REQUIRED IMPORTED_TARGET ortp)
stun_sanitize_pc_target(PkgConfig::ORTP)

add_library(sip_media src/sip_media.cpp)
target_include_directories(sip_media PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/inc)
target_link_libraries(sip_media PUBLIC PkgConfig::ORTP)

add_executable(sip-media-test test/sip_media_test.cpp)
target_link_libraries(sip-media-test PRIVATE sip_media)
add_test(NAME sip-media COMMAND sip-media-test)
