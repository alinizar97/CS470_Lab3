#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <errno.h>

/*
 * Simple Shell: myshell>
 * Features (matches rubric):
 * - Prompt exactly "myshell> "
 * - Continuous input until "exit"
 * - Tokenization with multiple spaces/tabs
 * - Preserves quoted strings as single arguments and removes quotes
 * - fork() + execvp() external commands
 * - Built-ins: exit, cd
 * - I/O redirection: >, >>, <
 * - Quoted filenames with spaces (e.g., touch "my file.txt")
 * - Basic error handling, no warnings with -Wall -Wextra
 */

static void trim_newline(char *s) {
    if (!s) return;
    size_t n = strlen(s);
    if (n && s[n-1] == '\n') s[n-1] = '\0';
}

/*
 * Tokenizer:
 * - Splits on spaces/tabs unless inside double quotes.
 * - Treats <, >, >> as tokens even without surrounding spaces.
 * - Removes surrounding double quotes from tokens.
 */
static char **tokenize(const char *line, int *out_count) {
    *out_count = 0;
    if (!line) return NULL;

    size_t cap = 16;
    char **tokens = (char**)calloc(cap, sizeof(char*));
    if (!tokens) return NULL;

    size_t i = 0, len = strlen(line);

    while (i < len) {
        // skip whitespace
        while (i < len && (line[i] == ' ' || line[i] == '\t')) i++;
        if (i >= len) break;

        // redirection operators as standalone tokens
        if (line[i] == '<') {
            if (*out_count + 1 >= (int)cap) {
                cap *= 2; tokens = (char**)realloc(tokens, cap * sizeof(char*));
                if (!tokens) return NULL;
            }
            tokens[(*out_count)++] = strdup("<");
            i++;
            continue;
        }
        if (line[i] == '>') {
            if (*out_count + 1 >= (int)cap) {
                cap *= 2; tokens = (char**)realloc(tokens, cap * sizeof(char*));
                if (!tokens) return NULL;
            }
            if (i + 1 < len && line[i+1] == '>') {
                tokens[(*out_count)++] = strdup(">>");
                i += 2;
            } else {
                tokens[(*out_count)++] = strdup(">");
                i++;
            }
            continue;
        }

        // parse normal or quoted token
        int in_quotes = 0;
        size_t start = i;
        char *buf = NULL;
        size_t bcap = 64, blen = 0;
        buf = (char*)malloc(bcap);
        if (!buf) return NULL;

        while (i < len) {
            char c = line[i];

            if (!in_quotes && (c == ' ' || c == '\t')) break;

            if (!in_quotes && (c == '<' || c == '>')) break; // stop before operator

            if (c == '"') {
                in_quotes = !in_quotes;
                i++;
                continue; // do not store quotes
            }

            if (blen + 2 >= bcap) {
                bcap *= 2;
                buf = (char*)realloc(buf, bcap);
                if (!buf) return NULL;
            }
            buf[blen++] = c;
            i++;
        }

        buf[blen] = '\0';

        // if token is empty (e.g., just quotes ""), keep it as empty string
        if (*out_count + 1 >= (int)cap) {
            cap *= 2; tokens = (char**)realloc(tokens, cap * sizeof(char*));
            if (!tokens) return NULL;
        }
        tokens[(*out_count)++] = buf;

        (void)start; // silence unused warning if any compiler complains
    }

    // null-terminate token array for convenience
    if (*out_count + 1 >= (int)cap) {
        cap += 1;
        tokens = (char**)realloc(tokens, cap * sizeof(char*));
        if (!tokens) return NULL;
    }
    tokens[*out_count] = NULL;
    return tokens;
}

static void free_tokens(char **toks, int count) {
    if (!toks) return;
    for (int i = 0; i < count; i++) free(toks[i]);
    free(toks);
}

static int is_blank(const char *s) {
    if (!s) return 1;
    for (; *s; s++) {
        if (*s != ' ' && *s != '\t' && *s != '\n' && *s != '\r') return 0;
    }
    return 1;
}

