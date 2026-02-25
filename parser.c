/*
 * =============================================================================
 *  parser.c — Input Tokenization and Command Parsing
 * =============================================================================
 *
 *  Transforms raw user input into a structured Pipeline.
 *
 *  INPUT:   "ls -la | grep .c > output.txt &"
 *
 *  OUTPUT:  Pipeline {
 *             commands[0] = { args=["ls", "-la"], input=NULL, output=NULL }
 *             commands[1] = { args=["grep", ".c"], input=NULL, output="output.txt" }
 *             num_commands = 2
 *             background = 1
 *           }
 *
 *  PARSING STRATEGY:
 *  ─────────────────
 *  1. Check for & at the end → set background flag
 *  2. Split by '|' → one Command per segment
 *  3. For each segment, tokenize by whitespace
 *  4. Handle special tokens: <, >, >>
 *  5. Remaining tokens become the args[] array
 *
 *  WHY NOT USE A FORMAL GRAMMAR?
 *  For a shell of this scope, recursive descent or yacc is overkill.
 *  Real shells (bash) have complex grammars for quoting, escaping,
 *  variable expansion, etc. Our parser handles the core operators.
 */

#include "shell.h"

/*
 * ── trim_whitespace() ───────────────────────────────────────────────────────
 *  Returns a pointer into the same string, past leading spaces.
 *  Also removes trailing spaces by writing '\0'.
 */
static char *trim_whitespace(char *str)
{
    /* Skip leading whitespace */
    while (*str == ' ' || *str == '\t') {
        str++;
    }

    if (*str == '\0') return str;

    /* Trim trailing whitespace */
    char *end = str + strlen(str) - 1;
    while (end > str && (*end == ' ' || *end == '\t')) {
        *end = '\0';
        end--;
    }

    return str;
}

/*
 * ── parse_command_segment() ─────────────────────────────────────────────────
 *  Parses a single command segment (between pipes).
 *
 *  Input:  "grep -r pattern < input.txt >> results.txt"
 *
 *  Output: Command {
 *            args = ["grep", "-r", "pattern", NULL]
 *            argc = 3
 *            input_file  = "input.txt"
 *            output_file = "results.txt"
 *            append = 1
 *          }
 *
 *  REDIRECTION HANDLING:
 *    >  file   → output_file = file, append = 0   (truncate)
 *    >> file   → output_file = file, append = 1   (append)
 *    <  file   → input_file  = file
 *
 *  The redirection tokens and filenames are consumed and NOT added to args[].
 */
static int parse_command_segment(char *segment, Command *cmd)
{
    /* Initialize the command structure */
    memset(cmd, 0, sizeof(Command));

    char *tokens[MAX_TOKENS];
    int num_tokens = 0;

    /*
     * Tokenize by whitespace.
     * strtok() modifies the input string by replacing delimiters with '\0'.
     * This is why we work on a copy in main.c.
     */
    char *token = strtok(segment, " \t");
    while (token != NULL && num_tokens < MAX_TOKENS - 1) {
        tokens[num_tokens++] = token;
        token = strtok(NULL, " \t");
    }

    if (num_tokens == 0) {
        return -1;  /* Empty segment */
    }

    /*
     * Walk through tokens and handle redirection operators.
     * Everything else becomes a command argument.
     */
    int arg_idx = 0;

    for (int i = 0; i < num_tokens; i++) {
        if (strcmp(tokens[i], ">>") == 0) {
            /* ── Append Output Redirection (>>) ──────────────────────── */
            if (i + 1 >= num_tokens) {
                fprintf(stderr, "myshell: syntax error: expected filename after '>>'\n");
                return -1;
            }
            cmd->output_file = tokens[++i];   /* Next token is filename */
            cmd->append = 1;

        } else if (strcmp(tokens[i], ">") == 0) {
            /* ── Output Redirection (>) ──────────────────────────────── */
            if (i + 1 >= num_tokens) {
                fprintf(stderr, "myshell: syntax error: expected filename after '>'\n");
                return -1;
            }
            cmd->output_file = tokens[++i];
            cmd->append = 0;

        } else if (strcmp(tokens[i], "<") == 0) {
            /* ── Input Redirection (<) ───────────────────────────────── */
            if (i + 1 >= num_tokens) {
                fprintf(stderr, "myshell: syntax error: expected filename after '<'\n");
                return -1;
            }
            cmd->input_file = tokens[++i];

        } else if (tokens[i][0] == '>' && tokens[i][1] == '>') {
            /* Handle ">>file" (no space) */
            cmd->output_file = tokens[i] + 2;
            cmd->append = 1;
            if (strlen(cmd->output_file) == 0) {
                if (i + 1 >= num_tokens) {
                    fprintf(stderr, "myshell: syntax error: expected filename after '>>'\n");
                    return -1;
                }
                cmd->output_file = tokens[++i];
            }

        } else if (tokens[i][0] == '>' && tokens[i][1] != '>') {
            /* Handle ">file" (no space) */
            cmd->output_file = tokens[i] + 1;
            cmd->append = 0;
            if (strlen(cmd->output_file) == 0) {
                if (i + 1 >= num_tokens) {
                    fprintf(stderr, "myshell: syntax error: expected filename after '>'\n");
                    return -1;
                }
                cmd->output_file = tokens[++i];
            }

        } else if (tokens[i][0] == '<') {
            /* Handle "<file" (no space) */
            cmd->input_file = tokens[i] + 1;
            if (strlen(cmd->input_file) == 0) {
                if (i + 1 >= num_tokens) {
                    fprintf(stderr, "myshell: syntax error: expected filename after '<'\n");
                    return -1;
                }
                cmd->input_file = tokens[++i];
            }

        } else {
            /* ── Regular argument ────────────────────────────────────── */
            if (arg_idx >= MAX_ARGS - 1) {
                fprintf(stderr, "myshell: too many arguments\n");
                return -1;
            }
            cmd->args[arg_idx++] = tokens[i];
        }
    }

    cmd->args[arg_idx] = NULL;   /* execvp requires NULL-terminated array */
    cmd->argc = arg_idx;

    return (arg_idx > 0) ? 0 : -1;
}

