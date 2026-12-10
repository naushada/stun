# sip_phone for iOS

Cross-builds the [sip_phone library](../README.md) and the libraries it needs
(OpenSSL, libevent, Lua, mbedTLS, bctoolbox, oRTP, Sofia-SIP) as static arm64
libraries, on a Mac with Xcode. iOS cannot be built in a container.

```sh
brew install cmake autoconf automake libtool pkgconf   # once
library/ios/build.sh iphonesimulator   # build/iphonesimulator/libsipphone.a
library/ios/build.sh iphoneos          # build/iphoneos/libsipphone.a
library/ios/build.sh xcframework       # both: build/SipPhone.xcframework
```

Everything goes into `library/ios/build/` (not in git). Each library is built once;
delete `build/<platform>/.<name>` to redo it, or set `ONLY="sofia ortp"` to run only
some steps. Minimum iOS is 15.

Changes made for iOS, all in the build script or behind `CMAKE_SYSTEM_NAME STREQUAL "iOS"`:

- Sofia-SIP: the macOS-only network-change notification (SystemConfiguration) is
  switched off; the file's own stub is used.
- bctoolbox: its iOS app-extension framework target is skipped.
- Lua: `os.execute` always fails and reports no shell (`system()` is unavailable on iOS).
- `modules/sip/audio`: `audio_device.cpp` is compiled as Objective-C++ and links
  AVFoundation, because miniaudio uses AVAudioSession there.

Status: builds for the simulator and the device, and the four `sip_phone_*`
functions are in the archive. Not yet run inside an app.
