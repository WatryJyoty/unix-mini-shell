# Unix Mini Shell with Job Control

A custom command-line shell written in C that interacts directly with the Linux kernel through POSIX system calls. Implements core bash/zsh behavior including pipeline execution, I/O redirection, background job management, and signal handling.

## Features

| Feature | Description | System Calls Used |
|---|---|---|
| Command Execution | Fork child processes and load programs | `fork()`, `execvp()`, `waitpid()` |
| Pipelines | Connect stdout → stdin across N commands | `pipe()`, `dup2()` |
| I/O Redirection | `>`, `>>`, `<` file redirection | `open()`, `dup2()`, `close()` |
| Background Jobs | Run processes with `&`, non-blocking | `fork()`, `waitpid(WNOHANG)` |
| Job Control | `jobs`, `fg N`, `bg N` | `kill()`, `tcsetpgrp()`, `SIGCONT` |
| Signal Handling | Ctrl+C/Ctrl+Z routed to children only | `sigaction()`, `signal()`, `setpgid()` |
| Process Groups | Each pipeline in its own group | `setpgid()`, `tcsetpgrp()` |
| Command History | Circular buffer, duplicate filtering | In-memory ring buffer |
| Built-in Commands | `cd`, `exit`, `jobs`, `fg`, `bg`, `history`, `help` | `chdir()` |

## Architecture

```
myshell/
├── shell.h        # Shared structs, constants, function declarations
├── main.c         # Shell loop (REPL), terminal initialization
├── parser.c       # Input tokenization, pipe/redirect/& detection
├── executor.c     # Pipeline execution engine (fork/exec/pipe/dup2)
├── builtins.c     # Built-in command handlers (cd, fg, bg, etc.)
├── jobs.c         # Job table management and zombie reaping
├── signals.c      # SIGCHLD handler, signal setup
├── history.c      # Command history with circular buffer
├── Makefile       # Build system with debug/valgrind targets
└── README.md
```

## Build & Run

```bash
make            # Release build
./myshell       # Launch the shell

make debug      # Debug build (for gdb)
make valgrind   # Run under valgrind for memory leak detection
make clean      # Remove build artifacts
```

## Usage Examples

```bash
myshell:/home/user> ls -la                          # Simple command
myshell:/home/user> ps aux | grep chrome | wc -l    # Multi-stage pipeline
myshell:/home/user> cat < input.txt > output.txt    # I/O redirection
myshell:/home/user> sleep 30 &                      # Background execution
[1] 12345
myshell:/home/user> jobs                            # List jobs
[1]  Running     sleep 30 &
myshell:/home/user> fg 1                            # Bring to foreground
^Z                                                  # Ctrl+Z → stop it
[1]+ Stopped     sleep 30
myshell:/home/user> bg 1                            # Resume in background
myshell:/home/user> history                         # View command history
```

## OS Concepts Implemented

**Process Creation & Execution**: Uses `fork()` to create child processes and `execvp()` to replace the child's image with the target program. Implements copy-on-write semantics awareness.

**Inter-Process Communication**: Kernel pipes connect processes in a pipeline. Each `pipe()` call creates a unidirectional channel. `dup2()` redirects standard file descriptors to pipe endpoints.

**Terminal Control & Process Groups**: Each pipeline runs in its own process group (`setpgid()`). The shell transfers terminal control to the foreground group (`tcsetpgrp()`) and reclaims it when the job finishes or stops.

**Signal Management**: The shell ignores SIGINT/SIGTSTP (so Ctrl+C/Z don't kill it). Child processes restore default handlers before `exec()`. SIGCHLD is caught via `sigaction()` to reap background processes and prevent zombies.

**Job Control State Machine**: Jobs transition between Running → Stopped → Done states via signals (SIGTSTP, SIGCONT) and are tracked in a fixed-size table.

## Memory Safety

- All allocations are bounded by fixed-size buffers (no dynamic allocation)
- Valgrind-clean execution verified
- No zombie processes (SIGCHLD handler + prompt-time reaping)
- All file descriptors properly closed (prevents pipe deadlocks)

## Technical Decisions

- **Fixed buffers over malloc**: Eliminates memory leak risk in a long-running process
- **Dual setpgid() calls**: Both parent and child call `setpgid()` to avoid PGID race conditions
- **SA_RESTART flag**: System calls interrupted by signals are automatically restarted
- **SA_NOCLDSTOP**: SIGCHLD only fires on exit, not on stop (prevents handler complexity)
- **Circular history buffer**: O(1) insertion with bounded memory, deduplication of consecutive commands
