/*
 * Host-side test of the PID force-feedback engine (no hardware needed).
 * Replays the report sequence Windows/DirectInput sends and checks the torque that comes out.
 *
 * Run from the repository root:
 *   gcc -std=gnu11 -Wall -Wextra -fsanitize=address,undefined -g \
 *       -Itools/host_test/inc -ICore/Inc -IDrivers/CMSIS/Include \
 *       -IDrivers/CMSIS/Device/ST/STM32F4xx/Include -IDrivers/STM32F4xx_HAL_Driver/Inc \
 *       tools/host_test/test_ffb_engine.c Core/Src/ffb_engine.c -lm -o /tmp/test_ffb && /tmp/test_ffb
 */
#include <stdio.h>
#include <string.h>
#include <assert.h>
#include <math.h>
#include "ffb_engine.h"
#include "usb_hid_desc.h"
#include "config.h"

WheelConfig_t g_cfg;
static uint32_t g_now = 1000;
uint32_t HAL_GetTick(void) { return g_now; }

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

static void send(void *r, size_t n) { FFB_ProcessReport(((uint8_t*)r)[0], (uint8_t*)r, (uint16_t)n); }

static uint8_t create_effect(uint8_t type_pos) {
    PID_CreateEffectFeature_t c = { REPORT_ID_CREATE_EFFECT, type_pos, 0 };
    send(&c, sizeof c);
    PID_BlockLoad_t bl; FFB_GetBlockLoadReport(&bl);
    CHECK(bl.report_id == REPORT_ID_BLOCK_LOAD);
    return (bl.load_status == PID_LOAD_SUCCESS) ? bl.effect_block_index : 0;
}
static void set_effect(uint8_t ebi, uint8_t type_pos, uint16_t dur, uint8_t gain) {
    PID_SetEffect_t e; memset(&e, 0, sizeof e);
    e.report_id = REPORT_ID_SET_EFFECT; e.effect_block_index = ebi; e.effect_type = type_pos;
    e.duration = dur; e.gain = gain; e.axes_dir_enable = 0x01;
    send(&e, sizeof e);
}
static void start(uint8_t ebi, uint8_t op) {
    PID_EffectOperation_t o = { REPORT_ID_OPERATION, ebi, op, 0 }; send(&o, sizeof o);
}

