#include "cmd.h"

#include <stdio.h>
#include <string.h>

static int is_space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

int cmd_dispatch(const cmd_t *table, size_t n, char *line)
{
    char *argv[CMD_MAX_ARGS];
    int   argc = 0;
    char *p = line;

    for (;;) {
        while (*p && is_space(*p)) {
            p++;
        }
        if (!*p) {
            break;
        }
        if (argc == CMD_MAX_ARGS) {
            return CMD_TOO_MANY_ARGS;
        }
        if (*p == '"') {
            argv[argc++] = ++p;
            while (*p && *p != '"') {
                p++;
            }
        } else {
            argv[argc++] = p;
            while (*p && !is_space(*p)) {
                p++;
            }
        }
        if (*p) {
            *p++ = '\0';
        }
    }

    if (argc == 0) {
        return CMD_EMPTY;
    }
    if (strcmp(argv[0], "help") == 0) {
        for (size_t i = 0; i < n; i++) {
            printf("%-12s %s\n", table[i].name, table[i].help);
        }
        return 0;
    }
    for (size_t i = 0; i < n; i++) {
        if (strcmp(argv[0], table[i].name) == 0) {
            return table[i].fn(argc, argv);
        }
    }
    return CMD_UNKNOWN;
}
