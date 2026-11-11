#include "link_tty.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>

static int make_raw(int fd, int baud_flag)
{
    struct termios t;
    if (tcgetattr(fd, &t) != 0) {
        return -1;
    }
    cfmakeraw(&t);
    /* cfmakeraw gives 8 data bits, no parity; one stop bit and no flow control
     * it leaves as found. */
    t.c_cflag &= ~(tcflag_t)(CSTOPB | CRTSCTS);
    t.c_cflag |= CLOCAL | CREAD;
    t.c_cc[VMIN] = 0;
    t.c_cc[VTIME] = 0;
    if (baud_flag) {
        cfsetispeed(&t, B115200);
        cfsetospeed(&t, B115200);
    }
    return tcsetattr(fd, TCSANOW, &t);
}

int link_tty_open(const char *path)
{
    const int fd = open(path, O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd < 0) {
        return -1;
    }
    if (make_raw(fd, 1) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

int link_pty_create(const char *symlink_path)
{
    struct stat st;
    if (lstat(symlink_path, &st) == 0) {
        if (!S_ISLNK(st.st_mode)) {
            return -1;
        }
        unlink(symlink_path);
    }

    const int m = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (m < 0) {
        return -1;
    }
    const char *slave;
    if (grantpt(m) != 0 || unlockpt(m) != 0 || (slave = ptsname(m)) == NULL ||
        make_raw(m, 0) != 0 || symlink(slave, symlink_path) != 0) {
        close(m);
        return -1;
    }
    return m;
}