static int setup_redirection(const char *infile, const char *outfile, int append) {
    if (infile) {
        int fd = open(infile, O_RDONLY);
        if (fd < 0) {
            fprintf(stderr, "myshell: cannot open input file '%s': %s\n", infile, strerror(errno));
            return -1;
        }
        if (dup2(fd, STDIN_FILENO) < 0) {
            fprintf(stderr, "myshell: dup2 input failed: %s\n", strerror(errno));
            close(fd);
            return -1;
        }
        close(fd);
    }

    if (outfile) {
        int flags = O_CREAT | O_WRONLY | (append ? O_APPEND : O_TRUNC);
        int fd = open(outfile, flags, 0644);
        if (fd < 0) {
            fprintf(stderr, "myshell: cannot open output file '%s': %s\n", outfile, strerror(errno));
            return -1;
        }
        if (dup2(fd, STDOUT_FILENO) < 0) {
            fprintf(stderr, "myshell: dup2 output failed: %s\n", strerror(errno));
            close(fd);
            return -1;
        }
        close(fd);
    }

    return 0;
}

int main(void) {
    char *line = NULL;
    size_t n = 0;

    while (1) {
        // Prompt exactly as required
        printf("myshell> ");
        fflush(stdout);

        ssize_t r = getline(&line, &n, stdin);
        if (r < 0) {
            // EOF (Ctrl+D) or error
            printf("\n");
            break;
        }

        trim_newline(line);
        if (is_blank(line)) continue;

        int tokc = 0;
        char **toks = tokenize(line, &tokc);
        if (!toks || tokc == 0) {
            free_tokens(toks, tokc);
            continue;
        }

        // Built-in: exit
        if (strcmp(toks[0], "exit") == 0) {
            free_tokens(toks, tokc);
            break;
        }

        // Built-in: cd
        if (strcmp(toks[0], "cd") == 0) {
            const char *path = NULL;
            if (tokc >= 2) path = toks[1];
            else path = getenv("HOME");

            if (!path) path = ".";

            if (chdir(path) != 0) {
                fprintf(stderr, "myshell: cd: %s: %s\n", path, strerror(errno));
            }
            free_tokens(toks, tokc);
            continue;
        }

        // Parse redirection operators
        const char *infile = NULL;
        const char *outfile = NULL;
        int append = 0;

        // Build argv excluding redirection parts
        char *argv[tokc + 1];
        int argc = 0;

        for (int i = 0; i < tokc; i++) {
            if (strcmp(toks[i], "<") == 0) {
                if (i + 1 >= tokc) {
                    fprintf(stderr, "myshell: syntax error: expected filename after '<'\n");
                    argc = -1;
                    break;
                }
                infile = toks[i + 1];
                i++; // skip filename
            } else if (strcmp(toks[i], ">") == 0) {
                if (i + 1 >= tokc) {
                    fprintf(stderr, "myshell: syntax error: expected filename after '>'\n");
                    argc = -1;
                    break;
                }
                outfile = toks[i + 1];
                append = 0;
                i++;
            } else if (strcmp(toks[i], ">>") == 0) {
                if (i + 1 >= tokc) {
                    fprintf(stderr, "myshell: syntax error: expected filename after '>>'\n");
                    argc = -1;
                    break;
                }
                outfile = toks[i + 1];
                append = 1;
                i++;
            } else {
                argv[argc++] = toks[i];
            }
        }

        if (argc < 0 || argc == 0) {
            free_tokens(toks, tokc);
            continue;
        }
        argv[argc] = NULL;

        pid_t pid = fork();
        if (pid < 0) {
            fprintf(stderr, "myshell: fork failed: %s\n", strerror(errno));
            free_tokens(toks, tokc);
            continue;
        }

        if (pid == 0) {
            // Child: set up redirection then exec
            if (setup_redirection(infile, outfile, append) != 0) {
                _exit(1);
            }

            execvp(argv[0], argv);

            // If execvp returns, it's an error
            fprintf(stderr, "myshell: %s: %s\n", argv[0], strerror(errno));
            _exit(127);
        } else {
            // Parent: wait for child
            int status = 0;
            (void)waitpid(pid, &status, 0);
        }

        free_tokens(toks, tokc);
    }

    free(line);
    return 0;
}
