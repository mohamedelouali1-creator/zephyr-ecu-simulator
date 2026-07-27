#ifndef ENGINE_ECU_H
#define ENGINE_ECU_H

#include <zephyr/kernel.h>
#include "state_vector.h"

void engine_model_start(void);
void engine_model_stop(void);
bool engine_model_is_running(void);
void engine_model_start_thread(void);

#endif /* ENGINE_ECU_H */
