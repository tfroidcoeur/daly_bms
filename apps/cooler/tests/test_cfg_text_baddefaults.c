/*
 * Built with COOLER_DEFAULT_PUMP_ON=100 (above too_hot_min, so invalid defaults):
 * a stored fix must still be applied, and without one the defaults are reported.
 */
#include <stdio.h>
#include <string.h>

#include "esp32kit/check.h"
#include "cooler_cfg_text.h"

int g_fail, g_checks;

int main(void)
{
    cooler_cfg_t d, c;
    cooler_cfg_defaults(&d);
    CHECK(cooler_cfg_validate(&d) != NULL);

    cfg_load_result_t r = cooler_cfg_text_parse(&c, "pump_on=50\n", NULL, NULL);
    CHECK_EQ(r.kind, CFG_LOAD_OK);
    CHECK(cooler_cfg_validate(&c) == NULL);
    CHECK_EQ(c.pump_on, 50);

    r = cooler_cfg_text_parse(&c, "", NULL, NULL);
    CHECK_EQ(r.kind, CFG_LOAD_REJECTED);
    CHECK(strstr(r.reason, "defaults invalid") != NULL);
    CHECK(memcmp(&c, &d, sizeof c) == 0);

    r = cooler_cfg_text_parse(&c, "hot_min=60\nbogus=1\n", NULL, NULL);
    CHECK_EQ(r.kind, CFG_LOAD_REJECTED);
    CHECK(strstr(r.reason, "stored+defaults invalid") != NULL);
    CHECK(memcmp(&c, &d, sizeof c) == 0);

    /* load_finish: NONE keeps no reason of its own, so it gets one. */
    cfg_load_result_t n = { CFG_LOAD_NONE, 0, false, false, {0} };
    cooler_cfg_load_finish(&n, &d);
    CHECK(n.defaults_invalid);
    CHECK(strcmp(n.reason, "defaults invalid") == 0);

    /* REJECTED with a specific reason: reason preserved, flag set. */
    r = cooler_cfg_text_parse(&c, "pump_off=abc\n", NULL, NULL);
    CHECK_EQ(r.kind, CFG_LOAD_REJECTED);
    cooler_cfg_load_finish(&r, &c);
    CHECK(r.defaults_invalid);
    CHECK(strstr(r.reason, "pump_off") != NULL);
    CHECK(strstr(r.reason, "defaults invalid") == NULL);

    /* ERROR: same. */
    cfg_load_result_t e = { CFG_LOAD_ERROR, 0, false, false, {0} };
    snprintf(e.reason, sizeof e.reason, "ESP_ERR_NVS_X");
    cooler_cfg_load_finish(&e, &d);
    CHECK(e.defaults_invalid);
    CHECK(strcmp(e.reason, "ESP_ERR_NVS_X") == 0);

    /* OK: the cfg is valid by construction, nothing to flag. */
    r = cooler_cfg_text_parse(&c, "pump_on=50\n", NULL, NULL);
    cooler_cfg_load_finish(&r, &c);
    CHECK(!r.defaults_invalid);

    printf("cfg_text_baddefaults: %d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
