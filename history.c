/*
 * =============================================================================
 *  history.c — Command History
 * =============================================================================
 *
 *  Implements a circular buffer to store the last MAX_HISTORY commands.
 *
 *  CIRCULAR BUFFER:
 *  ────────────────
 *  Instead of shifting elements when the buffer is full, we use modular
 *  arithmetic to wrap around:
 *
 *  Index:    [0]  [1]  [2]  [3]  [4]    ← size = 5
 *  Step 1:  "ls"                          count=1
 *  Step 2:  "ls" "pwd"                    count=2
 *  ...
 *  Step 5:  "ls" "pwd" "cd" "cat" "vim"   count=5 (FULL)
 *  Step 6:  "top" "pwd" "cd" "cat" "vim"  count=6, oldest overwritten
 *            ↑ start=(6%5)=1, so "pwd" is the oldest
 *
 *  The 'count' keeps track of total commands entered.
 *  The 'start' index = count % MAX_HISTORY.
 */

#include "shell.h"

/* ── History Storage ─────────────────────────────────────────────────────── */
static char history[MAX_HISTORY][MAX_INPUT_LEN];
static int  history_count = 0;  /* Total commands entered (ever) */

/*
 * ── init_history() ──────────────────────────────────────────────────────────
 *  Initializes the history buffer.
 */
void init_history(void)
{
    memset(history, 0, sizeof(history));
    history_count = 0;
}

/*
 * ── add_to_history() ────────────────────────────────────────────────────────
 *  Adds a command to the history buffer.
 *
 *  Duplicate consecutive commands are skipped (like bash HISTCONTROL=ignoredups).
 */
void add_to_history(const char *cmd)
{
    if (cmd == NULL || strlen(cmd) == 0) {
        return;
    }

    /* Skip consecutive duplicates */
    if (history_count > 0) {
        int last_idx = (history_count - 1) % MAX_HISTORY;
        if (strcmp(history[last_idx], cmd) == 0) {
            return;  /* Same as last command, skip */
        }
    }

    /* Store at the next position (wraps around) */
    int idx = history_count % MAX_HISTORY;
    strncpy(history[idx], cmd, MAX_INPUT_LEN - 1);
    history[idx][MAX_INPUT_LEN - 1] = '\0';
    history_count++;
}

/*
 * ── print_history() ─────────────────────────────────────────────────────────
 *  Displays the command history with line numbers.
 *
 *  Output format (matches bash):
 *    1  ls -la
 *    2  cd /tmp
 *    3  cat file.txt
 */
void print_history(void)
{
    int total = (history_count < MAX_HISTORY) ? history_count : MAX_HISTORY;
    int start_num = (history_count <= MAX_HISTORY) ? 1 : history_count - MAX_HISTORY + 1;

    for (int i = 0; i < total; i++) {
        /*
         * Calculate actual index in circular buffer:
         * If buffer hasn't wrapped: just use i
         * If wrapped: start from the oldest entry
         */
        int idx;
        if (history_count <= MAX_HISTORY) {
            idx = i;
        } else {
            idx = (history_count - MAX_HISTORY + i) % MAX_HISTORY;
        }

        printf("  %4d  %s\n", start_num + i, history[idx]);
    }
}
