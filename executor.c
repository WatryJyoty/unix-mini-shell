/*
 * =============================================================================
 *  executor.c — Pipeline Execution Engine
 * =============================================================================
 *
 *  This is the most complex module. It orchestrates:
 *    - Process creation with fork()
 *    - Program loading with execvp()
 *    - Inter-process communication with pipe()
 *    - File descriptor manipulation with dup2()
 *    - Process group management for job control
 *    - Foreground/background execution
 *
 *  ═══════════════════════════════════════════════════════════════════════════
 *  HOW A PIPELINE EXECUTES (e.g., "ls -l | grep txt | wc -l")
 *  ═══════════════════════════════════════════════════════════════════════════
 *
 *  Shell (parent)
 *    │
 *    ├── Creates pipe[0]: fd[0]=read, fd[1]=write
 *    ├── fork() → Child 1: "ls -l"
 *    │              ├── dup2(pipe[0].write → stdout)   // stdout goes to pipe
 *    │              ├── close unused fds
 *    │              └── execvp("ls", ["ls", "-l"])
 *    │
 *    ├── Creates pipe[1]: fd[0]=read, fd[1]=write
 *    ├── fork() → Child 2: "grep txt"
 *    │              ├── dup2(pipe[0].read  → stdin)    // stdin from pipe[0]
 *    │              ├── dup2(pipe[1].write → stdout)   // stdout to pipe[1]
 *    │              ├── close unused fds
 *    │              └── execvp("grep", ["grep", "txt"])
 *    │
 *    ├── fork() → Child 3: "wc -l"
 *    │              ├── dup2(pipe[1].read → stdin)     // stdin from pipe[1]
 *    │              ├── close unused fds
 *    │              └── execvp("wc", ["wc", "-l"])
 *    │
 *    ├── Close ALL pipe fds in parent
 *    └── waitpid() for all children (if foreground)
 *
 *  ═══════════════════════════════════════════════════════════════════════════
 *  KEY CONCEPT: dup2(oldfd, newfd)
 *  ═══════════════════════════════════════════════════════════════════════════
 *
 *  dup2() makes newfd refer to the same file/pipe as oldfd.
 *
 *  Before dup2(pipe_write, STDOUT_FILENO):
 *    fd 0 (stdin)  → terminal
 *    fd 1 (stdout) → terminal       ← this will change
 *    fd 4 (pipe_write) → pipe
 *
 *  After dup2(pipe_write, STDOUT_FILENO):
 *    fd 0 (stdin)  → terminal
 *    fd 1 (stdout) → pipe           ← now points to pipe!
 *    fd 4 (pipe_write) → pipe       ← still open, must close
 *
 *  The child's printf/write to stdout now goes into the pipe.
 *  We close fd 4 because fd 1 is sufficient.
 */

#include "shell.h"

/*
 * ── setup_child_signals() ───────────────────────────────────────────────────
 *  Reset signal handlers to DEFAULT in the child process.
 *
 *  WHY: The shell ignores SIGINT, SIGTSTP etc (so it doesn't die on Ctrl+C).
 *  But child processes (like 'cat', 'sleep') SHOULD respond to these signals.
 *  Before calling execvp(), we restore default behavior.
 *
 *  Signal inheritance rules:
 *    - fork() inherits ALL signal dispositions from parent
 *    - exec() resets caught signals to default, but IGNORED signals stay ignored
 *    - Therefore we MUST reset SIG_IGN → SIG_DFL before exec
 */
static void setup_child_signals(void)
{
    signal(SIGINT,  SIG_DFL);
    signal(SIGQUIT, SIG_DFL);
    signal(SIGTSTP, SIG_DFL);
    signal(SIGTTIN, SIG_DFL);
    signal(SIGTTOU, SIG_DFL);
    signal(SIGCHLD, SIG_DFL);
}

