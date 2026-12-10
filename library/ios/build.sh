#!/bin/bash
# Cross-builds sip_phone (library/) and everything it needs for iOS, on a Mac with Xcode:
#
#   library/ios/build.sh iphonesimulator     # arm64 simulator (Apple-silicon Mac)
#   library/ios/build.sh iphoneos            # arm64 device
#   library/ios/build.sh xcframework         # both, as build/SipPhone.xcframework
#   ONLY="openssl lua" library/ios/build.sh ...   # only these steps
#
# Needs: Xcode, cmake, autoconf, automake, glibtoolize (brew install autoconf automake libtool
# cmake pkgconf). Everything is built static and into library/ios/build/ (not in git).
# The Android build of the same libraries: soft-phone/android/native/Dockerfile.
set -euo pipefail

# the build must not depend on the shell's own compiler settings (e.g. Homebrew llvm flags)
unset CPPFLAGS CFLAGS CXXFLAGS CPATH LIBRARY_PATH SDKROOT

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
WORK=$HERE/build
SRC=$WORK/src
MIN_IOS=15.0
JOBS=$(sysctl -n hw.ncpu)

if [ "${1:-}" = "xcframework" ]; then
    "$0" iphonesimulator
    "$0" iphoneos
    rm -rf "$WORK/SipPhone.xcframework"
    xcodebuild -create-xcframework \
        -library "$WORK/iphonesimulator/libsipphone.a" -headers "$ROOT/library/inc" \
        -library "$WORK/iphoneos/libsipphone.a" -headers "$ROOT/library/inc" \
        -output "$WORK/SipPhone.xcframework"
    echo "built $WORK/SipPhone.xcframework"
    exit 0
fi

PLATFORM=${1:-iphonesimulator}
case "$PLATFORM" in
    iphonesimulator) TARGET=arm64-apple-ios$MIN_IOS-simulator ;;
    iphoneos)        TARGET=arm64-apple-ios$MIN_IOS ;;
    *) echo "usage: $0 iphonesimulator|iphoneos|xcframework" >&2; exit 2 ;;
esac

OUT=$WORK/$PLATFORM
PREFIX=$OUT/deps
BUILD=$OUT/b
mkdir -p "$SRC" "$PREFIX/lib/pkgconfig" "$BUILD"

SDK=$(xcrun --sdk "$PLATFORM" --show-sdk-path)
CC=$(xcrun --sdk "$PLATFORM" -f clang)
CXX=$(xcrun --sdk "$PLATFORM" -f clang++)
AR=$(xcrun --sdk "$PLATFORM" -f ar)
RANLIB=$(xcrun --sdk "$PLATFORM" -f ranlib)
FLAGS="-target $TARGET -isysroot $SDK -O2 -I$PREFIX/include"
LDFLAGS="-target $TARGET -isysroot $SDK -L$PREFIX/lib"

# only the libraries built here, never Homebrew's
export PKG_CONFIG_LIBDIR=$PREFIX/lib/pkgconfig
unset PKG_CONFIG_PATH
export PATH=$HERE/bin:$PATH

CMAKE_DEP=(-DCMAKE_SYSTEM_NAME=iOS "-DCMAKE_OSX_SYSROOT=$PLATFORM" -DCMAKE_OSX_ARCHITECTURES=arm64
    "-DCMAKE_OSX_DEPLOYMENT_TARGET=$MIN_IOS" "-DCMAKE_INSTALL_PREFIX=$PREFIX"
    "-DCMAKE_PREFIX_PATH=$PREFIX" "-DCMAKE_FIND_ROOT_PATH=$PREFIX" -DCMAKE_BUILD_TYPE=Release
    -DBUILD_SHARED_LIBS=OFF -DCMAKE_POLICY_VERSION_MINIMUM=3.5
    "-DCMAKE_C_FLAGS=-I$PREFIX/include" "-DCMAKE_CXX_FLAGS=-I$PREFIX/include"
    -DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY)

# step NAME COMMAND...: runs once; delete $OUT/.NAME to redo it
step() {
    local name=$1; shift
    if [ -n "${ONLY:-}" ] && [[ " $ONLY " != *" $name "* ]]; then return; fi
    if [ -e "$OUT/.$name" ]; then echo "== $name: done already"; return; fi
    echo "== $name"
    ( set -e; "$@" )
    touch "$OUT/.$name"
}

fetch() {  # fetch URL FILE: downloaded once, shared by both platforms
    [ -e "$SRC/$2" ] && return 0
    curl -fsSL "$1" -o "$SRC/$2.part"
    mv "$SRC/$2.part" "$SRC/$2"
}

unpack() {  # unpack ARCHIVE DIR: a fresh copy of the source for this platform
    rm -rf "$BUILD/$2"; mkdir -p "$BUILD/$2"
    tar xf "$SRC/$1" -C "$BUILD/$2" --strip-components=1
}

clone() {  # clone URL TAG DIR
    rm -rf "$BUILD/$3"
    git clone -q --depth 1 --branch "$2" "$1" "$BUILD/$3"
}

build_openssl() {
    fetch https://github.com/openssl/openssl/releases/download/openssl-3.0.16/openssl-3.0.16.tar.gz openssl.tgz
    unpack openssl.tgz openssl
    cd "$BUILD/openssl"
    CC=$CC CFLAGS="$FLAGS" LDFLAGS="$LDFLAGS" ./Configure darwin64-arm64-cc no-shared no-tests no-async no-dso \
        no-engine "--prefix=$PREFIX" --libdir=lib
    make -j"$JOBS" build_libs
    make install_dev
}

