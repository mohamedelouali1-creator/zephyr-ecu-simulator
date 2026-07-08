#include <zephyr/ztest.h>
#include <string.h>
#include "uds_core.h"
#include "dem.h"
#include "state_vector.h"

static uint8_t  rsp_buf[512];
static uint16_t rsp_len;

static void send_request(const uint8_t *req_data, uint16_t req_len)
{
    uds_message_t req = { .data = (uint8_t *)req_data, .len = req_len };
    uds_message_t rsp = { .data = NULL, .len = 0 };
    zassert_true(uds_process_request(&req, &rsp));
    zassert_not_null(rsp.data);
    rsp_len = rsp.len < sizeof(rsp_buf) ? rsp.len : sizeof(rsp_buf);
    memcpy(rsp_buf, rsp.data, rsp_len);
}

static void assert_neg(uint8_t expected_sid, uint8_t expected_nrc)
{
    zassert_equal(rsp_buf[0], 0x7F, "Not a negative response");
    zassert_equal(rsp_buf[1], expected_sid, "NRC SID mismatch");
    zassert_equal(rsp_buf[2], expected_nrc, "NRC code mismatch (got 0x%02X)", rsp_buf[2]);
}

static uint32_t rsp_u24(uint8_t off)
{
    return ((uint32_t)rsp_buf[off] << 16) |
           ((uint32_t)rsp_buf[off + 1] << 8) |
           rsp_buf[off + 2];
}

static void create_freeze_frame_for(uint32_t dtc_code, uint16_t rpm,
                                    float temp, float speed)
{
    ecu_state_set_rpm(rpm);
    ecu_state_set_temp(temp);
    ecu_state_set_speed(speed);
    for (int i = 0; i < 6; i++)
        dem_report_event(dtc_code, 0x00, true);
    dem_start_new_cycle();
    for (int i = 0; i < 6; i++)
        dem_report_event(dtc_code, 0x00, true);
}

/* =================================================================
 * SETUP – reset EVERYTHING before each test
 * ================================================================ */
static void *uds_setup(void)
{
    ecu_state_init();
    dem_init();
    return NULL;
}

static void uds_before(void *fixture)
{
    dem_clear_all();
    ecu_state_set_uds_session(UDS_SESSION_DEFAULT);
    ecu_state_set_security_status(false);
}

ZTEST_SUITE(uds_core, NULL, uds_setup, uds_before, NULL, NULL);

/* =================================================================
 * 0x10 – DiagnosticSessionControl
 * ================================================================ */
ZTEST(uds_core, test_10_switch_to_default)
{
    ecu_state_set_uds_session(UDS_SESSION_EXTENDED);
    uint8_t req[] = { 0x10, 0x01 };
    send_request(req, sizeof(req));
    zassert_equal(rsp_buf[0], 0x50);
    zassert_equal(ecu_state_get_uds_session(), UDS_SESSION_DEFAULT);
}

ZTEST(uds_core, test_10_switch_to_extended)
{
    uint8_t req[] = { 0x10, 0x03 };
    send_request(req, sizeof(req));
    zassert_equal(rsp_buf[0], 0x50);
    zassert_equal(ecu_state_get_uds_session(), UDS_SESSION_EXTENDED);
}

ZTEST(uds_core, test_10_switch_to_programming)
{
    uint8_t req[] = { 0x10, 0x02 };
    send_request(req, sizeof(req));
    zassert_equal(rsp_buf[0], 0x50);
    zassert_equal(ecu_state_get_uds_session(), UDS_SESSION_PROGRAMMING);
}

ZTEST(uds_core, test_10_invalid_subfunction)
{
    uint8_t req[] = { 0x10, 0xFF };
    send_request(req, sizeof(req));
    assert_neg(0x10, UDS_NRC_SFNS);
}

ZTEST(uds_core, test_10_security_reset_on_session_change)
{
    ecu_state_set_uds_session(UDS_SESSION_EXTENDED);
    ecu_state_set_security_status(true);
    uint8_t req[] = { 0x10, 0x01 };
    send_request(req, sizeof(req));
    zassert_equal(ecu_state_get_uds_session(), UDS_SESSION_DEFAULT);
    zassert_false(ecu_state_get_security_status(), "Security must reset on session change");
}

