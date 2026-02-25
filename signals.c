/*
 * =============================================================================
 *  signals.c — Signal Handling
 * =============================================================================
 *
 *  UNIX SIGNALS CRASH COURSE:
 *  ──────────────────────────
 *  Signals are asynchronous notifications sent to processes.
 *  They interrupt normal execution and invoke a "signal handler".
 *
 *  Key signals for a shell:
 *
 *  ┌──────────┬────────────┬─────────────────────────────────────────────┐
 *  │ Signal   │ Trigger    │ Default Action                              │
 *  ├──────────┼────────────┼─────────────────────────────────────────────┤
 *  │ SIGINT   │ Ctrl+C     │ Terminate process                          │
 *  │ SIGTSTP  │ Ctrl+Z     │ Stop (pause) process                       │
 *  │ SIGCHLD  │ Child exits│ Ignored (zombies accumulate)               │
 *  │ SIGCONT  │ fg/bg cmd  │ Resume stopped process                     │
 *  │ SIGQUIT  │ Ctrl+\     │ Terminate + core dump                      │
 *  │ SIGTTIN  │ BG read    │ Stop process                               │
 *  │ SIGTTOU  │ BG write   │ Stop process                               │
 *  └──────────┴────────────┴─────────────────────────────────────────────┘
 *
 *  SIGNAL ROUTING IN A SHELL:
 *  ──────────────────────────
 *  The terminal sends SIGINT/SIGTSTP to the FOREGROUND process group.
 *
 *  If the shell is in the foreground group → shell receives the signal.
 *  That's why the shell:
 *    1. Puts itself in its own process group
 *    2. Ignores SIGINT/SIGTSTP
 *    3. Puts child pipelines in separate groups
 *    4. Makes child groups the foreground (tcsetpgrp)
 *
 *  Result: Ctrl+C kills the child, not the shell.
 *
 *  ═══════════════════════════════════════════════════════════════════════
 *  SIGCHLD — The Most Important Signal for a Shell
 *  ═══════════════════════════════════════════════════════════════════════
 *
 *  When ANY child process exits or stops, the kernel sends SIGCHLD to
 *  the parent (our shell). Without handling SIGCHLD:
 *
 *    Problem 1: Background processes become zombies forever
 *    Problem 2: The shell never knows when a job finishes
 *
 *  Our handler:
 *    - Calls waitpid() in a loop with WNOHANG to reap all finished children
 *    - Updates the job table accordingly
 *
 *  NOTE ON ASYNC-SIGNAL-SAFETY:
 *  Signal handlers interrupt normal code at any point. Only certain
 *  functions are safe to call inside handlers (called "async-signal-safe").
 *  printf is NOT safe, but write() is. For simplicity, we keep our handler
 *  minimal and do most work in check_zombie_jobs() in the main loop.
 */

#include "shell.h"

/*
 * ── sigchld_handler() ───────────────────────────────────────────────────────
 *  Called when a child process exits or stops.
 *
 *  This is a MINIMAL handler. We just set a flag and let the main loop
 *  do the actual work (check_zombie_jobs). This avoids async-signal-safety
 *  issues.
 *
 *  In a more advanced shell, you'd use sigaction() with SA_RESTART
 *  and sa_flags for robust behavior.
 *
 *  WNOHANG: Don't block. Return immediately if no child has exited.
 *  We loop because multiple children could exit between handler invocations.
 */
void sigchld_handler(int sig)
{
    (void)sig;  /* Suppress unused parameter warning */

    int saved_errno = errno;    /* Save errno — handler must not alter it */

    int status;
    pid_t pid;

    /*
     * Reap ALL children that have exited since the last call.
     *
     * Why loop? Between the time we enter the handler and call waitpid,
     * multiple children might have exited. SIGCHLD is not queued —
     * if two children exit at the same time, we might only get one signal.
     */
    while ((pid = waitpid(-1, &status, WNOHANG | WUNTRACED)) > 0) {
        Job *job = get_job_by_pid(pid);
        if (job != NULL) {
            if (WIFEXITED(status) || WIFSIGNALED(status)) {
                job->state = JOB_DONE;
            } else if (WIFSTOPPED(status)) {
                job->state = JOB_STOPPED;
            }
        }
    }

    errno = saved_errno;    /* Restore errno */
}

/*
 * ── setup_signal_handlers() ─────────────────────────────────────────────────
 *  Installs signal handlers using sigaction() for reliability.
 *
 *  sigaction() vs signal():
 *    signal() has portability issues and undefined behavior on re-entry.
 *    sigaction() is the POSIX-standard way:
 *      - SA_RESTART: auto-restart interrupted system calls (like read())
 *      - SA_NOCLDSTOP: don't send SIGCHLD when child is stopped (optional)
 *
 *  We install SIGCHLD handler and keep SIGINT/SIGTSTP as SIG_IGN
 *  (already set in init_shell).
 */
void setup_signal_handlers(void)
{
    struct sigaction sa;

    /* ── SIGCHLD: child exited or stopped ────────────────────────────── */
    sa.sa_handler = sigchld_handler;
    sigemptyset(&sa.sa_mask);           /* Don't block other signals during handler */
    sa.sa_flags = SA_RESTART            /* Restart interrupted syscalls */
                | SA_NOCLDSTOP;         /* Don't notify on stop, only on exit */

    /*
     * sigaction() installs the handler:
     *   arg 1: which signal
     *   arg 2: new action (our handler)
     *   arg 3: old action (NULL = we don't care about previous handler)
     */
    if (sigaction(SIGCHLD, &sa, NULL) < 0) {
        perror("myshell: sigaction(SIGCHLD)");
        exit(1);
    }

    /*
     * SIGINT and SIGTSTP are already SIG_IGN from init_shell().
     * The shell must not respond to Ctrl+C or Ctrl+Z.
     * Children will reset these to SIG_DFL before exec.
     */
}
