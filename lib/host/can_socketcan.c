#include "can_socketcan.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/can.h>
#include <linux/can/raw.h>
#include <net/if.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

bool can_socketcan_open(can_link_t *l, const char *ifname,
                        const can_link_filter_t *filter)
{
    memset(&l->stats, 0, sizeof l->stats);
    l->fd = socket(PF_CAN, SOCK_RAW, CAN_RAW);
    if (l->fd < 0) {
        fprintf(stderr, "socket(PF_CAN): %s\n", strerror(errno));
        return false;
    }

    struct ifreq ifr;
    memset(&ifr, 0, sizeof ifr);
    snprintf(ifr.ifr_name, IFNAMSIZ, "%s", ifname);
    if (ioctl(l->fd, SIOCGIFINDEX, &ifr) < 0) {
        fprintf(stderr,
                "no such CAN interface '%s': %s\n"
                "  ./tools/setup-vcan.sh %s\n",
                ifname, strerror(errno), ifname);
        close(l->fd);
        l->fd = -1;
        return false;
    }

    struct sockaddr_can addr;
    memset(&addr, 0, sizeof addr);
    addr.can_family  = AF_CAN;
    addr.can_ifindex = ifr.ifr_ifindex;
    if (bind(l->fd, (struct sockaddr *)&addr, sizeof addr) < 0) {
        fprintf(stderr, "bind(%s): %s\n", ifname, strerror(errno));
        close(l->fd);
        l->fd = -1;
        return false;
    }

    /*
     * The kernel presents received extended identifiers with CAN_EFF_FLAG set,
     * so both can_id and can_mask must carry it for the filter to match (and
     * to keep standard and extended frames apart).
     */
    if (filter) {
        const struct can_filter filt = {
            .can_id   = (filter->id & (filter->ext ? CAN_EFF_MASK : CAN_SFF_MASK)) |
                        (filter->ext ? CAN_EFF_FLAG : 0u),
            .can_mask = (filter->mask & (filter->ext ? CAN_EFF_MASK : CAN_SFF_MASK)) |
                        CAN_EFF_FLAG,
        };
        if (setsockopt(l->fd, SOL_CAN_RAW, CAN_RAW_FILTER, &filt,
                       sizeof filt) < 0) {
            fprintf(stderr, "setsockopt(CAN_RAW_FILTER): %s\n", strerror(errno));
        }
    }
    /* No filter is the socket default: every frame on the wire. */

    const int flags = fcntl(l->fd, F_GETFL, 0);
    fcntl(l->fd, F_SETFL, flags | O_NONBLOCK);
    return true;
}

void can_socketcan_close(can_link_t *l)
{
    if (l->fd >= 0) {
        close(l->fd);
        l->fd = -1;
    }
}

bool can_link_send(can_link_t *l, const can_frame_t *fr)
{
    struct can_frame f;
    memset(&f, 0, sizeof f);
    f.can_id  = fr->ext ? (fr->id & CAN_EFF_MASK) | CAN_EFF_FLAG
                        : fr->id & CAN_SFF_MASK;
    f.can_dlc = fr->len > 8 ? 8 : fr->len;
    memcpy(f.data, fr->data, f.can_dlc);

    const ssize_t n = write(l->fd, &f, sizeof f);
    if (n == (ssize_t)sizeof f) {
        l->stats.tx_frames++;
        return true;
    }
    l->stats.tx_failed++;
    return false;
}

bool can_link_recv(can_link_t *l, can_frame_t *fr)
{
    /* RTR and error frames are never delivered (see can_link.h): skip them, but only a
     * bounded number per call so a flood cannot hold the caller. */
    for (int skipped = 0; skipped < 16; skipped++) {
        struct can_frame f;
        memset(&f, 0, sizeof f);
        const ssize_t n = read(l->fd, &f, sizeof f);
        if (n != (ssize_t)sizeof f) {
            return false;   /* EAGAIN on an empty queue */
        }
        if (f.can_id & (CAN_RTR_FLAG | CAN_ERR_FLAG)) {
            continue;
        }
        fr->ext = (f.can_id & CAN_EFF_FLAG) != 0;
        fr->id  = f.can_id & (fr->ext ? CAN_EFF_MASK : CAN_SFF_MASK);
        fr->len = f.can_dlc > 8 ? 8 : f.can_dlc;
        memcpy(fr->data, f.data, 8);
        l->stats.rx_frames++;
        return true;
    }
    return false;           /* only unwanted frames so far; the caller polls again */
}

void can_link_get_stats(can_link_t *l, can_link_stats_t *out)
{
    *out = l->stats;
}

bool can_link_recover(can_link_t *l)
{
    (void)l;
    return true;
}

uint32_t host_millis(void)
{
    static struct timespec t0;
    struct timespec now;

    clock_gettime(CLOCK_MONOTONIC, &now);
    if (t0.tv_sec == 0 && t0.tv_nsec == 0) {
        t0 = now;
    }
    return (uint32_t)((now.tv_sec - t0.tv_sec) * 1000 +
                      (now.tv_nsec - t0.tv_nsec) / 1000000);
}
