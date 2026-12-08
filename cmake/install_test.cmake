# Installs the build into a scratch prefix and checks what a package (such as a
# Yocto recipe) would get. Run by CTest with -DBUILD_DIR=<build directory>.
set(prefix "${BUILD_DIR}/install-test")
file(REMOVE_RECURSE "${prefix}")
execute_process(COMMAND ${CMAKE_COMMAND} --install "${BUILD_DIR}" --prefix "${prefix}"
                RESULT_VARIABLE result OUTPUT_QUIET)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "cmake --install failed: ${result}")
endif()

set(expected
    bin/sip-client
    bin/softphone-launcher
    bin/stun-client
    bin/stun-server
    bin/turn-server
    bin/oled-ui
    bin/web-bridge
    bin/wifi-helper
    share/stun/config/sip-prod.lua
    share/stun/config/sip-device.lua
    share/stun/config/sip-serve.lua
    share/stun/config/turn-prod.lua
    share/stun/web/index.html)
file(GLOB_RECURSE installed RELATIVE "${prefix}" "${prefix}/*")
list(SORT installed)
list(SORT expected)
# Exactly these: no test programs, libraries or sample configs.
if(NOT installed STREQUAL expected)
    message(FATAL_ERROR "installed [${installed}], expected [${expected}]")
endif()

# The installed program must start from its new location.
execute_process(COMMAND "${prefix}/bin/sip-client" -h
                RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE out)
if(NOT out MATCHES "usage: sip-client")
    message(FATAL_ERROR "installed sip-client did not run (${result}): ${out}")
endif()
