#include "led_rgb.h"
#include "../diag/dem.h"
#include "../comm/uds_core.h"
#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/led_strip.h>
#include <zephyr/sys/printk.h>

/* ------------------------------------------------------------------
 *  LED RGB d'état système
 *  Toute la logique est compilée seulement si CONFIG_ENABLE_RGB_LED=y.
 *  Sinon, les API deviennent des no-ops (stubs).
 * ------------------------------------------------------------------ */

#define STRIP_NODE      DT_ALIAS(led_strip)
#define STRIP_NUM_PIXELS DT_PROP(STRIP_NODE, chain_length)

#define LED_TICK_MS      100
#define MAGENTA_STICKY_MS 2000

/* Couleurs (r, g, b) — WS2812 en ordre GRB dans le driver */
struct rgb_color { uint8_t r, g, b; };

#define COLOR_BLACK   (struct rgb_color){ 0,   0,   0   }
#define COLOR_RED     (struct rgb_color){ 255, 0,   0   }
#define COLOR_GREEN   (struct rgb_color){ 0,   255, 0   }
#define COLOR_BLUE    (struct rgb_color){ 0,   0,   255 }
#define COLOR_ORANGE  (struct rgb_color){ 255, 119, 0   }
#define COLOR_YELLOW  (struct rgb_color){ 255, 255, 0   }
#define COLOR_WHITE   (struct rgb_color){ 255, 255, 255 }
#define COLOR_MAGENTA (struct rgb_color){ 255, 0,   255 }

#if defined(CONFIG_ENABLE_RGB_LED)

static const struct device *led_strip_dev;

static struct {
    bool     wifi_ok;
    bool     tcp_connected;
    int64_t  clear_at;         /* uptime ms du dernier ClearDiagnosticInformation */
} led_state;

static struct led_rgb last_pixel;
static bool last_valid;

K_THREAD_STACK_DEFINE(led_stack, 1024);
static struct k_thread led_thread;

/* Lire l'état DTC via DEM : un TestFailed → rouge */
static bool check_dtc_test_failed(void)
{
    dtc_entry_t entries[MAX_DTC_COUNT];
    uint8_t n = dem_get_all(entries, MAX_DTC_COUNT);

    for (uint8_t i = 0; i < n; i++) {
        if (entries[i].status_byte & DTC_STATUS_TEST_FAILED)
            return true;
    }
    return false;
}

static void apply_color(const struct rgb_color *c)
{
    struct led_rgb pixel = { .r = c->r, .g = c->g, .b = c->b };

    if (last_valid &&
        pixel.r == last_pixel.r &&
        pixel.g == last_pixel.g &&
        pixel.b == last_pixel.b) {
        return;  /* pas de changement */
    }

    if (led_strip_update_rgb(led_strip_dev, &pixel, STRIP_NUM_PIXELS) < 0) {
        printk("[LED] update failed\n");
        return;
    }
    last_pixel = pixel;
    last_valid = true;
}

static void led_thread_fn(void *arg1, void *arg2, void *arg3)
{
    ARG_UNUSED(arg1); ARG_UNUSED(arg2); ARG_UNUSED(arg3);

    led_strip_dev = DEVICE_DT_GET(STRIP_NODE);
    if (!device_is_ready(led_strip_dev)) {
        printk("[LED] LED strip device %s not ready\n",
               led_strip_dev->name);
        return;
    }

    printk("[LED] RGB status LED ready (%s)\n", led_strip_dev->name);

    struct rgb_color c = COLOR_WHITE;  /* boot */
    apply_color(&c);

    while (1) {
        int64_t now = k_uptime_get();
        uint8_t session = uds_get_session();

        if (check_dtc_test_failed()) {
            c = COLOR_RED;
        } else if (now - led_state.clear_at < MAGENTA_STICKY_MS) {
            c = COLOR_MAGENTA;
        } else if (led_state.tcp_connected && session == UDS_SESSION_DEFAULT) {
            c = COLOR_GREEN;
        } else if (led_state.tcp_connected && session == UDS_SESSION_EXTENDED) {
            c = COLOR_BLUE;
        } else if (led_state.tcp_connected && session == UDS_SESSION_PROGRAMMING) {
            c = COLOR_YELLOW;
        } else if (led_state.wifi_ok) {
            c = COLOR_ORANGE;
        } else {
            c = COLOR_WHITE;
        }

        apply_color(&c);
        k_sleep(K_MSEC(LED_TICK_MS));
    }
}

void led_rgb_init(void)
{
    k_thread_create(&led_thread, led_stack,
                    K_THREAD_STACK_SIZEOF(led_stack),
                    led_thread_fn, NULL, NULL, NULL,
                    K_PRIO_PREEMPT(7), 0, K_NO_WAIT);
    k_thread_name_set(&led_thread, "led_rgb");
}

void led_rgb_set_wifi_ok(bool ok)
{
    led_state.wifi_ok = ok;
}

void led_rgb_set_tcp_connected(bool connected)
{
    led_state.tcp_connected = connected;
}

void led_rgb_signal_clear_dtc(void)
{
    led_state.clear_at = k_uptime_get();
}

#else  /* !CONFIG_ENABLE_RGB_LED — stubs */

void led_rgb_init(void) { }
void led_rgb_set_wifi_ok(bool ok) { (void)ok; }
void led_rgb_set_tcp_connected(bool connected) { (void)connected; }
void led_rgb_signal_clear_dtc(void) { }

#endif /* CONFIG_ENABLE_RGB_LED */
