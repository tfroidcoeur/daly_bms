#include "cooler_cmd.h"

#include <stdio.h>
#include <string.h>

/* cmd_fn_t has no context argument, hence this one pointer (see the header). */
static cooler_cmd_ctx_t *s_ctx;

static void say(const char *s)
{
    s_ctx->print(s_ctx->user, s);
}

static void sayf_kv(const char *key, const char *val)
{
    char line[96];
    snprintf(line, sizeof line, "%s=%s", key, val);
    say(line);
}

static void sayf_num(const char *key, long long v)
{
    char val[24];
    snprintf(val, sizeof val, "%lld", v);
    sayf_kv(key, val);
}

static void show_cb(const char *key, const char *val, void *ctx)
{
    (void)ctx;
    sayf_kv(key, val);
}

static bool save(void)
{
    if (s_ctx->persist && !s_ctx->persist(s_ctx->cfg, s_ctx->user)) {
        say("error: applied but could not be saved (persist failed)");
        return false;
    }
    return true;
}

/* False (after saying so on stderr) if cooler_cmd_bind was never given a usable context. */
static bool ready(void)
{
    if (s_ctx && s_ctx->cfg && s_ctx->cooler && s_ctx->print) {
        return true;
    }
    fputs("error: cooler console used before cooler_cmd_bind\n", stderr);
    return false;
}

static int cmd_cfg(int argc, char **argv)
{
    if (!ready()) {
        return 1;
    }
    if (argc == 2 && strcmp(argv[1], "show") == 0) {
        cooler_cfg_foreach(s_ctx->cfg, show_cb, NULL);
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "reset") == 0) {
        cooler_cfg_t def;
        cooler_cfg_defaults(&def);
        const char *bad = cooler_cfg_validate(&def);
        if (bad) {
            /* A build-time mistake. Installing it would force the outputs ON for good. */
            char line[128];
            snprintf(line, sizeof line, "error: built-in defaults are invalid (%s); not applied",
                     bad);
            say(line);
            return 1;
        }
        *s_ctx->cfg = def;
        say("configuration reset to defaults");
        return save() ? 0 : 1;
    }
    if (argc >= 2 && strcmp(argv[1], "set") == 0) {
        if (argc != 4) {
            say("usage: cfg set <key> <value>");
            return 1;
        }
        const char *err = NULL;
        if (!cooler_cfg_set(s_ctx->cfg, argv[2], argv[3], &err)) {
            char line[128];
            snprintf(line, sizeof line, "error: %s", err ? err : "rejected");
            say(line);
            return 1;
        }
        char val[24];
        if (cooler_cfg_format(s_ctx->cfg, argv[2], val, sizeof val)) {
            sayf_kv(argv[2], val);
        }
        return save() ? 0 : 1;
    }
    say("usage: cfg show | cfg set <key> <value> | cfg reset");
    return 1;
}

/* out on|off|auto: the pump and the fan together. The older "out pump|fan <mode>"
 * is still accepted and also switches both. */
static int cmd_out(int argc, char **argv)
{
    if (!ready()) {
        return 1;
    }
    const char *mode = NULL;
    if (argc == 2) {
        mode = argv[1];
    } else if (argc == 3 && (strcmp(argv[1], "pump") == 0 || strcmp(argv[1], "fan") == 0)) {
        mode = argv[2];
    }
    cooler_ovr_t ovr;
    if (mode && strcmp(mode, "on") == 0) {
        ovr = OVR_ON;
    } else if (mode && strcmp(mode, "off") == 0) {
        ovr = OVR_OFF;
    } else if (mode && strcmp(mode, "auto") == 0) {
        ovr = OVR_AUTO;
    } else {
        say("usage: out on|off|auto");
        return 1;
    }
    const uint32_t now = s_ctx->now_ms ? s_ctx->now_ms(s_ctx->user) : 0;
    if (!cooler_set_override(s_ctx->cooler, ovr, now)) {
        if (ovr == OVR_OFF && s_ctx->cooler->band == BAND_TOO_HOT) {
            say("error: too hot - the outputs cannot be switched off");
        } else {
            say("error: no signal - the outputs stay on in auto");
        }
        return 1;
    }
    sayf_kv("ovr", mode);
    return 0;
}

static const char *src_name(cooler_src_t s)
{
    switch (s) {
    case SRC_OK:      return "ok";
    case SRC_WAITING: return "waiting";
    case SRC_STALE:   return "stale";
    case SRC_FAULT:   return "fault";
    case SRC_BUS_OFF: return "bus_off";
    case SRC_CFG_INVALID: return "cfg_invalid";
    }
    return "?";
}

static const char *band_name(cooler_band_t b)
{
    switch (b) {
    case BAND_COOL:    return "cool";
    case BAND_NORMAL:  return "normal";
    case BAND_HOT:     return "hot";
    case BAND_TOO_HOT: return "too_hot";
    }
    return "?";
}

static const char *ovr_name(cooler_ovr_t o)
{
    switch (o) {
    case OVR_AUTO: return "auto";
    case OVR_ON:   return "on";
    case OVR_OFF:  return "off";
    }
    return "?";
}

static void say_age(const char *key, uint32_t ms)
{
    if (ms == UINT32_MAX) {
        sayf_kv(key, "none");
    } else {
        sayf_num(key, ms);
    }
}

static int cmd_status(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    if (!ready()) {
        return 1;
    }
    const uint32_t now = s_ctx->now_ms ? s_ctx->now_ms(s_ctx->user) : 0;
    cooler_status_t st;
    cooler_tick(s_ctx->cooler, now);
    cooler_get_status(s_ctx->cooler, now, &st);

    sayf_kv("src", src_name(st.src));
    sayf_kv("band", band_name(st.band));
    if (st.have_valid) {
        sayf_num("motor_c", st.motor_c);
    } else {
        sayf_kv("motor_c", "none");
    }
    if (st.have_valid && st.has_heatsink) {
        sayf_num("heatsink_c", st.heatsink_c);
    } else {
        sayf_kv("heatsink_c", "none");
    }
    sayf_kv("pump", st.pump_on ? "on" : "off");
    sayf_kv("fan", st.fan_on ? "on" : "off");
    sayf_kv("pump_ovr", ovr_name(st.pump_ovr));
    sayf_kv("fan_ovr", ovr_name(st.fan_ovr));
    say_age("sample_age_ms", st.sample_age_ms);
    say_age("valid_age_ms", st.valid_age_ms);
    if (st.have_valid) {
        sayf_num("min_c", st.min_c);
        sayf_num("max_c", st.max_c);
    } else {
        sayf_kv("min_c", "none");
        sayf_kv("max_c", "none");
    }
    sayf_num("samples", st.sample_count);
    sayf_num("pump_changed_ms", st.pump_changed_ms);
    sayf_num("fan_changed_ms", st.fan_changed_ms);
    return 0;
}

static const cmd_t TABLE[] = {
    { "cfg",    "cfg show | cfg set <key> <value> | cfg reset", cmd_cfg },
    { "out",    "out on|off|auto (pump and fan together; manual override, expires)", cmd_out },
    { "status", "show temperatures, outputs and counters", cmd_status },
};

const cmd_t *cooler_cmd_bind(cooler_cmd_ctx_t *ctx, size_t *n)
{
    s_ctx = ctx;
    *n = sizeof TABLE / sizeof TABLE[0];
    return TABLE;
}