ZTEST(uds_core, test_10_security_reset_on_extended)
{
    ecu_state_set_security_status(true);
    uint8_t req[] = { 0x10, 0x03 };
    send_request(req, sizeof(req));
    zassert_equal(ecu_state_get_uds_session(), UDS_SESSION_EXTENDED);
    zassert_false(ecu_state_get_security_status(), "Security must reset entering Extended");
}

/* =================================================================
 * 0x11 – ECUReset (only negative tests — sys_reboot kills the process)
 * ================================================================ */
ZTEST(uds_core, test_11_denied_in_default)
{
    uint8_t req[] = { 0x11, 0x01 };
    send_request(req, sizeof(req));
    assert_neg(0x11, UDS_NRC_SNS);
}

ZTEST(uds_core, test_11_security_denied_in_extended)
{
    uint8_t req[] = { 0x10, 0x03 };
    send_request(req, sizeof(req));
    uint8_t req2[] = { 0x11, 0x01 };
    send_request(req2, sizeof(req2));
    assert_neg(0x11, UDS_NRC_SAD);
}

ZTEST(uds_core, test_11_invalid_subfunction)
{
    uint8_t req[] = { 0x10, 0x03 };
    send_request(req, sizeof(req));
    ecu_state_set_security_status(true);
    uint8_t req2[] = { 0x11, 0xFF };
    send_request(req2, sizeof(req2));
    assert_neg(0x11, UDS_NRC_SFNS);
}

/* =================================================================
 * 0x14 – ClearDiagnosticInformation
 * ================================================================ */
ZTEST(uds_core, test_14_clear_all)
{
    uint8_t req[] = { 0x10, 0x03 };
    send_request(req, sizeof(req));
    ecu_state_set_security_status(true);

    dem_report_event(0x021900, 0x00, true);
    dem_report_event(0x021700, 0x00, true);
    zassert_equal(dem_get_all(NULL, 0), 0);
    uint8_t cnt;
    {
        dtc_entry_t dtcs[10];
        cnt = dem_get_all(dtcs, 10);
    }
    zassert_equal(cnt, 2);

    uint8_t req2[] = { 0x14, 0xFF, 0xFF, 0xFF };
    send_request(req2, sizeof(req2));
    zassert_equal(rsp_buf[0], 0x54);
    zassert_equal(rsp_buf[1], 0xFF);
    zassert_equal(rsp_buf[2], 0xFF);
    zassert_equal(rsp_buf[3], 0xFF);

    {
        dtc_entry_t dtcs[10];
        cnt = dem_get_all(dtcs, 10);
    }
    zassert_equal(cnt, 0);
}

ZTEST(uds_core, test_14_non_ff_group)
{
    uint8_t req[] = { 0x10, 0x03 };
    send_request(req, sizeof(req));
    ecu_state_set_security_status(true);

    uint8_t req2[] = { 0x14, 0x00, 0x00, 0x01 };
    send_request(req2, sizeof(req2));
    assert_neg(0x14, UDS_NRC_ROOR);
}

ZTEST(uds_core, test_14_too_short)
{
    uint8_t req[] = { 0x10, 0x03 };
    send_request(req, sizeof(req));
    ecu_state_set_security_status(true);

    uint8_t req2[] = { 0x14, 0xFF };
    send_request(req2, sizeof(req2));
    assert_neg(0x14, UDS_NRC_IMLOIF);
}

ZTEST(uds_core, test_14_denied_in_default)
{
    uint8_t req[] = { 0x14, 0xFF, 0xFF, 0xFF };
    send_request(req, sizeof(req));
    assert_neg(0x14, UDS_NRC_SNS);
}

ZTEST(uds_core, test_14_security_denied)
{
    uint8_t req[] = { 0x10, 0x03 };
    send_request(req, sizeof(req));
    uint8_t req2[] = { 0x14, 0xFF, 0xFF, 0xFF };
    send_request(req2, sizeof(req2));
    assert_neg(0x14, UDS_NRC_SAD);
}

/* =================================================================
 * 0x19 – ReadDTCInformation
 * ================================================================ */
