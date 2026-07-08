#include <zephyr/ztest.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/gpio/gpio_emul.h>

#include "state_vector.h"
#include "engine_model.h"
#include "dem.h"
#include "nvm.h"

#define BTN_RPM_NODE  DT_ALIAS(sw0)
#define BTN_TEMP_NODE DT_ALIAS(sw1)

static const struct gpio_dt_spec btn_rpm  = GPIO_DT_SPEC_GET(BTN_RPM_NODE, gpios);
static const struct gpio_dt_spec btn_temp = GPIO_DT_SPEC_GET(BTN_TEMP_NODE, gpios);

/* ============================================================
 * SUITE : STATE_VECTOR (vehicle state only)
 * ============================================================ */
static void *state_setup(void)
{
    ecu_state_init();
    dem_init();
    return NULL;
}

ZTEST_SUITE(state_vector, NULL, state_setup, NULL, NULL, NULL);

ZTEST(state_vector, test_init_values)
{
    zassert_equal(ecu_state_get_rpm(), 0, "RPM should be 0 after init");
    zassert_equal(ecu_state_get_speed(), 0.0f, "Speed should be 0 after init");
    zassert_equal(ecu_state_get_temp(), 25.0f, "Temp should be ambient after init");
    zassert_equal(ecu_state_get_drive_mode(), DRIVE_MODE_CITY, "Drive mode should be CITY");
    zassert_equal(ecu_state_get_uds_session(), 0x01, "UDS session should be 0x01");
    zassert_false(ecu_state_get_security_status(), "Security should be locked");
}

ZTEST(state_vector, test_set_get_rpm)
{
    ecu_state_set_rpm(3000);
    zassert_equal(ecu_state_get_rpm(), 3000, "RPM set/get mismatch");
    ecu_state_set_rpm(0);
    zassert_equal(ecu_state_get_rpm(), 0, "RPM set/get mismatch after reset");
}

ZTEST(state_vector, test_set_get_temp)
{
    ecu_state_set_temp(90.0f);
    zassert_equal(ecu_state_get_temp(), 90.0f, "Temp set/get mismatch");
}

ZTEST(state_vector, test_set_get_speed)
{
    ecu_state_set_speed(50.0f);
    zassert_equal(ecu_state_get_speed(), 50.0f, "Speed set/get mismatch");
}

ZTEST(state_vector, test_drive_mode)
{
    ecu_state_set_drive_mode(DRIVE_MODE_SPORT);
    zassert_equal(ecu_state_get_drive_mode(), DRIVE_MODE_SPORT, "Drive mode should be SPORT");
    ecu_state_set_drive_mode(DRIVE_MODE_HIGHWAY);
    zassert_equal(ecu_state_get_drive_mode(), DRIVE_MODE_HIGHWAY, "Drive mode should be HIGHWAY");
    ecu_state_set_drive_mode(DRIVE_MODE_CITY);
    zassert_equal(ecu_state_get_drive_mode(), DRIVE_MODE_CITY, "Drive mode should be CITY");
}

ZTEST(state_vector, test_uds_session)
{
    ecu_state_set_uds_session(0x03);
    zassert_equal(ecu_state_get_uds_session(), 0x03, "UDS session should be 0x03");
}

ZTEST(state_vector, test_security_status)
{
    ecu_state_set_security_status(true);
    zassert_true(ecu_state_get_security_status(), "Security should be unlocked");
    ecu_state_set_security_status(false);
    zassert_false(ecu_state_get_security_status(), "Security should be locked");
}

/* ============================================================
 * SUITE : DEM (Diagnostic Event Manager)
 * ============================================================ */
static void *dem_setup(void)
{
    ecu_state_init();
    dem_init();
    return NULL;
}

static void dem_before(void *fixture)
{
    dem_clear_all();
}

ZTEST_SUITE(dem, NULL, dem_setup, dem_before, NULL, NULL);

ZTEST(dem, test_add_dtc)
{
    bool ret = dem_report_event(0x021900, 0x00, true);
    zassert_true(ret, "dem_report_event should succeed");

    dtc_entry_t dtcs[MAX_DTC_COUNT];
    uint8_t count = dem_get_all(dtcs, MAX_DTC_COUNT);
    zassert_equal(count, 1, "Should have 1 DTC");
    zassert_equal(dtcs[0].dtc_code, 0x021900, "DTC code mismatch");
    zassert_true(dtcs[0].status_byte & DTC_STATUS_TEST_FAILED, "Status should indicate test failed");
    zassert_equal(dtcs[0].ftb, 0x00, "FTB should be 0x00");
}

ZTEST(dem, test_add_dtc_ok)
{
    dem_report_event(0x021900, 0x00, false);
    dtc_entry_t dtcs[MAX_DTC_COUNT];
    uint8_t count = dem_get_all(dtcs, MAX_DTC_COUNT);
    zassert_equal(count, 1, "Should have 1 DTC even on OK");
    zassert_false(dtcs[0].status_byte & DTC_STATUS_TEST_FAILED, "Status should NOT indicate failed");
}

