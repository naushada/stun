/*
 * softphone-launcher: starts the softphone UI and the SIP client and connects
 * them with two pipes (see softphone/SPEC.md).
 *
 *     softphone-launcher [-g <grace-ms>] <ui command...> -- <client command...>
 *
 * UI stdout -> client stdin and client stdout -> UI stdin. stderr and the
 * environment are inherited by both.
 *
 * When one program exits, the other sees end of file and has <grace-ms> to
 * finish; then it gets SIGTERM, and after another <grace-ms> SIGKILL. SIGTERM,
 * SIGINT or SIGHUP to the launcher stops both the same way, starting at SIGTERM.
 *
 * Exit status: 0 if both programs exited with 0 on their own, 2 for a usage
 * error, otherwise 1.
 */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define DEFAULT_GRACE_MS 5000
#define MAX_GRACE_MS 600000

enum { UI, CLIENT, CHILDREN };

static const char *const names[CHILDREN] = {"UI", "SIP client"};

static int usage(void)
{
    fprintf(stderr, "usage: softphone-launcher [-g <grace-ms>] <ui command...> -- <client command...>\n");
    return 2;
}

/* Keep descriptors 0-2 occupied, so that pipe() never returns one of them. */
static int open_standard_fds(void)
{
    for (int fd = 0; fd <= 2; ++fd) {
        if (fcntl(fd, F_GETFD) < 0 && open("/dev/null", O_RDWR) != fd)
            return -1;
    }
    return 0;
}

/* A pipe whose ends are closed on exec; dup2() clears that for the copies. */
static int make_pipe(int fds[2])
{
    if (pipe(fds) < 0)
        return -1;
    if (fcntl(fds[0], F_SETFD, FD_CLOEXEC) < 0 || fcntl(fds[1], F_SETFD, FD_CLOEXEC) < 0)
        return -1;
    return 0;
}

static pid_t spawn(char **argv, int in, int out, const sigset_t *mask)
{
    pid_t pid = fork();
    if (pid != 0)
        return pid;

    sigprocmask(SIG_SETMASK, mask, NULL);
    if (dup2(in, STDIN_FILENO) >= 0 && dup2(out, STDOUT_FILENO) >= 0)
        execvp(argv[0], argv);
    fprintf(stderr, "softphone-launcher: cannot start %s: %s\n", argv[0], strerror(errno));
    _exit(127);
}

static long long now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static void signal_children(const pid_t pids[CHILDREN], int sig)
{
    for (int i = 0; i < CHILDREN; ++i) {
        if (pids[i] > 0)
            kill(pids[i], sig);
    }
}

/* Wait until both children are gone, escalating as described at the top. */
static int supervise(pid_t pids[CHILDREN], const sigset_t *waited, long grace_ms)
{
    enum { RUNNING, EOF_GIVEN, TERMINATED, KILLED } phase = RUNNING;
    long long deadline = 0;
    int failed = 0;

    for (;;) {
        for (int i = 0; i < CHILDREN; ++i) {
            int status;
            if (pids[i] <= 0 || waitpid(pids[i], &status, WNOHANG) != pids[i])
                continue;
            pids[i] = 0;
            if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
                failed = 1;
                if (WIFSIGNALED(status))
                    fprintf(stderr, "softphone-launcher: %s ended by signal %d\n", names[i], WTERMSIG(status));
                else
                    fprintf(stderr, "softphone-launcher: %s exited with %d\n", names[i], WEXITSTATUS(status));
            }
            if (phase == RUNNING) {
                phase = EOF_GIVEN;
                deadline = now_ms() + grace_ms;
            }
        }
        if (pids[UI] <= 0 && pids[CLIENT] <= 0)
            return failed;

        if ((phase == EOF_GIVEN || phase == TERMINATED) && now_ms() >= deadline) {
            const int sig = phase == EOF_GIVEN ? SIGTERM : SIGKILL;
            fprintf(stderr, "softphone-launcher: sending signal %d to the remaining program\n", sig);
            signal_children(pids, sig);
            phase = phase == EOF_GIVEN ? TERMINATED : KILLED;
            deadline = now_ms() + grace_ms;
            failed = 1;
        }

        int sig;
        if (phase == RUNNING || phase == KILLED) {
            if (sigwait(waited, &sig) != 0)
                continue;
        } else {
            long long left = deadline - now_ms();
            if (left < 0)
                left = 0;
            struct timespec timeout = {left / 1000, (left % 1000) * 1000000};
            sig = sigtimedwait(waited, NULL, &timeout);
        }
        if (sig > 0 && sig != SIGCHLD) {
            failed = 1;
            if (phase == RUNNING || phase == EOF_GIVEN) {
                signal_children(pids, SIGTERM);
                phase = TERMINATED;
                deadline = now_ms() + grace_ms;
            }
        }
    }
}

int main(int argc, char **argv)
{
    long grace_ms = DEFAULT_GRACE_MS;
    int first = 1;

    if (argc > 2 && strcmp(argv[1], "-g") == 0) {
        char *end;
        errno = 0;
        grace_ms = strtol(argv[2], &end, 10);
        if (errno || end == argv[2] || *end || grace_ms < 0 || grace_ms > MAX_GRACE_MS)
            return usage();
        first = 3;
    }

    int separator = first;
    while (separator < argc && strcmp(argv[separator], "--") != 0)
        ++separator;
    if (separator == first || separator >= argc - 1)
        return usage();
    argv[separator] = NULL;

    if (open_standard_fds() < 0)
        return 1;

    /* Collect these with sigwait; leave ignored ones ignored (e.g. nohup). */
    const int stop_signals[] = {SIGINT, SIGTERM, SIGHUP};
    sigset_t waited, original;
    sigemptyset(&waited);
    signal(SIGCHLD, SIG_DFL);
    sigaddset(&waited, SIGCHLD);
    for (size_t i = 0; i < sizeof stop_signals / sizeof stop_signals[0]; ++i) {
        struct sigaction old;
        if (sigaction(stop_signals[i], NULL, &old) == 0 && old.sa_handler != SIG_IGN)
            sigaddset(&waited, stop_signals[i]);
    }
    sigprocmask(SIG_BLOCK, &waited, &original);

    int commands[2], events[2];
    if (make_pipe(commands) < 0 || make_pipe(events) < 0) {
        perror("softphone-launcher: pipe");
        return 1;
    }

    pid_t pids[CHILDREN];
    pids[UI] = spawn(argv + first, events[0], commands[1], &original);
    pids[CLIENT] = pids[UI] > 0 ? spawn(argv + separator + 1, commands[0], events[1], &original) : -1;

    /* Otherwise neither program would ever see end of file. */
    close(commands[0]);
    close(commands[1]);
    close(events[0]);
    close(events[1]);

    if (pids[CLIENT] < 0) {
        perror("softphone-launcher: fork");
        signal_children(pids, SIGKILL);
        return 1;
    }
    return supervise(pids, &waited, grace_ms);
}
