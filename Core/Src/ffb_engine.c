#include "ffb_engine.h"
#include "ffb_wheel.h"
#include "usb_hid_desc.h"
#include "config.h"
#include "stm32f4xx_hal.h"
#include <math.h>
#include <string.h>

/* ── Globals ─────────────────────────────────────────────────────────────── */
uint8_t g_ffb_device_gain = 255;
uint8_t g_ffb_enabled     = 1;

static uint8_t      s_paused = 0;          /* Device Control: pause/continue    */
static FFB_Effect_t s_effects[FFB_MAX_EFFECTS];

static PID_BlockLoad_t s_block_load = {
    .report_id          = REPORT_ID_BLOCK_LOAD,
    .effect_block_index = 0,
    .load_status        = PID_LOAD_SUCCESS,
    .ram_pool_avail     = FFB_MAX_EFFECTS
};

static uint16_t count_free_slots(void)
{
    uint16_t free_count = 0;
    for (int i = 0; i < FFB_MAX_EFFECTS; i++) {
        if (s_effects[i].state == FFB_STATE_FREE) {
            free_count++;
        }
    }
    return free_count;
}

/* ── Init ────────────────────────────────────────────────────────────────── */
void FFB_Init(void)
{
    memset(s_effects, 0, sizeof(s_effects));
    s_paused = 0;
    s_block_load.report_id          = REPORT_ID_BLOCK_LOAD;
    s_block_load.effect_block_index = 0;
    s_block_load.load_status        = PID_LOAD_SUCCESS;
    s_block_load.ram_pool_avail     = FFB_MAX_EFFECTS;
}

/* ── Slot management ─────────────────────────────────────────────────────── */
static void reset_slot(FFB_Effect_t *e)
{
    memset(e, 0, sizeof(*e));
    e->state = FFB_STATE_ALLOCATED;
    e->gain  = 255;
}

int8_t FFB_AllocEffect(void)
{
    uint32_t now = HAL_GetTick();

    for (int i = 0; i < FFB_MAX_EFFECTS; i++) {
        /* Accept a FREE slot immediately */
        if (s_effects[i].state == FFB_STATE_FREE) {
            reset_slot(&s_effects[i]);
            return (int8_t)i;
        }
    }

    /* Table full: reclaim a slot whose effect has finished playing.
       Without this, a game that never frees its effects would eventually
       get "effect table full".                                            */
    for (int i = 0; i < FFB_MAX_EFFECTS; i++) {
        if ((s_effects[i].state & FFB_STATE_PLAYING) &&
            s_effects[i].duration_ms != 0xFFFFFFFF &&
            (now - s_effects[i].start_ms) >= s_effects[i].duration_ms) {
            reset_slot(&s_effects[i]);
            return (int8_t)i;
        }
    }
    return -1;   /* all slots genuinely in use */
}

void FFB_FreeEffect(uint8_t idx)
{
    if (idx < FFB_MAX_EFFECTS)
        memset(&s_effects[idx], 0, sizeof(FFB_Effect_t));   /* state = FFB_STATE_FREE */
}

/* Effect Type is an HID *array* field: the host sends the 1-based position of
   the chosen usage in the descriptor's list (PID_ET_*), not the usage code.  */
static uint8_t map_et(uint8_t pid_et)
{
    switch (pid_et) {
        case PID_ET_CONSTANT: return FFB_ET_CONSTANT;
        case PID_ET_RAMP:     return FFB_ET_RAMP;
        case PID_ET_SQUARE:   return FFB_ET_SQUARE;
        case PID_ET_SINE:     return FFB_ET_SINE;
        case PID_ET_TRIANGLE: return FFB_ET_TRIANGLE;
        case PID_ET_SAW_UP:   return FFB_ET_SAW_UP;
        case PID_ET_SAW_DOWN: return FFB_ET_SAW_DOWN;
        case PID_ET_SPRING:   return FFB_ET_SPRING;
        case PID_ET_DAMPER:   return FFB_ET_DAMPER;
        case PID_ET_INERTIA:  return FFB_ET_INERTIA;
        case PID_ET_FRICTION: return FFB_ET_FRICTION;
        default:              return FFB_ET_NONE;
    }
}