int main(void)
{
    FFB_Init();
    g_cfg.ffb_strength = 100; g_cfg.spring_gain = 100; g_cfg.damper_gain = 100; g_cfg.friction_gain = 100; g_cfg.inertia_gain = 100;

    /* 1. Pool report sanity */
    PID_PoolReport_t pool; FFB_GetPidPoolReport(&pool);
    CHECK(pool.report_id == REPORT_ID_PID_POOL && pool.ram_pool_size == FFB_MAX_EFFECTS && (pool.memory_management & 1));

    /* 2. Constant force: Create -> BlockLoad -> SetEffect -> SetConstant -> Start */
    uint8_t c = create_effect(PID_ET_CONSTANT);
    CHECK(c == 1);
    set_effect(c, PID_ET_CONSTANT, PID_DURATION_INFINITE, 255);
    PID_SetConstant_t k = { REPORT_ID_SET_CONSTANT, c, 5000 }; send(&k, sizeof k);
    CHECK(FFB_Calculate(0, 0) == 0);                 /* not started yet */
    start(c, PID_OP_START);
    int32_t t = FFB_Calculate(0, 0);
    printf("constant +5000 -> torque %d\n", t);
    CHECK(t > 0);
    PID_SetConstant_t k2 = { REPORT_ID_SET_CONSTANT, c, -5000 }; send(&k2, sizeof k2);
    CHECK(FFB_Calculate(0, 0) < 0);                  /* sign follows magnitude */

    /* 3. Spring (type position 5) must restore toward centre */
    uint8_t sp = create_effect(PID_ET_SPRING);
    CHECK(sp == 2);
    set_effect(sp, PID_ET_SPRING, PID_DURATION_INFINITE, 255);
    PID_SetCondition_t sc; memset(&sc, 0, sizeof sc);
    sc.report_id = REPORT_ID_SET_CONDITION; sc.effect_block_index = sp;
    sc.positive_coeff = 5000; sc.negative_coeff = 5000;
    send(&sc, sizeof sc);
    start(c, PID_OP_STOP);                           /* stop the constant */
    start(sp, PID_OP_START);
    int32_t right = FFB_Calculate(100.0f, 0), left = FFB_Calculate(-100.0f, 0);
    printf("spring: +100deg -> %d, -100deg -> %d\n", right, left);
    CHECK(right < 0 && left > 0);

    /* 4. Second-axis condition report (block offset 1) must be ignored */
    PID_SetCondition_t sc2 = sc; sc2.block_offsets = 0x01; sc2.positive_coeff = -9000; sc2.negative_coeff = -9000;
    send(&sc2, sizeof sc2);
    CHECK(FFB_Calculate(100.0f, 0) == right);

    /* 5. Block free releases the slot and stops it */
    PID_BlockFree_t bf = { REPORT_ID_BLOCK_FREE, sp }; send(&bf, sizeof bf);
    CHECK(FFB_Calculate(100.0f, 0) == 0);
    PID_BlockLoad_t bl; FFB_GetBlockLoadReport(&bl);
    CHECK(bl.ram_pool_avail == FFB_MAX_EFFECTS - 1);

    /* 6. Effect type position that is not in the descriptor list (12) is refused */
    PID_CreateEffectFeature_t bad = { REPORT_ID_CREATE_EFFECT, 12, 0 }; send(&bad, sizeof bad);
    FFB_GetBlockLoadReport(&bl);
    CHECK(bl.load_status == PID_LOAD_ERROR && bl.effect_block_index == 0);

    /* 7. Fill the table: 8 effects, 9th reports FULL */
    FFB_Init();
    for (int i = 0; i < FFB_MAX_EFFECTS; i++) CHECK(create_effect(PID_ET_DAMPER) == i + 1);
    PID_CreateEffectFeature_t one = { REPORT_ID_CREATE_EFFECT, PID_ET_DAMPER, 0 }; send(&one, sizeof one);
    FFB_GetBlockLoadReport(&bl);
    CHECK(bl.load_status == PID_LOAD_FULL);

    /* 8. Device control: values are positions, not bit masks */
    FFB_Init();
    PID_DeviceControl_t dc = { REPORT_ID_DEVICE_CTRL, PID_DC_DISABLE_ACTUATORS }; send(&dc, sizeof dc);
    CHECK(g_ffb_enabled == 0);
    dc.control = PID_DC_ENABLE_ACTUATORS; send(&dc, sizeof dc);
    CHECK(g_ffb_enabled == 1);
    c = create_effect(PID_ET_CONSTANT); set_effect(c, PID_ET_CONSTANT, PID_DURATION_INFINITE, 255);
    PID_SetConstant_t k3 = { REPORT_ID_SET_CONSTANT, c, 4000 }; send(&k3, sizeof k3);
    start(c, PID_OP_START);
    CHECK(FFB_Calculate(0, 0) > 0);
    dc.control = PID_DC_DEVICE_PAUSE; send(&dc, sizeof dc);
    CHECK(FFB_Calculate(0, 0) == 0);
    PID_State_t st; FFB_GetPidStateReport(&st);
    CHECK((st.flags & 1) && st.report_id == REPORT_ID_PID_STATE);
    dc.control = PID_DC_DEVICE_CONTINUE; send(&dc, sizeof dc);
    CHECK(FFB_Calculate(0, 0) > 0);
    FFB_GetPidStateReport(&st);
    CHECK((st.playing_ebi & 1) && (st.playing_ebi >> 1) == c);
    dc.control = PID_DC_STOP_ALL_EFFECTS; send(&dc, sizeof dc);
    CHECK(FFB_Calculate(0, 0) == 0 && g_ffb_enabled == 1);   /* stop-all must NOT disable the device */

    /* 9. Per-effect gain and device gain */
    set_effect(c, PID_ET_CONSTANT, PID_DURATION_INFINITE, 128);
    start(c, PID_OP_START);
    int32_t half = FFB_Calculate(0, 0);
    set_effect(c, PID_ET_CONSTANT, PID_DURATION_INFINITE, 255);
    int32_t full = FFB_Calculate(0, 0);
    printf("effect gain 128 -> %d, 255 -> %d\n", half, full);
    CHECK(half > 0 && half < full);
    PID_DeviceGain_t dg = { REPORT_ID_DEVICE_GAIN, 100 }; send(&dg, sizeof dg);
    CHECK(FFB_Calculate(0, 0) < full);

    /* 10. Finite duration expires */
    g_now = 5000; FFB_Init();
    c = create_effect(PID_ET_CONSTANT); set_effect(c, PID_ET_CONSTANT, 200, 255);
    PID_SetConstant_t k4 = { REPORT_ID_SET_CONSTANT, c, 3000 }; send(&k4, sizeof k4);
    start(c, PID_OP_START);
    CHECK(FFB_Calculate(0, 0) > 0);
    g_now += 250;
    CHECK(FFB_Calculate(0, 0) == 0);

    /* 11. Ramp and sawtooth (types a game may create at start-up) */
    g_now = 20000; FFB_Init();
    uint8_t rp = create_effect(PID_ET_RAMP); CHECK(rp == 1);
    set_effect(rp, PID_ET_RAMP, 1000, 255);
    PID_SetRamp_t rr = { REPORT_ID_SET_RAMP, rp, -4000, 4000 }; send(&rr, sizeof rr);
    start(rp, PID_OP_START);
    int32_t r0 = FFB_Calculate(0, 0); g_now += 500; int32_t r1 = FFB_Calculate(0, 0); g_now += 499; int32_t r2 = FFB_Calculate(0, 0);
    printf("ramp: t=0 -> %d, t=500 -> %d, t=999 -> %d\n", r0, r1, r2);
    CHECK(r0 < 0 && r2 > 0 && r0 < r1 && r1 <= r2);
    FFB_Init();
    uint8_t sw = create_effect(PID_ET_SAW_UP); CHECK(sw == 1);
    set_effect(sw, PID_ET_SAW_UP, PID_DURATION_INFINITE, 255);
    PID_SetPeriodic_t sp2 = { REPORT_ID_SET_PERIODIC, sw, 5000, 0, 0, 1000 }; send(&sp2, sizeof sp2);
    g_now = 30000; start(sw, PID_OP_START);
    int32_t s0 = FFB_Calculate(0, 0); g_now += 900; int32_t s1 = FFB_Calculate(0, 0);
    printf("sawtooth up: start -> %d, late -> %d\n", s0, s1);
    CHECK(s0 < 0 && s1 > 0);
    for (int ty = PID_ET_CONSTANT; ty <= PID_ET_FRICTION; ty++) { FFB_Init(); CHECK(create_effect((uint8_t)ty) == 1); }

    printf(fails ? "\n%d CHECK(S) FAILED\n" : "\nALL ENGINE CHECKS PASSED\n", fails);
    return fails != 0;
}
