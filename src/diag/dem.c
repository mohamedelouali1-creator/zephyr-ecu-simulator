#include "dem.h"
#include "nvm.h"
#include "ffm.h"
#include "state_vector.h"
#include "../led/led_rgb.h"
#include <zephyr/sys/printk.h>
#include <string.h>

/* Lire l'état ECU depuis Zbus pour les freeze frames */
static ecu_state_zbus_t dem_read_ecu_state(void)
{
    ecu_state_zbus_t state;
    zbus_chan_read(&ecu_state_chan, &state, K_NO_WAIT);
    return state;
}

static struct {
    dtc_entry_t table[MAX_DTC_COUNT];
    uint8_t     count;
} dem_data;

static K_MUTEX_DEFINE(dem_mutex);

static dtc_entry_t *find_entry(uint32_t code)
{
    for (uint8_t i = 0; i < dem_data.count; i++) {
        if (dem_data.table[i].dtc_code == code) {
            return &dem_data.table[i];
        }
    }
    return NULL;
}

static dtc_entry_t *create_entry(uint32_t code, uint8_t ftb)
{
    if (dem_data.count >= MAX_DTC_COUNT) return NULL;

    dtc_entry_t *e = &dem_data.table[dem_data.count];
    memset(e, 0, sizeof(dtc_entry_t));
    e->dtc_code = code;
    e->ftb = ftb;
    e->status_byte = DTC_STATUS_TEST_NOT_COMPLETED_SINCE_LAST_CLEAR |
                     DTC_STATUS_TEST_NOT_COMPLETED_THIS_OP_CYCLE;
    dem_data.count++;

    printk("[DEM] Created DTC 0x%06X FTB=0x%02X (entry #%u)\n", code, ftb, dem_data.count - 1);
    nvm_save_table(dem_data.table, dem_data.count);
    return e;
}

void dem_init(void)
{
    nvm_init();

    memset(&dem_data, 0, sizeof(dem_data));

    uint8_t loaded = nvm_load_table(dem_data.table, MAX_DTC_COUNT);
    if (loaded > 0) {
        dem_data.count = loaded;
        printk("[DEM] Restored %u DTC(s) from NVS\n", loaded);
    } else {
        printk("[DEM] No DTCs in NVS, starting fresh\n");
    }

    ffm_init();
}

void dem_start_new_cycle(void)
{
    k_mutex_lock(&dem_mutex, K_FOREVER);

    for (uint8_t i = 0; i < dem_data.count; i++) {
        dtc_entry_t *e = &dem_data.table[i];

        uint8_t old_status = e->status_byte;
        bool had_failure_last_cycle = (old_status & DTC_STATUS_TEST_FAILED_THIS_OP_CYCLE) != 0;
        bool was_pending = (old_status & DTC_STATUS_PENDING_DTC) != 0;

        printk("[DEM] NEW_CYCLE DTC 0x%06X old=0x%02X "
               "failed_last=%u was_pending=%u\n",
               e->dtc_code, old_status, had_failure_last_cycle, was_pending);

        if (had_failure_last_cycle) {
            /* Cycle précédent avec défaillance : le PENDING reste posé et on
             * prépare la confirmation 2-trip pour le cycle suivant. */
            e->pending_prev_cycle = 1;
            e->aging_counter = 0;
        } else {
            /* Cycle propre : le PENDING (s'il était latched) se réinitialise,
             * et un DTC confirmé commence à vieillir. */
            e->pending_prev_cycle = 0;

            if (e->status_byte & DTC_STATUS_CONFIRMED_DTC) {
                e->aging_counter++;
                printk("[DEM] DTC 0x%06X aging_counter=%u/%u\n",
                       e->dtc_code, e->aging_counter, DEM_AGING_THRESHOLD);
                if (e->aging_counter >= DEM_AGING_THRESHOLD) {
                    e->status_byte &= ~(DTC_STATUS_CONFIRMED_DTC |
                                        DTC_STATUS_WARNING_INDICATOR_REQUESTED);
                    e->aging_counter = 0;
                    printk("[DEM] DTC 0x%06X healed after %u clean cycles\n",
                           e->dtc_code, DEM_AGING_THRESHOLD);
                }
            }
        }

        e->status_byte &= ~(DTC_STATUS_TEST_FAILED |
                            DTC_STATUS_TEST_FAILED_THIS_OP_CYCLE |
                            DTC_STATUS_PENDING_DTC |
                            DTC_STATUS_TEST_NOT_COMPLETED_THIS_OP_CYCLE);
        e->status_byte |= DTC_STATUS_TEST_NOT_COMPLETED_THIS_OP_CYCLE;

        if (had_failure_last_cycle)
            e->status_byte |= DTC_STATUS_PENDING_DTC;

    }

    ffm_increment_cycle();

    k_mutex_unlock(&dem_mutex);

    nvm_save_table(dem_data.table, dem_data.count);

    printk("[DEM] New operation cycle started\n");
}

