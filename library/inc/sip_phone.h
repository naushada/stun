/* The SIP client as a library, for an app that cannot start it as a program
 * (iOS), or that prefers not to. It is `sip-client -a control` running on a thread
 * of the calling process; the UI talks to it over two pipes with the same line
 * protocol as the program's stdin and stdout (softphone/SPEC.md section 4).
 *
 * One phone per process: Sofia-SIP and the audio device are shared state.
 */
#ifndef SIP_PHONE_H
#define SIP_PHONE_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sip_phone sip_phone;

/* Starts the client with the Lua config in `config_path` (keys: docs/configuration.md).
 * Returns NULL if the config is bad or the client cannot start; the reason goes to
 * the log (stderr). */
sip_phone* sip_phone_start(const char* config_path);

/* Write command lines here ("CALL sip:bob@host\n", "ACCOUNT user password\n"...).
 * A line ends in '\n' only. Valid until sip_phone_stop; do not close it.
 * Once the client has stopped a write fails with EPIPE; on Apple systems that does not
 * raise SIGPIPE, elsewhere the caller should ignore SIGPIPE. */
int sip_phone_command_fd(const sip_phone* phone);

/* Read event lines from here ("REGISTERED\n", "INCOMING sip:...\n"...). Blocking;
 * use poll() to wait with a timeout. At end of file the client has stopped.
 * Valid until sip_phone_stop; do not close it. */
int sip_phone_event_fd(const sip_phone* phone);

/* Hangs up, unregisters, stops the client, closes both descriptors and frees
 * `phone`. Waits a few seconds for a clean stop, then forces it. NULL is ignored. */
void sip_phone_stop(sip_phone* phone);

#ifdef __cplusplus
}
#endif

#endif /* SIP_PHONE_H */
