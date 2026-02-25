# ==============================================================================
#  Makefile — Unix Mini Shell with Job Control
# ==============================================================================
#
#  Targets:
#    make          → Build the shell (release mode)
#    make debug    → Build with debug symbols (for gdb)
#    make clean    → Remove build artifacts
#    make valgrind → Run with valgrind (memory leak detection)
#    make test     → Quick smoke test
#
#  Compiler Flags Explained:
#    -Wall         All common warnings
#    -Wextra       Extra warnings (unused params, sign comparison)
#    -Werror       Treat warnings as errors (enforces clean code)
#    -std=c11      Use C11 standard
#    -pedantic     Strict ISO C compliance
#    -D_POSIX_C_SOURCE=200809L  Enable POSIX.1-2008 features (sigaction, etc.)

CC       = gcc
CFLAGS   = -Wall -Wextra -Werror -std=c11 -pedantic -D_POSIX_C_SOURCE=200809L
LDFLAGS  =

# Source files and objects
SRCS     = main.c parser.c executor.c builtins.c jobs.c signals.c history.c
OBJS     = $(SRCS:.c=.o)
TARGET   = myshell

# ── Default: Release Build ─────────────────────────────────────────────────
all: CFLAGS += -O2
all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^

# ── Pattern rule: .c → .o ─────────────────────────────────────────────────
%.o: %.c shell.h
	$(CC) $(CFLAGS) -c $< -o $@

# ── Debug Build ────────────────────────────────────────────────────────────
debug: CFLAGS += -g -O0 -DDEBUG
debug: clean $(TARGET)

# ── Clean ──────────────────────────────────────────────────────────────────
clean:
	rm -f $(OBJS) $(TARGET)

# ── Valgrind Memory Check ─────────────────────────────────────────────────
valgrind: debug
	valgrind --leak-check=full --show-leak-kinds=all --track-origins=yes ./$(TARGET)

# ── Quick Smoke Test ──────────────────────────────────────────────────────
test: $(TARGET)
	@echo "=== Running smoke tests ==="
	@echo "echo hello world" | ./$(TARGET)
	@echo "---"
	@echo "ls -la | head -5" | ./$(TARGET)
	@echo "---"
	@echo "echo test > /tmp/myshell_test.txt && cat /tmp/myshell_test.txt" | ./$(TARGET)
	@echo "---"
	@echo "=== All smoke tests passed ==="

.PHONY: all debug clean valgrind test
