#ifndef PLANT_ENGINE_H
#define PLANT_ENGINE_H

#include "amp_common.h"

/*
 * Runs one physics tick of the engine plant on the appcpu.
 * Pure AMP-side module: no zbus, no DEM, no msgq — it consumes the
 * latest plant_cmd from the ECU and produces plant_telemetry.
 */
void plant_engine_tick(const struct plant_cmd *cmd, struct plant_telemetry *tel);

#endif /* PLANT_ENGINE_H */
