#include "control_server.h"
#include "../state/state_vector.h"
#include "../engine/engine_ecu.h"
#include <zephyr/sys/printk.h>
#include <zephyr/net/socket.h>
#include <zephyr/zbus/zbus.h>
#include <string.h>
#include <stdio.h>

static bool control_running;
static int control_sock = -1;

K_THREAD_STACK_DEFINE(control_stack, CONTROL_STACK_SIZE);
static struct k_thread control_thread;

static driver_cmd_t driver_cache = {
    .throttle_pedal = 0,
    .brake_pedal    = 0,
    .drive_mode     = DRIVE_MODE_CITY,
};

static int send_str(int sock, const char *s)
{
    return zsock_send(sock, s, strlen(s), 0);
}

static void push_driver_cmd(void)
{
    k_msgq_purge(&driver_cmd_q);
    k_msgq_put(&driver_cmd_q, &driver_cache, K_NO_WAIT);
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
                    driver_cache.throttle_pedal = (uint8_t)val;
                    push_driver_cmd();
                    send_str(client_sock, "OK\n");
                } else {
                    send_str(client_sock, "ERROR INVALID\n");
                }
            } else if (strncmp(buf, "SET_BRAKE ", 10) == 0) {
                int val = 0;
                if (sscanf(buf + 10, "%d", &val) == 1 && val >= 0 && val <= 100) {
                    driver_cache.brake_pedal = (uint8_t)val;
                    push_driver_cmd();
                    send_str(client_sock, "OK\n");
                } else {
                    send_str(client_sock, "ERROR INVALID\n");
                }
            } else if (strncmp(buf, "SET_DRIVE_MODE ", 15) == 0) {
                int val = 0;
                if (sscanf(buf + 15, "%d", &val) == 1 && val >= 0 && val <= 2) {
                    driver_cache.drive_mode = (drive_mode_t)val;
                    push_driver_cmd();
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
                ecu_state_zbus_t state;
                zbus_chan_read(&ecu_state_chan, &state, K_NO_WAIT);
                char rsp[128];
                int len = snprintf(rsp, sizeof(rsp),
                    "RPM=%u SPEED=%.1f THROTTLE=%u BRAKE=%u MODE=%u GEAR=%u TEMP=%.1f FUEL=%u\n",
                    (unsigned)state.engine_rpm,
                    (double)state.vehicle_speed,
                    (unsigned)state.throttle_pedal,
                    (unsigned)state.brake_pedal,
                    (unsigned)state.drive_mode,
                    (unsigned)state.gear,
                    (double)state.coolant_temp,
                    (unsigned)state.fuel_level);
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

    uint64_t prev_idle = 0, prev_cpu_exec = 0;

    while (control_running) {
        g_cpu_load = cpu_load_update(&prev_idle, &prev_cpu_exec);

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
