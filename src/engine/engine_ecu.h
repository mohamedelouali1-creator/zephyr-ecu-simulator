#ifndef ENGINE_ECU_H
#define ENGINE_ECU_H

#include <zephyr/kernel.h>
#include "state_vector.h"
#include "fault_injection.h"

void engine_model_start(void);
void engine_model_stop(void);
bool engine_model_is_running(void);
void engine_model_start_thread(void);

/* Injection de panne : transférée au plant (appcpu) via RPMsg */
void plant_fault_inject(fault_signal_t sig, fault_type_t type,
                        uint16_t duration_sec, float p1, float p2);
bool plant_fault_is_active(uint8_t sig_id);

#endif /* ENGINE_ECU_H */
