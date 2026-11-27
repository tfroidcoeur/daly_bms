/*
 * Built with COOLER_DEFAULT_PUMP_ON=100, which is above too_hot_min and so invalid:
 * `cfg reset` must notice that the built-in defaults are bad, say so, and leave the
 * current (valid) configuration alone instead of installing something that would
 * force the outputs ON forever.
 */
#include <stdio.h>
#include <string.h>

#include "esp32kit/check.h"
#include "cooler_cmd.h"

int g_fail, g_checks;

typedef struct {
    cooler_cfg_t     cfg;
    cooler_t         cooler;
    cooler_cmd_ctx_t ctx;
    char             out[1024];
    int              persists;
} fx_t;

static void sink(void *user, const char *s)
{
    fx_t *f = user;
    strncat(f->out, s, sizeof f->out - strlen(f->out) - 2);
    strcat(f->out, "\n");
}

static bool persist(const cooler_cfg_t *c, void *user)
{
    (void)c;
    ((fx_t *)user)->persists++;
    return true;
}

int main(void)
{
    fx_t f;
    memset(&f, 0, sizeof f);
    cooler_cfg_defaults(&f.cfg);
    CHECK(cooler_cfg_validate(&f.cfg) != NULL);              /* the premise of this test */

    const char *err = NULL;
    CHECK(cooler_cfg_set(&f.cfg, "pump_on", "50", &err));     /* a valid working config */
    CHECK(cooler_cfg_validate(&f.cfg) == NULL);
    cooler_init(&f.cooler, &f.cfg, 0);

    f.ctx.cfg = &f.cfg;
    f.ctx.cooler = &f.cooler;
    f.ctx.print = sink;
    f.ctx.persist = persist;
    f.ctx.user = &f;
    size_t n;
    const cmd_t *tbl = cooler_cmd_bind(&f.ctx, &n);

    char line[] = "cfg reset";
    CHECK(cmd_dispatch(tbl, n, line) != 0);
    CHECK(strstr(f.out, "error") != NULL);
    CHECK(strstr(f.out, "defaults") != NULL);
    CHECK(strstr(f.out, "pump_on") != NULL);                  /* the reason is reported */
    CHECK_EQ(f.cfg.pump_on, 50);                              /* untouched */
    CHECK_EQ(f.persists, 0);                                  /* nothing saved */
    CHECK(cooler_cfg_validate(&f.cfg) == NULL);

    printf("baddefaults: %d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
