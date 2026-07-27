#include "state_vector.h"

/* =================================================================
 *  k_msgq + Zbus channels
 * ================================================================ */

K_MSGQ_DEFINE(driver_cmd_q,  sizeof(driver_cmd_t),  3, 4);
K_MSGQ_DEFINE(actuator_cmd_q, sizeof(actuator_cmd_t), 1, 4);
K_MSGQ_DEFINE(sensor_data_q, sizeof(sensor_data_t), 1, 4);

ZBUS_CHAN_DEFINE(ecu_state_chan,
    ecu_state_zbus_t,
    NULL,
    NULL,
    ZBUS_OBSERVERS(),
    ZBUS_MSG_INIT(0)
);

ZBUS_CHAN_DEFINE(diag_cmd_chan,
    diag_cmd_t,
    NULL,
    NULL,
    ZBUS_OBSERVERS(),
    ZBUS_MSG_INIT(0)
);

/* Total CPU load global */
volatile float g_cpu_load = 0.0f;
