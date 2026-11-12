/*
 * CM5 dashboard state: link status and aging, per-side cooling alarms, the
 * BMS model, and the touch navigation. Pure C, no LVGL. The UI reads it and
 * calls dash_on_line / dash_tick / dash_input.
 *
 * dash_state_t holds pointers into itself (alarm -> cfg): do not copy it
 * after dash_init.
 */
#ifndef DASH_STATE_H
#define DASH_STATE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "alarm_state.h"
#include "bms_model.h"
#include "cooler.h"

#define DASH_DETAIL_TIMEOUT_MS 60000u

typedef enum { DASH_LINK_BMS, DASH_LINK_COOL_L, DASH_LINK_COOL_R, DASH_LINK_COUNT } dash_link_id_t;
typedef enum { DASH_VIEW_BANK, DASH_VIEW_PACK1, DASH_VIEW_PACK2, DASH_VIEW_PACK3, DASH_VIEW_COUNT } dash_view_t;
typedef enum { DASH_IN_TAP_LEFT, DASH_IN_TAP_RIGHT, DASH_IN_TAP_CENTRE, DASH_IN_LONG_CENTRE } dash_input_t;

typedef struct {
    bool up;
    bool bad_version;
    uint32_t last_rx_ms;
    uint32_t lines, dropped;
} dash_link_t;

typedef struct {
    cooler_cfg_t cfg;
    bool have_cfg;
    cooler_status_t st;         /* as received */
    uint32_t st_rx_ms;
    alarm_state_t alarm;
    bool detail;
    bool outputs_known;         /* st is fresh: its pump/fan state is current */
    bool have_st;               /* a cool line has been decoded */
    cooler_status_t disp;       /* st aged for display; see dash_cool_status */
} dash_cool_t;

/* The latest "rep" line seen; `seq` counts them, so a caller notices a new one. */
typedef struct {
    uint32_t seq;
    dash_link_id_t from;
    uint32_t id;
    int rc;
    char text[96];
} dash_rep_t;

typedef struct {
    dash_link_t link[DASH_LINK_COUNT];
    dash_rep_t last_rep;
    dash_cool_t cool[2];
    system_model_t bms;
    bool have_bms;
    uint32_t bms_rx_ms;
    dash_view_t view;
    bool bms_detail;
    uint32_t last_input_ms;
    uint32_t next_cmd_id;
    uint32_t hb_seq;
    uint32_t boot_ms;           /* dash_init time; boot grace runs LINK_LOST_MS from here */
} dash_state_t;

void dash_init(dash_state_t *d, uint32_t now_ms);
void dash_on_line(dash_state_t *d, dash_link_id_t from, const char *line, uint32_t now_ms);
void dash_tick(dash_state_t *d, uint32_t now_ms);
void dash_input(dash_state_t *d, dash_input_t in, uint32_t now_ms);

/* The aged status the UI shows for side 0 (L) or 1 (R); NULL for another side. */
const cooler_status_t *dash_cool_status(const dash_state_t *d, int side);

/* Each returns the line length including "\n", or 0 if it did not fit. */
size_t dash_hb_line(dash_state_t *d, char *buf, size_t cap);
/* `*id` (may be NULL) receives the command id, which starts at 1. */
size_t dash_cmd_line(dash_state_t *d, const char *cmd, char *buf, size_t cap, uint32_t *id);

#endif