/*
 * ── setup_redirections() ────────────────────────────────────────────────────
 *  Applies file redirections for a command.
 *
 *  For input redirection  (< file):  open file → dup2 to stdin
 *  For output redirection (> file):  open/create file → dup2 to stdout
 *  For append redirection (>> file): open/append file → dup2 to stdout
 *
 *  CALLED IN THE CHILD PROCESS AFTER FORK, BEFORE EXEC.
 *
 *  File descriptor table after setup:
 *    stdin (fd 0)  → input_file   (or unchanged)
 *    stdout (fd 1) → output_file  (or unchanged)
 */
static int setup_redirections(Command *cmd)
{
    if (cmd->input_file != NULL) {
        /*
         * Open the input file for reading.
         * O_RDONLY: read-only access
         *
         * open() returns a new file descriptor (e.g., fd 3).
         * dup2(fd3, 0) makes stdin point to this file.
         * Then we close fd3 since fd 0 is now sufficient.
         */
        int fd = open(cmd->input_file, O_RDONLY);
        if (fd < 0) {
            fprintf(stderr, "myshell: cannot open '%s': %s\n",
                    cmd->input_file, strerror(errno));
            return -1;
        }
        if (dup2(fd, STDIN_FILENO) < 0) {
            perror("myshell: dup2 input");
            close(fd);
            return -1;
        }
        close(fd);  /* fd 0 now points to the file; close the extra fd */
    }

    if (cmd->output_file != NULL) {
        int flags;

        if (cmd->append) {
            /*
             * >> (append): open for writing, create if needed, append to end
             * O_WRONLY: write-only
             * O_CREAT:  create file if it doesn't exist
             * O_APPEND: always write at end of file
             */
            flags = O_WRONLY | O_CREAT | O_APPEND;
        } else {
            /*
             * > (truncate): open for writing, create if needed, truncate to 0
             * O_TRUNC: if file exists, discard all content
             */
            flags = O_WRONLY | O_CREAT | O_TRUNC;
        }

        /*
         * 0644 = file permissions: rw-r--r--
         * Owner: read+write, Group: read, Others: read
         */
        int fd = open(cmd->output_file, flags, 0644);
        if (fd < 0) {
            fprintf(stderr, "myshell: cannot open '%s': %s\n",
                    cmd->output_file, strerror(errno));
            return -1;
        }
        if (dup2(fd, STDOUT_FILENO) < 0) {
            perror("myshell: dup2 output");
            close(fd);
            return -1;
        }
        close(fd);
    }

    return 0;
}

/*
 * ── wait_for_foreground() ───────────────────────────────────────────────────
 *  Waits for a foreground process (group) to finish or stop.
 *
 *  Uses waitpid() with WUNTRACED flag:
 *    - WUNTRACED: also return if child is stopped (not just terminated)
 *
 *  waitpid() return values:
 *    - WIFEXITED(status):   child exited normally
 *    - WIFSIGNALED(status): child was killed by a signal
 *    - WIFSTOPPED(status):  child was stopped (SIGTSTP from Ctrl+Z)
 *
 *  If stopped:
 *    - We add it to the job table as STOPPED
 *    - Give the terminal back to the shell
 *    - Print the job notification
 */
static void wait_for_foreground(pid_t pid, pid_t pgid, const char *cmd_str)
{
    int status;
    pid_t wpid;

    /*
     * Wait for the specific process.
     * We loop because waitpid might be interrupted by signals.
     */
    do {
        wpid = waitpid(pid, &status, WUNTRACED);
    } while (wpid == -1 && errno == EINTR);

    if (wpid == -1) {
        if (errno != ECHILD) {
            perror("myshell: waitpid");
        }
        return;
    }

    if (WIFSTOPPED(status)) {
        /*
         * Process was stopped by SIGTSTP (Ctrl+Z).
         * Add it to the job table so the user can resume with fg/bg.
         */
        int job_id = add_job(pid, pgid, JOB_STOPPED, cmd_str);
        printf("\n[%d]+ Stopped\t\t%s\n", job_id, cmd_str);
    }

    /*
     * CRITICAL: Give the terminal back to the shell.
     *
     * While a foreground job is running, the terminal belongs to
     * the child's process group. When it finishes or stops,
     * we must reclaim the terminal.
     */
    tcsetpgrp(shell_terminal, shell_pgid);
}

