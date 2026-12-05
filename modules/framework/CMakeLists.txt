# Framework: shared low-level utilities (byte order, event loop) + libevent.
find_package(PkgConfig REQUIRED)
pkg_check_modules(LIBEVENT REQUIRED IMPORTED_TARGET libevent)
pkg_check_modules(LIBEVENT_OPENSSL REQUIRED IMPORTED_TARGET libevent_openssl)
pkg_check_modules(LIBSSL REQUIRED IMPORTED_TARGET libssl)
pkg_check_modules(LIBCRYPTO REQUIRED IMPORTED_TARGET libcrypto)
# Lua's pkg-config name differs: lua5.4 on Debian/Ubuntu, lua on Homebrew/macOS.
pkg_check_modules(LUA IMPORTED_TARGET lua5.4)
if(NOT LUA_FOUND)
    pkg_check_modules(LUA REQUIRED IMPORTED_TARGET lua)
endif()

foreach(_pc IN ITEMS PkgConfig::LIBEVENT PkgConfig::LIBEVENT_OPENSSL PkgConfig::LIBSSL PkgConfig::LIBCRYPTO PkgConfig::LUA)
    stun_sanitize_pc_target(${_pc})
endforeach()

add_library(framework src/byte_order.cpp src/event_loop.cpp src/udp_socket.cpp src/crypto.cpp src/tcp.cpp src/tls.cpp src/lua_config.cpp src/unix_dgram.cpp)
target_include_directories(framework PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/inc)
target_link_libraries(framework PUBLIC PkgConfig::LIBEVENT PkgConfig::LIBEVENT_OPENSSL PkgConfig::LIBSSL PkgConfig::LIBCRYPTO PkgConfig::LUA)

add_executable(framework-crypto-test test/crypto_test.cpp)
target_link_libraries(framework-crypto-test PRIVATE framework)
add_test(NAME crypto COMMAND framework-crypto-test)

add_executable(framework-tcp-test test/tcp_test.cpp)
target_link_libraries(framework-tcp-test PRIVATE framework)
add_test(NAME tcp COMMAND framework-tcp-test)

add_executable(framework-lua-config-test test/lua_config_test.cpp)
target_link_libraries(framework-lua-config-test PRIVATE framework)
add_test(NAME lua-config COMMAND framework-lua-config-test)
