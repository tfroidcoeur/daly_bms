/* Serial link protocol v1 constants. See docs/dash/link-protocol.md. */
#ifndef LINK_PROTO_H
#define LINK_PROTO_H

#define LINK_PROTO_VERSION    1
#define LINK_BAUD             115200
#define LINK_LINE_MAX         8256  /* SNAPSHOT_JSON_MAX + 64 */
#define LINK_COOL_PERIOD_MS   250
#define LINK_BMS_PERIOD_MS    1000
#define LINK_HELLO_PERIOD_MS  5000
#define LINK_HB_PERIOD_MS     1000
#define LINK_LOST_MS          3000
#define LINK_CMD_TIMEOUT_MS   2000

#endif
