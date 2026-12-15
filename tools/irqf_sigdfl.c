/* irqf-sigdfl - demo addendum helper (not part of the RC2 build-29 binary set).
 *
 *   irqf-sigdfl program [args...]
 *
 * Restores the default disposition of SIGHUP, SIGTERM and SIGINT, removes them
 * from the signal mask, then execs the program (same pid).
 *
 * Why: a signal that is IGNORED when a process starts (e.g. under nohup, or
 * after `trap '' HUP`) stays ignored across sudo and exec. devc-irqf (build 29)
 * blocks SIGHUP and collects it with sigwait() as the operator RESET; an ignored
 * signal is discarded before it becomes pending, so sigwait() never sees it and
 * the RESET is silently lost. Measured on the Pi: evidence/demo/T07_*.txt.
 * Running the driver through this helper gives it the disposition it expects.
 */
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    static const int sigs[] = { SIGHUP, SIGTERM, SIGINT };
    sigset_t set;
    size_t i;

    if (argc < 2) {
        fprintf(stderr, "usage: irqf-sigdfl program [args...]\n");
        return 2;
    }
    sigemptyset(&set);
    for (i = 0; i < sizeof sigs / sizeof sigs[0]; i++) {
        if (signal(sigs[i], SIG_DFL) == SIG_ERR) {
            fprintf(stderr, "irqf-sigdfl: signal(%d): %s\n", sigs[i], strerror(errno));
            return 2;
        }
        sigaddset(&set, sigs[i]);
    }
    if (sigprocmask(SIG_UNBLOCK, &set, NULL) != 0) {
        fprintf(stderr, "irqf-sigdfl: sigprocmask: %s\n", strerror(errno));
        return 2;
    }
    execvp(argv[1], argv + 1);
    fprintf(stderr, "irqf-sigdfl: exec %s: %s\n", argv[1], strerror(errno));
    return 127;
}