ZTEST(dem, test_clear_dtcs)
{
    dem_report_event(0x021900, 0x00, true);
    dem_clear_all();

    dtc_entry_t dtcs[MAX_DTC_COUNT];
    uint8_t count = dem_get_all(dtcs, MAX_DTC_COUNT);
    zassert_equal(count, 0, "Should have 0 DTC after clear");
}

ZTEST(dem, test_new_operation_cycle)
{
    dem_report_event(0x021900, 0x00, true);

    dem_start_new_cycle();

    dtc_entry_t dtcs[MAX_DTC_COUNT];
    uint8_t count = dem_get_all(dtcs, MAX_DTC_COUNT);
    zassert_equal(count, 1, "DTC should persist across cycles");
    zassert_true(dtcs[0].status_byte & DTC_STATUS_TEST_NOT_COMPLETED_THIS_OP_CYCLE,
                 "Bit 6 should be set for new cycle");
    zassert_false(dtcs[0].status_byte & DTC_STATUS_TEST_FAILED_THIS_OP_CYCLE,
                  "Bit 1 should be cleared for new cycle");
    zassert_false(dtcs[0].status_byte & DTC_STATUS_TEST_FAILED,
                  "Bit 0 should be cleared for new cycle");
}

ZTEST(dem, test_dtc_count_multiple)
{
    dem_report_event(0x021900, 0x00, true);
    dem_report_event(0x021700, 0x00, true);
    dem_report_event(0x010100, 0x00, true);
    dem_report_event(0x010200, 0x00, true);

    dtc_entry_t dtcs[MAX_DTC_COUNT];
    uint8_t count = dem_get_all(dtcs, MAX_DTC_COUNT);
    zassert_equal(count, 4, "Should have 4 DTCs, got %d", count);

    printk("[TEST] DTC total count = %d\n", count);
    for (uint8_t i = 0; i < count; i++) {
        printk("[TEST]   DTC[%d] = 0x%06lX | FTB=0x%02X | status=0x%02X | occ=%u\n",
               i, (unsigned long)dtcs[i].dtc_code,
               dtcs[i].ftb, dtcs[i].status_byte, dtcs[i].occurrence_counter);
    }
}

ZTEST(dem, test_dtc_count_duplicate)
{
    dem_report_event(0x021900, 0x00, true);
    dem_report_event(0x021900, 0x00, true);

    dtc_entry_t dtcs[MAX_DTC_COUNT];
    uint8_t count = dem_get_all(dtcs, MAX_DTC_COUNT);
    zassert_equal(count, 1, "Duplicate DTC should not increase count, got %d", count);
    zassert_equal(dtcs[0].counter, 2,
                  "Debounce counter should be 2 after 2 calls (need >= 5 for pending)");
}

ZTEST(dem, test_dtc_count_max)
{
    for (uint32_t code = 0x010001; code <= 0x010001 + MAX_DTC_COUNT; code++) {
        dem_report_event(code, 0x00, true);
    }

    dtc_entry_t dtcs[MAX_DTC_COUNT + 5];
    uint8_t count = dem_get_all(dtcs, sizeof(dtcs) / sizeof(dtcs[0]));
    zassert_equal(count, MAX_DTC_COUNT,
                  "Should be capped at MAX_DTC_COUNT=%d, got %d", MAX_DTC_COUNT, count);

    printk("[TEST] DTC table max capacity = %d/%d\n", count, MAX_DTC_COUNT);
}

ZTEST(dem, test_dtc_pending_state)
{
    for (int i = 0; i < 6; i++) {
        dem_report_event(0x021900, 0x00, true);
    }

    dtc_entry_t dtcs[MAX_DTC_COUNT];
    uint8_t count = dem_get_all(dtcs, MAX_DTC_COUNT);
    zassert_equal(count, 1, "Should have 1 DTC in table");

    zassert_equal(dtcs[0].dtc_code, 0x021900, "DTC code mismatch");
    zassert_true(dtcs[0].status_byte & DTC_STATUS_TEST_FAILED, "test_failed bit not set");
    zassert_true(dtcs[0].status_byte & DTC_STATUS_TEST_FAILED_SINCE_LAST_CLEAR,
                 "failed_since_last_clear bit not set");
    zassert_true(dtcs[0].status_byte & DTC_STATUS_PENDING_DTC,
                 "pending bit should be set (counter >= 5)");
    zassert_false(dtcs[0].status_byte & DTC_STATUS_CONFIRMED_DTC,
                  "confirmed should NOT be set yet (2-trip: needs 2nd cycle)");
    zassert_equal(dtcs[0].occurrence_counter, 0,
                  "occ counter should be 0 (only incremented on 2-trip confirmation)");
    zassert_equal(dtcs[0].pending_prev_cycle, 0,
                  "pending_prev_cycle should be 0 (no previous cycle)");

    printk("[TEST] Single-cycle pending state:\n");
    printk("[TEST]   code=0x%06lX status=0x%02X counter=%d occ=%u pprev=%u\n",
           (unsigned long)dtcs[0].dtc_code, dtcs[0].status_byte,
           dtcs[0].counter, dtcs[0].occurrence_counter, dtcs[0].pending_prev_cycle);
}