/* Convert a 1-based Effect Block Index from a report into a slot index.
   Returns -1 if out of range.                                            */
static int slot_from_ebi(uint8_t ebi)
{
    if (ebi < 1 || ebi > FFB_MAX_EFFECTS) return -1;
    return (int)ebi - 1;
}

void FFB_GetBlockLoadReport(PID_BlockLoad_t *out_report)
{
    if (!out_report) return;
    s_block_load.report_id      = REPORT_ID_BLOCK_LOAD;
    s_block_load.ram_pool_avail = count_free_slots();
    *out_report = s_block_load;
}

void FFB_GetPidPoolReport(PID_PoolReport_t *out_report)
{
    if (!out_report) return;
    out_report->report_id         = REPORT_ID_PID_POOL;
    out_report->ram_pool_size     = FFB_MAX_EFFECTS;
    out_report->max_simultaneous  = FFB_MAX_EFFECTS;
    out_report->memory_management = 0x01; /* bit0: Device Managed Pool */
}

void FFB_GetPidStateReport(PID_State_t *out_report)
{
    if (!out_report) return;
    uint8_t playing = 0, ebi = 0;
    for (int i = 0; i < FFB_MAX_EFFECTS; i++) {
        if (s_effects[i].state & FFB_STATE_PLAYING) { playing = 1; ebi = (uint8_t)(i + 1); break; }
    }
    out_report->report_id = REPORT_ID_PID_STATE;
    out_report->flags     = (uint8_t)((s_paused ? 0x01 : 0) |
                                      (g_ffb_enabled ? 0x02 : 0) |   /* actuators enabled */
                                      0x04 |                          /* safety switch on  */
                                      (g_ffb_enabled ? 0x10 : 0));    /* actuator power    */
    out_report->playing_ebi = (uint8_t)((playing ? 0x01 : 0) | (ebi << 1));
}

