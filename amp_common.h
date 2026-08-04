/*
 * ECU Simulator — AMP architecture (ESP32-S3 dual core)
 * Shared definitions + inter-core RPMsg protocol.
 *
 * procpu (Core 0) = ECU  : sends plant_cmd, receives plant_telemetry
 * appcpu (Core 1) = PLANT: receives plant_cmd, computes physics, replies
 *
 * The physical engine model, gearbox and fault injection run on the
 * appcpu. The ECU (control loop, DoIP/UDS, DEM, WiFi) runs on the procpu.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef ECU_SIM_COMMON_H
#define ECU_SIM_COMMON_H

#include <stdint.h>
#include <zephyr/kernel.h>

/* ------------------------------------------------------------------
 *  Shared memory / virtio layout (same values on both cores)
 * ------------------------------------------------------------------ */
#define VDEV_START_ADDR		DT_REG_ADDR(DT_CHOSEN(zephyr_ipc_shm))
#define VDEV_SIZE		DT_REG_SIZE(DT_CHOSEN(zephyr_ipc_shm))

#define VDEV_STATUS_ADDR	VDEV_START_ADDR
#define VDEV_STATUS_SIZE	0x400

#define SHM_START_ADDR		(VDEV_START_ADDR + VDEV_STATUS_SIZE)
#define SHM_SIZE		(VDEV_SIZE - VDEV_STATUS_SIZE)
#define SHM_DEVICE_NAME		"sramx.shm"

#define VRING_COUNT		2
#define VRING_RX_ADDRESS	(VDEV_START_ADDR + SHM_SIZE - VDEV_STATUS_SIZE)
#define VRING_TX_ADDRESS	(VDEV_START_ADDR + SHM_SIZE)
#define VRING_ALIGNMENT		4
#define VRING_SIZE		16

/* RPMsg name-service endpoint shared by both cores */
#define PLANT_EPT_NAME		"ecu.plant"

/* ------------------------------------------------------------------
 *  Plant physical constants (shared with ECU for stop state etc.)
 *  Peugeot 508 2.0 BlueHDi 180
 * ------------------------------------------------------------------ */
#define PLANT_RPM_IDLE            750
#define PLANT_RPM_REDLINE         5000
#define PLANT_TEMP_AMBIENT        25.0f
#define PLANT_MAX_GEARS           6

/* ------------------------------------------------------------------
 *  Drive modes (kept in sync with drive_mode_t in state_vector.h)
 * ------------------------------------------------------------------ */
#define PLANT_MODE_CITY		0
#define PLANT_MODE_HIGHWAY	1
#define PLANT_MODE_SPORT	2

/* ------------------------------------------------------------------
 *  Protocol: ECU (procpu) -> PLANT (appcpu)
 *  Sent at 50 Hz while the ECU control loop runs.
 *  The ECU computes all control actions (gear request, fan PWM,
 *  idle torque offset) from the previous plant_telemetry.
 * ------------------------------------------------------------------ */
struct plant_cmd {
	uint8_t  throttle;      /* raw throttle pedal 0..100 */
	uint8_t  brake;         /* raw brake pedal 0..100 */
	uint8_t  drive_mode;    /* PLANT_MODE_* */
	uint8_t  start;         /* 1 = engine running */

	/* Commandes de contrôle calculées par le ECU (procpu) */
	uint8_t  gear;          /* rapport demandé (1..6) */
	uint8_t  _pad;
	uint16_t seq;
	float    fan_pwm;       /* PWM ventilateur 0..100 (PID ECU) */
	float    torque_offset; /* couple ralenti Nm (PID ECU) */

	/* Fault injection request: valid when fault_sig != 0xFF */
	uint8_t  fault_sig;     /* fault_signal_t + 1 (1..INJECT_COUNT) */
	uint8_t  fault_type;    /* fault_type_t */
	uint8_t  fault_duration;/* seconds, 0 = stop injection */
	uint8_t  _pad2;
	float    fault_p1;      /* offset / amplitude / max */
	float    fault_p2;      /* min (oscillate) */
};

/* ------------------------------------------------------------------
 *  Protocol: PLANT (appcpu) -> ECU (procpu)
 *  One reply per received plant_cmd.
 * ------------------------------------------------------------------ */
struct plant_telemetry {
	uint16_t engine_rpm;
	uint16_t gear;
	uint8_t  fuel_level;
	uint8_t  running;       /* 1 = plant running */
	uint16_t faults_active; /* bitmask: bit i <-> fault_signal_t i */
	uint16_t seq;
	float    coolant_temp;
	float    vehicle_speed;
	float    oil_pressure;
	float    battery_soc;
	float    battery_voltage;
	float    battery_current;
	float    battery_temp;
	float    throttle_effective;
	float    brake_effective;
};

#endif /* ECU_SIM_COMMON_H */