ZTEST(dem, test_dtc_two_trip_confirmation)
{
    for (int i = 0; i < 6; i++) {
        dem_report_event(0x021900, 0x00, true);
    }

    dtc_entry_t e_before;
    zassert_true(dem_find_entry(0x021900, &e_before), "DTC should exist");
    zassert_equal(e_before.pending_prev_cycle, 0,
                  "pending_prev_cycle should be 0 before cycle transition");

    dem_start_new_cycle();

    {
        dtc_entry_t e;
                zassert_true(dem_find_entry(0x021900, &e), "DTC should exist");
        zassert_equal(e.pending_prev_cycle, 1,
                      "pending_prev_cycle should be 1 after cycle transition");
        zassert_false(e.status_byte & DTC_STATUS_PENDING_DTC,
                      "PENDING should be cleared for new cycle");
        zassert_false(e.status_byte & DTC_STATUS_CONFIRMED_DTC,
                      "CONFIRMED should not be set yet (2-trip: needs fault in 2nd cycle)");
        zassert_equal(e.occurrence_counter, 0,
                      "occ counter should be 0 (not confirmed yet)");
    }

    for (int i = 0; i < 6; i++) {
        dem_report_event(0x021900, 0x00, true);
    }

    {
        dtc_entry_t e;
                zassert_true(dem_find_entry(0x021900, &e), "DTC should exist");
        zassert_true(e.status_byte & DTC_STATUS_CONFIRMED_DTC,
                     "CONFIRMED should be set after 2-trip confirmation");
        zassert_true(e.status_byte & DTC_STATUS_WARNING_INDICATOR_REQUESTED,
                     "WARNING_INDICATOR should be set with CONFIRMED");
        zassert_equal(e.occurrence_counter, 1,
                      "occ counter should be 1 after one confirmation event");
        zassert_equal(e.pending_prev_cycle, 0,
                      "pending_prev_cycle should be consumed after confirmation");
    }

    printk("[TEST] 2-trip confirmation OK\n");
}

ZTEST(dem, test_dtc_healing)
{
    for (int i = 0; i < 6; i++) {
        dem_report_event(0x021900, 0x00, true);
    }

    dem_start_new_cycle();

    for (int i = 0; i < 6; i++) {
        dem_report_event(0x021900, 0x00, true);
    }

    {
        dtc_entry_t e;
                zassert_true(dem_find_entry(0x021900, &e), "DTC should exist");
        zassert_true(e.status_byte & DTC_STATUS_CONFIRMED_DTC, "DTC should be confirmed");
    }

    for (int cycle = 0; cycle < DEM_AGING_THRESHOLD + 1; cycle++) {
        dem_start_new_cycle();
    }

    {
        dtc_entry_t e;
                zassert_true(dem_find_entry(0x021900, &e), "DTC should exist");
        zassert_false(e.status_byte & DTC_STATUS_CONFIRMED_DTC,
                      "DTC should auto-heal after %d clean cycles", DEM_AGING_THRESHOLD);
        zassert_false(e.status_byte & DTC_STATUS_WARNING_INDICATOR_REQUESTED,
                      "WARNING_INDICATOR should clear on healing");
    }

    printk("[TEST] DTC healing OK after %d clean cycles (1 cycle to clear pending + %d actual)\n",
           DEM_AGING_THRESHOLD + 1, DEM_AGING_THRESHOLD);
}

ZTEST(dem, test_dtc_flash_persistence)
{
    dem_clear_all();

    dem_report_event(0x021900, 0x00, true);
    dem_report_event(0x021700, 0x00, true);

    uint8_t count_before;
    {
        dtc_entry_t dtcs[MAX_DTC_COUNT];
        count_before = dem_get_all(dtcs, MAX_DTC_COUNT);
    }
    zassert_equal(count_before, 2, "Should have 2 DTCs before re-init");

    dem_init();
    dem_start_new_cycle();

    dtc_entry_t dtcs[MAX_DTC_COUNT];
    uint8_t count_after = dem_get_all(dtcs, MAX_DTC_COUNT);
    zassert_equal(count_after, 2,
                  "Should have 2 DTCs restored from flash after re-init, got %d", count_after);

    printk("[TEST] Flash restored %d DTCs after re-init:\n", count_after);
    for (uint8_t i = 0; i < count_after; i++) {
        printk("[TEST]   DTC[%d] = 0x%06lX | FTB=0x%02X | status=0x%02X | occ=%u | pprev=%u\n",
               i, (unsigned long)dtcs[i].dtc_code,
               dtcs[i].ftb, dtcs[i].status_byte, dtcs[i].occurrence_counter,
               dtcs[i].pending_prev_cycle);
    }

    bool found_rpm = false, found_temp = false;
    for (uint8_t i = 0; i < count_after; i++) {
        if (dtcs[i].dtc_code == 0x021900) found_rpm = true;
        if (dtcs[i].dtc_code == 0x021700) found_temp = true;
    }
    zassert_true(found_rpm, "DTC 0x021900 should persist in flash");
    zassert_true(found_temp, "DTC 0x021700 should persist in flash");
}

