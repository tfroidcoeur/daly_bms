/* Host unit tests for apps/cooler/core. Each module's tests live in test_<module>.c. */
#include <stdio.h>

#include "esp32kit/check.h"
#include "tests.h"

int g_fail, g_checks;

static void run(const char *group, const test_case_t *t)
{
    for (; t->name; t++) {
        const int before = g_fail;
        t->fn();
        printf("%-8s %-40s %s\n", group, t->name, g_fail == before ? "ok" : "FAILED");
    }
}

int main(void)
{
    run("sevcon", tests_sevcon);
    run("cfg", tests_cfg);
    run("cooler", tests_cooler);
    run("canrate", tests_canrate);
    run("alarm", tests_alarm);
    run("cmd", tests_cmd);
    run("link", tests_link);

    printf("\n%d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
