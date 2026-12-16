#include "config.h"
#include "motor.h"
#include "failsafe.h"
#include "stm32f4xx_hal.h"
#include <string.h>

#define STEER_MIN_SPAN  128U   /* smallest believable min..max span, in ADC counts */

WheelConfig_t g_cfg;

static uint8_t Config_IsValid(const WheelConfig_t *cfg)
{
    if (cfg == NULL) return 0;
    if (cfg->magic != CONFIG_MAGIC) return 0;
    if (cfg->wheel_range == 0 || cfg->wheel_range == 0xFFFF || cfg->wheel_range > 2160) return 0;
    if (cfg->ffb_strength > 200) return 0;
    /* The gain fields are uint8_t, so range checks above 255 can never trigger;
       the magic number already rejects erased (0xFF) flash. */
    return 1;
}

static void Config_Sanitize(WheelConfig_t *cfg)
{
    if (cfg->wheel_range < 90 || cfg->wheel_range > 1440) {
        cfg->wheel_range = DEFAULT_WHEEL_RANGE;
    }
    if (cfg->ffb_strength > 150) {
        cfg->ffb_strength = DEFAULT_FFB_STRENGTH;
    }
    if (cfg->max_torque == 0 || cfg->max_torque > 100) {
        cfg->max_torque = DEFAULT_MAX_TORQUE;
    }

    /* Steering calibration must be an ordered range (min < centre < max) with a usable span.
       Otherwise the angle calculation saturates: e.g. min=2048, centre=2033, max=2062 pins the
       angle at a fixed value no matter how far the wheel really turned. Fall back to the
       full ADC range if the stored values are unusable. */
    if (cfg->steer_max > ADC_MAX ||
        !(cfg->steer_min < cfg->steer_center && cfg->steer_center < cfg->steer_max) ||
        (uint16_t)(cfg->steer_max - cfg->steer_min) < STEER_MIN_SPAN) {
        cfg->steer_min    = 0;
        cfg->steer_center = ADC_MAX / 2;
        cfg->steer_max    = ADC_MAX;
    }
}

/* ── Factory defaults ────────────────────────────────────────────────────── */
void Config_Defaults(void)
{
    memset(&g_cfg, 0, sizeof(WheelConfig_t));
    g_cfg.magic           = CONFIG_MAGIC;

    /* Wheel */
    g_cfg.wheel_range     = DEFAULT_WHEEL_RANGE;
    g_cfg.pulley_ratio    = DEFAULT_PULLEY_RATIO;
    g_cfg.pot_degrees     = DEFAULT_POT_DEGREES;
    g_cfg.steer_invert    = 0;
    g_cfg.steer_center    = ADC_MAX / 2;
    g_cfg.steer_min       = 0;
    g_cfg.steer_max       = ADC_MAX;

    /* Input source */
    g_cfg.input_mode      = INPUT_MODE_POT;
    g_cfg.encoder_ppr     = DEFAULT_ENCODER_PPR;

    /* FFB */
    g_cfg.ffb_strength    = DEFAULT_FFB_STRENGTH;
    g_cfg.spring_gain     = DEFAULT_SPRING_GAIN;
    g_cfg.damper_gain     = DEFAULT_DAMPER_GAIN;
    g_cfg.friction_gain   = DEFAULT_FRICTION_GAIN;
    g_cfg.inertia_gain    = DEFAULT_INERTIA_GAIN;
    g_cfg.max_torque      = DEFAULT_MAX_TORQUE;

    /* Advanced FFB */
    g_cfg.filter_strength   = DEFAULT_FILTER_STRENGTH;
    g_cfg.bumpstop_strength = DEFAULT_BUMPSTOP_STRENGTH;
    g_cfg.center_spring     = DEFAULT_CENTER_SPRING;
    g_cfg.torque_smooth     = DEFAULT_TORQUE_SMOOTH;

    /* Misc */
    g_cfg.center_deadzone = DEFAULT_CENTER_DEADZONE;

    /* Pedals */
    g_cfg.thr_min    = 0;   g_cfg.thr_max    = ADC_MAX;
    g_cfg.brake_min  = 0;   g_cfg.brake_max  = ADC_MAX;
    g_cfg.clutch_min = 0;   g_cfg.clutch_max = ADC_MAX;
    g_cfg.thr_curve    = 1;   /* linear */
    g_cfg.brake_curve  = 2;   /* square for brake feel */
    g_cfg.clutch_curve = 1;

    /* Default 5-point curves: linear (0,25,50,75,100) */
    for (uint8_t i = 0; i < CURVE_POINTS; i++) {
        uint8_t v = (uint8_t)(i * 25);
        g_cfg.thr_pts[i]    = v;
        g_cfg.brake_pts[i]  = v;
        g_cfg.clutch_pts[i] = v;
    }

    /* Shifter */
    g_cfg.shft_x_left  = 1365;
    g_cfg.shft_x_right = 2730;
    g_cfg.shft_y_fwd   = 2730;
    g_cfg.shft_y_rev   = 1365;
}

/* ── Load from flash ─────────────────────────────────────────────────────── */
void Config_Load(void)
{
    const WheelConfig_t *flash = (const WheelConfig_t *)CONFIG_FLASH_ADDR;

    if (Config_IsValid(flash)) {
        memcpy(&g_cfg, flash, sizeof(WheelConfig_t));
        Config_Sanitize(&g_cfg);
    } else {
        Config_Defaults();
    }
}

/* ── Save to flash ───────────────────────────────────────────────────────── */
uint8_t Config_Save(void)
{
    HAL_StatusTypeDef status;
    uint32_t words = (sizeof(WheelConfig_t) + 3U) / 4U;
    uint32_t staging[words];

    memset(staging, 0, sizeof(staging));
    memcpy(staging, &g_cfg, sizeof(WheelConfig_t));

    Motor_Stop();
    Failsafe_KickWDT();

    if (HAL_FLASH_Unlock() != HAL_OK) return 0;

    FLASH_EraseInitTypeDef erase = {0};
    erase.TypeErase    = FLASH_TYPEERASE_SECTORS;
    erase.VoltageRange = FLASH_VOLTAGE_RANGE_3;
    erase.Sector       = FLASH_SECTOR_7;
    erase.NbSectors    = 1;
    uint32_t sector_error = 0;
    status = HAL_FLASHEx_Erase(&erase, &sector_error);
    if (status != HAL_OK || sector_error != 0xFFFFFFFFU) {
        HAL_FLASH_Lock();
        return 0;
    }

    Failsafe_KickWDT();

    uint32_t addr = CONFIG_FLASH_ADDR;
    for (uint32_t i = 0; i < words; i++) {
        status = HAL_FLASH_Program(FLASH_TYPEPROGRAM_WORD, addr, staging[i]);
        if (status != HAL_OK) {
            HAL_FLASH_Lock();
            return 0;
        }
        addr += 4U;
    }

    HAL_FLASH_Lock();

    if (memcmp((const void *)CONFIG_FLASH_ADDR, &g_cfg, sizeof(WheelConfig_t)) != 0) {
        return 0;
    }

    return 1;
}