static uint32_t rsp_u32(uint8_t off)
{
    return ((uint32_t)rsp_buf[off] << 24) |
           ((uint32_t)rsp_buf[off + 1] << 16) |
           ((uint32_t)rsp_buf[off + 2] << 8) |
           rsp_buf[off + 3];
}

ZTEST(uds_core, test_19_01_count_by_mask)
{
    dem_report_event(0x021900, 0x00, true);
    for (int i = 0; i < 6; i++)
        dem_report_event(0x010100, 0x11, true);
    dem_start_new_cycle();
    for (int i = 0; i < 6; i++)
        dem_report_event(0x010100, 0x11, true);

    uint8_t req_con[] = { 0x19, 0x01, DTC_STATUS_CONFIRMED_DTC };
    send_request(req_con, sizeof(req_con));
    zassert_equal(rsp_buf[0], 0x59);
    zassert_equal(rsp_buf[1], 0x01);
    zassert_equal(rsp_buf[2], DTC_STATUS_CONFIRMED_DTC);
    zassert_equal(rsp_u32(3), 1);

    uint8_t req_any[] = { 0x19, 0x01, 0xFF };
    send_request(req_any, sizeof(req_any));
    zassert_equal(rsp_u32(3), 2);
}

ZTEST(uds_core, test_19_01_no_match)
{
    uint8_t req[] = { 0x19, 0x01, DTC_STATUS_CONFIRMED_DTC };
    send_request(req, sizeof(req));
    zassert_equal(rsp_buf[0], 0x59);
    zassert_equal(rsp_u32(3), 0);
}

ZTEST(uds_core, test_19_02_list_by_mask)
{
    dem_report_event(0x021900, 0x00, true);
    dem_report_event(0x021700, 0x00, true);

    uint8_t req[] = { 0x19, 0x02, DTC_STATUS_TEST_FAILED };
    send_request(req, sizeof(req));
    zassert_equal(rsp_buf[0], 0x59);
    zassert_equal(rsp_buf[1], 0x01);
    zassert_equal(rsp_buf[2], DTC_STATUS_TEST_FAILED);
    uint8_t cnt = rsp_buf[3];
    zassert_equal(cnt, 2);

    bool found_a = false, found_b = false;
    for (uint32_t i = 0; i < cnt; i++) {
        uint8_t *p = rsp_buf + 4 + i * 4;
        uint32_t code = ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
        if (code == 0x021900) found_a = true;
        if (code == 0x021700) found_b = true;
    }
    zassert_true(found_a);
    zassert_true(found_b);
}

ZTEST(uds_core, test_19_02_empty_mask)
{
    uint8_t req[] = { 0x19, 0x02, 0x00 };
    send_request(req, sizeof(req));
    zassert_equal(rsp_buf[0], 0x59);
    zassert_equal(rsp_buf[3], 0);
}

ZTEST(uds_core, test_19_04_snapshot_by_dtc)
{
    create_freeze_frame_for(0x021900, 4800, 95.0f, 180.0f);

    uint8_t req[] = { 0x19, 0x04, 0x02, 0x19, 0x00, 0x01 };
    send_request(req, sizeof(req));
    zassert_equal(rsp_buf[0], 0x59);
    zassert_equal(rsp_buf[1], 0x02);
    zassert_equal(rsp_buf[2], 0x19);
    zassert_equal(rsp_buf[3], 0x00);
    zassert_equal(rsp_buf[4], 0x01);
    zassert_true(rsp_buf[5] & DTC_STATUS_CONFIRMED_DTC);

    uint16_t got_rpm = ((uint16_t)rsp_buf[6] << 8) | rsp_buf[7];
    int16_t  got_temp_raw = (int16_t)((rsp_buf[8] << 8) | rsp_buf[9]);
    uint16_t got_speed_raw = ((uint16_t)rsp_buf[10] << 8) | rsp_buf[11];

    zassert_equal(got_rpm, 4800);
    zassert_within(got_temp_raw / 10.0f, 95.0f, 0.1f);
    zassert_within(got_speed_raw / 10.0f, 180.0f, 0.1f);
}

ZTEST(uds_core, test_19_04_nonexistent_dtc)
{
    uint8_t req[] = { 0x19, 0x04, 0xFF, 0xFF, 0xFF, 0x01 };
    send_request(req, sizeof(req));
    assert_neg(0x19, UDS_NRC_CNC);
}

