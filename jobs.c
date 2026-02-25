/*
 * =============================================================================
 *  jobs.c — Job Table Management
 * =============================================================================
 *
 *  Manages the table of background and stopped processes.
 *
 *  JOB LIFECYCLE:
 *  ──────────────
 *
 *    ┌──────────┐     &      ┌──────────────┐    SIGTSTP    ┌──────────┐
 *    │ Not a job│ ──────────▶│ JOB_RUNNING  │ ◀────────────▶│JOB_STOPPED│
 *    └──────────┘            │ (background) │    SIGCONT     │ (Ctrl+Z) │
 *                            └──────┬───────┘                └─────┬────┘
 *                                   │ exits                        │ fg
 *                                   ▼                              ▼
 *                            ┌──────────────┐              ┌──────────────┐
 *                            │  JOB_DONE    │              │ Foreground   │
 *                            │ (reaped)     │              │ (waiting)    │
 *                            └──────────────┘              └──────────────┘
 *
 *  WHY WE NEED THIS:
 *    Without a job table, background processes become orphans.
 *    The user has no way to:
 *      - See what's running (jobs)
 *      - Bring it back to foreground (fg)
 *      - Resume a stopped process (bg)
 *
 *  ZOMBIE PREVENTION:
 *    When a child exits, it becomes a "zombie" until the parent calls waitpid().
 *    check_zombie_jobs() is called at every prompt to reap finished children.
 */

#include "shell.h"

/* Counter for generating unique job IDs */
static int next_job_id = 1;

/*
 * ── add_job() ───────────────────────────────────────────────────────────────
 *  Adds a new job to the job table.
 *
 *  Finds the first empty slot (job_id == 0) and fills it.
 *  Returns the assigned job_id.
 */
int add_job(pid_t pid, pid_t pgid, JobState state, const char *command)
{
    for (int i = 0; i < MAX_JOBS; i++) {
        if (job_table[i].job_id == 0) {
            job_table[i].job_id = next_job_id++;
            job_table[i].pid    = pid;
            job_table[i].pgid   = pgid;
            job_table[i].state  = state;
            strncpy(job_table[i].command, command, MAX_INPUT_LEN - 1);
            job_table[i].command[MAX_INPUT_LEN - 1] = '\0';
            num_jobs++;
            return job_table[i].job_id;
        }
    }

    fprintf(stderr, "myshell: job table full\n");
    return -1;
}

/*
 * ── remove_job() ────────────────────────────────────────────────────────────
 *  Removes a job from the table by zeroing its slot.
 */
void remove_job(int job_id)
{
    for (int i = 0; i < MAX_JOBS; i++) {
        if (job_table[i].job_id == job_id) {
            memset(&job_table[i], 0, sizeof(Job));
            num_jobs--;
            return;
        }
    }
}

/*
 * ── update_job_state() ──────────────────────────────────────────────────────
 *  Updates the state of a job identified by PID.
 */
void update_job_state(pid_t pid, JobState state)
{
    for (int i = 0; i < MAX_JOBS; i++) {
        if (job_table[i].pid == pid) {
            job_table[i].state = state;
            return;
        }
    }
}

/*
 * ── get_job_by_id() ─────────────────────────────────────────────────────────
 *  Returns a pointer to the Job with the given job_id, or NULL.
 */
Job *get_job_by_id(int job_id)
{
    for (int i = 0; i < MAX_JOBS; i++) {
        if (job_table[i].job_id == job_id) {
            return &job_table[i];
        }
    }
    return NULL;
}

/*
 * ── get_job_by_pid() ────────────────────────────────────────────────────────
 *  Returns a pointer to the Job with the given PID, or NULL.
 */
Job *get_job_by_pid(pid_t pid)
{
    for (int i = 0; i < MAX_JOBS; i++) {
        if (job_table[i].pid == pid) {
            return &job_table[i];
        }
    }
    return NULL;
}

/*
 * ── print_jobs() ────────────────────────────────────────────────────────────
 *  Displays all active jobs (like the 'jobs' builtin in bash).
 *
 *  Format:  [job_id]  state    command
 *  Example: [1]+  Running    sleep 100 &
 *           [2]-  Stopped    vim file.txt
 */
void print_jobs(void)
{
    int found = 0;

    for (int i = 0; i < MAX_JOBS; i++) {
        if (job_table[i].job_id > 0 && job_table[i].state != JOB_DONE) {
            const char *state_str;
            switch (job_table[i].state) {
                case JOB_RUNNING: state_str = "Running";  break;
                case JOB_STOPPED: state_str = "Stopped";  break;
                case JOB_DONE:    state_str = "Done";     break;
                default:          state_str = "Unknown";  break;
            }

            printf("[%d]  %-10s  %s", job_table[i].job_id,
                   state_str, job_table[i].command);

            if (job_table[i].state == JOB_RUNNING) {
                printf(" &");
            }
            printf("\n");

            found = 1;
        }
    }

    if (!found) {
        printf("No active jobs.\n");
    }
}

/*
 * ── check_zombie_jobs() ─────────────────────────────────────────────────────
 *  Called before every prompt to reap finished background processes.
 *
 *  ZOMBIE PROCESSES EXPLAINED:
 *  ──────────────────────────
 *  When a child process exits, the kernel keeps its entry in the process
 *  table until the parent calls waitpid(). This half-dead process is called
 *  a "zombie" (shown as <defunct> in 'ps').
 *
 *  Zombies waste kernel resources (PID slots, process table entries).
 *  A well-behaved shell must reap them.
 *
 *  We use waitpid(-1, ..., WNOHANG | WUNTRACED):
 *    -1:       Wait for ANY child
 *    WNOHANG:  Don't block; return immediately if no child has exited
 *    WUNTRACED: Also report stopped children
 */
void check_zombie_jobs(void)
{
    int status;
    pid_t pid;

    /*
     * Loop: reap as many finished children as possible.
     * waitpid returns 0 when no more children have exited (WNOHANG).
     * waitpid returns -1 on error (e.g., no children at all).
     */
    while ((pid = waitpid(-1, &status, WNOHANG | WUNTRACED)) > 0) {
        Job *job = get_job_by_pid(pid);
        if (job == NULL) continue;

        if (WIFEXITED(status) || WIFSIGNALED(status)) {
            /* Process finished → print notification and remove */
            printf("[%d]  Done\t\t%s\n", job->job_id, job->command);
            remove_job(job->job_id);
        } else if (WIFSTOPPED(status)) {
            /* Process stopped (e.g., by SIGTSTP from another source) */
            job->state = JOB_STOPPED;
        }
    }
}