ZTEST(dem, test_freeze_frame_capture)
{
    dem_clear_all();

    ecu_state_set_rpm(4800);
    ecu_state_set_temp(95.0f);
    ecu_state_set_speed(180.0f);

    for (int i = 0; i < 6; i++) {
        dem_report_event(0x021900, 0x00, true);
    }
    dem_start_new_cycle();
    for (int i = 0; i < 6; i++) {
        dem_report_event(0x021900, 0x00, true);
    }

    ff_snapshot_t snaps[10];
    uint8_t snap_count = dem_get_freeze_frames(snaps, 10);
    zassert_equal(snap_count, 1, "Should have 1 freeze frame after confirmation");
    zassert_equal(snaps[0].dtc_code, 0x021900, "Freeze frame DTC code mismatch");
    zassert_equal(snaps[0].ff_rpm, 4800, "Freeze frame RPM mismatch");
    zassert_equal(snaps[0].ff_temp, 95.0f, "Freeze frame temp mismatch");
    zassert_equal(snaps[0].ff_speed, 180.0f, "Freeze frame speed mismatch");

    printk("[TEST] Freeze frame captured at RPM=%u Temp=%.1fC Speed=%.1fkm/h\n",
           snaps[0].ff_rpm, (double)snaps[0].ff_temp, (double)snaps[0].ff_speed);
}

/* ============================================================
 * SUITE : ENGINE_MODEL
 * ============================================================ */
static void *engine_setup(void)
{
    ecu_state_init();
    dem_init();
    engine_model_start_thread();
    engine_model_start();
    k_sleep(K_MSEC(500));
    return NULL;
}

static void engine_before(void *fixture)
{
    dem_clear_all();
    gpio_emul_input_set(btn_rpm.port, btn_rpm.pin, 0);
    gpio_emul_input_set(btn_temp.port, btn_temp.pin, 0);
    k_sleep(K_MSEC(200));
}

ZTEST_SUITE(engine_model, NULL, engine_setup, engine_before, NULL, NULL);

ZTEST(engine_model, test_start_stop)
{
    zassert_true(engine_model_is_running(), "Engine should be running after start");
    engine_model_stop();
    zassert_false(engine_model_is_running(), "Engine should not be running after stop");
    engine_model_start();
    zassert_true(engine_model_is_running(), "Engine should be running after restart");
}

ZTEST(engine_model, test_rpm_injection)
{
    gpio_emul_input_set(btn_rpm.port, btn_rpm.pin, 1);
    k_sleep(K_MSEC(500));

    uint16_t rpm = ecu_state_get_rpm();
    zassert_true(rpm >= 7000, "RPM should be >= 7000 with trouble active, got %d", rpm);
}

ZTEST(engine_model, test_rpm_injection_release)
{
    gpio_emul_input_set(btn_rpm.port, btn_rpm.pin, 1);
    k_sleep(K_MSEC(300));
    gpio_emul_input_set(btn_rpm.port, btn_rpm.pin, 0);
    k_sleep(K_MSEC(500));

    uint16_t rpm = ecu_state_get_rpm();
    zassert_true(rpm < 6500, "RPM should drop below threshold after release, got %d", rpm);
}

ZTEST(engine_model, test_temp_injection)
{
    float baseline = ecu_state_get_temp();
    gpio_emul_input_set(btn_temp.port, btn_temp.pin, 1);
    k_sleep(K_MSEC(1000));

    float temp = ecu_state_get_temp();
    zassert_true(temp > 140.0f,
                 "Temp should jump to ~150°C with trouble active: %.1f -> %.1f", baseline, temp);
}

ZTEST(engine_model, test_register_rpm_dtc)
{
    dem_clear_all();
    dem_report_event(0x021900, 0x00, true);

    dtc_entry_t dtcs[MAX_DTC_COUNT];
    uint8_t count = dem_get_all(dtcs, MAX_DTC_COUNT);
    zassert_true(count >= 1, "Should have at least 1 DTC");
    bool found = false;
    for (uint8_t i = 0; i < count; i++) {
        if (dtcs[i].dtc_code == 0x021900) {
            found = true;
            break;
        }
    }
    zassert_true(found, "DTC 0x021900 should be registered");
}