/*
 * ── execute_pipeline() ──────────────────────────────────────────────────────
 *  Executes a complete pipeline of commands.
 *
 *  This is the main execution function. It handles:
 *    1. Creating pipes between commands
 *    2. Forking child processes
 *    3. Setting up process groups
 *    4. Connecting pipes with dup2
 *    5. Applying file redirections
 *    6. Executing the program with execvp
 *    7. Managing foreground/background execution
 *
 *  PROCESS GROUP STRATEGY:
 *    All processes in a pipeline share the same PGID.
 *    The PGID is set to the PID of the first process.
 *    This allows us to send signals to the entire pipeline at once.
 *
 *    Pipeline: ls | grep | wc
 *    PGID for all three = PID of "ls" (the first child)
 */
void execute_pipeline(Pipeline *pipeline, char *original_cmd)
{
    int num_cmds = pipeline->num_commands;

    /*
     * Pipe file descriptors.
     * For N commands, we need N-1 pipes.
     * Each pipe is a pair: [read_end, write_end]
     *
     * pipes[i][0] = read end of pipe i
     * pipes[i][1] = write end of pipe i
     *
     * Command i writes to pipes[i][1]
     * Command i+1 reads from pipes[i][0]
     */
    int pipes[MAX_PIPES][2];
    pid_t pids[MAX_PIPES];
    pid_t pgid = 0;     /* Process Group ID (set from first child's PID) */

    /* ── Step 1: Create all pipes ────────────────────────────────────── */
    for (int i = 0; i < num_cmds - 1; i++) {
        /*
         * pipe() creates a unidirectional data channel:
         *   pipes[i][0] = read end  (data comes out here)
         *   pipes[i][1] = write end (data goes in here)
         *
         * Data written to write end can be read from read end.
         * This is how the kernel connects processes.
         */
        if (pipe(pipes[i]) < 0) {
            perror("myshell: pipe");
            return;
        }
    }

    /* ── Step 2: Fork and exec each command ──────────────────────────── */
    for (int i = 0; i < num_cmds; i++) {
        /*
         * fork() creates a nearly identical copy of the current process.
         *
         * Returns:
         *   In parent: child's PID (positive number)
         *   In child:  0
         *   On error:  -1
         *
         * After fork, TWO processes are running the same code.
         * We use the return value to distinguish parent from child.
         *
         * MEMORY: fork uses copy-on-write (COW). Pages are shared
         * until one process modifies them, then a copy is made.
         */
        pids[i] = fork();

        if (pids[i] < 0) {
            perror("myshell: fork");
            return;
        }

        if (pids[i] == 0) {
            /* ════════════════════════════════════════════════════════════
             *  CHILD PROCESS
             * ════════════════════════════════════════════════════════════ */

            /*
             * Set process group.
             * First child: pgid=0 → setpgid uses own PID as PGID
             * Other children: pgid = first child's PID
             *
             * This puts all pipeline processes in the same group.
             */
            if (i == 0) {
                setpgid(0, 0);       /* PGID = own PID */
            } else {
                setpgid(0, pids[0]); /* PGID = first child's PID */
            }

            /* Restore default signal handlers */
            setup_child_signals();

            /*
             * ── Connect pipes ──────────────────────────────────────
             *
             * If NOT the first command: redirect stdin from previous pipe
             *   pipe[i-1] read end → stdin
             *
             * If NOT the last command: redirect stdout to next pipe
             *   pipe[i] write end → stdout
             *
             * Visualization for "A | B | C":
             *
             *   A:  stdout → pipe[0].write
             *   B:  stdin  ← pipe[0].read,  stdout → pipe[1].write
             *   C:  stdin  ← pipe[1].read
             */
            if (i > 0) {
                /* Not the first command: get input from previous pipe */
                if (dup2(pipes[i - 1][0], STDIN_FILENO) < 0) {
                    perror("myshell: dup2 pipe read");
                    exit(1);
                }
            }

            if (i < num_cmds - 1) {
                /* Not the last command: send output to next pipe */
                if (dup2(pipes[i][1], STDOUT_FILENO) < 0) {
                    perror("myshell: dup2 pipe write");
                    exit(1);
                }
            }

            /*
             * ── Close ALL pipe file descriptors ────────────────────
             *
             * CRITICAL: Every pipe fd must be closed in every child.
             * If we don't, the read end won't get EOF because the
             * write end is still open somewhere.
             *
             * This is the #1 mistake in pipe programming.
             */
            for (int j = 0; j < num_cmds - 1; j++) {
                close(pipes[j][0]);
                close(pipes[j][1]);
            }

            /* ── Apply file redirections (< and >) ──────────────── */
            if (setup_redirections(&pipeline->commands[i]) < 0) {
                exit(1);
            }

            /*
             * ── Execute the program ────────────────────────────────
             *
             * execvp(file, argv):
             *   file: program name (searched in PATH)
             *   argv: NULL-terminated argument array
             *
             * execvp REPLACES the current process image with a new one.
             * If it returns, it means the exec FAILED.
             *
             * The 'p' in execvp means PATH lookup.
             * The 'v' means we pass args as a vector (array).
             */
            execvp(pipeline->commands[i].args[0],
                   pipeline->commands[i].args);

            /* If we get here, execvp failed */
            fprintf(stderr, "myshell: %s: command not found\n",
                    pipeline->commands[i].args[0]);
            exit(127);  /* 127 = command not found (bash convention) */
        }

        /* ════════════════════════════════════════════════════════════════
         *  PARENT PROCESS (continues here after fork)
         * ════════════════════════════════════════════════════════════════ */

        /*
         * Set the child's process group from the parent too.
         * We do this BOTH in parent and child to avoid a race condition.
         *
         * RACE CONDITION EXPLANATION:
         *   If only the child calls setpgid, the parent might try to
         *   use the PGID before the child has set it up. By calling
         *   setpgid in both places, whoever runs first establishes it.
         */
        if (i == 0) {
            pgid = pids[0];
            setpgid(pids[0], pids[0]);
        } else {
            setpgid(pids[i], pids[0]);
        }
    }

    /* ── Step 3: Close all pipe fds in the parent ────────────────────── *
     *
     * The parent doesn't use the pipes. If we don't close them,
     * the children will never see EOF on their reads, and the
     * pipeline will hang forever.
     */
    for (int i = 0; i < num_cmds - 1; i++) {
        close(pipes[i][0]);
        close(pipes[i][1]);
    }

    /* ── Step 4: Foreground or background? ───────────────────────────── */
    if (!pipeline->background) {
        /*
         * FOREGROUND: Give the terminal to the child's process group
         * and wait for it to finish.
         *
         * tcsetpgrp() tells the terminal driver which process group
         * should receive input and signals (SIGINT, SIGTSTP).
         *
         * Without this, the child process can't read from the terminal.
         */
        if (shell_is_interactive) {
            tcsetpgrp(shell_terminal, pgid);
        }

        /* Wait for the LAST process in the pipeline */
        wait_for_foreground(pids[num_cmds - 1], pgid, original_cmd);

    } else {
        /*
         * BACKGROUND: Don't wait. Add to job table and return.
         * The shell continues immediately and prints the prompt.
         *
         * The SIGCHLD handler (in signals.c) will reap the process
         * when it finishes.
         */
        int job_id = add_job(pids[num_cmds - 1], pgid, JOB_RUNNING, original_cmd);
        printf("[%d] %d\n", job_id, pids[num_cmds - 1]);
    }
}
