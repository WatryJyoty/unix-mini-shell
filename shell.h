/*
 * =============================================================================
 *  shell.h — Unix Mini Shell with Job Control
 * =============================================================================
 *  Shared header: structs, constants, and function declarations for all modules.
 *
 *  Architecture Overview:
 *  ┌──────────┐    ┌──────────┐    ┌────────────┐
 *  │  main.c  │───▶│ parser.c │───▶│ executor.c │
 *  │ (REPL)   │    │ (tokenize│    │ (fork/exec │
 *  └──────────┘    │  & parse)│    │  pipe/redir)│
 *       │          └──────────┘    └────────────┘
 *       │                                │
 *       ▼                                ▼
 *  ┌──────────┐    ┌──────────┐    ┌────────────┐
 *  │signals.c │    │builtins.c│    │   jobs.c   │
 *  │ (SIGCHLD │    │ (cd, fg, │    │ (job table │
 *  │  SIGINT  │    │  bg, etc)│    │  tracking) │
 *  │  SIGTSTP)│    └──────────┘    └────────────┘
 *  └──────────┘
 *       │
 *       ▼
 *  ┌──────────┐
 *  │history.c │
 *  │ (command │
 *  │  recall) │
 *  └──────────┘
 */

#ifndef SHELL_H
#define SHELL_H

/* ── Standard Library Headers ────────────────────────────────────────────── */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <signal.h>
#include <fcntl.h>
#include <errno.h>
#include <termios.h>

/* ── Constants ───────────────────────────────────────────────────────────── */
#define MAX_INPUT_LEN   1024    /* Max characters per input line              */
#define MAX_TOKENS      128     /* Max tokens after splitting                 */
#define MAX_ARGS        64      /* Max arguments per single command           */
#define MAX_PIPES       16      /* Max piped commands in a pipeline           */
#define MAX_JOBS        64      /* Max tracked background/stopped jobs        */
#define MAX_HISTORY     100     /* Max commands stored in history             */

/* ── Job States ──────────────────────────────────────────────────────────── */
typedef enum {
    JOB_RUNNING,        /* Process is actively running                       */
    JOB_STOPPED,        /* Process received SIGTSTP (Ctrl+Z)                 */
    JOB_DONE            /* Process has terminated                            */
} JobState;

/* ── Job Structure ───────────────────────────────────────────────────────── *
 *  Each background or stopped process is tracked here.
 *  job_id:  User-facing job number (1, 2, 3, ...)
 *  pid:     Process ID returned by fork()
 *  pgid:    Process Group ID (for sending signals to entire pipeline)
 *  state:   Current state (running/stopped/done)
 *  command: Original command string for display
 */
typedef struct {
    int       job_id;
    pid_t     pid;
    pid_t     pgid;
    JobState  state;
    char      command[MAX_INPUT_LEN];
} Job;

/* ── Command Structure ───────────────────────────────────────────────────── *
 *  Represents a single command in a pipeline.
 *  args:       NULL-terminated array of arguments (for execvp)
 *  argc:       Number of arguments
 *  input_file: If non-NULL, redirect stdin from this file  (< file)
 *  output_file:If non-NULL, redirect stdout to this file   (> file)
 *  append:     If true, use >> instead of >
 */
typedef struct {
    char *args[MAX_ARGS];
    int   argc;
    char *input_file;
    char *output_file;
    int   append;           /* 1 for >>, 0 for > */
} Command;

/* ── Pipeline Structure ──────────────────────────────────────────────────── *
 *  A full user input may contain multiple piped commands:
 *    ls -l | grep txt | wc -l
 *  This struct holds all commands in the pipeline.
 *  background: 1 if the line ends with '&'
 */
typedef struct {
    Command commands[MAX_PIPES];
    int     num_commands;
    int     background;     /* 1 if ends with '&' */
} Pipeline;

/* ── Global State (declared in main.c) ───────────────────────────────────── */
extern Job   job_table[MAX_JOBS];
extern int   num_jobs;
extern pid_t shell_pgid;        /* Shell's own process group ID              */
extern int   shell_terminal;    /* File descriptor for the terminal (STDIN)  */
extern int   shell_is_interactive;

/* ── Function Declarations ───────────────────────────────────────────────── */

/* parser.c — Input parsing and tokenization */
int  parse_input(char *input, Pipeline *pipeline);

/* executor.c — Process creation and pipeline execution */
void execute_pipeline(Pipeline *pipeline, char *original_cmd);

/* builtins.c — Shell built-in commands */
int  is_builtin(const char *cmd);
int  execute_builtin(Command *cmd);

/* jobs.c — Job table management */
int  add_job(pid_t pid, pid_t pgid, JobState state, const char *command);
void remove_job(int job_id);
void update_job_state(pid_t pid, JobState state);
Job *get_job_by_id(int job_id);
Job *get_job_by_pid(pid_t pid);
void print_jobs(void);
void check_zombie_jobs(void);

/* signals.c — Signal handler installation */
void setup_signal_handlers(void);
void sigchld_handler(int sig);

/* history.c — Command history */
void add_to_history(const char *cmd);
void print_history(void);
void init_history(void);

#endif /* SHELL_H */
