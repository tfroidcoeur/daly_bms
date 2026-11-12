/*
 * CM5 dashboard link: UART1, 115200 8N1. The CAN loop owns the model, so it
 * publishes a copy under a mutex it only try-locks; this task encodes and
 * sends from the copy. Writes never block: a full TX buffer drops the line.
 */
#include "sdkconfig.h"

#ifdef CONFIG_LIER_CM5_LINK

#include "cm5_link.h"

#include <string.h>

#include "board.h"
#include "bms_link.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "link_line.h"
#include "link_node.h"
#include "link_proto.h"
#include "link_tx.h"
#include "run_remote.h"
#include "warnings.h"

#define LINK_UART      UART_NUM_1
#define LINK_TX_GPIO   CONFIG_LIER_CM5_LINK_TX_GPIO
#define LINK_RX_GPIO   CONFIG_LIER_CM5_LINK_RX_GPIO
#define LINK_TX_BUF    16384
#define LINK_RX_BUF    1024
#define LINK_TASK_PRIO 1
#define LINK_TASK_STACK 14336   /* bms_link_encode uses SNAPSHOT_JSON_MAX of stack */

/* RX -1 means not wired: no pin to clash. */
#define PIN_CLASH(p) ((p) >= 0 && ((p) == BOARD_CAN_TX || (p) == BOARD_CAN_RX || (p) == BOARD_BTN_GPIO))
#if PIN_CLASH(LINK_TX_GPIO) || PIN_CLASH(LINK_RX_GPIO)
#error "CM5 link pins clash with BOARD_CAN_TX/RX or BOARD_BTN_GPIO"
#endif
#ifdef CONFIG_BMS_VICTRON_SEPARATE_BUS
#if LINK_TX_GPIO == CONFIG_BMS_VICTRON_TX_GPIO || LINK_TX_GPIO == CONFIG_BMS_VICTRON_RX_GPIO || \
    (LINK_RX_GPIO >= 0 && LINK_RX_GPIO == CONFIG_BMS_VICTRON_TX_GPIO) || LINK_RX_GPIO == CONFIG_BMS_VICTRON_RX_GPIO
#error "CM5 link pins clash with the Victron second-bus pins"
#endif
#endif
#if LINK_RX_GPIO >= 0 && LINK_TX_GPIO == LINK_RX_GPIO
#error "CM5 link TX and RX are the same pin"
#endif

static const char *TAG = "cm5link";

static link_tx_t   g_tx;       /* ~8 KB */
static link_node_t g_node;     /* ~4.8 KB: never on a stack */
static char        g_out[LINK_LINE_MAX + 1];
static char        g_inbuf[LINK_LINE_MAX + 1];

static system_model_t    g_shared;   /* written by the CAN loop under g_lock */
static bool              g_have;
static SemaphoreHandle_t g_lock;

static uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

static int uart_write_cb(void *user, const char *buf, size_t n)
{
    (void)user;
    const int r = uart_tx_chars(LINK_UART, buf, n);   /* never blocks */
    return r < 0 ? 0 : r;
}

static void link_write(void *user, const char *buf, size_t n)
{
    (void)user;
    (void)link_tx_send(&g_tx, buf, n);
}

void cm5_link_publish(const system_model_t *m)
{
    if (g_lock && xSemaphoreTake(g_lock, 0) == pdTRUE) {
        g_shared = *m;
        g_have = true;
        xSemaphoreGive(g_lock);
    }
}

static void link_rx(link_line_t *ll, uint32_t now)
{
    uint8_t rx[128];
    int n;
    while ((n = uart_read_bytes(LINK_UART, rx, sizeof rx, 0)) > 0) {
        size_t off = 0;
        while (off < (size_t)n) {
            size_t used = 0;
            const char *line = link_line_feed(ll, rx + off, (size_t)n - off, &used);
            off += used;
            if (line) {
                link_node_on_line(&g_node, line, now);
            }
        }
    }
}

static void link_task(void *arg)
{
    (void)arg;
    static system_model_t model;
    static warning_set_t  warn;
    link_line_t ll;
    link_line_init(&ll, g_inbuf, sizeof g_inbuf);

    uint32_t last_bms = now_ms() - LINK_BMS_PERIOD_MS, seq = 0;
    for (;;) {
        const uint32_t now = now_ms();
        link_tx_poll(&g_tx);
        link_rx(&ll, now);
        (void)link_node_hello_due(&g_node, now);

        if ((uint32_t)(now - last_bms) >= LINK_BMS_PERIOD_MS) {
            last_bms = now;
            bool have = false;
            if (xSemaphoreTake(g_lock, pdMS_TO_TICKS(5)) == pdTRUE) {
                have = g_have;
                if (have) {
                    model = g_shared;
                }
                xSemaphoreGive(g_lock);
            }
            if (have) {
                warnings_evaluate(&model, &warn);
                const snapshot_meta_t meta = { NULL, BMS_FW_VERSION,
                                               (uint32_t)(esp_timer_get_time() / 1000000) };
                const size_t n = bms_link_encode(&model, &warn, &meta, seq++, g_out, sizeof g_out);
                if (n) {
                    (void)link_tx_send(&g_tx, g_out, n);
                }
            }
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

void cm5_link_start(void)
{
    const uart_config_t cfg = {
        .baud_rate = 115200,
        .data_bits = UART_DATA_8_BITS,
        .parity    = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    if (uart_driver_install(LINK_UART, LINK_RX_BUF, LINK_TX_BUF, 0, NULL, 0) != ESP_OK ||
        uart_param_config(LINK_UART, &cfg) != ESP_OK ||
        uart_set_pin(LINK_UART, LINK_TX_GPIO, LINK_RX_GPIO < 0 ? UART_PIN_NO_CHANGE : LINK_RX_GPIO, UART_PIN_NO_CHANGE,
                     UART_PIN_NO_CHANGE) != ESP_OK) {
        ESP_LOGE(TAG, "UART setup failed; no CM5 link");
        return;
    }
    g_lock = xSemaphoreCreateMutex();
    if (!g_lock) {
        return;
    }
    g_node.cmds = NULL;
    g_node.ncmds = 0;
    g_node.node = "bms";
    g_node.side = "";
    g_node.fw = BMS_FW_VERSION;
    g_node.write = link_write;
    g_node.user = NULL;
    link_tx_init(&g_tx, uart_write_cb, NULL);
    link_node_init(&g_node, now_ms());
    xTaskCreate(link_task, "cm5link", LINK_TASK_STACK, NULL, LINK_TASK_PRIO, NULL);
    ESP_LOGI(TAG, "UART1 tx=%d rx=%d", LINK_TX_GPIO, LINK_RX_GPIO);
}

#endif /* CONFIG_LIER_CM5_LINK */