ZTEST(engine_model, test_register_temp_dtc)
{
    dem_clear_all();
    dem_report_event(0x021700, 0x00, true);

    dtc_entry_t dtcs[MAX_DTC_COUNT];
    uint8_t count = dem_get_all(dtcs, MAX_DTC_COUNT);
    bool found = false;
    for (uint8_t i = 0; i < count; i++) {
        if (dtcs[i].dtc_code == 0x021700) {
            found = true;
            break;
        }
    }
    zassert_true(found, "DTC 0x021700 should be registered");
}

ZTEST(engine_model, test_dual_injection)
{
    gpio_emul_input_set(btn_rpm.port, btn_rpm.pin, 1);
    gpio_emul_input_set(btn_temp.port, btn_temp.pin, 1);
    k_sleep(K_MSEC(500));

    uint16_t rpm = ecu_state_get_rpm();
    float temp = ecu_state_get_temp();
    zassert_true(rpm >= 7000, "RPM should be high with trouble active, got %d", rpm);
    zassert_true(temp > 140.0f, "Temp should jump to ~150°C with trouble active, got %.1f", temp);
}

/* ============================================================
 * SUITE : DEM_EXTENDED (edge cases for diagnostic manager)
 * ============================================================ */
static void *dem_ext_setup(void)
{
    ecu_state_init();
    dem_init();
    return NULL;
}

static void dem_ext_before(void *fixture)
{
    dem_clear_all();
}

ZTEST_SUITE(dem_extended, NULL, dem_ext_setup, dem_ext_before, NULL, NULL);

ZTEST(dem_extended, test_pending_bit_cleared_on_counter_zero)
{
    for (int i = 0; i < 6; i++)
        dem_report_event(0x021900, 0x00, true);

    dtc_entry_t e;
        zassert_true(dem_find_entry(0x021900, &e), "DTC should exist");
    zassert_true(e.status_byte & DTC_STATUS_PENDING_DTC,
                 "PENDING should be set after 6 failures (counter >= 5)");

    for (int i = 0; i < 7; i++)
        dem_report_event(0x021900, 0x00, false);

    zassert_true(dem_find_entry(0x021900, &e), "DTC should exist");
    zassert_false(e.status_byte & DTC_STATUS_PENDING_DTC,
                  "PENDING should be cleared when counter reaches 0");
    zassert_false(e.status_byte & DTC_STATUS_TEST_FAILED,
                  "TEST_FAILED should be cleared");
    zassert_equal(e.counter, 0, "Counter should be 0 after healing");
}

ZTEST(dem_extended, test_counter_saturates_at_max)
{
    for (int i = 0; i < 110; i++)
        dem_report_event(0x021900, 0x00, true);

    dtc_entry_t e;
        zassert_true(dem_find_entry(0x021900, &e), "DTC should exist");
    zassert_equal(e.counter, 100, "Counter should saturate at 100, got %u", e.counter);
}

ZTEST(dem_extended, test_pending_not_set_below_threshold)
{
    dem_report_event(0x021900, 0x00, true);

    dtc_entry_t e;
        zassert_true(dem_find_entry(0x021900, &e), "DTC should exist");
    zassert_true(e.status_byte & DTC_STATUS_TEST_FAILED,
                 "TEST_FAILED should be set with 1 report");
    zassert_false(e.status_byte & DTC_STATUS_PENDING_DTC,
                  "PENDING should NOT be set (counter=%u < 5)", e.counter);
    zassert_equal(e.counter, 1, "Counter should be 1 after 1 report");
}

ZTEST(dem_extended, test_status_byte_after_create_then_new_cycle)
{
    dem_report_event(0x021900, 0x00, true);

    dem_start_new_cycle();

    dtc_entry_t e;
        zassert_true(dem_find_entry(0x021900, &e), "DTC should exist");

    zassert_true(e.status_byte & DTC_STATUS_TEST_NOT_COMPLETED_THIS_OP_CYCLE,
                 "Bit 6 should be set for new cycle");
    zassert_false(e.status_byte & DTC_STATUS_TEST_FAILED,
                  "TEST_FAILED should be cleared for new cycle");
    zassert_false(e.status_byte & DTC_STATUS_TEST_FAILED_THIS_OP_CYCLE,
                  "TEST_FAILED_THIS_OP_CYCLE should be cleared for new cycle");
    zassert_false(e.status_byte & DTC_STATUS_PENDING_DTC,
                  "PENDING should be cleared for new cycle");
    zassert_equal(e.counter, 0, "Counter should be reset to 0 for new cycle");
}

