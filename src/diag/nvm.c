#include "nvm.h"
#include <zephyr/sys/printk.h>
#include <zephyr/fs/nvs.h>
#include <string.h>
#include <zephyr/drivers/flash.h>
#include <zephyr/storage/flash_map.h>

#define NVS_DTC_TABLE_ID   1
#define NVS_DTC_COUNT_ID   2
#define NVS_FFM_TABLE_ID   3
#define NVS_FFM_COUNT_ID   4
#define NVS_WIFI_SSID_ID   5
#define NVS_WIFI_PSK_ID    6

typedef struct {
    uint32_t dtc_code;
    uint8_t  ftb;
    uint8_t  status_byte;
    uint8_t  pending_prev_cycle;
    uint16_t occurrence_counter;
    uint8_t  aging_counter;
} dtc_persistent_t;

static struct nvs_fs dtc_fs;
static bool nvs_ready = false;

void nvm_init(void)
{
    if (nvs_ready) return;

    int rc;
    struct flash_pages_info info;
    const struct flash_area *fa;

    rc = flash_area_open(FIXED_PARTITION_ID(storage_partition), &fa);
    if (rc) {
        printk("[NVM] flash_area_open failed (%d)\n", rc);
        return;
    }

    if (!device_is_ready(fa->fa_dev)) {
        printk("[NVM] Flash device not ready\n");
        return;
    }

    dtc_fs.flash_device = fa->fa_dev;
    dtc_fs.offset       = fa->fa_off;

    rc = flash_get_page_info_by_offs(fa->fa_dev, dtc_fs.offset, &info);
    if (rc) {
        printk("[NVM] flash_get_page_info failed (%d)\n", rc);
        return;
    }

    dtc_fs.sector_size  = info.size;
    dtc_fs.sector_count = 4;

    rc = nvs_mount(&dtc_fs);
    if (rc) {
        printk("[NVM] nvs_mount failed (%d)\n", rc);
        return;
    }

    nvs_ready = true;
    printk("[NVM] Mounted: offset=0x%lx size=%u\n",
           (unsigned long)dtc_fs.offset, dtc_fs.sector_size);
}

void nvm_save_table(const dtc_entry_t *table, uint8_t count)
{
    if (!nvs_ready || count == 0) return;

    dtc_persistent_t persistent[MAX_DTC_COUNT];
    for (uint8_t i = 0; i < count; i++) {
        persistent[i].dtc_code           = table[i].dtc_code;
        persistent[i].ftb                = table[i].ftb;
        persistent[i].status_byte        = table[i].status_byte;
        persistent[i].pending_prev_cycle = table[i].pending_prev_cycle;
        persistent[i].occurrence_counter = table[i].occurrence_counter;
        persistent[i].aging_counter      = table[i].aging_counter;
    }

    nvs_write(&dtc_fs, NVS_DTC_COUNT_ID, &count, sizeof(count));
    nvs_write(&dtc_fs, NVS_DTC_TABLE_ID, persistent, count * sizeof(dtc_persistent_t));

    printk("[NVM] Saved %u DTC(s) to Flash\n", count);
}

uint8_t nvm_load_table(dtc_entry_t *table, uint8_t max)
{
    if (!nvs_ready || !table || max == 0) return 0;

    uint8_t count = 0;
    int rc = nvs_read(&dtc_fs, NVS_DTC_COUNT_ID, &count, sizeof(count));
    if (rc <= 0 || count == 0 || count > max) {
        return 0;
    }

    dtc_persistent_t persistent[MAX_DTC_COUNT];
    rc = nvs_read(&dtc_fs, NVS_DTC_TABLE_ID, persistent, count * sizeof(dtc_persistent_t));
    if (rc <= 0) {
        printk("[NVM] Error reading DTC table from Flash (%d)\n", rc);
        return 0;
    }

    for (uint8_t i = 0; i < count; i++) {
        table[i].dtc_code           = persistent[i].dtc_code;
        table[i].ftb                = persistent[i].ftb;
        table[i].status_byte        = persistent[i].status_byte;
        table[i].counter            = 0;
        table[i].pending_prev_cycle = persistent[i].pending_prev_cycle;
        table[i].occurrence_counter = persistent[i].occurrence_counter;
        table[i].aging_counter      = persistent[i].aging_counter;
    }

    printk("[NVM] Loaded %u DTC(s) from Flash\n", count);
    return count;
}

