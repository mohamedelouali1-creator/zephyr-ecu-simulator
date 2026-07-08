#include "control_server.h"
#include "../state/state_vector.h"
#include "../engine/engine_model.h"
#include <zephyr/sys/printk.h>
#include <zephyr/net/socket.h>
#include <string.h>
#include <stdio.h>

static bool control_running;
static int control_sock = -1;

K_THREAD_STACK_DEFINE(control_stack, CONTROL_STACK_SIZE);
static struct k_thread control_thread;

static int send_str(int sock, const char *s)
{
    return zsock_send(sock, s, strlen(s), 0);
}

static void handle_control_client(int client_sock)
{
    char buf[CONTROL_BUF_SIZE];
    int pos = 0;

    send_str(client_sock, "OK CONTROL\n");

    while (control_running) {
        char c;
        int n = zsock_recv(client_sock, &c, 1, 0);
        if (n <= 0)
            break;

        if (c == '\n' || c == '\r') {
            if (pos == 0)
                continue;

            buf[pos] = '\0';
            pos = 0;

            if (strncmp(buf, "SET_THROTTLE ", 13) == 0) {
                int val = 0;
                if (sscanf(buf + 13, "%d", &val) == 1 && val >= 0 && val <= 100) {
                    ecu_state_set_throttle_pedal((uint8_t)val);
                    send_str(client_sock, "OK\n");
                } else {
                    send_str(client_sock, "ERROR INVALID\n");
                }
            } else if (strncmp(buf, "SET_BRAKE ", 10) == 0) {
                int val = 0;
                if (sscanf(buf + 10, "%d", &val) == 1 && val >= 0 && val <= 100) {
                    ecu_state_set_brake_pedal((uint8_t)val);
                    send_str(client_sock, "OK\n");
                } else {
                    send_str(client_sock, "ERROR INVALID\n");
                }
            } else if (strncmp(buf, "SET_DRIVE_MODE ", 15) == 0) {
                int val = 0;
                if (sscanf(buf + 15, "%d", &val) == 1 && val >= 0 && val <= 2) {
                    ecu_state_set_drive_mode((drive_mode_t)val);
                    send_str(client_sock, "OK\n");
                } else {
                    send_str(client_sock, "ERROR INVALID\n");
                }
            } else if (strncmp(buf, "INJECT_RPM ", 11) == 0) {
                int val = 0;
                if (sscanf(buf + 11, "%d", &val) == 1 && (val == 0 || val == 1)) {
                    engine_model_inject_rpm_fault((bool)val);
                    send_str(client_sock, "OK\n");
                } else {
                    send_str(client_sock, "ERROR INVALID\n");
                }
            } else if (strncmp(buf, "INJECT_TEMP ", 12) == 0) {
                int val = 0;
                if (sscanf(buf + 12, "%d", &val) == 1 && (val == 0 || val == 1)) {
                    engine_model_inject_temp_fault((bool)val);
                    send_str(client_sock, "OK\n");
                } else {
                    send_str(client_sock, "ERROR INVALID\n");
                }
            } else if (strncmp(buf, "INJECT_FUEL_PRESS ", 18) == 0) {
                int val = 0;
                if (sscanf(buf + 18, "%d", &val) == 1 && (val == 0 || val == 1)) {
                    engine_model_inject_fuel_press_fault((bool)val);
                    send_str(client_sock, "OK\n");
                } else {
                    send_str(client_sock, "ERROR INVALID\n");
                }
            } else if (strncmp(buf, "INJECT_VSS ", 11) == 0) {
                int val = 0;
                if (sscanf(buf + 11, "%d", &val) == 1 && (val == 0 || val == 1)) {
                    engine_model_inject_vss_fault((bool)val);
                    send_str(client_sock, "OK\n");
                } else {
                    send_str(client_sock, "ERROR INVALID\n");
                }
            } else if (strncmp(buf, "INJECT_FUEL_LEVEL ", 18) == 0) {
                int val = 0;
                if (sscanf(buf + 18, "%d", &val) == 1 && (val == 0 || val == 1)) {
                    engine_model_inject_fuel_level_fault((bool)val);
                    send_str(client_sock, "OK\n");
                } else {
                    send_str(client_sock, "ERROR INVALID\n");
                }
            } else if (strncmp(buf, "INJECT_OIL_PRESS ", 17) == 0) {
                int val = 0;
                if (sscanf(buf + 17, "%d", &val) == 1 && (val == 0 || val == 1)) {
                    engine_model_inject_oil_press_fault((bool)val);
                    send_str(client_sock, "OK\n");
                } else {
                    send_str(client_sock, "ERROR INVALID\n");
                }
            } else if (strcmp(buf, "ENGINE_START") == 0) {
                engine_model_start();
                send_str(client_sock, "OK ENGINE_START\n");
            } else if (strcmp(buf, "ENGINE_STOP") == 0) {
                engine_model_stop();
                send_str(client_sock, "OK ENGINE_STOP\n");
            } else if (strcmp(buf, "GET_STATE") == 0) {
                char rsp[128];
                int len = snprintf(rsp, sizeof(rsp),
                    "RPM=%u SPEED=%.1f THROTTLE=%u BRAKE=%u MODE=%u GEAR=%u TEMP=%.1f FUEL=%u\n",
                    ecu_state_get_rpm(),
                    ecu_state_get_speed(),
                    ecu_state_get_throttle_pedal(),
                    ecu_state_get_brake_pedal(),
                    (unsigned)ecu_state_get_drive_mode(),
                    ecu_state_get_gear(),
                    ecu_state_get_temp(),
                    ecu_state_get_fuel_level());
                if (len > 0)
                    zsock_send(client_sock, rsp, len < (int)sizeof(rsp) ? len : (int)sizeof(rsp), 0);
            } else {
                send_str(client_sock, "ERROR UNKNOWN\n");
            }
        } else if (pos < (int)sizeof(buf) - 1) {
            buf[pos++] = c;
        }
    }

    zsock_close(client_sock);
    printk("[CTRL] Client disconnected\n");
}

