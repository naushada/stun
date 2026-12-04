# RTP/RTCP media session (oRTP) + the MediaWorker active object.
find_package(PkgConfig REQUIRED)
pkg_check_modules(ORTP REQUIRED IMPORTED_TARGET ortp)
stun_sanitize_pc_target(PkgConfig::ORTP)
# ortp.pc does not pull its logging dependency; the log bridge needs it.
pkg_check_modules(BCTOOLBOX REQUIRED IMPORTED_TARGET bctoolbox)
stun_sanitize_pc_target(PkgConfig::BCTOOLBOX)

add_library(sip_media src/sip_media.cpp)
target_include_directories(sip_media PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/inc)
target_link_libraries(sip_media PUBLIC PkgConfig::ORTP PkgConfig::BCTOOLBOX stun_log)

add_library(sip_media_worker src/media_worker.cpp src/jitter_buffer.cpp)
target_include_directories(sip_media_worker PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/inc)
target_link_libraries(sip_media_worker PUBLIC sip_media sip_audio framework stun_log)

add_executable(sip-media-test test/sip_media_test.cpp)
target_link_libraries(sip-media-test PRIVATE sip_media)
add_test(NAME sip-media COMMAND sip-media-test)

add_executable(sip-media-worker-test test/media_worker_test.cpp)
target_link_libraries(sip-media-worker-test PRIVATE sip_media_worker)
target_include_directories(sip-media-worker-test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../audio/test)
add_test(NAME sip-media-worker COMMAND sip-media-worker-test)

add_executable(sip-jitter-buffer-test test/jitter_buffer_test.cpp)
target_link_libraries(sip-jitter-buffer-test PRIVATE sip_media_worker)
add_test(NAME sip-jitter-buffer COMMAND sip-jitter-buffer-test)
