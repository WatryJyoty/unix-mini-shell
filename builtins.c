/*
 * =============================================================================
 *  builtins.c — Shell Built-in Commands
 * =============================================================================
 *
 *  WHY BUILTINS EXIST:
 *  ───────────────────
 *  Some commands CANNOT be external programs. They must run inside the shell
 *  process itself because they modify the shell's own state:
 *
 *    cd:    Changes the shell's working directory.
 *           If 'cd' were an external program, it would fork a child,
 *           chdir() in the child, then the child would exit.
 *           The parent shell's directory would be UNCHANGED.
 *
 *    exit:  Terminates the shell itself.
 *
 *    fg/bg: Manipulate the shell's job table and terminal control.
 *           External programs have no access to these.
 *
 *    jobs:  Reads the shell's internal job table.
 *
 *  DESIGN:
 *    is_builtin()     → checks if a command name is a builtin
 *    execute_builtin() → dispatches to the appropriate handler
 */

#include "shell.h"

/* ── List of builtin command names ───────────────────────────────────────── */
static const char *builtin_names[] = {
    "cd", "exit", "jobs", "fg", "bg", "history", "help", NULL
};

/*
 * ── is_builtin() ────────────────────────────────────────────────────────────
 *  Returns 1 if the command is a shell builtin, 0 otherwise.
 */
int is_builtin(const char *cmd)
{
    if (cmd == NULL) return 0;

    for (int i = 0; builtin_names[i] != NULL; i++) {
        if (strcmp(cmd, builtin_names[i]) == 0) {
            return 1;
        }
    }
    return 0;
}

/*
 * ── builtin_cd() ────────────────────────────────────────────────────────────
 *  Changes the current working directory.
 *
 *  Usage:
 *    cd          → go to HOME directory
 *    cd ~        → go to HOME directory
 *    cd path     → go to specified path
 *    cd -        → go to previous directory (OLDPWD)
 *
 *  System call: chdir()
 *    Changes the calling process's working directory.
 *    All subsequent relative paths are resolved from the new directory.
 *
 *  Environment variables:
 *    HOME:   user's home directory
 *    OLDPWD: previous working directory (set by cd)
 *    PWD:    current working directory (updated by cd)
 */
static int builtin_cd(Command *cmd)
{
    char *target;
    char old_cwd[512];

    /* Save current directory as OLDPWD */
    if (getcwd(old_cwd, sizeof(old_cwd)) == NULL) {
        old_cwd[0] = '\0';
    }

    if (cmd->argc < 2 || strcmp(cmd->args[1], "~") == 0) {
        /* No argument or ~ → go to HOME */
        target = getenv("HOME");
        if (target == NULL) {
            fprintf(stderr, "myshell: cd: HOME not set\n");
            return 1;
        }
    } else if (strcmp(cmd->args[1], "-") == 0) {
        /* cd - → go to previous directory */
        target = getenv("OLDPWD");
        if (target == NULL) {
            fprintf(stderr, "myshell: cd: OLDPWD not set\n");
            return 1;
        }
        printf("%s\n", target);     /* Print the path (like bash) */
    } else {
        target = cmd->args[1];
    }

    /*
     * chdir() changes the process's working directory.
     * Returns 0 on success, -1 on failure.
     */
    if (chdir(target) != 0) {
        fprintf(stderr, "myshell: cd: %s: %s\n", target, strerror(errno));
        return 1;
    }

    /* Update environment variables */
    setenv("OLDPWD", old_cwd, 1);

    char new_cwd[512];
    if (getcwd(new_cwd, sizeof(new_cwd)) != NULL) {
        setenv("PWD", new_cwd, 1);
    }

    return 0;
}

/*
 * ── builtin_fg() ────────────────────────────────────────────────────────────
 *  Brings a background/stopped job to the foreground.
 *
 *  Usage:
 *    fg        → resume most recent job
 *    fg N      → resume job number N
 *
 *  HOW IT WORKS:
 *    1. Find the job in the job table
 *    2. Send SIGCONT to the process group (in case it was stopped)
 *    3. Give the terminal to the job's process group (tcsetpgrp)
 *    4. Wait for it to finish or stop again
 *
 *  SIGCONT:
 *    If a process is stopped (by SIGTSTP), sending SIGCONT resumes it.
 *    If the process is already running, SIGCONT has no effect.
 *    We always send it just in case.
 */
static int builtin_fg(Command *cmd)
{
    int job_id;

    if (cmd->argc >= 2) {
        job_id = atoi(cmd->args[1]);
    } else {
        /* Find the most recent job */
        job_id = 0;
        for (int i = 0; i < MAX_JOBS; i++) {
            if (job_table[i].job_id > 0 && job_table[i].state != JOB_DONE) {
                if (job_table[i].job_id > job_id) {
                    job_id = job_table[i].job_id;
                }
            }
        }
    }

    Job *job = get_job_by_id(job_id);
    if (job == NULL) {
        fprintf(stderr, "myshell: fg: no such job: %d\n", job_id);
        return 1;
    }

    printf("%s\n", job->command);

    /*
     * Send SIGCONT to the entire process group.
     * kill(-pgid, sig) sends signal to all processes in group pgid.
     * The negative PID means "process group".
     */
    if (kill(-job->pgid, SIGCONT) < 0) {
        if (errno != ESRCH) {   /* ESRCH = no such process (already dead) */
            perror("myshell: fg: kill(SIGCONT)");
        }
    }

    job->state = JOB_RUNNING;

    /* Give the terminal to the job's process group */
    tcsetpgrp(shell_terminal, job->pgid);

    /* Wait for the job to finish or stop */
    int status;
    pid_t wpid;

    do {
        wpid = waitpid(job->pid, &status, WUNTRACED);
    } while (wpid == -1 && errno == EINTR);

    /* Take the terminal back */
    tcsetpgrp(shell_terminal, shell_pgid);

    if (WIFSTOPPED(status)) {
        job->state = JOB_STOPPED;
        printf("\n[%d]+ Stopped\t\t%s\n", job->job_id, job->command);
    } else {
        /* Job completed, remove from table */
        remove_job(job->job_id);
    }

    return 0;
}