ZTEST(uds_core, test_19_04_invalid_record_number)
{
    create_freeze_frame_for(0x021900, 3000, 90.0f, 100.0f);
    uint8_t req[] = { 0x19, 0x04, 0x02, 0x19, 0x00, 0x02 };
    send_request(req, sizeof(req));
    assert_neg(0x19, UDS_NRC_ROOR);
}

ZTEST(uds_core, test_19_04_too_short)
{
    uint8_t req[] = { 0x19, 0x04, 0x01 };
    send_request(req, sizeof(req));
    assert_neg(0x19, UDS_NRC_IMLOIF);
}

ZTEST(uds_core, test_19_01_too_short)
{
    uint8_t req[] = { 0x19, 0x01 };
    send_request(req, sizeof(req));
    assert_neg(0x19, UDS_NRC_IMLOIF);
}

ZTEST(uds_core, test_19_multiple_freeze_frames)
{
    create_freeze_frame_for(0x021900, 4800, 95.0f, 180.0f);
    dem_start_new_cycle();
    create_freeze_frame_for(0x021700, 1500, 130.0f, 60.0f);

    uint8_t req1[] = { 0x19, 0x04, 0x02, 0x19, 0x00, 0x01 };
    send_request(req1, sizeof(req1));
    zassert_equal(rsp_buf[0], 0x59);
    zassert_equal(((uint16_t)rsp_buf[6] << 8) | rsp_buf[7], 4800);

    uint8_t req2[] = { 0x19, 0x04, 0x02, 0x17, 0x00, 0x01 };
    send_request(req2, sizeof(req2));
    zassert_equal(rsp_buf[0], 0x59);
    zassert_equal(((uint16_t)rsp_buf[6] << 8) | rsp_buf[7], 1500);
}

ZTEST(uds_core, test_19_denied_in_programming)
{
    uint8_t req[] = { 0x10, 0x02 };
    send_request(req, sizeof(req));
    uint8_t req2[] = { 0x19, 0x01, 0xFF };
    send_request(req2, sizeof(req2));
    assert_neg(0x19, UDS_NRC_SNS);
}

ZTEST(uds_core, test_19_invalid_subfunction)
{
    uint8_t req[] = { 0x19, 0xFF, 0x00 };
    send_request(req, sizeof(req));
    assert_neg(0x19, UDS_NRC_SFNS);
}

/* =================================================================
 * 0x22 – ReadDataByIdentifier
 * ================================================================ */
ZTEST(uds_core, test_22_read_rpm)
{
    ecu_state_set_rpm(4200);
    uint8_t req[] = { 0x22, 0x20, 0x01 };
    send_request(req, sizeof(req));
    zassert_equal(rsp_buf[0], 0x62);
    zassert_equal(rsp_buf[1], 0x20);
    zassert_equal(rsp_buf[2], 0x01);
    zassert_equal(((uint16_t)rsp_buf[3] << 8) | rsp_buf[4], 4200);
}

static float be32_bytes_to_float(uint8_t b0, uint8_t b1, uint8_t b2, uint8_t b3)
{
    uint32_t be = ((uint32_t)b0 << 24) | ((uint32_t)b1 << 16) | ((uint32_t)b2 << 8) | b3;
    uint32_t le = ((be >> 24) & 0xFF) | ((be >> 8) & 0xFF00) |
                  ((be << 8) & 0xFF0000) | ((be << 24) & 0xFF000000);
    float f;
    memcpy(&f, &le, sizeof(f));
    return f;
}

ZTEST(uds_core, test_22_read_temp)
{
    ecu_state_set_temp(88.5f);
    uint8_t req[] = { 0x22, 0x20, 0x02 };
    send_request(req, sizeof(req));
    zassert_equal(rsp_buf[0], 0x62);
    float temp = be32_bytes_to_float(rsp_buf[3], rsp_buf[4], rsp_buf[5], rsp_buf[6]);
    zassert_within(temp, 88.5f, 0.01f);
}

