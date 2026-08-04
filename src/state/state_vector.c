#include "state_vector.h"

/* =================================================================
 *  k_msgq + Zbus channels
 * ================================================================ */

K_MSGQ_DEFINE(driver_cmd_q,  sizeof(driver_cmd_t),  3, 4);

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