/* ── Process incoming PID report ─────────────────────────────────────────── */
void FFB_ProcessReport(uint8_t report_id, uint8_t *data, uint16_t len)
{
    switch (report_id) {

    case REPORT_ID_CREATE_EFFECT: {
        if (len < 2) break;
        s_block_load.report_id = REPORT_ID_BLOCK_LOAD;
        uint8_t type = map_et(data[1]);
        if (type == FFB_ET_NONE) {                 /* effect type we do not implement */
            s_block_load.effect_block_index = 0;
            s_block_load.load_status = PID_LOAD_ERROR;
        } else {
            int8_t idx = FFB_AllocEffect();
            if (idx >= 0) {
                s_effects[idx].type = type;
                s_block_load.effect_block_index = (uint8_t)(idx + 1);
                s_block_load.load_status = PID_LOAD_SUCCESS;
            } else {
                s_block_load.effect_block_index = 0;
                s_block_load.load_status = PID_LOAD_FULL;
            }
        }
        s_block_load.ram_pool_avail = count_free_slots();
        break;
    }

    case REPORT_ID_SET_EFFECT: {
        if (len < sizeof(PID_SetEffect_t)) break;
        const PID_SetEffect_t *r = (const PID_SetEffect_t *)data;
        int idx = slot_from_ebi(r->effect_block_index);
        if (idx < 0) break;
        FFB_Effect_t *e = &s_effects[idx];
        if (e->state == FFB_STATE_FREE) reset_slot(e);      /* host skipped Create: be lenient */
        uint8_t type = map_et(r->effect_type);
        if (type != FFB_ET_NONE) e->type = type;
        e->duration_ms = (r->duration >= PID_DURATION_INFINITE) ? 0xFFFFFFFF
                                                                 : (uint32_t)r->duration;
        e->gain = r->gain;
        break;
    }

    case REPORT_ID_SET_CONDITION: {
        if (len < sizeof(PID_SetCondition_t)) break;
        const PID_SetCondition_t *r = (const PID_SetCondition_t *)data;
        int idx = slot_from_ebi(r->effect_block_index);
        if (idx < 0) break;
        /* One report per axis; this is a single-axis wheel, so only axis 0 (X) counts. */
        if ((r->block_offsets & 0x0F) != 0) break;
        FFB_Effect_t *e = &s_effects[idx];
        e->offset         = r->cp_offset;
        e->positive_coeff = r->positive_coeff;
        e->negative_coeff = r->negative_coeff;
        e->deadband       = r->dead_band;
        break;
    }

    case REPORT_ID_SET_CONSTANT: {
        if (len < sizeof(PID_SetConstant_t)) break;
        const PID_SetConstant_t *r = (const PID_SetConstant_t *)data;
        int idx = slot_from_ebi(r->effect_block_index);
        if (idx < 0) break;
        s_effects[idx].magnitude = r->magnitude;
        break;
    }

    case REPORT_ID_SET_RAMP: {
        if (len < sizeof(PID_SetRamp_t)) break;
        const PID_SetRamp_t *r = (const PID_SetRamp_t *)data;
        int idx = slot_from_ebi(r->effect_block_index);
        if (idx < 0) break;
        s_effects[idx].ramp_start = r->ramp_start;
        s_effects[idx].ramp_end   = r->ramp_end;
        break;
    }

    case REPORT_ID_SET_PERIODIC: {
        if (len < sizeof(PID_SetPeriodic_t)) break;
        const PID_SetPeriodic_t *r = (const PID_SetPeriodic_t *)data;
        int idx = slot_from_ebi(r->effect_block_index);
        if (idx < 0) break;
        s_effects[idx].magnitude = (int16_t)r->magnitude;
        s_effects[idx].offset    = r->offset;
        s_effects[idx].phase     = r->phase;
        s_effects[idx].period_ms = (r->period > 0xFFFFU) ? 0xFFFFU : (uint16_t)r->period;
        break;
    }

    case REPORT_ID_SET_ENVELOPE: {
        if (len < sizeof(PID_SetEnvelope_t)) break;
        const PID_SetEnvelope_t *r = (const PID_SetEnvelope_t *)data;
        int idx = slot_from_ebi(r->effect_block_index);
        if (idx < 0) break;
        s_effects[idx].attack_level = (int16_t)r->attack_level;
        s_effects[idx].fade_level   = (int16_t)r->fade_level;
        s_effects[idx].attack_time  = (r->attack_time > 0xFFFFU) ? 0xFFFFU : (uint16_t)r->attack_time;
        s_effects[idx].fade_time    = (r->fade_time   > 0xFFFFU) ? 0xFFFFU : (uint16_t)r->fade_time;
        break;
    }

    case REPORT_ID_OPERATION: {
        if (len < sizeof(PID_EffectOperation_t)) break;
        const PID_EffectOperation_t *r = (const PID_EffectOperation_t *)data;
        int idx = slot_from_ebi(r->effect_block_index);
        if (idx < 0) break;
        switch (r->operation) {
            case PID_OP_START:
            case PID_OP_START_SOLO:
                if (s_effects[idx].state == FFB_STATE_FREE) break;   /* never created */
                if (r->operation == PID_OP_START_SOLO)
                    for (int i = 0; i < FFB_MAX_EFFECTS; i++)
                        if (i != idx) s_effects[i].state &= (uint8_t)~FFB_STATE_PLAYING;
                s_effects[idx].state   |= FFB_STATE_PLAYING;
                s_effects[idx].start_ms = HAL_GetTick();
                break;
            case PID_OP_STOP:
                s_effects[idx].state &= (uint8_t)~FFB_STATE_PLAYING;
                break;
        }
        break;
    }

    case REPORT_ID_BLOCK_FREE: {
        if (len < sizeof(PID_BlockFree_t)) break;
        const PID_BlockFree_t *r = (const PID_BlockFree_t *)data;
        int idx = slot_from_ebi(r->effect_block_index);
        if (idx < 0) break;
        FFB_FreeEffect((uint8_t)idx);
        break;
    }

    case REPORT_ID_DEVICE_CTRL: {
        if (len < sizeof(PID_DeviceControl_t)) break;
        /* Array field: the value is the selector's position, not a bit mask. */
        switch (((const PID_DeviceControl_t *)data)->control) {
            case PID_DC_ENABLE_ACTUATORS:  g_ffb_enabled = 1; break;
            case PID_DC_DISABLE_ACTUATORS: g_ffb_enabled = 0; break;
            case PID_DC_STOP_ALL_EFFECTS:
                for (int i = 0; i < FFB_MAX_EFFECTS; i++)
                    s_effects[i].state &= (uint8_t)~FFB_STATE_PLAYING;
                break;
            case PID_DC_DEVICE_RESET:      FFB_Init(); g_ffb_enabled = 1; g_ffb_device_gain = 255; break;
            case PID_DC_DEVICE_PAUSE:      s_paused = 1; break;
            case PID_DC_DEVICE_CONTINUE:   s_paused = 0; break;
        }
        break;
    }

    case REPORT_ID_DEVICE_GAIN:
        if (len >= sizeof(PID_DeviceGain_t))
            g_ffb_device_gain = ((const PID_DeviceGain_t *)data)->gain;
        break;
    }
}