/*
 * ── builtin_bg() ────────────────────────────────────────────────────────────
 *  Resumes a stopped job in the background.
 *
 *  Usage:
 *    bg        → resume most recent stopped job
 *    bg N      → resume job N in background
 *
 *  Unlike fg, we do NOT give the terminal to the job.
 *  We just send SIGCONT and mark it as running.
 *  The shell keeps the terminal and the prompt.
 */
static int builtin_bg(Command *cmd)
{
    int job_id;

    if (cmd->argc >= 2) {
        job_id = atoi(cmd->args[1]);
    } else {
        /* Find the most recent stopped job */
        job_id = 0;
        for (int i = 0; i < MAX_JOBS; i++) {
            if (job_table[i].job_id > 0 && job_table[i].state == JOB_STOPPED) {
                if (job_table[i].job_id > job_id) {
                    job_id = job_table[i].job_id;
                }
            }
        }
    }

    Job *job = get_job_by_id(job_id);
    if (job == NULL) {
        fprintf(stderr, "myshell: bg: no such job: %d\n", job_id);
        return 1;
    }

    printf("[%d]+ %s &\n", job->job_id, job->command);

    /* Send SIGCONT but don't give it the terminal */
    if (kill(-job->pgid, SIGCONT) < 0) {
        if (errno != ESRCH) {
            perror("myshell: bg: kill(SIGCONT)");
        }
    }

    job->state = JOB_RUNNING;
    return 0;
}

/*
 * ── builtin_help() ──────────────────────────────────────────────────────────
 *  Displays usage information.
 */
static int builtin_help(void)
{
    printf("\n");
    printf("╔══════════════════════════════════════════════════════════╗\n");
    printf("║              Unix Mini Shell — Help                     ║\n");
    printf("╠══════════════════════════════════════════════════════════╣\n");
    printf("║                                                        ║\n");
    printf("║  BUILT-IN COMMANDS:                                    ║\n");
    printf("║    cd [dir]        Change directory                    ║\n");
    printf("║    exit            Exit the shell                      ║\n");
    printf("║    jobs            List background/stopped jobs        ║\n");
    printf("║    fg [N]          Bring job N to foreground           ║\n");
    printf("║    bg [N]          Resume job N in background          ║\n");
    printf("║    history         Show command history                ║\n");
    printf("║    help            Show this help message              ║\n");
    printf("║                                                        ║\n");
    printf("║  FEATURES:                                             ║\n");
    printf("║    cmd1 | cmd2     Pipe (connect stdout → stdin)       ║\n");
    printf("║    cmd > file      Redirect output (truncate)          ║\n");
    printf("║    cmd >> file     Redirect output (append)            ║\n");
    printf("║    cmd < file      Redirect input from file            ║\n");
    printf("║    cmd &           Run command in background           ║\n");
    printf("║    Ctrl+C          Interrupt foreground process        ║\n");
    printf("║    Ctrl+Z          Stop foreground process             ║\n");
    printf("║    Ctrl+D          Exit shell                          ║\n");
    printf("║                                                        ║\n");
    printf("╚══════════════════════════════════════════════════════════╝\n");
    printf("\n");
    return 0;
}

/*
 * ── execute_builtin() ───────────────────────────────────────────────────────
 *  Dispatcher for builtin commands.
 *  Returns: 0 on success, 1 on error, -1 to exit the shell
 */
int execute_builtin(Command *cmd)
{
    if (cmd->args[0] == NULL) return 0;

    if (strcmp(cmd->args[0], "cd") == 0) {
        return builtin_cd(cmd);
    }

    if (strcmp(cmd->args[0], "exit") == 0) {
        /*
         * Check for running/stopped jobs before exiting.
         * Warn the user so they don't accidentally orphan processes.
         */
        int active_jobs = 0;
        for (int i = 0; i < MAX_JOBS; i++) {
            if (job_table[i].job_id > 0 && job_table[i].state != JOB_DONE) {
                active_jobs++;
            }
        }
        if (active_jobs > 0) {
            printf("myshell: there are %d active job(s). Use 'exit' again to force quit.\n",
                   active_jobs);
            /* A production shell would track if this is the second 'exit' */
        }
        printf("Goodbye!\n");
        exit(0);
    }

    if (strcmp(cmd->args[0], "jobs") == 0) {
        print_jobs();
        return 0;
    }

    if (strcmp(cmd->args[0], "fg") == 0) {
        return builtin_fg(cmd);
    }

    if (strcmp(cmd->args[0], "bg") == 0) {
        return builtin_bg(cmd);
    }

    if (strcmp(cmd->args[0], "history") == 0) {
        print_history();
        return 0;
    }

    if (strcmp(cmd->args[0], "help") == 0) {
        return builtin_help();
    }

    return 1;   /* Unknown builtin (shouldn't happen) */
}
