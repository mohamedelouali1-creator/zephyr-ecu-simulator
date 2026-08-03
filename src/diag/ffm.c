#include "ffm.h"
#include "nvm.h"
#include <string.h>
#include <zephyr/kernel.h>

static struct {
    ff_snapshot_t snapshots[FFM_MAX_SNAPSHOTS];
    uint8_t       count;
} ffm_data;

static uint32_t ffm_now_sec(void)
{
    return (uint32_t)(k_uptime_get() / 1000);
}

void ffm_init(void)
{
    memset(&ffm_data, 0, sizeof(ffm_data));

    ffm_data.count = nvm_load_ffm(ffm_data.snapshots, FFM_MAX_SNAPSHOTS);
    if (ffm_data.count > 0) {
        printk("[FFM] Restored %u freeze frame(s) from NVS\n", ffm_data.count);
    }
}

void ffm_increment_cycle(void)
{
}

bool ffm_capture(uint32_t code, uint8_t ftb, uint16_t rpm, float temp, float speed,
                 float oil_pressure, uint8_t fuel_level, uint8_t throttle, uint8_t brake,
                 float batt_soc, float batt_voltage, float batt_current, float batt_temp)
{
    for (uint8_t i = 0; i < ffm_data.count; i++) {
        if (ffm_data.snapshots[i].dtc_code == code) {
            ff_snapshot_t *s = &ffm_data.snapshots[i];
            s->ftb = ftb;
            s->ff_rpm = rpm;
            s->ff_temp = temp;
            s->ff_speed = speed;
            s->ff_oil_pressure = oil_pressure;
            s->ff_fuel_level = fuel_level;
            s->ff_timestamp_cycles = ffm_now_sec();
            s->ff_throttle = throttle;
            s->ff_brake = brake;
            s->ff_batt_soc = batt_soc;
            s->ff_batt_voltage = batt_voltage;
            s->ff_batt_current = batt_current;
            s->ff_batt_temp = batt_temp;
            nvm_save_ffm(ffm_data.snapshots, ffm_data.count);
            return true;
        }
    }

    if (ffm_data.count >= FFM_MAX_SNAPSHOTS) return false;

    ff_snapshot_t *s = &ffm_data.snapshots[ffm_data.count];
    s->dtc_code = code;
    s->ftb = ftb;
    s->ff_rpm = rpm;
    s->ff_temp = temp;
    s->ff_speed = speed;
    s->ff_oil_pressure = oil_pressure;
    s->ff_fuel_level = fuel_level;
    s->ff_timestamp_cycles = ffm_now_sec();
    s->ff_throttle = throttle;
    s->ff_brake = brake;
    s->ff_batt_soc = batt_soc;
    s->ff_batt_voltage = batt_voltage;
    s->ff_batt_current = batt_current;
    s->ff_batt_temp = batt_temp;
    ffm_data.count++;

    nvm_save_ffm(ffm_data.snapshots, ffm_data.count);

    return true;
}

uint8_t ffm_get_all(ff_snapshot_t *dest, uint8_t max)
{
    if (!dest || max == 0) return 0;
    uint8_t copy = (ffm_data.count < max) ? ffm_data.count : max;
    memcpy(dest, ffm_data.snapshots, copy * sizeof(ff_snapshot_t));
    return copy;
}

bool ffm_remove_by_dtc(uint32_t code)
{
    for (uint8_t i = 0; i < ffm_data.count; i++) {
        if (ffm_data.snapshots[i].dtc_code == code) {
            uint8_t tail = ffm_data.count - i - 1;
            if (tail > 0)
                memmove(&ffm_data.snapshots[i], &ffm_data.snapshots[i + 1],
                        tail * sizeof(ff_snapshot_t));
            ffm_data.count--;
            nvm_save_ffm(ffm_data.snapshots, ffm_data.count);
            return true;
        }
    }
    return false;
}

void ffm_clear(void)
{
    memset(&ffm_data, 0, sizeof(ffm_data));
    nvm_save_ffm(ffm_data.snapshots, 0);
}