/* ══════════════════════════════════════════════════════════════════════════
   EFFECT MIXING — VALIDATED
   ══════════════════════════════════════════════════════════════════════════

   Rules applied here:
   1. Effects are split into two buckets: POSITION effects (spring) and
      DYNAMIC effects (damper, friction, inertia, constant, periodic).
   2. Position bucket: all springs are summed then clamped to ±SPRING_MAX.
      This prevents two spring effects fighting each other to ±infinity.
   3. Dynamic bucket: summed separately, clamped to ±DYNAMIC_MAX.
   4. Combined: position + dynamic, final clamp to ±1000.
   5. Spring always has priority — if spring is near its ceiling it is not
      reduced to make room for dynamic effects.
   6. Envelope scaling applied per-effect before mixing.
   7. Opposing constant forces are allowed to cancel (this is correct
      physics — the game may send opposing forces intentionally).          */

#define SPRING_MAX   800   /* spring bucket ceiling before global clamp    */
#define DYNAMIC_MAX  600   /* dynamic bucket ceiling                       */

static inline int32_t clamp(int32_t v, int32_t lo, int32_t hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

/* Apply envelope to a raw torque value.
   Returns scaled torque accounting for attack and fade phases.            */
static int32_t apply_envelope(FFB_Effect_t *e, int32_t torque, uint32_t now)
{
    /* If no envelope defined (all zeros) return torque unchanged */
    if (e->attack_time == 0 && e->fade_time == 0) return torque;

    uint32_t elapsed = now - e->start_ms;
    float scale = 1.0f;

    if (elapsed < e->attack_time && e->attack_time > 0) {
        /* Attack phase: ramp from attack_level to full magnitude */
        float t = (float)elapsed / (float)e->attack_time;
        float a = (float)e->attack_level / 10000.0f;
        scale = a + (1.0f - a) * t;
    } else if (e->duration_ms != 0xFFFFFFFF) {
        uint32_t fade_start = e->duration_ms > e->fade_time
                              ? e->duration_ms - e->fade_time : 0;
        if (elapsed >= fade_start && e->fade_time > 0) {
            /* Fade phase: ramp from full to fade_level */
            float t = (float)(elapsed - fade_start) / (float)e->fade_time;
            if (t > 1.0f) t = 1.0f;
            float f = (float)e->fade_level / 10000.0f;
            scale = 1.0f - (1.0f - f) * t;
        }
    }

    return (int32_t)((float)torque * scale);
}

/* ── Per-effect torque calculation ──────────────────────────────────────── */
static int32_t calc_effect(FFB_Effect_t *e, float angle,
                            float velocity, uint32_t now)
{
    const float SCALE = 0.1f; /* PID range ±10000 → our range ±1000        */
    int32_t torque = 0;

    switch (e->type) {

    case FFB_ET_SPRING: {
        float error = angle - (float)e->offset * SCALE;
        float dz    = (float)e->deadband * SCALE;
        if      (error >  dz) error -= dz;
        else if (error < -dz) error += dz;
        else                  error  = 0.0f;

        int16_t coeff = (error >= 0) ? e->positive_coeff : e->negative_coeff;
        torque = (int32_t)(error * (float)coeff * SCALE * 0.01f);
        torque = -torque; /* spring opposes displacement                    */
        torque = (torque * g_cfg.spring_gain) / 100;
        break;
    }

    case FFB_ET_DAMPER: {
        int16_t coeff = (velocity >= 0) ? e->positive_coeff : e->negative_coeff;
        torque = (int32_t)(velocity * (float)coeff * SCALE * 0.001f);
        torque = -torque; /* damper opposes velocity                        */
        torque = (torque * g_cfg.damper_gain) / 100;
        break;
    }

    case FFB_ET_FRICTION: {
        /* Friction: constant force opposing any motion above threshold     */
        const float VEL_THRESHOLD = 2.0f; /* deg/s — ignore micro-jitter   */
        float sign = 0.0f;
        if      (velocity >  VEL_THRESHOLD) sign = -1.0f;
        else if (velocity < -VEL_THRESHOLD) sign =  1.0f;
        torque = (int32_t)(sign * (float)e->positive_coeff * SCALE * 0.1f);
        torque = (torque * g_cfg.friction_gain) / 100;
        break;
    }

    case FFB_ET_INERTIA: {
        /* Inertia: resist acceleration — approximate from velocity delta   */
        /* Uses a simple first-order model                                  */
        static float prev_vel = 0.0f;
        float accel = velocity - prev_vel;
        prev_vel = velocity;
        torque = (int32_t)(-accel * (float)e->positive_coeff * SCALE * 0.005f);
        torque = (torque * g_cfg.inertia_gain) / 100;
        break;
    }

    case FFB_ET_CONSTANT: {
        torque = (int32_t)((float)e->magnitude * SCALE);
        torque = (torque * g_cfg.ffb_strength) / 100;
        break;
    }

    case FFB_ET_SINE: {
        if (e->period_ms == 0) break;
        float t = (float)((now - e->start_ms) % e->period_ms)
                  / (float)e->period_ms;
        float phase = (float)e->phase / 35999.0f * 2.0f * 3.14159f;
        torque = (int32_t)(((float)e->magnitude * sinf(2.0f*3.14159f*t + phase)
                            + (float)e->offset) * SCALE);
        torque = (torque * g_cfg.ffb_strength) / 100;
        break;
    }

    case FFB_ET_SQUARE: {
        if (e->period_ms == 0) break;
        uint32_t phase = (now - e->start_ms) % e->period_ms;
        int32_t mag = (int32_t)((float)e->magnitude * SCALE);
        torque = (phase < (e->period_ms / 2)) ? mag : -mag;
        torque += (int32_t)((float)e->offset * SCALE);
        torque = (torque * g_cfg.ffb_strength) / 100;
        break;
    }

    case FFB_ET_RAMP: {
        /* Linear change from ramp_start to ramp_end over the effect duration. */
        float frac = 0.0f;
        if (e->duration_ms != 0xFFFFFFFF && e->duration_ms > 0) {
            frac = (float)(now - e->start_ms) / (float)e->duration_ms;
            if (frac > 1.0f) frac = 1.0f;
        }
        float v = (float)e->ramp_start + ((float)e->ramp_end - (float)e->ramp_start) * frac;
        torque = (int32_t)(v * SCALE);
        torque = (torque * g_cfg.ffb_strength) / 100;
        break;
    }

    case FFB_ET_SAW_UP:
    case FFB_ET_SAW_DOWN: {
        if (e->period_ms == 0) break;
        float t = (float)((now - e->start_ms) % e->period_ms) / (float)e->period_ms;
        float saw = (e->type == FFB_ET_SAW_UP) ? (2.0f * t - 1.0f) : (1.0f - 2.0f * t);
        torque = (int32_t)((saw * (float)e->magnitude + (float)e->offset) * SCALE);
        torque = (torque * g_cfg.ffb_strength) / 100;
        break;
    }

    case FFB_ET_TRIANGLE: {
        if (e->period_ms == 0) break;
        float t = (float)((now - e->start_ms) % e->period_ms)
                  / (float)e->period_ms;
        float tri = (t < 0.25f) ? (4.0f*t)
                  : (t < 0.75f) ? (2.0f - 4.0f*t)
                  :               (4.0f*t - 4.0f);
        torque = (int32_t)((tri * (float)e->magnitude
                            + (float)e->offset) * SCALE);
        torque = (torque * g_cfg.ffb_strength) / 100;
        break;
    }

    default: break;
    }

    return apply_envelope(e, torque, now);
}

/* ── Main calculation with validated mixing ─────────────────────────────── */
int32_t FFB_Calculate(float wheel_angle_deg, float wheel_velocity)
{
    if (!g_ffb_enabled || s_paused) return 0;

    uint32_t now = HAL_GetTick();

    /* Two separate buckets */
    int32_t spring_sum  = 0;   /* position effects                          */
    int32_t dynamic_sum = 0;   /* all other effects                         */

    for (int i = 0; i < FFB_MAX_EFFECTS; i++) {
        FFB_Effect_t *e = &s_effects[i];
        if (!(e->state & FFB_STATE_PLAYING)) continue;

        /* Expire finished effects */
        if (e->duration_ms != 0xFFFFFFFF) {
            if ((now - e->start_ms) >= e->duration_ms) {
                e->state &= ~FFB_STATE_PLAYING;
                continue;
            }
        }

        int32_t t = calc_effect(e, wheel_angle_deg, wheel_velocity, now);
        t = (t * (int32_t)e->gain) / 255;       /* per-effect gain from Set Effect */

        /* Route to correct bucket */
        if (e->type == FFB_ET_SPRING) {
            spring_sum += t;
        } else {
            dynamic_sum += t;
        }
    }

    /* Clamp each bucket independently */
    spring_sum  = clamp(spring_sum,  -SPRING_MAX,  SPRING_MAX);
    dynamic_sum = clamp(dynamic_sum, -DYNAMIC_MAX, DYNAMIC_MAX);

    /* Combine: spring takes priority.
       If spring is already using most of its budget, dynamic effects are
       scaled down proportionally so they never override the spring entirely. */
    int32_t spring_headroom = SPRING_MAX - (spring_sum < 0
                              ? -spring_sum : spring_sum);
    int32_t dynamic_allowed = (spring_headroom * DYNAMIC_MAX) / SPRING_MAX;
    dynamic_sum = clamp(dynamic_sum, -dynamic_allowed, dynamic_allowed);

    int32_t total = spring_sum + dynamic_sum;

    /* Apply global device gain from host */
    total = (total * (int32_t)g_ffb_device_gain) / 255;

    /* Final hard clamp */
    return clamp(total, -1000, 1000);
}