static void control_thread_fn(void *arg1, void *arg2, void *arg3)
{
    ARG_UNUSED(arg1); ARG_UNUSED(arg2); ARG_UNUSED(arg3);

    control_sock = zsock_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (control_sock < 0) {
        printk("[CTRL] Socket error: %d\n", errno);
        return;
    }

    struct sockaddr_in bind_addr = {
        .sin_family = AF_INET,
        .sin_port   = sys_cpu_to_be16(CONTROL_PORT),
        .sin_addr   = { .s_addr = INADDR_ANY }
    };

    if (zsock_bind(control_sock, (struct sockaddr *)&bind_addr,
                   sizeof(bind_addr)) < 0) {
        printk("[CTRL] Bind error: %d\n", errno);
        zsock_close(control_sock);
        control_sock = -1;
        return;
    }

    if (zsock_listen(control_sock, 1) < 0) {
        printk("[CTRL] Listen error: %d\n", errno);
        zsock_close(control_sock);
        control_sock = -1;
        return;
    }

    printk("[CTRL] Listening on port %d\n", CONTROL_PORT);

    while (control_running) {
        struct sockaddr_in client;
        socklen_t client_len = sizeof(client);
        int client_sock = zsock_accept(control_sock,
                                        (struct sockaddr *)&client,
                                        &client_len);
        if (client_sock < 0) {
            if (control_running)
                printk("[CTRL] Accept error: %d\n", errno);
            break;
        }
        printk("[CTRL] Client connected\n");
        handle_control_client(client_sock);
    }

    zsock_close(control_sock);
    control_sock = -1;
    printk("[CTRL] Server stopped\n");
}

void control_server_init(void)
{
}

void control_server_start(void)
{
    if (control_running)
        return;
    control_running = true;
    k_thread_create(&control_thread, control_stack,
                    K_THREAD_STACK_SIZEOF(control_stack),
                    control_thread_fn, NULL, NULL, NULL,
                    CONTROL_PRIORITY, 0, K_NO_WAIT);
    k_thread_name_set(&control_thread, "ctrl_srv");
    printk("[CTRL] Server started\n");
}

void control_server_stop(void)
{
    control_running = false;
    if (control_sock >= 0) {
        zsock_close(control_sock);
        control_sock = -1;
    }
    printk("[CTRL] Server stopped\n");
}
