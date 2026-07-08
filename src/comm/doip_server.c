#include "doip_server.h"
#include "uds_core.h"
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/printk.h>
#include <zephyr/net/socket.h>
#include <string.h>

//  ISO 13400-2 : Diagnostic over IP

/* Données identification véhicule */
static const uint8_t doip_eid[6]  = { DOIP_EID };
static const uint8_t doip_gid[6]  = { DOIP_GID };
static const char    doip_vin[17] = DOIP_VIN;

static bool doip_running;
static int  udp_sock = -1;
static int  tcp_sock = -1;

/* État du routage : adresse logique du client, si activé */
static bool  routing_active;
static uint16_t client_logical_address;

K_THREAD_STACK_DEFINE(doip_udp_stack, DOIP_UDP_STACK_SIZE);
static struct k_thread doip_udp_thread;

K_THREAD_STACK_DEFINE(doip_tcp_stack, DOIP_TCP_STACK_SIZE);
static struct k_thread doip_tcp_thread;

//  Construire la réponse Vehicle Announcement (0x0004)
//  Payload : EID(6) + GID(6) + VIN(17) + LA(2) + FAB(1)
static void build_vehicle_announcement(uint8_t *buf, uint16_t *len)
{
    uint16_t pos = 0;

    memcpy(buf + pos, doip_eid, 6);                 pos += 6;
    memcpy(buf + pos, doip_gid, 6);                 pos += 6;
    memcpy(buf + pos, doip_vin, 17);                pos += 17;

    buf[pos++] = (uint8_t)(DOIP_ECU_LOGICAL_ADDRESS >> 8);
    buf[pos++] = (uint8_t)(DOIP_ECU_LOGICAL_ADDRESS);

    buf[pos++] = 0x00;   /* Further Action Byte : pas d'action requise */

    *len = pos;
}

/* ------------------------------------------------------------------
 *  Envoyer une réponse UDP avec entête DoIP + payload
 * ------------------------------------------------------------------ */
static int udp_reply(int sock, const struct sockaddr *dest, socklen_t dest_len,
                     uint16_t payload_type, const uint8_t *payload, uint16_t plen)
{
    uint8_t header[DOIP_HEADER_LEN];
    doip_header_fill(header, payload_type, plen);

    struct iovec iov[2];
    iov[0].iov_base = header;
    iov[0].iov_len  = DOIP_HEADER_LEN;
    iov[1].iov_base = (void *)payload;
    iov[1].iov_len  = plen;

    struct msghdr msg = { 0 };
    msg.msg_iov    = iov;
    msg.msg_iovlen = 2;
    msg.msg_name   = (void *)dest;
    msg.msg_namelen = dest_len;

    return zsock_sendmsg(sock, &msg, 0);
}

/* ------------------------------------------------------------------
 *  Envoyer une réponse TCP : entête DoIP + payload en une seule écriture
 * ------------------------------------------------------------------ */
static int tcp_send(int sock, uint16_t payload_type,
                    const uint8_t *payload, uint16_t plen)
{
    uint8_t header[DOIP_HEADER_LEN];
    doip_header_fill(header, payload_type, plen);

    struct iovec iov[2];
    iov[0].iov_base = header;
    iov[0].iov_len  = DOIP_HEADER_LEN;
    iov[1].iov_base = (void *)payload;
    iov[1].iov_len  = plen;

    struct msghdr msg = { 0 };
    msg.msg_iov    = iov;
    msg.msg_iovlen = 2;

    return zsock_sendmsg(sock, &msg, 0);
}

/* ------------------------------------------------------------------
 *  Gérer une connexion TCP client
 * ------------------------------------------------------------------ */
