#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

void main(void)
{
    printk("MSG\n");
    printk("OTA_1 demo firmware running!\n");

    while (1) {
        k_sleep(K_FOREVER);
    }
}
