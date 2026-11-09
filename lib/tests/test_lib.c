/*
 * Host unit tests for lib/: button state machine, command parser, and the
 * simulator script parser.
 */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "button.h"
#include "check.h"
#include "cmd.h"
#include "sim_script.h"

int g_fail, g_checks;

#define DEB   60000
#define LONGP 800000

/* ---- button -------------------------------------------------------------- */

static void test_button_bounce_ignored(void)
{
    button_t b;
    bool lp = false;
    button_init(&b, DEB, LONGP, false, 0);

    /* Press, then release again within the debounce window: the release is
     * swallowed as bounce and the button stays "down". */
    CHECK(!button_update(&b, true, 100000, &lp));
    CHECK(!button_update(&b, false, 100000 + DEB - 1, &lp));
    CHECK(b.was_down);
    /* A glitch shorter than the debounce at the very start is ignored too. */
    button_t c;
    button_init(&c, DEB, LONGP, false, 0);
    CHECK(!button_update(&c, true, DEB - 1, &lp));
    CHECK(!c.was_down);
}

static void test_button_short_press(void)
{
    button_t b;
    bool lp = true;
    button_init(&b, DEB, LONGP, false, 0);

    CHECK(!button_update(&b, true, 100000, &lp));
    CHECK(!button_update(&b, true, 150000, &lp));
    CHECK(button_update(&b, false, 300000, &lp));
    CHECK(!lp);
    /* Once per release. */
    CHECK(!button_update(&b, false, 400000, &lp));
}

static void test_button_long_press(void)
{
    button_t b;
    bool lp = false;

    button_init(&b, DEB, LONGP, false, 0);
    CHECK(!button_update(&b, true, 100000, &lp));
    CHECK(button_update(&b, false, 100000 + LONGP, &lp));   /* at the threshold */
    CHECK(lp);

    button_init(&b, DEB, LONGP, false, 0);
    lp = true;
    CHECK(!button_update(&b, true, 100000, &lp));
    CHECK(button_update(&b, false, 100000 + LONGP - 1, &lp));
    CHECK(!lp);
}

static void test_button_swallow_boot_press(void)
{
    button_t b;
    bool lp = false;
    button_init(&b, DEB, LONGP, true, 1000);

    CHECK(b.was_down);
    CHECK(b.swallow);
    /* Release of the waking press: no input. */
    CHECK(!button_update(&b, false, 1000 + DEB + 1, &lp));
    CHECK(!b.swallow);
    /* The next press counts. */
    CHECK(!button_update(&b, true, 500000, &lp));
    CHECK(button_update(&b, false, 600000, &lp));
    CHECK(!lp);
}

static void test_button_boot_hold_edges(void)
{
    button_t b;
    bool lp = false;
    button_init(&b, DEB, LONGP, true, 1000);

    /* An edge inside the debounce window of the boot press is ignored. */
    CHECK(!button_update(&b, false, 1000 + DEB - 1, &lp));
    CHECK(b.was_down);
    CHECK(b.swallow);
    /* The release is swallowed once the window has passed. */
    CHECK(!button_update(&b, false, 1000 + DEB, &lp));
    CHECK(!b.swallow);
    /* A following long press reports long. */
    CHECK(!button_update(&b, true, 400000, &lp));
    CHECK(button_update(&b, false, 400000 + LONGP, &lp));
    CHECK(lp);
}

/* ---- cmd ----------------------------------------------------------------- */

static int g_argc;
static char g_argv0[32], g_argv1[32], g_argv2[32];

static int fn_echo(int argc, char **argv)
{
    g_argc = argc;
    g_argv0[0] = g_argv1[0] = g_argv2[0] = '\0';
    if (argc > 0) snprintf(g_argv0, sizeof g_argv0, "%s", argv[0]);
    if (argc > 1) snprintf(g_argv1, sizeof g_argv1, "%s", argv[1]);
    if (argc > 2) snprintf(g_argv2, sizeof g_argv2, "%s", argv[2]);
    return 42;
}

static int fn_neg(int argc, char **argv)
{
    (void)argc; (void)argv;
    return -7;
}

