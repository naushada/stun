# softphone-launcher

Starts the Java UI and the SIP client, connects them with two pipes, and waits
for both to finish. Source: [`src/launcher.c`](src/launcher.c). Where it fits:
[softphone/SPEC.md](../SPEC.md) section 2.

```sh
softphone-launcher [-g <grace-ms>] <ui command...> -- <client command...>
```

Exit status: 0 if both programs exited with 0 on their own, 2 for a usage
error, otherwise 1.

## The pipes

There are two, and each program holds the opposite end of each:

| Pipe | Written by | Read by |
|---|---|---|
| `commands` | UI (its stdout) | SIP client (its stdin) |
| `events` | SIP client (its stdout) | UI (its stdin) |

stderr and the environment are inherited by both programs, so their error
messages appear where the launcher's do.

## Setting up the descriptors

- `open_standard_fds()` keeps descriptors 0, 1 and 2 occupied (opening
  `/dev/null` if one is closed). Otherwise `pipe()` could return one of those
  numbers and the `dup2()` calls below would mix up the pipes and the standard
  streams.
- `dup2()` runs **in the child only**, after `fork()`. Every process has its own
  descriptor table and `fork()` copies it, so the launcher's own 0, 1 and 2 are
  never changed. The second `fork()` therefore starts from the same table as the
  first.

```text
launcher           0,1,2 unchanged
  +-- fork #1  dup2(events[0], 0); dup2(commands[1], 1)  -> exec UI
  +-- fork #2  dup2(commands[0], 0); dup2(events[1], 1)  -> exec SIP client
```

- The pipe ends are created with `FD_CLOEXEC`, so the originals vanish when each
  program starts. The `dup2()` copies do not carry that flag and survive, which
  leaves each program with only its own two pipe ends.
- After both forks the launcher closes all four of its own pipe ends. If it kept
  them open, a program reading a pipe would never see end of file when the other
  side exited.

## Signals

Before forking, the launcher blocks `SIGCHLD`, `SIGINT`, `SIGTERM` and `SIGHUP`
(except any that were already ignored, for example under `nohup`), and collects
them with `sigwait()` in `supervise()`. The children get the original signal
mask back in `spawn()`.

## Waiting and shutting down: `supervise()`

The loop runs until both programs have gone.

```text
RUNNING --a program exits--> EOF_GIVEN --deadline--> TERMINATED --deadline--> KILLED
   |                            ^                         ^
   +-- stop signal ------------+--- SIGTERM to both ------+
```

Each pass:

1. **Reap:** `waitpid(WNOHANG)` for each program. A finished program is
   recorded as gone. A non-zero exit, or death by a signal, is reported and
   marks the run as failed. The first one to finish moves `RUNNING` to
   `EOF_GIVEN` and starts the grace period.
2. **Done:** if both are gone, return whether anything failed.
3. **Escalate:** when the deadline passes, send `SIGTERM` (from `EOF_GIVEN`) or
   `SIGKILL` (from `TERMINATED`) to the remaining program, and start another
   grace period. This marks the run as failed.
4. **Wait:** in `RUNNING` and `KILLED` block in `sigwait()`; otherwise use
   `sigtimedwait()` with the time left to the deadline.
5. **Stop signal:** anything other than `SIGCHLD` marks the run as failed and,
   in `RUNNING` or `EOF_GIVEN`, sends `SIGTERM` to both.

Why the first exit works as a shutdown request: with the launcher's pipe ends
closed, the survivor reads end of file when the other program exits and can
leave on its own within the grace period (`-g`, default 5000 ms, at most
600000 ms). Only then does it get `SIGTERM`, and last `SIGKILL`.

`SIGCHLD` that arrives before the first wait is not lost, because the reap step
runs first on every pass.

## Tests

[`test/launcher_test.sh`](test/launcher_test.sh).
