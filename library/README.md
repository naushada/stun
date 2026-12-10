# sip_phone: the SIP client as a library

`sip-client -a control` running on a thread of the calling process, with a small C API
([`inc/sip_phone.h`](inc/sip_phone.h)). For an app that cannot start the client as a
program (an iOS app may not start child processes) or does not want to.

```c
sip_phone* p = sip_phone_start("/path/sip.lua");   // Lua config: docs/configuration.md
write(sip_phone_command_fd(p), "ACCOUNT alice secret\n", 21);
/* read event lines from sip_phone_event_fd(p): "REGISTERED\n", "INCOMING sip:...\n" ... */
sip_phone_stop(p);                                  // QUIT, join, close, free
```

The two descriptors carry the same line protocol as the program's stdin and stdout
([softphone/SPEC.md](../softphone/SPEC.md) section 4), so a UI written for the program
works unchanged. When the client stops (`QUIT`, or an error) the event descriptor
reaches end of file; `sip_phone_stop` is still called to free it.

- One phone per process (Sofia-SIP and the audio device are shared state).
- Logs go to stderr, as with the program.
- The configuration is read by `sip::client::load_config_file`
  ([`modules/sip/client`](../modules/sip/client/inc/config_loader.h)), the same code the
  program now uses.

Test: `ctest -R sip-phone` (in the container: `podman build .`, then
`podman run --rm <image> sh -c 'cd build && ctest -R sip-phone'`).

Not done: a single archive of the library and its dependencies for iOS (built on a Mac
with Xcode), and the Swift side.
