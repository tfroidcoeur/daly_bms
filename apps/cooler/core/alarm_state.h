/* Which alarm is showing, whether it is acknowledged, and its 1 Hz blink phase. */
#ifndef ALARM_STATE_H
#define ALARM_STATE_H

#include <stdbool.h>
#include <stdint.h>

#include "cooler.h"

#define ALARM_BLINK_PERIOD_MS 1000u   /* 500 ms on, 500 ms off */

/* Priority when several apply: BUS_OFF > NO_DATA > SENSOR_FAULT > TOO_HOT. */
typedef enum {
    ALARM_NONE,
    ALARM_NO_DATA,        /* waiting or stale */
    ALARM_SENSOR_FAULT,
    ALARM_BUS_OFF,
    ALARM_TOO_HOT,
    ALARM_CFG_INVALID     /* the configuration fails validation: data-lost family */
} alarm_kind_t;

typedef struct {
    const cooler_cfg_t *cfg;    /* ack_ms and clear_holdoff_ms */
    alarm_kind_t kind;
    bool         acked;
    uint32_t     ack_ms;        /* when the ack happened */
    uint32_t     blink_ms;      /* when the current kind began */
    bool         absent;        /* condition gone, hold-off running */
    uint32_t     absent_ms;
    bool         blink_on;
    bool         warn_hot;
} alarm_state_t;

void alarm_state_init(alarm_state_t *a, const cooler_cfg_t *cfg);
void alarm_state_update(alarm_state_t *a, const cooler_status_t *st, uint32_t now_ms);
void alarm_state_ack(alarm_state_t *a, uint32_t now_ms);

/* Display text for a kind ("NO DATA", ...); "" for ALARM_NONE. */
const char  *alarm_kind_text(alarm_kind_t k);

alarm_kind_t alarm_state_kind(const alarm_state_t *a);
bool         alarm_state_acked(const alarm_state_t *a);
/* 1 Hz, phase starts ON when a kind begins. False while acked (steady display) or no alarm. */
bool         alarm_state_blink_on(const alarm_state_t *a);
/* HOT band with good data: a warning, not an alarm. */
bool         alarm_state_warn_hot(const alarm_state_t *a);

#endif /* ALARM_STATE_H */