build_libevent() {
    fetch https://github.com/libevent/libevent/releases/download/release-2.1.12-stable/libevent-2.1.12-stable.tar.gz libevent.tgz
    unpack libevent.tgz libevent
    cd "$BUILD/libevent"
    CC=$CC CPPFLAGS="$FLAGS" CFLAGS="$FLAGS" LDFLAGS="$LDFLAGS" ./configure --host=arm-apple-darwin "--prefix=$PREFIX" \
        --disable-shared --enable-static --disable-samples --disable-libevent-regress --disable-debug-mode
    make -j"$JOBS"
    make install
}

build_lua() {
    fetch https://www.lua.org/ftp/lua-5.4.7.tar.gz lua.tgz
    unpack lua.tgz lua
    cd "$BUILD/lua"
    # iOS marks system() unavailable: os.execute is not needed on a phone
    sed -i '' 's/stat = l_system(cmd);/stat = (cmd == NULL) ? 0 : -1;/' src/loslib.c
    make -C src -j"$JOBS" CC="$CC" AR="$AR rcu" RANLIB="$RANLIB" MYCFLAGS="$FLAGS -DLUA_USE_POSIX" \
        MYLDFLAGS="$LDFLAGS" liblua.a
    mkdir -p "$PREFIX/include"
    cp src/lua.h src/luaconf.h src/lualib.h src/lauxlib.h src/lua.hpp "$PREFIX/include/"
    cp src/liblua.a "$PREFIX/lib/liblua5.4.a"
    printf 'prefix=%s\nName: lua5.4\nDescription: Lua\nVersion: 5.4.7\nLibs: -L${prefix}/lib -llua5.4\nCflags: -I${prefix}/include\n' \
        "$PREFIX" > "$PREFIX/lib/pkgconfig/lua5.4.pc"
}

cmake_dep() {  # cmake_dep DIR [extra cmake args]: configure, build and install a CMake project
    local dir=$1; shift
    cmake -S "$BUILD/$dir" -B "$BUILD/$dir/out" "${CMAKE_DEP[@]}" "$@"
    cmake --build "$BUILD/$dir/out" -j "$JOBS"
    cmake --install "$BUILD/$dir/out"
}

build_mbedtls() {
    fetch https://github.com/Mbed-TLS/mbedtls/archive/refs/tags/v2.28.9.tar.gz mbedtls.tgz
    unpack mbedtls.tgz mbedtls
    cmake_dep mbedtls -DENABLE_TESTING=OFF -DENABLE_PROGRAMS=OFF -DMBEDTLS_FATAL_WARNINGS=OFF
}

build_bctoolbox() {
    clone https://github.com/BelledonneCommunications/bctoolbox.git 5.2.114 bctoolbox
    # its iOS-only framework (app-extension helpers) links a shared library we do not build
    sed -i '' 's/^\tif(IOS)$/\tif(FALSE)/' "$BUILD/bctoolbox/src/CMakeLists.txt"
    cmake_dep bctoolbox -DENABLE_TESTS_COMPONENT=OFF -DENABLE_UNIT_TESTS=OFF -DENABLE_STRICT=OFF \
        -DENABLE_DECAF=OFF -DENABLE_SHARED=OFF -DENABLE_STATIC=ON
}

build_ortp() {
    clone https://github.com/BelledonneCommunications/ortp.git 5.2.114 ortp
    cmake_dep ortp -DENABLE_DOC=OFF -DENABLE_UNIT_TESTS=OFF -DENABLE_STRICT=OFF \
        -DENABLE_SHARED=OFF -DENABLE_STATIC=ON
}

build_sofia() {
    clone https://github.com/freeswitch/sofia-sip.git v1.13.17 sofia-sip
    cd "$BUILD/sofia-sip"
    # network-change notification uses macOS-only SystemConfiguration calls; iOS gets the
    # stub the file already has for other systems
    sed -i '' -E 's/defined ?\(__APPLE_CC__\)/0/g' libsofia-sip-ua/su/su_os_nw.c
    ./bootstrap.sh
    CC=$CC CPPFLAGS="$FLAGS" CFLAGS="$FLAGS -std=gnu11 -D__bswap_64=__builtin_bswap64" LDFLAGS="$LDFLAGS" ./configure --host=arm-apple-darwin \
        "--prefix=$PREFIX" --disable-shared --enable-static --with-openssl --without-glib --without-doxygen \
        LIBS="-lssl -lcrypto"
    make -j"$JOBS"
    make install
    sed -i '' 's|^Libs:.*|& -lssl -lcrypto -lz|' "$PREFIX/lib/pkgconfig/sofia-sip-ua.pc"
}

# sip_phone and the project libraries under it, then one archive with every dependency inside
build_stun() {
    cmake -S "$ROOT" -B "$OUT/stun" "${CMAKE_DEP[@]}" -DCMAKE_MACOSX_BUNDLE=OFF -DCMAKE_INSTALL_PREFIX="$OUT/stun-install"
    cmake --build "$OUT/stun" -j "$JOBS" --target sip_phone
}

package() {
    local libs=("$OUT"/stun/lib*.a)
    for lib in "$PREFIX"/lib/*.a; do
        case "$lib" in */libevent.a) ;; *) libs+=("$lib") ;; esac  # libevent.a repeats core+extra
    done
    rm -f "$OUT/libsipphone.a"
    xcrun libtool -static -o "$OUT/libsipphone.a" "${libs[@]}"
    echo "built $OUT/libsipphone.a ($(du -h "$OUT/libsipphone.a" | cut -f1))"
}

step openssl build_openssl
step libevent build_libevent
step lua build_lua
step mbedtls build_mbedtls
step bctoolbox build_bctoolbox
step ortp build_ortp
step sofia build_sofia
build_stun  # always: cmake rebuilds only what changed
echo "== libraries built in $PREFIX"
package
