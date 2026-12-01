# Audio capture/playback primitives: G.711 μ-law codec + WAV PCM I/O.

add_library(sip_audio src/g711.cpp src/wav.cpp)
target_include_directories(sip_audio PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/inc)

add_executable(audio-test test/audio_test.cpp)
target_link_libraries(audio-test PRIVATE sip_audio)
add_test(NAME audio COMMAND audio-test)