ZTEST(uds_core, test_22_read_speed)
{
    ecu_state_set_speed(120.0f);
    uint8_t req[] = { 0x22, 0x20, 0x03 };
    send_request(req, sizeof(req));
    zassert_equal(rsp_buf[0], 0x62);
    float speed = be32_bytes_to_float(rsp_buf[3], rsp_buf[4], rsp_buf[5], rsp_buf[6]);
    zassert_within(speed, 120.0f, 0.01f);
}

ZTEST(uds_core, test_22_invalid_did)
{
    uint8_t req[] = { 0x22, 0xFF, 0xFF };
    send_request(req, sizeof(req));
    assert_neg(0x22, UDS_NRC_ROOR);
}

ZTEST(uds_core, test_22_too_short)
{
    uint8_t req[] = { 0x22, 0x20 };
    send_request(req, sizeof(req));
    assert_neg(0x22, UDS_NRC_IMLOIF);
}

ZTEST(uds_core, test_22_denied_in_programming)
{
    uint8_t req[] = { 0x10, 0x02 };
    send_request(req, sizeof(req));
    uint8_t req2[] = { 0x22, 0x20, 0x01 };
    send_request(req2, sizeof(req2));
    assert_neg(0x22, UDS_NRC_SNS);
}

/* =================================================================
 * 0x27 – SecurityAccess
 * ================================================================ */
ZTEST(uds_core, test_27_seed_key_cycle)
{
    uint8_t req[] = { 0x10, 0x03 };
    send_request(req, sizeof(req));

    uint8_t req_seed[] = { 0x27, 0x01 };
    send_request(req_seed, sizeof(req_seed));
    zassert_equal(rsp_buf[0], 0x67);
    zassert_equal(rsp_buf[1], 0x01);
    zassert_equal(rsp_len, 6, "Seed response should be 6 bytes (SID+sub+4 seed)");

    uint32_t seed = ((uint32_t)rsp_buf[2] << 24) |
                    ((uint32_t)rsp_buf[3] << 16) |
                    ((uint32_t)rsp_buf[4] << 8)  |
                    rsp_buf[5];
    zassert_true((seed & 0x80000000) != 0, "Seed MSB should be 1");

    zassert_false(ecu_state_get_security_status(), "Still locked after seed");

    uint32_t key = ~seed;
    uint8_t req_key[] = {
        0x27, 0x02,
        (uint8_t)(key >> 24), (uint8_t)(key >> 16),
        (uint8_t)(key >> 8),  (uint8_t)(key)
    };
    send_request(req_key, sizeof(req_key));
    zassert_equal(rsp_buf[0], 0x67);
    zassert_equal(rsp_buf[1], 0x02);
    zassert_true(ecu_state_get_security_status(), "Should be unlocked after valid key");
}

ZTEST(uds_core, test_27_invalid_key)
{
    uint8_t req[] = { 0x10, 0x03 };
    send_request(req, sizeof(req));

    uint8_t req_seed[] = { 0x27, 0x01 };
    send_request(req_seed, sizeof(req_seed));

    uint8_t req_bad[] = { 0x27, 0x02, 0x00, 0x00, 0x00, 0x00 };
    send_request(req_bad, sizeof(req_bad));
    assert_neg(0x27, UDS_NRC_SAD);
    zassert_false(ecu_state_get_security_status(), "Should stay locked after bad key");
}

ZTEST(uds_core, test_27_denied_in_default)
{
    uint8_t req[] = { 0x27, 0x01 };
    send_request(req, sizeof(req));
    assert_neg(0x27, UDS_NRC_SFNSIAS);
}

ZTEST(uds_core, test_27_invalid_subfunction)
{
    uint8_t req[] = { 0x10, 0x03 };
    send_request(req, sizeof(req));
    uint8_t req2[] = { 0x27, 0xFF };
    send_request(req2, sizeof(req2));
    assert_neg(0x27, UDS_NRC_SFNS);
}

ZTEST(uds_core, test_27_send_key_too_short)
{
    uint8_t req[] = { 0x10, 0x03 };
    send_request(req, sizeof(req));
    uint8_t req_seed[] = { 0x27, 0x01 };
    send_request(req_seed, sizeof(req_seed));
    uint8_t req_short[] = { 0x27, 0x02, 0x01 };
    send_request(req_short, sizeof(req_short));
    assert_neg(0x27, UDS_NRC_IMLOIF);
}

