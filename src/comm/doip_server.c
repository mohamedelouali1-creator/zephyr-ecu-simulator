#include "doip_server.h"
#include "uds_core.h"
#include "../state/state_vector.h"
#include "../led/led_rgb.h"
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

K_THREAD_STACK_DEFINE(doip_tcp_stack, DOIP_TCP_STACK_SIZE);
static struct k_thread doip_tcp_thread;

K_THREAD_STACK_DEFINE(doip_client_stack, DOIP_TCP_STACK_SIZE);
static struct k_thread doip_client_thread;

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
 *  Gérer une trame DoIP sur le socket client
 *  Retourne 0 si client toujours connecté, -1 si déconnexion
 * ------------------------------------------------------------------ */
static int handle_tcp_frame(int client_sock)
{
    uint8_t buf[1024];
    int n = zsock_recv(client_sock, buf, sizeof(buf), 0);
    if (n <= 0)
        return -1;
    if (n < DOIP_HEADER_LEN)
        return 0;

    doip_header_t *hdr = (doip_header_t *)buf;
    if (doip_header_validate(hdr) < 0)
        return 0;

    uint16_t pt    = sys_be16_to_cpu(hdr->payload_type);
    uint32_t plen  = sys_be32_to_cpu(hdr->payload_length);
    uint8_t *pdata = buf + DOIP_HEADER_LEN;
    uint16_t avail = (uint16_t)(n - DOIP_HEADER_LEN);

    if (plen > avail)
        return 0;

    switch (pt) {

    // *  Routing Activation Request  (0x0005)
    case DOIP_PT_ROUTING_ACT_REQ: {
        if (plen < DOIP_RA_REQ_PAYLOAD_LEN)
            return 0;

        uint16_t sa = ((uint16_t)pdata[0] << 8) | pdata[1];

        printk("[DoIP] Routing Activation Request from SA 0x%04X\n", sa);

        uint8_t rsp_payload[DOIP_RA_RSP_PAYLOAD_LEN];
        uint16_t pos = 0;
        rsp_payload[pos++] = (uint8_t)(sa >> 8);
        rsp_payload[pos++] = (uint8_t)(sa);
        rsp_payload[pos++] = (uint8_t)(DOIP_ECU_LOGICAL_ADDRESS >> 8);
        rsp_payload[pos++] = (uint8_t)(DOIP_ECU_LOGICAL_ADDRESS);

        uint8_t result = DOIP_RA_RESULT_SUCCESS;
        rsp_payload[pos++] = result;
        memset(rsp_payload + pos, 0, 7);
        pos += 7;

        tcp_send(client_sock, DOIP_PT_ROUTING_ACT_RSP, rsp_payload, pos);

        routing_active = (result == DOIP_RA_RESULT_SUCCESS);
        client_logical_address = sa;

        printk("[DoIP] Routing Activation %s (SA=0x%04X, result=%u)\n",
               routing_active ? "ACCEPTED" : "DENIED", sa, result);
        break;
    }

    // *  Diagnostic Message  (0x8001)
    case DOIP_PT_DIAG_MSG: {
        if (!routing_active)
            return 0;

        if (plen < DOIP_DIAG_MSG_PAYLOAD_MIN)
            return 0;

        uint16_t sa_req = ((uint16_t)pdata[0] << 8) | pdata[1];
        uint16_t ta     = ((uint16_t)pdata[2] << 8) | pdata[3];

        if (ta != DOIP_ECU_LOGICAL_ADDRESS)
            return 0;

        uds_message_t req;
        req.data = pdata + 4;
        req.len  = plen - 4;

        uds_message_t rsp;
        uds_process_request(&req, &rsp);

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
    return 0;
}

/* ------------------------------------------------------------------
 *  Thread dédié à un client TCP : boucle bloquante recv (pas de poll)
 * ------------------------------------------------------------------ */
static void handle_tcp_client(void *arg1, void *arg2, void *arg3)
{
    int client_sock = (int)(intptr_t)arg1;
    ARG_UNUSED(arg2); ARG_UNUSED(arg3);

    routing_active = false;
    client_logical_address = 0;

    printk("[DoIP] TCP client connected\n");
    led_rgb_set_tcp_connected(true);

    while (doip_running) {
        if (handle_tcp_frame(client_sock) < 0) {
            printk("[DoIP] TCP client disconnected\n");
            break;
        }
    }

    routing_active = false;
    led_rgb_set_tcp_connected(false);
    zsock_close(client_sock);
}

/* ------------------------------------------------------------------
 *  Thread unique : TCP (port 13400) + UDP (port 13400) via poll
 * ------------------------------------------------------------------ */
static void doip_thread_fn(void *arg1, void *arg2, void *arg3)
{
    ARG_UNUSED(arg1); ARG_UNUSED(arg2); ARG_UNUSED(arg3);

    /* --- Socket TCP --- */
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

    /* --- Socket UDP --- */
    udp_sock = zsock_socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (udp_sock < 0) {
        printk("[DoIP] UDP socket error: %d\n", errno);
        zsock_close(tcp_sock);
        tcp_sock = -1;
        return;
    }

    if (zsock_bind(udp_sock, (struct sockaddr *)&bind_addr,
                   sizeof(bind_addr)) < 0) {
        printk("[DoIP] UDP bind error: %d\n", errno);
        zsock_close(udp_sock);
        udp_sock = -1;
        zsock_close(tcp_sock);
        tcp_sock = -1;
        return;
    }

    printk("[DoIP] UDP discovery listening on port %d\n", DOIP_PORT);

    /* --- Boucle poll (UDP + accept TCP) --- */

    uint32_t poll_cycles = 0;
    while (doip_running) {
        poll_cycles++;

        struct zsock_pollfd fds[2];

        fds[0].fd      = tcp_sock;
        fds[0].events  = ZSOCK_POLLIN;
        fds[0].revents = 0;

        fds[1].fd      = udp_sock;
        fds[1].events  = ZSOCK_POLLIN;
        fds[1].revents = 0;

        int ret = zsock_poll(fds, 2, 1000);
        if (ret < 0) {
            if (errno == EINTR)
                continue;
            printk("[DoIP] poll error: %d (errno=%d)\n", ret, errno);
            break;
        }
        if (ret == 0) {
            if (poll_cycles % 30 == 0)
                printk("[DoIP] poll timeout (cycle %u), no data\n", poll_cycles);
            continue;
        }
        printk("[DoIP] poll returned %d events (TCP=0x%04X UDP=0x%04X)\n",
               ret, fds[0].revents, fds[1].revents);

        /* UDP : Vehicle Identification Request */
        if (fds[1].revents & ZSOCK_POLLIN) {
            uint8_t buf[512];
            struct sockaddr_in client;
            socklen_t client_len = sizeof(client);
            memset(&client, 0, sizeof(client));

            int n = zsock_recvfrom(udp_sock, buf, sizeof(buf), 0,
                                   (struct sockaddr *)&client, &client_len);
            if (n < 0) {
                printk("[DoIP] UDP recvfrom error: %d (errno=%d)\n", n, errno);
            } else {
                printk("[DoIP] UDP recvfrom: %d bytes from %d.%d.%d.%d:%d\n", n,
                       client.sin_addr.s_addr & 0xFF,
                       (client.sin_addr.s_addr >> 8) & 0xFF,
                       (client.sin_addr.s_addr >> 16) & 0xFF,
                       (client.sin_addr.s_addr >> 24) & 0xFF,
                       ntohs(client.sin_port));
                if (n >= DOIP_HEADER_LEN) {
                    doip_header_t *hdr = (doip_header_t *)buf;
                    uint16_t pt = sys_be16_to_cpu(hdr->payload_type);
                    printk("[DoIP] UDP header: ver=0x%02X inv=0x%02X pt=0x%04X len=%u\n",
                           hdr->protocol_version, hdr->inverse_version, pt,
                           sys_be32_to_cpu(hdr->payload_length));
                    if (doip_header_validate(hdr) == 0) {
                        if (pt == DOIP_PT_VEHICLE_ID_REQ) {
                            printk("[DoIP] Vehicle Identification Request received\n");
                            uint8_t ann[DOIP_ANNOUNCE_PAYLOAD_LEN];
                            uint16_t ann_len;
                            build_vehicle_announcement(ann, &ann_len);
                            printk("[DoIP] Sending Vehicle Announcement (%u bytes)\n", ann_len);
                            int ret = udp_reply(udp_sock, (struct sockaddr *)&client,
                                       client_len, DOIP_PT_VEHICLE_ANNOUNC,
                                       ann, ann_len);
                            if (ret >= 0)
                                printk("[DoIP] Vehicle Announcement sent OK\n");
                            printk("[DoIP] Vehicle Announcement sent (ret=%d)\n", ret);
                        } else {
                            printk("[DoIP] Ignoring UDP payload type 0x%04X\n", pt);
                        }
                    } else {
                        printk("[DoIP] Invalid DoIP header: ver=0x%02X inv=0x%02X\n",
                               hdr->protocol_version, hdr->inverse_version);
                    }
                } else {
                    printk("[DoIP] UDP packet too short: %d bytes (need %d)\n",
                           n, DOIP_HEADER_LEN);
                }
            }
        }

        /* TCP : nouvelle connexion */
        if (fds[0].revents & ZSOCK_POLLIN) {
            struct sockaddr_in client;
            socklen_t client_len = sizeof(client);

            int new_sock = zsock_accept(tcp_sock,
                                        (struct sockaddr *)&client,
                                        &client_len);
            if (new_sock >= 0) {
                k_thread_create(&doip_client_thread, doip_client_stack,
                                K_THREAD_STACK_SIZEOF(doip_client_stack),
                                handle_tcp_client,
                                (void *)(intptr_t)new_sock,
                                NULL, NULL,
                                DOIP_TCP_PRIORITY, 0, K_NO_WAIT);
                k_thread_name_set(&doip_client_thread, "doip_cli");
            } else if (doip_running) {
                printk("[DoIP] TCP accept error: %d\n", errno);
            }
        }
    }
    zsock_close(udp_sock);
    udp_sock = -1;
    zsock_close(tcp_sock);
    tcp_sock = -1;
    printk("[DoIP] Server stopped\n");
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
                    doip_thread_fn, NULL, NULL, NULL,
                    DOIP_TCP_PRIORITY, 0, K_NO_WAIT);
    k_thread_name_set(&doip_tcp_thread, "doip");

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
