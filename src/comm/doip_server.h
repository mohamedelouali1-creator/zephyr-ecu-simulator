#ifndef DOIP_SERVER_H
#define DOIP_SERVER_H

#include <zephyr/kernel.h>
#include <stdint.h>
#include <stdbool.h>

//  ISO 13400-2 : Diagnostic over IP

#define DOIP_PROTOCOL_VERSION       0x02
#define DOIP_PORT                   13400

#define DOIP_HEADER_LEN             8
#define DOIP_MAX_PAYLOAD            4095

/* Payload Types (ISO 13400-2 Table 8) */
#define DOIP_PT_GENERIC_NACK        0x0000
#define DOIP_PT_VEHICLE_ID_REQ      0x0001
#define DOIP_PT_VEHICLE_ANNOUNC     0x0004
#define DOIP_PT_ROUTING_ACT_REQ     0x0005
#define DOIP_PT_ROUTING_ACT_RSP     0x0006
#define DOIP_PT_DIAG_MSG            0x8001
#define DOIP_PT_DIAG_ACK            0x8002



/* Vehicle Announcement payload = EID(6) + GID(6) + VIN(17) + LA(2) + FAB(1) */
#define DOIP_ANNOUNCE_PAYLOAD_LEN   32

/* VIN simulateur (ISO 3779, 17 caractères) */
#define DOIP_VIN                    "VF38R5HZ0AS000001"

/* Adresse MAC réelle ESP32-S3 */
#define DOIP_EID                    0x68, 0xB6, 0xB3, 0x3D, 0x75, 0xFC

/* GID zéro (pas de groupe) */
#define DOIP_GID                    0x00, 0x00, 0x00, 0x00, 0x00, 0x00

/* Adresse logique ECU */
#define DOIP_ECU_LOGICAL_ADDRESS    0x1000

/* Routing Activation */
#define DOIP_TCP_STACK_SIZE         8192
#define DOIP_TCP_PRIORITY           K_PRIO_PREEMPT(5)

#define DOIP_RA_RESULT_SUCCESS      0x01
#define DOIP_RA_RESULT_UNKNOWN_SA   0x00

#define DOIP_RA_REQ_PAYLOAD_LEN     10  /* SA(2) + reserved(4) + OEM(4) */
#define DOIP_RA_RSP_PAYLOAD_LEN     12  /* SA(2) + TA(2) + result(1) + reserved(7) */
#define DOIP_DIAG_MSG_PAYLOAD_MIN   4   /* SA(2) + TA(2) */

/* Taille des piles threads */
#define DOIP_UDP_STACK_SIZE         2048
#define DOIP_UDP_PRIORITY           K_PRIO_PREEMPT(6)

// *  DoIP Header (8 bytes, Big-Endian on wire)
typedef struct __attribute__((packed)) {
    uint8_t  protocol_version;
    uint8_t  inverse_version;
    uint16_t payload_type;
    uint32_t payload_length;
} doip_header_t;

_Static_assert(sizeof(doip_header_t) == DOIP_HEADER_LEN,
               "DoIP header must be exactly 8 bytes");

// *  Public API
void doip_server_init(void);
void doip_server_start(void);
void doip_server_stop(void);

// *  Header helpers (internal, exposed for testing)
void doip_header_fill(uint8_t buf[DOIP_HEADER_LEN],
                      uint16_t payload_type,
                      uint32_t payload_length);

int  doip_header_validate(const doip_header_t *hdr);

#endif /* DOIP_SERVER_H */