bool dem_report_event(uint32_t code, uint8_t ftb, bool test_failed)
{
    k_mutex_lock(&dem_mutex, K_FOREVER);

    dtc_entry_t *entry = find_entry(code);
    if (!entry) {
        if (!test_failed) {
            k_mutex_unlock(&dem_mutex);
            return true;
        }
        entry = create_entry(code, ftb);
        if (!entry) {
            printk("[DEM] Cannot create DTC 0x%06X: table full (%u/%u)\n",
                   code, dem_data.count, MAX_DTC_COUNT);
            k_mutex_unlock(&dem_mutex);
            return false;
        }
    }

    uint8_t old_status = entry->status_byte;

    entry->status_byte &= ~(DTC_STATUS_TEST_NOT_COMPLETED_SINCE_LAST_CLEAR |
                            DTC_STATUS_TEST_NOT_COMPLETED_THIS_OP_CYCLE);

    if (test_failed) {
        /* Défaillance : PENDING posé immédiatement (pas de debounce). */
        entry->status_byte |= DTC_STATUS_TEST_FAILED;
        entry->status_byte |= DTC_STATUS_TEST_FAILED_THIS_OP_CYCLE;
        entry->status_byte |= DTC_STATUS_TEST_FAILED_SINCE_LAST_CLEAR;
        entry->status_byte |= DTC_STATUS_PENDING_DTC;

        if (!(old_status & DTC_STATUS_PENDING_DTC)) {
            printk("[DEM] DTC 0x%06X PENDING (first failure)\n", code);
        }

        /* 2-trip : défaillance présente sur deux cycles consécutifs -> CONFIRMED */
        if (entry->pending_prev_cycle) {
            entry->status_byte |= DTC_STATUS_CONFIRMED_DTC;
            entry->status_byte |= DTC_STATUS_WARNING_INDICATOR_REQUESTED;
            entry->occurrence_counter++;

            printk("[DEM] DTC 0x%06X CONFIRMED (2-trip), occurrence #%u\n",
                   code, entry->occurrence_counter);

            ecu_state_zbus_t zbus = dem_read_ecu_state();
            ffm_capture(code, ftb,
                        zbus.engine_rpm,
                        zbus.coolant_temp,
                        zbus.vehicle_speed,
                        zbus.oil_pressure,
                        zbus.fuel_level,
                        zbus.throttle_pedal,
                        zbus.brake_pedal,
                        zbus.battery_soc,
                        zbus.battery_voltage,
                        zbus.battery_current,
                        zbus.battery_temp);

            entry->pending_prev_cycle = 0;
        }
    } else {
        /* Test réussi : PENDING reste posé (verrouillé). Il ne se réinitialise
         * qu'à la frontière d'un cycle entièrement propre. */
        if (entry->status_byte & DTC_STATUS_TEST_FAILED) {
            printk("[DEM] DTC 0x%06X test PASSED (fault cleared, PENDING latched)\n", code);
        }
        entry->status_byte &= ~DTC_STATUS_TEST_FAILED;
    }

    if (entry->status_byte != old_status)
        nvm_save_table(dem_data.table, dem_data.count);

    k_mutex_unlock(&dem_mutex);

    return true;
}

void dem_clear_all(void)
{
    k_mutex_lock(&dem_mutex, K_FOREVER);
    dem_data.count = 0;
    memset(dem_data.table, 0, sizeof(dem_data.table));
    k_mutex_unlock(&dem_mutex);

    nvm_erase_all();
    ffm_clear();

    led_rgb_signal_clear_dtc();

    printk("[DEM] All DTCs cleared (ClearDiagnosticInformation)\n");
}

uint8_t dem_get_all(dtc_entry_t *dest, uint8_t max)
{
    if (!dest || max == 0) return 0;

    k_mutex_lock(&dem_mutex, K_FOREVER);
    uint8_t copy = (dem_data.count < max) ? dem_data.count : max;
    memcpy(dest, dem_data.table, copy * sizeof(dtc_entry_t));
    k_mutex_unlock(&dem_mutex);

    return copy;
}

bool dem_find_entry(uint32_t code, dtc_entry_t *out)
{
    if (!out) return false;

    k_mutex_lock(&dem_mutex, K_FOREVER);
    dtc_entry_t *e = find_entry(code);
    if (e) {
        memcpy(out, e, sizeof(dtc_entry_t));
    }
    k_mutex_unlock(&dem_mutex);

    return e != NULL;
}

uint8_t dem_get_freeze_frames(ff_snapshot_t *dest, uint8_t max)
{
    return ffm_get_all(dest, max);
}

bool dem_remove_entry(uint32_t code)
{
    k_mutex_lock(&dem_mutex, K_FOREVER);

    for (uint8_t i = 0; i < dem_data.count; i++) {
        if (dem_data.table[i].dtc_code == code) {
            uint8_t tail = dem_data.count - i - 1;
            if (tail > 0)
                memmove(&dem_data.table[i], &dem_data.table[i + 1],
                        tail * sizeof(dtc_entry_t));
            dem_data.count--;
            k_mutex_unlock(&dem_mutex);

            nvm_save_table(dem_data.table, dem_data.count);
            ffm_remove_by_dtc(code);
            printk("[DEM] Removed DTC 0x%06X\n", code);
            return true;
        }
    }

    k_mutex_unlock(&dem_mutex);
    return false;
}

bool dem_set_status(uint32_t code, uint8_t status)
{
    k_mutex_lock(&dem_mutex, K_FOREVER);

    dtc_entry_t *e = find_entry(code);
    if (!e) {
        k_mutex_unlock(&dem_mutex);
        return false;
    }

    e->status_byte = status;
    k_mutex_unlock(&dem_mutex);

    nvm_save_table(dem_data.table, dem_data.count);
    printk("[DEM] Set DTC 0x%06X status to 0x%02X\n", code, status);
    return true;
}

void dem_clear_freeze_frames(void)
{
    ffm_clear();
}
