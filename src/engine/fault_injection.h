#ifndef FAULT_INJECTION_H
#define FAULT_INJECTION_H

#include <stdint.h>
#include <stdbool.h>

typedef enum {
    INJECT_RPM = 0,
    INJECT_TEMP,
    INJECT_SPEED,
    INJECT_OIL_PRESSURE,
    INJECT_FUEL_LEVEL,
    INJECT_BATT_CURRENT,
    INJECT_BATT_VOLTAGE,
    INJECT_BATT_SOC,
    INJECT_BATT_TEMP,
    INJECT_COUNT
} fault_signal_t;

typedef enum {
    INJ_STUCK = 0,
    INJ_ZERO,
    INJ_OFFSET,
    INJ_NOISE,
    INJ_OSCILLATE
} fault_type_t;

typedef struct {
    bool      active;
    fault_type_t type;
    uint16_t  duration;     /* ticks (1 tick = 100ms at 10Hz) */
    uint16_t  elapsed;
    float     param1;       /* offset / amplitude / max */
    float     param2;       /* min (oscillate) / unused */
    float     phase;        /* oscillate phase tracker */
    float     stuck_value;  /* captured value for STUCK */
} fault_inject_entry_t;

/* Applique l'injection sur *value si active. Appeler à chaque tick ENGINE. */
void fault_inject_apply(fault_signal_t sig, float *value);

/* Démarre une injection */
void fault_inject_start(fault_signal_t sig, fault_type_t type,
                        uint16_t duration, float p1, float p2);

/* Stoppe l'injection d'un signal */
void fault_inject_stop(fault_signal_t sig);

/* Appeler une fois par tick ENGINE (10 Hz) pour décrémenter les compteurs */
void fault_inject_tick(void);

/* Vérifie si une injection est active pour un signal donné (par ID UDS 0x01..0x05) */
bool fault_inject_is_active(uint8_t sig_id);

#endif
