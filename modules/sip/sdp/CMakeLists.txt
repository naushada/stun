# Minimal SDP offer/answer helpers (pure C++, no external deps).

add_library(sip_sdp src/sdp.cpp)
target_include_directories(sip_sdp PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/inc)

add_executable(sdp-test test/sdp_test.cpp)
target_link_libraries(sdp-test PRIVATE sip_sdp)
add_test(NAME sdp COMMAND sdp-test)
