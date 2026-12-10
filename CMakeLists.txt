cmake_minimum_required(VERSION 3.15)
project(stun VERSION 1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Keep all build artifacts in the top-level build directory.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})

enable_testing()

# Homebrew's *.pc files bake in versioned Cellar paths (e.g.
# /opt/homebrew/Cellar/openssl@4/4.0.3/include) that go stale after upgrades.
# Those stale -I flags are harmless, but CMake's generator rejects the imported
# target. Drop non-existent include dirs from a pkg-config IMPORTED target.
function(stun_sanitize_pc_target _target)
    get_target_property(_incs ${_target} INTERFACE_INCLUDE_DIRECTORIES)
    if(_incs)
        set(_kept "")
        foreach(_d IN LISTS _incs)
            if(EXISTS "${_d}")
                list(APPEND _kept "${_d}")
            endif()
        endforeach()
        set_target_properties(${_target} PROPERTIES INTERFACE_INCLUDE_DIRECTORIES "${_kept}")
    endif()
endfunction()

add_subdirectory(modules/framework)
add_subdirectory(logging)
add_subdirectory(modules/stun/core)
add_subdirectory(modules/stun/client)
add_subdirectory(modules/stun/server)
add_subdirectory(modules/turn/core)
add_subdirectory(modules/turn/server)
add_subdirectory(modules/sip/client)
add_subdirectory(modules/sip/sdp)
add_subdirectory(modules/sip/media)
add_subdirectory(modules/sip/audio)
add_subdirectory(modules/sip/control)
add_subdirectory(library)
add_subdirectory(softphone/launcher)
add_subdirectory(modules/wifi)
add_subdirectory(modules/web)
add_subdirectory(modules/oled)

# Install layout, used by packaging (see yocto/SPEC.md). The libraries are
# static, so only the programs and the production configs are installed.
include(GNUInstallDirs)
install(TARGETS softphone-launcher wifi-helper web-bridge oled-ui sip-client stun-client stun-server turn-server
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES config/sip-prod.lua config/sip-device.lua config/sip-serve.lua config/turn-prod.lua
        DESTINATION ${CMAKE_INSTALL_DATADIR}/stun/config)
install(FILES modules/web/web/index.html DESTINATION ${CMAKE_INSTALL_DATADIR}/stun/web)

add_test(NAME install-layout
         COMMAND ${CMAKE_COMMAND} -DBUILD_DIR=${CMAKE_BINARY_DIR}
                 -P ${CMAKE_SOURCE_DIR}/cmake/install_test.cmake)