static void handle_tcp_client(int client_sock)
{
    printk("[DoIP] TCP client connected\n");

    routing_active = false;
    client_logical_address = 0;

    while (doip_running) {
        uint8_t buf[1024];
        int n = zsock_recv(client_sock, buf, sizeof(buf), 0);
        if (n <= 0) {
            printk("[DoIP] TCP client disconnected (%d)\n", n);
            break;
        }
        if (n < DOIP_HEADER_LEN)
            continue;

        doip_header_t *hdr = (doip_header_t *)buf;
        if (doip_header_validate(hdr) < 0)
            continue;

        uint16_t pt    = sys_be16_to_cpu(hdr->payload_type);
        uint32_t plen  = sys_be32_to_cpu(hdr->payload_length);
        uint8_t *pdata = buf + DOIP_HEADER_LEN;
        uint16_t avail = (uint16_t)(n - DOIP_HEADER_LEN);

        if (plen > avail)
            continue;

        switch (pt) {

        // *  Routing Activation Request  (0x0005)
        case DOIP_PT_ROUTING_ACT_REQ: {
            if (plen < DOIP_RA_REQ_PAYLOAD_LEN)
                continue;

            uint16_t sa = ((uint16_t)pdata[0] << 8) | pdata[1];

            printk("[DoIP] Routing Activation Request from SA 0x%04X\n", sa);

            /* Construire Routing Activation Response */
            uint8_t rsp_payload[DOIP_RA_RSP_PAYLOAD_LEN];
            uint16_t pos = 0;
            rsp_payload[pos++] = (uint8_t)(sa >> 8);
            rsp_payload[pos++] = (uint8_t)(sa);
            rsp_payload[pos++] = (uint8_t)(DOIP_ECU_LOGICAL_ADDRESS >> 8);
            rsp_payload[pos++] = (uint8_t)(DOIP_ECU_LOGICAL_ADDRESS);

            uint8_t result = DOIP_RA_RESULT_SUCCESS;
            rsp_payload[pos++] = result;
            /* 7 bytes réservés (mis à zéro) */
            memset(rsp_payload + pos, 0, 7);
            pos += 7;

            tcp_send(client_sock, DOIP_PT_ROUTING_ACT_RSP,
                     rsp_payload, pos);

            routing_active = (result == DOIP_RA_RESULT_SUCCESS);
            client_logical_address = sa;

            printk("[DoIP] Routing Activation %s (SA=0x%04X, result=%u)\n",
                   routing_active ? "ACCEPTED" : "DENIED", sa, result);
            break;
        }

        // *  Diagnostic Message  (0x8001)
        case DOIP_PT_DIAG_MSG: {
            if (!routing_active)
                continue;

            if (plen < DOIP_DIAG_MSG_PAYLOAD_MIN)
                continue;

            uint16_t sa_req = ((uint16_t)pdata[0] << 8) | pdata[1];
            uint16_t ta     = ((uint16_t)pdata[2] << 8) | pdata[3];

            if (ta != DOIP_ECU_LOGICAL_ADDRESS)
                continue;

            /* Extraire les données UDS (après SA + TA) */
            uds_message_t req;
            req.data = pdata + 4;
            req.len  = plen - 4;

            uds_message_t rsp;
            uds_process_request(&req, &rsp);

            /* Reconstruire le payload DoIP : SA(ECU) + TA(client) + UDS_rsp */
            if (rsp.len > 0 && rsp.len <= 1024 - 4) {
                uint8_t diag_rsp[1024];
                uint16_t dpos = 0;
                diag_rsp[dpos++] = (uint8_t)(DOIP_ECU_LOGICAL_ADDRESS >> 8);
                diag_rsp[dpos++] = (uint8_t)(DOIP_ECU_LOGICAL_ADDRESS);
                diag_rsp[dpos++] = (uint8_t)(sa_req >> 8);
                diag_rsp[dpos++] = (uint8_t)(sa_req);
                memcpy(diag_rsp + dpos, rsp.data, rsp.len);
                dpos += rsp.len;

                tcp_send(client_sock, DOIP_PT_DIAG_MSG, diag_rsp, dpos);
            }
            break;
        }

        default:
            break;
        }
    }

    routing_active = false;
    zsock_close(client_sock);
    printk("[DoIP] TCP client handler finished\n");
}

/* ------------------------------------------------------------------
 *  Thread UDP : écoute port 13400, répond aux requêtes
 *  Vehicle Identification Request (0x0001)
 * ------------------------------------------------------------------ */
static void udp_thread_fn(void *arg1, void *arg2, void *arg3)
{
    ARG_UNUSED(arg1); ARG_UNUSED(arg2); ARG_UNUSED(arg3);

    udp_sock = zsock_socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (udp_sock < 0) {
        printk("[DoIP] UDP socket error: %d\n", errno);
        return;
    }

    struct sockaddr_in bind_addr = {
        .sin_family = AF_INET,
        .sin_port   = sys_cpu_to_be16(DOIP_PORT),
        .sin_addr   = { .s_addr = INADDR_ANY }
    };

    if (zsock_bind(udp_sock, (struct sockaddr *)&bind_addr,
                   sizeof(bind_addr)) < 0) {
        printk("[DoIP] UDP bind error: %d\n", errno);
        zsock_close(udp_sock);
        udp_sock = -1;
        return;
    }

    printk("[DoIP] UDP discovery listening on port %d\n", DOIP_PORT);

    while (doip_running) {
        uint8_t buf[512];
        struct sockaddr_in client;
        socklen_t client_len = sizeof(client);
        memset(&client, 0, sizeof(client));

        int n = zsock_recvfrom(udp_sock, buf, sizeof(buf), 0,
                               (struct sockaddr *)&client, &client_len);
        if (n < DOIP_HEADER_LEN)
            continue;

        doip_header_t *hdr = (doip_header_t *)buf;
        if (doip_header_validate(hdr) < 0)
            continue;

        uint16_t pt = sys_be16_to_cpu(hdr->payload_type);

        if (pt != DOIP_PT_VEHICLE_ID_REQ)
            continue;

        /* Construire et envoyer Vehicle Announcement */
        uint8_t ann[DOIP_ANNOUNCE_PAYLOAD_LEN];
        uint16_t ann_len;
        build_vehicle_announcement(ann, &ann_len);

        udp_reply(udp_sock, (struct sockaddr *)&client, client_len,
                  DOIP_PT_VEHICLE_ANNOUNC, ann, ann_len);

        printk("[DoIP] Vehicle Announcement sent to %pI4\n",
               &client.sin_addr);
    }

    zsock_close(udp_sock);
    udp_sock = -1;
    printk("[DoIP] UDP discovery stopped\n");
}