/* =================================================================
 * 0x2E – WriteDataByIdentifier
 * ================================================================ */
ZTEST(uds_core, test_2E_write_drive_mode)
{
    uint8_t req[] = { 0x10, 0x03 };
    send_request(req, sizeof(req));
    ecu_state_set_security_status(true);

    zassert_equal(ecu_state_get_drive_mode(), DRIVE_MODE_CITY);

    uint8_t req2[] = { 0x2E, 0x20, 0x04, 0x02 };
    send_request(req2, sizeof(req2));
    zassert_equal(rsp_buf[0], 0x6E);
    zassert_equal(ecu_state_get_drive_mode(), DRIVE_MODE_SPORT);
}

ZTEST(uds_core, test_2E_write_uds_session)
{
    uint8_t req[] = { 0x10, 0x03 };
    send_request(req, sizeof(req));
    ecu_state_set_security_status(true);

    uint8_t req2[] = { 0x2E, 0x20, 0x05, 0x03 };
    send_request(req2, sizeof(req2));
    zassert_equal(rsp_buf[0], 0x6E);
    zassert_equal(ecu_state_get_uds_session(), UDS_SESSION_EXTENDED);
}

ZTEST(uds_core, test_2E_write_security_status)
{
    uint8_t req[] = { 0x10, 0x03 };
    send_request(req, sizeof(req));
    ecu_state_set_security_status(true);

    uint8_t req2[] = { 0x2E, 0x20, 0x06, 0x01 };
    send_request(req2, sizeof(req2));
    zassert_equal(rsp_buf[0], 0x6E);
    zassert_true(ecu_state_get_security_status());
}

ZTEST(uds_core, test_2E_invalid_did)
{
    uint8_t req[] = { 0x10, 0x03 };
    send_request(req, sizeof(req));
    ecu_state_set_security_status(true);

    uint8_t req2[] = { 0x2E, 0xFF, 0xFF, 0x00 };
    send_request(req2, sizeof(req2));
    assert_neg(0x2E, UDS_NRC_ROOR);
}

ZTEST(uds_core, test_2E_too_short)
{
    uint8_t req[] = { 0x10, 0x03 };
    send_request(req, sizeof(req));
    ecu_state_set_security_status(true);

    uint8_t req2[] = { 0x2E, 0x20 };
    send_request(req2, sizeof(req2));
    assert_neg(0x2E, UDS_NRC_IMLOIF);
}

ZTEST(uds_core, test_2E_invalid_drive_mode)
{
    uint8_t req[] = { 0x10, 0x03 };
    send_request(req, sizeof(req));
    ecu_state_set_security_status(true);

    uint8_t req2[] = { 0x2E, 0x20, 0x04, 0xFF };
    send_request(req2, sizeof(req2));
    assert_neg(0x2E, UDS_NRC_ROOR);
}

ZTEST(uds_core, test_2E_denied_in_default)
{
    uint8_t req[] = { 0x2E, 0x20, 0x04, 0x01 };
    send_request(req, sizeof(req));
    assert_neg(0x2E, UDS_NRC_SNS);
}

ZTEST(uds_core, test_2E_security_denied)
{
    uint8_t req[] = { 0x10, 0x03 };
    send_request(req, sizeof(req));
    uint8_t req2[] = { 0x2E, 0x20, 0x04, 0x01 };
    send_request(req2, sizeof(req2));
    assert_neg(0x2E, UDS_NRC_SAD);
}

/* =================================================================
 * 0x3E – TesterPresent
 * ================================================================ */
ZTEST(uds_core, test_3E_normal)
{
    uint8_t req[] = { 0x10, 0x03 };
    send_request(req, sizeof(req));
    uint8_t req2[] = { 0x3E, 0x00 };
    send_request(req2, sizeof(req2));
    zassert_equal(rsp_buf[0], 0x7E);
    zassert_equal(rsp_buf[1], 0x00);
}

ZTEST(uds_core, test_3E_suppress_positive_response)
{
    uint8_t req[] = { 0x10, 0x03 };
    send_request(req, sizeof(req));
    uint8_t req2[] = { 0x3E, 0x80 };
    send_request(req2, sizeof(req2));
    zassert_equal(rsp_len, 0, "Suppress bit set → no response bytes");
}