ZTEST(dem_extended, test_aging_counter_increments_on_clean_cycles)
{
    for (int i = 0; i < 6; i++)
        dem_report_event(0x021900, 0x00, true);
    dem_start_new_cycle();
    for (int i = 0; i < 6; i++)
        dem_report_event(0x021900, 0x00, true);

    dtc_entry_t e;
        zassert_true(dem_find_entry(0x021900, &e), "DTC should exist");
    zassert_true(e.status_byte & DTC_STATUS_CONFIRMED_DTC,
                 "DTC should be confirmed after 2-trip");

    for (int i = 0; i < 7; i++)
        dem_report_event(0x021900, 0x00, false);

    zassert_true(dem_find_entry(0x021900, &e), "DTC should exist");
    zassert_false(e.status_byte & DTC_STATUS_PENDING_DTC,
                  "PENDING must be 0 before clean cycle for aging");

    zassert_equal(e.aging_counter, 0, "Aging should be 0 initially");

    dem_start_new_cycle();
    zassert_true(dem_find_entry(0x021900, &e), "DTC should exist");
    zassert_equal(e.aging_counter, 1,
                  "Aging should be 1 after 1 clean cycle, got %u", e.aging_counter);

    dem_start_new_cycle();
    zassert_true(dem_find_entry(0x021900, &e), "DTC should exist");
    zassert_equal(e.aging_counter, 2,
                  "Aging should be 2 after 2 clean cycles, got %u", e.aging_counter);
}

ZTEST(dem_extended, test_aging_counter_reset_on_fault_recurrence)
{
    for (int i = 0; i < 6; i++)
        dem_report_event(0x021900, 0x00, true);
    dem_start_new_cycle();
    for (int i = 0; i < 6; i++)
        dem_report_event(0x021900, 0x00, true);

    dtc_entry_t e;
        zassert_true(dem_find_entry(0x021900, &e), "DTC should exist");
    zassert_true(e.status_byte & DTC_STATUS_CONFIRMED_DTC,
                 "DTC should be confirmed");

    for (int i = 0; i < 7; i++)
        dem_report_event(0x021900, 0x00, false);

    dem_start_new_cycle();
    zassert_true(dem_find_entry(0x021900, &e), "DTC should exist");
    zassert_equal(e.aging_counter, 1, "Aging = 1 after first clean cycle");

    dem_start_new_cycle();
    zassert_true(dem_find_entry(0x021900, &e), "DTC should exist");
    zassert_equal(e.aging_counter, 2, "Aging = 2 after second clean cycle");

    for (int i = 0; i < 6; i++)
        dem_report_event(0x021900, 0x00, true);

    dem_start_new_cycle();
    zassert_true(dem_find_entry(0x021900, &e), "DTC should exist");
    zassert_equal(e.aging_counter, 0,
                  "Aging should reset to 0 when fault recurs in previous cycle, got %u",
                  e.aging_counter);
}

ZTEST(dem_extended, test_full_healing_lifecycle)
{
    for (int i = 0; i < 6; i++)
        dem_report_event(0x021900, 0x00, true);
    dem_start_new_cycle();
    for (int i = 0; i < 6; i++)
        dem_report_event(0x021900, 0x00, true);

    dtc_entry_t e;
        zassert_true(dem_find_entry(0x021900, &e), "DTC should exist");
    zassert_true(e.status_byte & DTC_STATUS_CONFIRMED_DTC,
                 "DTC should be confirmed");
    zassert_true(e.status_byte & DTC_STATUS_WARNING_INDICATOR_REQUESTED,
                 "WARNING should be set with CONFIRMED");

    for (int i = 0; i < 7; i++)
        dem_report_event(0x021900, 0x00, false);

    for (int i = 0; i < DEM_AGING_THRESHOLD; i++)
        dem_start_new_cycle();

    zassert_true(dem_find_entry(0x021900, &e), "DTC should exist");
    zassert_false(e.status_byte & DTC_STATUS_CONFIRMED_DTC,
                  "DTC should be healed after %d clean cycles", DEM_AGING_THRESHOLD);
    zassert_false(e.status_byte & DTC_STATUS_WARNING_INDICATOR_REQUESTED,
                  "WARNING should be cleared on healing");
    zassert_equal(e.aging_counter, 0, "Aging counter should reset after healing");
}

ZTEST(dem_extended, test_multiple_freeze_frames_same_dtc)
{
    for (int i = 0; i < 6; i++)
        dem_report_event(0x021900, 0x00, true);
    dem_start_new_cycle();  // cycle_count → 1

    ecu_state_set_rpm(4200);
    for (int i = 0; i < 6; i++)
        dem_report_event(0x021900, 0x00, true);

    {
        ff_snapshot_t snaps[10];
        uint8_t cnt = dem_get_freeze_frames(snaps, 10);
        zassert_equal(cnt, 1, "Should have 1 FF after first 2-trip, got %u", cnt);
        zassert_equal(snaps[0].ff_rpm, 4200,
                      "FF captures state at CONFIRMED moment, got %u",
                      snaps[0].ff_rpm);
    }

    for (int i = 0; i < 6; i++)
        dem_report_event(0x021900, 0x00, true);
    dem_start_new_cycle();  // cycle_count → 2

    ecu_state_set_rpm(1500);
    for (int i = 0; i < 6; i++)
        dem_report_event(0x021900, 0x00, true);

    {
        ff_snapshot_t snaps[10];
        uint8_t cnt = dem_get_freeze_frames(snaps, 10);
        zassert_equal(cnt, 2, "Should have 2 FFs after second 2-trip, got %u", cnt);
        zassert_equal(snaps[1].ff_rpm, 1500, "Second FF RPM should be 1500");
    }
}

