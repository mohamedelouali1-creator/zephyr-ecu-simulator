#include "fault_injection.h"
#include <string.h>

static fault_inject_entry_t entries[INJECT_COUNT];

void fault_inject_start(fault_signal_t sig, fault_type_t type,
                        uint16_t duration, float p1, float p2)
{
    if (sig >= INJECT_COUNT) return;
    fault_inject_entry_t *e = &entries[sig];
    memset(e, 0, sizeof(*e));
    e->active   = true;
    e->type     = type;
    e->duration = duration;
    e->elapsed  = 0;
    e->param1   = p1;
    e->param2   = p2;
    e->phase    = 0.0f;
}

void fault_inject_stop(fault_signal_t sig)
{
    if (sig >= INJECT_COUNT) return;
    entries[sig].active = false;
}

void fault_inject_tick(void)
{
    for (int i = 0; i < INJECT_COUNT; i++) {
        if (!entries[i].active) continue;
        if (entries[i].elapsed < entries[i].duration) {
            entries[i].elapsed++;
        } else {
            entries[i].active = false;
        }
    }
}

bool fault_inject_is_active(uint8_t sig_id)
{
    if (sig_id < 0x01 || sig_id > 0x09) return false;
    fault_signal_t sig = (fault_signal_t)(sig_id - 1);
    if (sig >= INJECT_COUNT) return false;
    return entries[sig].active;
}

static uint32_t xor_state = 12345;
static float rand_float(void)
{
    xor_state ^= xor_state << 13;
    xor_state ^= xor_state >> 17;
    xor_state ^= xor_state << 5;
    return (float)(xor_state & 0xFFFF) / 65535.0f;
}

void fault_inject_apply(fault_signal_t sig, float *value)
{
    if (sig >= INJECT_COUNT) return;
    fault_inject_entry_t *e = &entries[sig];
    if (!e->active) return;

    switch (e->type) {

    case INJ_STUCK:
        if (e->elapsed == 0)
            e->stuck_value = *value;
        *value = e->stuck_value;
        break;

    case INJ_ZERO:
        *value = 0.0f;
        break;

    case INJ_OFFSET:
        *value += e->param1;
        break;

    case INJ_NOISE:
        *value += (rand_float() - 0.5f) * 2.0f * e->param1;
        break;

    case INJ_OSCILLATE: {
        e->phase += 0.1f;
        if (e->phase > 6.2832f) e->phase -= 6.2832f;
        float t = (e->phase + 1.0f) / 2.0f;
        *value = e->param2 + (e->param1 - e->param2) * t;
        break;
    }

    }
}
