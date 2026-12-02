# Audio capture/playback: G.711 μ-law codec, WAV PCM I/O, miniaudio backend.
# miniaudio dlopen()s its platform backend at runtime (ALSA/CoreAudio/…), so no
# audio dev package is needed at build time.

add_library(sip_audio src/g711.cpp src/wav.cpp src/audio_device.cpp)
target_include_directories(sip_audio PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
    ${CMAKE_SOURCE_DIR}/thirdparty/miniaudio)
target_link_libraries(sip_audio PUBLIC stun_log)

if(APPLE)
    target_link_libraries(sip_audio PUBLIC
        "-framework CoreFoundation" "-framework CoreAudio" "-framework AudioToolbox")
endif()

add_executable(audio-test test/audio_test.cpp)
target_link_libraries(audio-test PRIVATE sip_audio)
add_test(NAME audio COMMAND audio-test)
