#ifndef CONTROL_SERVER_H
#define CONTROL_SERVER_H

#include <zephyr/kernel.h>
#include <stdint.h>
#include <stdbool.h>

#define CONTROL_PORT                5000
#define CONTROL_STACK_SIZE          2048
#define CONTROL_PRIORITY            K_PRIO_PREEMPT(6)
#define CONTROL_BUF_SIZE            128

void control_server_init(void);
void control_server_start(void);
void control_server_stop(void);

#endif
