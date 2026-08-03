#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include "engine_ecu.h"
#include "state_vector.h"
#include "dem.h"
#include "doip_server.h"
#include "control_server.h"
#include "led_rgb.h"

int main(void)
{
    printk("[MAIN] Starting ECU... (Version: %s)\n", ECU_VERSION);
    dem_init();
    doip_server_init();
    led_rgb_init();
    engine_model_start_thread();
    engine_model_start();
    doip_server_start();
    control_server_start();
    k_sleep(K_FOREVER);
    return 0;
}