static const cmd_t k_table[] = {
    { "echo", "echo arguments", fn_echo },
    { "neg",  "return -7",      fn_neg },
};
#define NTAB (sizeof k_table / sizeof k_table[0])

static int run(const char *line)
{
    char buf[256];
    snprintf(buf, sizeof buf, "%s", line);
    return cmd_dispatch(k_table, NTAB, buf);
}

static void test_cmd(void)
{
    CHECK_EQ(run(""), CMD_EMPTY);
    CHECK_EQ(run("   \t "), CMD_EMPTY);
    CHECK_EQ(run("nope"), CMD_UNKNOWN);
    CHECK(CMD_EMPTY < 0 && CMD_UNKNOWN < 0 && CMD_TOO_MANY_ARGS < 0);

    CHECK_EQ(run("echo a  b"), 42);
    CHECK_EQ(g_argc, 3);
    CHECK(strcmp(g_argv0, "echo") == 0);
    CHECK(strcmp(g_argv1, "a") == 0);
    CHECK(strcmp(g_argv2, "b") == 0);

    CHECK_EQ(run("  echo \"hello world\" x"), 42);
    CHECK_EQ(g_argc, 3);
    CHECK(strcmp(g_argv1, "hello world") == 0);
    CHECK(strcmp(g_argv2, "x") == 0);

    CHECK_EQ(run("neg"), -7);   /* the fn's own negative value passes through */
    CHECK_EQ(run("help"), 0);

    /* argc limit: exactly CMD_MAX_ARGS is fine, one more is not. */
    char line[128] = "echo";
    for (int i = 1; i < CMD_MAX_ARGS; i++) strcat(line, " x");
    CHECK_EQ(run(line), 42);
    CHECK_EQ(g_argc, CMD_MAX_ARGS);
    strcat(line, " x");
    CHECK_EQ(run(line), CMD_TOO_MANY_ARGS);
}

static char g_tok[4][32];

static int fn_tokens(int argc, char **argv)
{
    for (int i = 0; i < 4; i++) g_tok[i][0] = '\0';
    for (int i = 0; i < argc && i < 4; i++) {
        snprintf(g_tok[i], sizeof g_tok[i], "%s", argv[i]);
    }
    return argc;
}

static void test_cmd_quoting_edges(void)
{
    static const cmd_t t[] = { { "echo", "tokens", fn_tokens } };
    char l1[] = "echo \"abc";            /* unterminated: runs to end of line */
    CHECK_EQ(cmd_dispatch(t, 1, l1), 2);
    CHECK(strcmp(g_tok[1], "abc") == 0);

    char l2[] = "echo \"\" x";           /* empty quoted argument */
    CHECK_EQ(cmd_dispatch(t, 1, l2), 3);
    CHECK(strcmp(g_tok[1], "") == 0);
    CHECK(strcmp(g_tok[2], "x") == 0);

    char l3[] = "echo \"a\"b";           /* the closing quote ends the token */
    CHECK_EQ(cmd_dispatch(t, 1, l3), 3);
    CHECK(strcmp(g_tok[1], "a") == 0);
    CHECK(strcmp(g_tok[2], "b") == 0);

    char l4[] = "echo\ta\rb\nc";          /* tab, CR and LF all separate */
    CHECK_EQ(cmd_dispatch(t, 1, l4), 4);
    CHECK(strcmp(g_tok[1], "a") == 0);
    CHECK(strcmp(g_tok[2], "b") == 0);
    CHECK(strcmp(g_tok[3], "c") == 0);
}

/* ---- sim_script ---------------------------------------------------------- */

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

/* ---- sim_script_step with mock hooks ------------------------------------ */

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
        { "button bounce ignored",  test_button_bounce_ignored },
        { "button short press",     test_button_short_press },
        { "button long press",      test_button_long_press },
        { "button swallowed boot",  test_button_swallow_boot_press },
        { "button boot-hold edges", test_button_boot_hold_edges },
        { "cmd dispatch",           test_cmd },
        { "cmd quoting edges",      test_cmd_quoting_edges },
        { "sim_script parse",       test_sim_script_parse },
        { "sim_script step",        test_sim_script_step },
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
