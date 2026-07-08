#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

void main(void)
{
    printk("Slaoui was here !\n");
    printk("OTA 01 demo firmware running!\n");

    while (1) {
        k_sleep(K_FOREVER);
    }
}
