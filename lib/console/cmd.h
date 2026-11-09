/* Tiny command table and line parser, shared by the ESP and sim consoles. */
#ifndef CMD_H
#define CMD_H

#include <stddef.h>

#define CMD_MAX_ARGS 16

#define CMD_EMPTY         (-1000)   /* blank line */
#define CMD_UNKNOWN       (-1001)
#define CMD_TOO_MANY_ARGS (-1002)

typedef int (*cmd_fn_t)(int argc, char **argv);

typedef struct {
    const char *name;
    const char *help;
    cmd_fn_t    fn;
} cmd_t;

/*
 * Tokenise `line` in place (whitespace separated; "double quotes" group a token
 * with spaces), look up argv[0] and call its fn. Returns the fn's return value,
 * or CMD_EMPTY / CMD_UNKNOWN / CMD_TOO_MANY_ARGS. "help" is built in: it prints
 * each entry's name and help to stdout.
 */
int cmd_dispatch(const cmd_t *table, size_t n, char *line);

#endif /* CMD_H */
