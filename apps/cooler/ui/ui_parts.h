/*
 * The parts of the cooler UI, one .c file each, and the instance that holds
 * their state (struct cooler_ui, one struct per part). Each create function
 * adds its objects to `parent` (the box the instance fills, sized from the
 * parent's content area) and is called once, in z-order, by ui_cooler_create.
 * Each update function reads the model only and must be cheap when nothing
 * changed.
 */
#ifndef UI_PARTS_H
#define UI_PARTS_H

#include <stdbool.h>
#include <stdint.h>

#include "ui_cooler.h"

/* ------------------------------------------------------------ gauge.c */

#define GAUGE_SEG_N 4
/*
 * Lit arcs per segment. The arcs of the active segment are resized on every
 * animation frame, so this count drives animation cost. TODO(T9a): measure on
 * the P4.
 */
#define GAUGE_LIT_N 4

typedef struct {
    lv_obj_t *dim;               /* the whole segment, ~23 % */
    lv_obj_t *lit[GAUGE_LIT_N];  /* glow wide/near, bright, white-hot inner edge */
    int32_t   lo, hi;            /* segment bounds, degrees C, already clamped */
    int32_t   lit_a0, lit_a1;    /* cached lit span in arc degrees; a0 == a1: hidden */
} gauge_seg_t;

typedef enum { MODE_INIT, MODE_OK, MODE_NO_DATA } gauge_mode_t;

typedef struct {
    /* geometry, in the parent's coordinates */
    int32_t cx, cy, s;          /* parent centre and the smaller side */
    int32_t rc, rw;             /* ring centre-line radius and width */
    int32_t needle_r0, needle_r1, needle_glow_w;

    lv_obj_t *face;             /* radial tint, A8 image */
    lv_draw_buf_t *face_buf;
    lv_obj_t *breath;           /* HOT warning halo */
    lv_timer_t *breath_tmr;
    lv_opa_t  breath_opa;
    gauge_seg_t seg[GAUGE_SEG_N];
    lv_obj_t *scale;
    lv_obj_t *needle_glow, *needle;
    lv_point_precise_t pts_glow[2], pts_core[2];
    lv_obj_t *hub;
    lv_obj_t *num_box, *num, *unit, *band;

    /* cached inputs */
    int16_t   gmax, cool_max, hot_min, too_hot_min;
    gauge_mode_t mode;
    cooler_band_t band_v;
    bool      breathing;
    bool      needle_shown;
    int32_t   cur10;            /* animated value, 1/10 degree C */
    int32_t   target10;
    bool      have_target;
    char      num_txt[8];
    char      band_txt[12];
} gauge_t;

/* ------------------------------------------------------------ status_row.c */

#define PUMP_DROPS 4

typedef struct {
    lv_obj_t *icon;      /* container, rotated for the fan */
    lv_obj_t *moving;    /* animated while ON: the fan's icon, the screw's flights */
    lv_obj_t *drop[PUMP_DROPS]; /* the pump's water drops, falling now and then while ON; or NULL */
    lv_obj_t *parts[12]; /* filled shapes recoloured with the state */
    int       n_parts;
    lv_obj_t *badge;
    int       state;     /* -1 unknown, 0 off, 1 on */
    int       manual;    /* -1 unknown, 0 auto, 1 manual */
} row_unit_t;

typedef struct {
    row_unit_t pump, fan;
    lv_obj_t  *hs, *src;
    int        hs_val;
    char       src_txt[64];
} status_row_t;

/* ------------------------------------------------------------ page_detail.c */

enum {
    R_TH1, R_TH2, R_TH3, R_OUT, R_DATA1, R_DATA2, R_DATA3, R_CAN1, R_CAN2, R_CAN3, R_COUNT
};

typedef struct {
    lv_obj_t *l;
    char      txt[96];
} detail_row_t;

typedef struct {
    lv_obj_t    *panel;
    detail_row_t row[R_COUNT];
    bool         shown;
    bool         have_t;
    uint32_t     last_ms;
} page_detail_t;

/* ------------------------------------------------------------ alarm_ui.c */

typedef enum { OV_OFF, OV_LOST, OV_HOT, OV_BANNER } ov_mode_t;

typedef struct {
    int32_t d;                  /* diameter of the round face */
    int32_t cx, cy;             /* its centre, relative to root */
    int32_t haz_out, haz_in, haz_skew, haz_lw;
    int32_t shock_r0, shock_r1, shock_w;

    lv_obj_t *root;
    lv_obj_t *full;             /* opaque disc: bezel ground / heartbeat */
    lv_obj_t *ring;             /* hazard stripes (custom draw) */
    lv_obj_t *face, *tri, *title, *ghost;
    lv_obj_t *shock;            /* shockwave ring (custom draw) */
    lv_obj_t *num, *hot_txt;
    lv_obj_t *pill;             /* steady "PUMP + FAN FORCED ON" */
    lv_obj_t *banner, *ban_title, *ban_line;

    ov_mode_t    mode;
    alarm_kind_t kind;
    int          phase;         /* LOST: face inverted; HOT: red pulse; -1 = unknown */
    uint32_t     haz_step;
    int32_t      haz_off;       /* bezel rotation, tenths of a degree */
    bool         prev_blink;
    uint32_t     beat_t0;       /* now_ms when the current heartbeat began */
    int32_t      shock_step;
    int32_t      shock_r;       /* outer radius of the shockwave */
    lv_opa_t     shock_opa;
    lv_color_t   tri_fg, tri_bg;
    char         ghost_txt[48];
    char         num_txt[16];
    char         out_txt[40];   /* outputs line shown for TOO HOT */
} alarm_ui_t;

/* ------------------------------------------------------------ the instance */

struct cooler_ui {
    gauge_t       gauge;
    status_row_t  row;
    page_detail_t detail;
    alarm_ui_t    alarm;
    bool          detail_shown;
};

/* gauge.c */
void gauge_create(cooler_ui_t *ui, lv_obj_t *parent, const cooler_cfg_t *cfg);
void gauge_update(cooler_ui_t *ui, const ui_model_t *m);
const char *gauge_value_text(const cooler_ui_t *ui);

/* status_row.c: side_label ("L", "R") or NULL for none. */
void status_row_create(cooler_ui_t *ui, lv_obj_t *parent, const char *side_label);
void status_row_update(cooler_ui_t *ui, const ui_model_t *m);

/* page_detail.c: covers the gauge and status row; hidden until _show(true). */
void page_detail_create(cooler_ui_t *ui, lv_obj_t *parent);
void page_detail_show(cooler_ui_t *ui, bool on);
void page_detail_update(cooler_ui_t *ui, const ui_model_t *m);   /* may be called while hidden */

/* alarm_ui.c: topmost layer of the instance, hidden while the alarm kind is ALARM_NONE. */
void alarm_ui_create(cooler_ui_t *ui, lv_obj_t *parent);
void alarm_ui_update(cooler_ui_t *ui, const ui_model_t *m);

#endif /* UI_PARTS_H */