ZTEST(dem_extended, test_freeze_frames_multiple_dtcs)
{
    ecu_state_set_rpm(4800);
    ecu_state_set_temp(95.0f);
    ecu_state_set_speed(180.0f);

    for (int i = 0; i < 6; i++)
        dem_report_event(0x021900, 0x00, true);
    dem_start_new_cycle();
    for (int i = 0; i < 6; i++)
        dem_report_event(0x021900, 0x00, true);

    dem_start_new_cycle();

    for (int i = 0; i < 6; i++)
        dem_report_event(0x021700, 0x00, true);
    dem_start_new_cycle();
    for (int i = 0; i < 6; i++)
        dem_report_event(0x021700, 0x00, true);

    ff_snapshot_t snaps[10];
    uint8_t cnt = dem_get_freeze_frames(snaps, 10);
    zassert_equal(cnt, 2, "Should have 2 FFs for 2 different DTCs, got %u", cnt);

    bool found_rpm = false, found_temp = false;
    for (uint8_t i = 0; i < cnt; i++) {
        if (snaps[i].dtc_code == 0x021900) found_rpm = true;
        if (snaps[i].dtc_code == 0x021700) found_temp = true;
    }
    zassert_true(found_rpm, "FF for DTC 0x021900 should exist");
    zassert_true(found_temp, "FF for DTC 0x021700 should exist");
}

ZTEST(dem_extended, test_occurrence_counter_multiple_confirmations)
{
    for (int i = 0; i < 6; i++)
        dem_report_event(0x021900, 0x00, true);
    dem_start_new_cycle();
    for (int i = 0; i < 6; i++)
        dem_report_event(0x021900, 0x00, true);

    dtc_entry_t e;
        zassert_true(dem_find_entry(0x021900, &e), "DTC should exist");
    zassert_equal(e.occurrence_counter, 1, "Occ=1 after first 2-trip");

    dem_start_new_cycle();
    for (int i = 0; i < 6; i++)
        dem_report_event(0x021900, 0x00, true);

    zassert_true(dem_find_entry(0x021900, &e), "DTC should exist");
    zassert_equal(e.occurrence_counter, 2, "Occ=2 after second 2-trip");

    dem_start_new_cycle();
    for (int i = 0; i < 6; i++)
        dem_report_event(0x021900, 0x00, true);

    zassert_true(dem_find_entry(0x021900, &e), "DTC should exist");
    zassert_equal(e.occurrence_counter, 3, "Occ=3 after third 2-trip");
}

ZTEST(dem_extended, test_test_failed_since_last_clear_persists)
{
    dem_report_event(0x021900, 0x00, true);

    dtc_entry_t e;
        zassert_true(dem_find_entry(0x021900, &e), "DTC should exist");
    zassert_true(e.status_byte & DTC_STATUS_TEST_FAILED_SINCE_LAST_CLEAR,
                 "Bit 5 (failed_since_clear) should be set");

    dem_start_new_cycle();

    zassert_true(dem_find_entry(0x021900, &e), "DTC should exist");
    zassert_true(e.status_byte & DTC_STATUS_TEST_FAILED_SINCE_LAST_CLEAR,
                 "Bit 5 should persist across cycles");
}

/* ============================================================
 * SUITE : SYSTEM (integration lifecycle tests)
 * ============================================================ */
static void *system_setup(void)
{
    ecu_state_init();
    dem_init();
    engine_model_start_thread();
    return NULL;
}

static void system_before(void *fixture)
{
    dem_clear_all();
    engine_model_stop();
    gpio_emul_input_set(btn_rpm.port, btn_rpm.pin, 0);
    gpio_emul_input_set(btn_temp.port, btn_temp.pin, 0);
    k_sleep(K_MSEC(200));
}

static void system_after(void *fixture)
{
    engine_model_stop();
}

ZTEST_SUITE(system, NULL, system_setup, system_before, system_after, NULL);

