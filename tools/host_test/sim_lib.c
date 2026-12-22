/* Shared library wrapper around the firmware's FFB engine, used by tools/host_test/pid_host_sim.py */
#include <string.h>
#include "ffb_engine.h"
#include "usb_hid_desc.h"
#include "config.h"

WheelConfig_t g_cfg;
static uint32_t s_now = 1000;
uint32_t HAL_GetTick(void) { return s_now; }

void sim_init(void)                 { memset(&g_cfg, 0, sizeof g_cfg); g_cfg.ffb_strength = 100; g_cfg.spring_gain = 100;
                                      g_cfg.damper_gain = 100; g_cfg.friction_gain = 100; g_cfg.inertia_gain = 100;
                                      s_now = 1000; g_ffb_enabled = 1; g_ffb_device_gain = 255; FFB_Init(); }
void sim_set_tick(uint32_t t)       { s_now = t; }
void sim_process(const uint8_t *d, uint16_t len)  { uint8_t tmp[64]; memset(tmp, 0, sizeof tmp);
                                      memcpy(tmp, d, len > 64 ? 64 : len); FFB_ProcessReport(tmp[0], tmp, len); }
int  sim_get_feature(uint8_t id, uint8_t *out)  {
    if (id == REPORT_ID_BLOCK_LOAD) { PID_BlockLoad_t b; FFB_GetBlockLoadReport(&b); memcpy(out, &b, sizeof b); return (int)sizeof b; }
    if (id == REPORT_ID_PID_POOL)   { PID_PoolReport_t p; FFB_GetPidPoolReport(&p);  memcpy(out, &p, sizeof p); return (int)sizeof p; }
    return -1; }
int  sim_get_state(uint8_t *out)    { PID_State_t s; FFB_GetPidStateReport(&s); memcpy(out, &s, sizeof s); return (int)sizeof s; }
int32_t sim_calc(float angle, float vel) { return FFB_Calculate(angle, vel); }
