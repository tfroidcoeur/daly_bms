/* Host side of the serial link: a real tty, or a pty standing in for one. */
#ifndef LINK_TTY_H
#define LINK_TTY_H

/* Open a tty O_RDWR|O_NOCTTY|O_NONBLOCK, raw 115200 8N1. Returns fd or -1. */
int link_tty_open(const char *path);

/*
 * Create a pty, raw and non-blocking, and point `symlink_path` at its slave.
 * A stale symlink is replaced; a regular file is refused. Returns the master
 * fd or -1.
 */
int link_pty_create(const char *symlink_path);

#endif /* LINK_TTY_H */