ZTEST(system, test_full_dtc_lifecycle_through_engine)
{
    engine_model_start();
    k_sleep(K_MSEC(500));

    gpio_emul_input_set(btn_temp.port, btn_temp.pin, 1);
    k_sleep(K_MSEC(1000));

    {
        dtc_entry_t dtcs[MAX_DTC_COUNT];
        uint8_t cnt = dem_get_all(dtcs, MAX_DTC_COUNT);
        zassert_true(cnt >= 1, "Should have at least 1 DTC (temp), got %u", cnt);

        bool found_temp = false;
        for (uint8_t i = 0; i < cnt; i++) {
            if (dtcs[i].dtc_code == 0x021700) {
                found_temp = true;
                zassert_true(dtcs[i].status_byte & DTC_STATUS_TEST_FAILED,
                             "Temp DTC should have TEST_FAILED");
                if (dtcs[i].status_byte & DTC_STATUS_PENDING_DTC) {
                    zassert_true(dtcs[i].counter >= DEM_DEBOUNCE_THRESHOLD,
                                 "PENDING set => counter >= %d, got %u",
                                 DEM_DEBOUNCE_THRESHOLD, dtcs[i].counter);
                }
                break;
            }
        }
        zassert_true(found_temp, "DTC 0x021700 should exist after temp fault injection");
    }

    gpio_emul_input_set(btn_temp.port, btn_temp.pin, 0);
    k_sleep(K_MSEC(300));
}

ZTEST(system, test_dem_persistence_across_engine_cycles)
{
    dem_report_event(0x021900, 0x11, true);

    engine_model_start();
    k_sleep(K_MSEC(300));

    {
        dtc_entry_t e;
                zassert_true(dem_find_entry(0x021900, &e), "DTC should exist");
        zassert_equal(e.ftb, 0x11, "FTB should be 0x11");
    }

    engine_model_stop();
    engine_model_start();
    k_sleep(K_MSEC(300));

    {
        dtc_entry_t e;
                zassert_true(dem_find_entry(0x021900, &e), "DTC should exist");
    }
}

ZTEST(system, test_dtc_created_on_first_failure)
{
    dem_report_event(0x021900, 0x00, true);

    dtc_entry_t dtcs[MAX_DTC_COUNT];
    uint8_t cnt = dem_get_all(dtcs, MAX_DTC_COUNT);
    zassert_equal(cnt, 1, "Should have 1 DTC after first failure");
    zassert_equal(dtcs[0].dtc_code, 0x021900, "DTC code should match");
}

ZTEST(system, test_ok_report_creates_dtc_entry)
{
    dem_report_event(0x021900, 0x00, false);

    dtc_entry_t dtcs[MAX_DTC_COUNT];
    uint8_t cnt = dem_get_all(dtcs, MAX_DTC_COUNT);
    zassert_equal(cnt, 1, "Should have 1 DTC even on OK report");
    zassert_false(dtcs[0].status_byte & DTC_STATUS_TEST_FAILED,
                  "Status should NOT indicate test failed");
}

ZTEST(system, test_multiple_dtcs_at_once)
{
    dem_report_event(0x021900, 0x00, true);
    dem_report_event(0x021700, 0x00, true);
    dem_report_event(0x010100, 0x11, true);

    dtc_entry_t dtcs[MAX_DTC_COUNT];
    uint8_t cnt = dem_get_all(dtcs, MAX_DTC_COUNT);
    zassert_equal(cnt, 3, "Should have exactly 3 DTCs, got %u", cnt);

    int codes[3] = {0};
    for (uint8_t i = 0; i < cnt; i++)
        codes[i] = dtcs[i].dtc_code;

    bool found[3] = {false, false, false};
    for (uint8_t i = 0; i < cnt; i++) {
        if (codes[i] == 0x021900) found[0] = true;
        if (codes[i] == 0x021700) found[1] = true;
        if (codes[i] == 0x010100) found[2] = true;
    }
    zassert_true(found[0] && found[1] && found[2],
                 "All 3 DTC codes should be present");
}

ZTEST(system, test_clear_all_removes_freeze_frames)
{
    ecu_state_set_rpm(4800);

    for (int i = 0; i < 6; i++)
        dem_report_event(0x021900, 0x00, true);
    dem_start_new_cycle();
    for (int i = 0; i < 6; i++)
        dem_report_event(0x021900, 0x00, true);

    ff_snapshot_t snaps[10];
    uint8_t cnt_before = dem_get_freeze_frames(snaps, 10);
    zassert_equal(cnt_before, 1, "Should have 1 FF before clear");

    dem_clear_all();

    uint8_t cnt_after = dem_get_freeze_frames(snaps, 10);
    zassert_equal(cnt_after, 0, "Should have 0 FF after clear");
}

ZTEST(system, test_aging_does_not_start_for_unconfirmed_dtc)
{
    dem_report_event(0x021900, 0x00, true);

    dem_start_new_cycle();

    dtc_entry_t e;
        zassert_true(dem_find_entry(0x021900, &e), "DTC should exist");
    zassert_false(e.status_byte & DTC_STATUS_CONFIRMED_DTC,
                  "DTC should NOT be confirmed (no 2-trip)");
    zassert_equal(e.aging_counter, 0,
                  "Aging should stay 0 for unconfirmed DTC");
}