/* ------------------------------------------------------------------
 *  Thread TCP : écoute port 13400, accepte une connexion à la fois
 * ------------------------------------------------------------------ */
static void tcp_thread_fn(void *arg1, void *arg2, void *arg3)
{
    ARG_UNUSED(arg1); ARG_UNUSED(arg2); ARG_UNUSED(arg3);

    tcp_sock = zsock_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (tcp_sock < 0) {
        printk("[DoIP] TCP socket error: %d\n", errno);
        return;
    }

    struct sockaddr_in bind_addr = {
        .sin_family = AF_INET,
        .sin_port   = sys_cpu_to_be16(DOIP_PORT),
        .sin_addr   = { .s_addr = INADDR_ANY }
    };

    if (zsock_bind(tcp_sock, (struct sockaddr *)&bind_addr,
                   sizeof(bind_addr)) < 0) {
        printk("[DoIP] TCP bind error: %d\n", errno);
        zsock_close(tcp_sock);
        tcp_sock = -1;
        return;
    }

    if (zsock_listen(tcp_sock, 1) < 0) {
        printk("[DoIP] TCP listen error: %d\n", errno);
        zsock_close(tcp_sock);
        tcp_sock = -1;
        return;
    }

    printk("[DoIP] TCP diagnostic listening on port %d\n", DOIP_PORT);

    while (doip_running) {
        struct sockaddr_in client;
        socklen_t client_len = sizeof(client);

        int client_sock = zsock_accept(tcp_sock,
                                       (struct sockaddr *)&client,
                                       &client_len);
        if (client_sock < 0) {
            if (doip_running)
                printk("[DoIP] TCP accept error: %d\n", errno);
            break;
        }

        handle_tcp_client(client_sock);
    }

    zsock_close(tcp_sock);
    tcp_sock = -1;
    printk("[DoIP] TCP diagnostic stopped\n");
}

/* ------------------------------------------------------------------
 *  API publique
 * ------------------------------------------------------------------ */

void doip_server_init(void)
{
}

void doip_server_start(void)
{
    if (doip_running)
        return;

    doip_running = true;

    k_thread_create(&doip_tcp_thread, doip_tcp_stack,
                    K_THREAD_STACK_SIZEOF(doip_tcp_stack),
                    tcp_thread_fn, NULL, NULL, NULL,
                    DOIP_TCP_PRIORITY, 0, K_NO_WAIT);
    k_thread_name_set(&doip_tcp_thread, "doip_tcp");

    k_thread_create(&doip_udp_thread, doip_udp_stack,
                    K_THREAD_STACK_SIZEOF(doip_udp_stack),
                    udp_thread_fn, NULL, NULL, NULL,
                    DOIP_UDP_PRIORITY, 0, K_NO_WAIT);
    k_thread_name_set(&doip_udp_thread, "doip_udp");

    printk("[DoIP] Server started\n");
}

void doip_server_stop(void)
{
    doip_running = false;

    if (udp_sock >= 0) {
        zsock_close(udp_sock);
        udp_sock = -1;
    }
    if (tcp_sock >= 0) {
        zsock_close(tcp_sock);
        tcp_sock = -1;
    }
    printk("[DoIP] Server stopped\n");
}

/* ------------------------------------------------------------------
 *  Header helpers
 * ------------------------------------------------------------------ */

void doip_header_fill(uint8_t buf[DOIP_HEADER_LEN],
                      uint16_t payload_type,
                      uint32_t payload_length)
{
    doip_header_t *hdr = (doip_header_t *)buf;
    hdr->protocol_version = DOIP_PROTOCOL_VERSION;
    hdr->inverse_version  = (uint8_t)(~DOIP_PROTOCOL_VERSION);
    hdr->payload_type     = sys_cpu_to_be16(payload_type);
    hdr->payload_length   = sys_cpu_to_be32(payload_length);
}

int doip_header_validate(const doip_header_t *hdr)
{
    if (hdr->protocol_version != DOIP_PROTOCOL_VERSION)
        return -1;
    if (hdr->inverse_version != (uint8_t)(~DOIP_PROTOCOL_VERSION))
        return -1;
    return 0;
}
