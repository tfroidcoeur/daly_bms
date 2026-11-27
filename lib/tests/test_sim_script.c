/*
 * Host unit tests for lib/host/sim_script: the scripted-input parser and stepper.
 */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp32kit/check.h"
#include "sim_script.h"

int g_fail, g_checks;

static void test_sim_script_parse(void)
{
    sim_script_entry_t e[8];
    bool bad = true;

    int n = sim_script_parse("3000:n,1500:n,1500:N", e, 8, &bad);
    CHECK_EQ(n, 3);
    CHECK(!bad);
    CHECK_EQ(e[0].delay_ms, 3000);
    CHECK_EQ(e[0].key, 'n');
    CHECK_EQ(e[2].delay_ms, 1500);
    CHECK_EQ(e[2].key, 'N');

    /* Malformed: parsing stops at the bad entry, keeping the good ones. */
    n = sim_script_parse("100:n,oops,200:N", e, 8, &bad);
    CHECK_EQ(n, 1);
    CHECK(bad);

    n = sim_script_parse("", e, 8, &bad);
    CHECK_EQ(n, 0);
    CHECK(!bad);

    n = sim_script_parse("1:a,2:b,3:c", e, 2, NULL);
    CHECK_EQ(n, 2);
}

/* sim_script_step with mock hooks. */
static char g_log[512];
static int  g_shots;

static void lg(const char *fmt, const char *a)
{
    char tmp[128];
    snprintf(tmp, sizeof tmp, fmt, a);
    strncat(g_log, tmp, sizeof g_log - strlen(g_log) - 1);
}
static void h_prepare(void *ctx) { (void)ctx; lg("P ", ""); }
static const char *h_tag(void *ctx) { (void)ctx; return g_shots % 2 ? "cells" : "page"; }
static bool h_shot(const char *path, bool final, void *ctx)
{
    (void)ctx; (void)final;
    g_shots++;
    lg("S(%s) ", path);
    return true;
}
static void h_key(char key, void *ctx)
{
    (void)ctx;
    char k[2] = { key, 0 };
    lg("K(%s) ", k);
}

static void test_sim_script_step(void)
{
    setenv("SIM_SCRIPT", "100:n,200:N", 1);
    setenv("SIM_SHOT_DIR", "/x", 1);
    setenv("SIM_QUIT_MS", "1000", 1);
    sim_script_t s;
    sim_script_init(&s);
    CHECK_EQ(s.n_steps, 2);

    const sim_script_hooks_t h = { h_prepare, h_tag, h_shot, h_key };
    g_log[0] = '\0';
    g_shots = 0;

    CHECK(sim_script_step(&s, 0, &h, NULL));      /* nothing due yet */
    CHECK(strcmp(g_log, "") == 0);
    CHECK(sim_script_step(&s, 100, &h, NULL));    /* step 0 */
    CHECK(strcmp(g_log, "P S(/x/00-page.ppm) K(n) ") == 0);
    CHECK(sim_script_step(&s, 100, &h, NULL));    /* step 1 scheduled for 300 */
    CHECK(sim_script_step(&s, 299, &h, NULL));
    g_log[0] = '\0';
    CHECK(sim_script_step(&s, 300, &h, NULL));
    CHECK(strcmp(g_log, "P S(/x/01-cells.ppm) K(N) ") == 0);
    g_log[0] = '\0';
    CHECK(!sim_script_step(&s, 1000, &h, NULL));  /* quit: final shot */
    CHECK(strcmp(g_log, "P S(/x/02-final.ppm) ") == 0);

    unsetenv("SIM_SCRIPT");
    unsetenv("SIM_SHOT_DIR");
    unsetenv("SIM_QUIT_MS");
}

int main(void)
{
    static const struct { const char *name; void (*fn)(void); } tests[] = {
        { "sim_script parse",        test_sim_script_parse },
        { "sim_script step",         test_sim_script_step },
    };

    for (unsigned i = 0; i < sizeof tests / sizeof tests[0]; i++) {
        const int before = g_fail;
        tests[i].fn();
        printf("%-32s %s\n", tests[i].name,
               g_fail == before ? "ok" : "FAILED");
    }

    printf("\n%d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