/*
 * ── parse_input() ───────────────────────────────────────────────────────────
 *  Main parsing entry point.
 *
 *  1. Detect & remove background operator '&'
 *  2. Split input by pipe '|' character
 *  3. Parse each segment into a Command struct
 *  4. Fill in the Pipeline structure
 *
 *  Returns: 0 on success, -1 on error
 */
int parse_input(char *input, Pipeline *pipeline)
{
    /* Initialize */
    pipeline->num_commands = 0;
    pipeline->background = 0;

    /* Trim input */
    char *trimmed = trim_whitespace(input);
    if (strlen(trimmed) == 0) {
        return 0;
    }

    /*
     * Step 1: Check for background operator '&' at end of input.
     *
     * "sleep 10 &" → background=1, then we parse "sleep 10"
     *
     * The & tells the shell: "Don't wait for this pipeline to finish.
     * Put it in the background and give me my prompt back."
     */
    size_t len = strlen(trimmed);
    if (len > 0 && trimmed[len - 1] == '&') {
        pipeline->background = 1;
        trimmed[len - 1] = '\0';
        trimmed = trim_whitespace(trimmed);
        if (strlen(trimmed) == 0) {
            fprintf(stderr, "myshell: syntax error near '&'\n");
            return -1;
        }
    }

    /*
     * Step 2: Split by pipe '|' character.
     *
     * "ls -l | grep txt | wc -l" → ["ls -l ", " grep txt ", " wc -l"]
     *
     * We manually scan for '|' because strtok would destroy our ability
     * to later strtok within each segment.
     *
     * HOW PIPES WORK (conceptual):
     *   Process A stdout ──pipe──▶ Process B stdin ──pipe──▶ Process C stdin
     *   Each '|' creates a kernel pipe (two file descriptors) connecting
     *   the stdout of the left process to the stdin of the right process.
     */
    char *segments[MAX_PIPES];
    int num_segments = 0;

    char *pipe_pos;
    char *current = trimmed;

    while ((pipe_pos = strchr(current, '|')) != NULL) {
        if (num_segments >= MAX_PIPES - 1) {
            fprintf(stderr, "myshell: too many pipes (max %d)\n", MAX_PIPES);
            return -1;
        }
        *pipe_pos = '\0';                   /* Replace | with null terminator */
        segments[num_segments++] = current;  /* Save pointer to this segment  */
        current = pipe_pos + 1;              /* Move past the |               */
    }
    segments[num_segments++] = current;      /* Last segment (after final |)  */

    /*
     * Step 3: Parse each segment into a Command.
     */
    for (int i = 0; i < num_segments; i++) {
        char *seg = trim_whitespace(segments[i]);
        if (strlen(seg) == 0) {
            fprintf(stderr, "myshell: syntax error near '|'\n");
            return -1;
        }

        if (parse_command_segment(seg, &pipeline->commands[i]) < 0) {
            return -1;
        }
        pipeline->num_commands++;
    }

    return 0;
}
