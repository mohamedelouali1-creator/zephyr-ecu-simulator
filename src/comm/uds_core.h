#ifndef UDS_CORE_H
#define UDS_CORE_H

#include <zephyr/kernel.h>
#include <stdint.h>
#include <stdbool.h>

#define UDS_MAX_RESPONSE_SIZE 512

typedef struct {
    uint8_t  *data;
    uint16_t  len;
} uds_message_t;

void uds_init(void);
void uds_reset(void);
bool uds_process_request(const uds_message_t *req, uds_message_t *rsp);

uint8_t uds_get_session(void);
bool    uds_get_security(void);

void uds_test_set_session(uint8_t session);
void uds_test_set_security(bool unlocked);

#define UDS_SID_DIAGNOSTIC_SESSION_CONTROL   0x10
#define UDS_SID_ECU_RESET                    0x11
#define UDS_SID_CLEAR_DIAGNOSTIC_INFO        0x14
#define UDS_SID_READ_DTC_INFO                0x19
#define UDS_SID_READ_DATA_BY_IDENTIFIER      0x22
#define UDS_SID_SECURITY_ACCESS              0x27
#define UDS_SID_TESTER_PRESENT               0x3E
#define UDS_SID_REQUEST_DOWNLOAD             0x34
#define UDS_SID_TRANSFER_DATA                0x36
#define UDS_SID_TRANSFER_EXIT                0x37
#define UDS_SID_WRITE_DATA_BY_IDENTIFIER     0x2E
#define UDS_SID_ROUTINE_CONTROL              0x31
#define UDS_SID_RESPONSE_BASE                0x40

/* Routine Control sub-functions (ISO 14229) */
#define UDS_31_SUB_START              0x01
#define UDS_31_SUB_STOP               0x02
#define UDS_31_SUB_REQUEST_RESULTS    0x03

/* Routine Identifiers for fault injection */
#define RID_INJECT_FAULT              0xFF00
#define RID_CLEAR_FAULTS              0xFF01
#define RID_GET_FAULT_STATUS          0xFF02

#define UDS_19_SUB_REPORT_NUMBER_BY_MASK     0x01
#define UDS_19_SUB_REPORT_DTC_BY_MASK        0x02
#define UDS_19_SUB_REPORT_SNAPSHOT_BY_DTC    0x04
#define UDS_19_SUB_REPORT_SUPPORTED_DTC      0x0A
#define UDS_19_SUB_DELETE_DTC                0x50
#define UDS_19_SUB_SET_DTC_STATUS            0x51

#define UDS_NRC_SNS                          0x11
#define UDS_NRC_SFNS                         0x12
#define UDS_NRC_IMLOIF                       0x13
#define UDS_NRC_CNC                          0x22
#define UDS_NRC_ROOR                         0x31
#define UDS_NRC_SAD                          0x33
#define UDS_NRC_SFNSIAS                      0x7E
#define UDS_NRC_UPLOADDOWNLOAD_NOT_ACCEPTED  0x70
#define UDS_NRC_GENERAL_PROGRAMMING_FAILURE  0x72
#define UDS_NRC_WRONG_BLOCK_SEQUENCE_COUNTER 0x73

#define UDS_SESSION_DEFAULT                  0x01
#define UDS_SESSION_PROGRAMMING              0x02
#define UDS_SESSION_EXTENDED                 0x03
#define S3_SERVER_TIMEOUT_MS                 5000

#define UDS_27_SUB_REQUEST_SEED              0x01
#define UDS_27_SUB_SEND_KEY                  0x02

#define DID_ENGINE_RPM       0x2001
#define DID_COOLANT_TEMP     0x2002
#define DID_VEHICLE_SPEED    0x2003
#define DID_DRIVE_MODE       0x2004
#define DID_UDS_SESSION      0x2005
#define DID_SECURITY_STATUS  0x2006
#define DID_OIL_PRESSURE     0x2007
#define DID_FUEL_LEVEL       0x2008
#define DID_GEAR             0x2009
#define DID_DTC_STATUS       0x200A
#define DID_BATT_SOC         0x200B
#define DID_BATT_VOLTAGE     0x200C
#define DID_BATT_CURRENT     0x200D
#define DID_BATT_TEMP        0x200E
#define DID_VIN              0xF190
#define DID_MAC              0xF1A0
#define DID_WIFI_SSID        0xF1B0
#define DID_WIFI_PSK         0xF1B1
#define DID_ECU_VERSION      0xF1C0

/* Wire protocol signal IDs for RID 0xFF00 (INJECT_FAULT) */
#define UDS_SIG_ID_RPM               0x01
#define UDS_SIG_ID_TEMP              0x02
#define UDS_SIG_ID_SPEED             0x03
#define UDS_SIG_ID_OIL_PRESSURE      0x04
#define UDS_SIG_ID_FUEL_LEVEL        0x05
#define UDS_SIG_ID_BATT_CURRENT      0x06
#define UDS_SIG_ID_BATT_VOLTAGE      0x07
#define UDS_SIG_ID_BATT_SOC          0x08
#define UDS_SIG_ID_BATT_TEMP         0x09
#define UDS_SIG_ID_THROTTLE_PEDAL    0x0B
#define UDS_SIG_ID_BRAKE_PEDAL       0x0C
#define UDS_SIG_ID_THROTTLE_ACTUAL   0x0D
#define UDS_SIG_ID_BRAKE_ACTUAL      0x0E
#define UDS_SIG_ID_DRIVE_MODE        0x0F
#define UDS_SIG_ID_MAX               0x09

/* Injection types for RID 0xFF00 */
#define INJ_TYPE_STUCK       0x00
#define INJ_TYPE_ZERO        0x01
#define INJ_TYPE_OFFSET      0x02
#define INJ_TYPE_NOISE       0x03
#define INJ_TYPE_OSCILLATE   0x04

#endif