void nvm_save_ffm(const ff_snapshot_t *snapshots, uint8_t count)
{
    if (!nvs_ready || count == 0) return;

    nvs_write(&dtc_fs, NVS_FFM_COUNT_ID, &count, sizeof(count));
    nvs_write(&dtc_fs, NVS_FFM_TABLE_ID, (const void *)snapshots,
              count * sizeof(ff_snapshot_t));

    printk("[NVM] Saved %u freeze frame(s) to Flash\n", count);
}

uint8_t nvm_load_ffm(ff_snapshot_t *snapshots, uint8_t max)
{
    if (!nvs_ready || !snapshots || max == 0) return 0;

    uint8_t count = 0;
    int rc = nvs_read(&dtc_fs, NVS_FFM_COUNT_ID, &count, sizeof(count));
    if (rc <= 0 || count == 0 || count > max) {
        return 0;
    }

    rc = nvs_read(&dtc_fs, NVS_FFM_TABLE_ID, (void *)snapshots,
                  count * sizeof(ff_snapshot_t));
    if (rc <= 0) {
        printk("[NVM] Error reading freeze frames from Flash (%d)\n", rc);
        return 0;
    }

    printk("[NVM] Loaded %u freeze frame(s) from Flash\n", count);
    return count;
}

void nvm_erase_all(void)
{
    if (!nvs_ready) return;

    nvs_delete(&dtc_fs, NVS_DTC_TABLE_ID);
    nvs_delete(&dtc_fs, NVS_DTC_COUNT_ID);
    nvs_delete(&dtc_fs, NVS_FFM_TABLE_ID);
    nvs_delete(&dtc_fs, NVS_FFM_COUNT_ID);
    printk("[NVM] Flash DTC/FFM storage erased\n");
}

void nvm_save_wifi_ssid(const char *ssid)
{
    if (!nvs_ready || !ssid) return;
    uint8_t len = strlen(ssid);
    if (len >= WIFI_SSID_MAX) len = WIFI_SSID_MAX - 1;
    nvs_write(&dtc_fs, NVS_WIFI_SSID_ID, &len, sizeof(len));
    nvs_write(&dtc_fs, NVS_WIFI_SSID_ID + 100, ssid, len);
    printk("[NVM] WiFi SSID saved (len=%u)\n", len);
}

uint8_t nvm_load_wifi_ssid(char *buf, uint8_t max_len)
{
    if (!nvs_ready || !buf || max_len == 0) return 0;
    uint8_t len = 0;
    if (nvs_read(&dtc_fs, NVS_WIFI_SSID_ID, &len, sizeof(len)) <= 0)
        return 0;
    if (len == 0 || len >= max_len) return 0;
    if (nvs_read(&dtc_fs, NVS_WIFI_SSID_ID + 100, buf, len) <= 0)
        return 0;
    buf[len] = '\0';
    return len;
}

void nvm_save_wifi_psk(const char *psk)
{
    if (!nvs_ready || !psk) return;
    uint8_t len = strlen(psk);
    if (len >= WIFI_PSK_MAX) len = WIFI_PSK_MAX - 1;
    nvs_write(&dtc_fs, NVS_WIFI_PSK_ID, &len, sizeof(len));
    nvs_write(&dtc_fs, NVS_WIFI_PSK_ID + 100, psk, len);
    printk("[NVM] WiFi PSK saved (len=%u)\n", len);
}

uint8_t nvm_load_wifi_psk(char *buf, uint8_t max_len)
{
    if (!nvs_ready || !buf || max_len == 0) return 0;
    uint8_t len = 0;
    if (nvs_read(&dtc_fs, NVS_WIFI_PSK_ID, &len, sizeof(len)) <= 0)
        return 0;
    if (len == 0 || len >= max_len) return 0;
    if (nvs_read(&dtc_fs, NVS_WIFI_PSK_ID + 100, buf, len) <= 0)
        return 0;
    buf[len] = '\0';
    return len;
}
