# Audio capture/playback: G.711 μ-law codec, WAV PCM I/O, ALSA device backend.
find_package(PkgConfig REQUIRED)
pkg_check_modules(ALSA REQUIRED IMPORTED_TARGET alsa)

add_library(sip_audio src/g711.cpp src/wav.cpp src/audio_device.cpp)
target_include_directories(sip_audio PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/inc)
target_link_libraries(sip_audio PUBLIC PkgConfig::ALSA)

add_executable(audio-test test/audio_test.cpp)
target_link_libraries(audio-test PRIVATE sip_audio)
add_test(NAME audio COMMAND audio-test)