ZTEST(uds_core, test_3E_allowed_in_default)
{
    uint8_t req[] = { 0x3E, 0x00 };
    send_request(req, sizeof(req));
    zassert_equal(rsp_buf[0], 0x7E);
}

ZTEST(uds_core, test_3E_allowed_in_programming)
{
    uint8_t req[] = { 0x10, 0x02 };
    send_request(req, sizeof(req));
    uint8_t req2[] = { 0x3E, 0x00 };
    send_request(req2, sizeof(req2));
    zassert_equal(rsp_buf[0], 0x7E);
}

ZTEST(uds_core, test_3E_no_subfunction)
{
    uint8_t req[] = { 0x10, 0x03 };
    send_request(req, sizeof(req));
    uint8_t req2[] = { 0x3E };
    send_request(req2, sizeof(req2));
    zassert_equal(rsp_buf[0], 0x7E);
    zassert_equal(rsp_len, 1, "Without sub-function, response is just 0x7E");
}

/* =================================================================
 * Session access matrix — general negative tests
 * ================================================================ */
ZTEST(uds_core, test_default_rejects_write)
{
    uint8_t req[] = { 0x2E, 0x20, 0x04, 0x01 };
    send_request(req, sizeof(req));
    assert_neg(0x2E, UDS_NRC_SNS);
}

ZTEST(uds_core, test_default_rejects_clear)
{
    uint8_t req[] = { 0x14, 0xFF, 0xFF, 0xFF };
    send_request(req, sizeof(req));
    assert_neg(0x14, UDS_NRC_SNS);
}

ZTEST(uds_core, test_programming_rejects_read)
{
    uint8_t req[] = { 0x10, 0x02 };
    send_request(req, sizeof(req));
    uint8_t req2[] = { 0x22, 0x20, 0x01 };
    send_request(req2, sizeof(req2));
    assert_neg(0x22, UDS_NRC_SNS);
}

ZTEST(uds_core, test_programming_rejects_dtc)
{
    uint8_t req[] = { 0x10, 0x02 };
    send_request(req, sizeof(req));
    uint8_t req2[] = { 0x19, 0x01, 0xFF };
    send_request(req2, sizeof(req2));
    assert_neg(0x19, UDS_NRC_SNS);
}

ZTEST(uds_core, test_programming_rejects_clear)
{
    uint8_t req[] = { 0x10, 0x02 };
    send_request(req, sizeof(req));
    uint8_t req2[] = { 0x14, 0xFF, 0xFF, 0xFF };
    send_request(req2, sizeof(req2));
    assert_neg(0x14, UDS_NRC_SNS);
}

/* =================================================================
 * Security access matrix
 * ================================================================ */
ZTEST(uds_core, test_all_services_allowed_when_unlocked)
{
    uint8_t req[] = { 0x10, 0x03 };
    send_request(req, sizeof(req));
    ecu_state_set_security_status(true);

    uint8_t r1[] = { 0x22, 0x20, 0x01 };
    send_request(r1, sizeof(r1));
    zassert_equal(rsp_buf[0], 0x62, "0x22 should work when unlocked");

    uint8_t r2[] = { 0x19, 0x01, 0xFF };
    send_request(r2, sizeof(r2));
    zassert_equal(rsp_buf[0], 0x59, "0x19 should work when unlocked");

    uint8_t r3[] = { 0x14, 0xFF, 0xFF, 0xFF };
    send_request(r3, sizeof(r3));
    zassert_equal(rsp_buf[0], 0x54, "0x14 should work when unlocked");

    uint8_t r4[] = { 0x2E, 0x20, 0x04, 0x01 };
    send_request(r4, sizeof(r4));
    zassert_equal(rsp_buf[0], 0x6E, "0x2E should work when unlocked");
}

/* =================================================================
 * Unknown SID
 * ================================================================ */
ZTEST(uds_core, test_unknown_sid)
{
    uint8_t req[] = { 0x01, 0x00 };
    send_request(req, sizeof(req));
    assert_neg(0x01, UDS_NRC_SNS);
}
