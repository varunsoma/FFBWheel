#ifndef USB_HID_DESC_H
#define USB_HID_DESC_H

#include <stdint.h>
#include "usb_hid_desc_size.h"   /* HID_REPORT_DESC_SIZE - generated together with usb_hid_desc.c */

/* ── Report IDs ──────────────────────────────────────────────────────────── */
#define REPORT_ID_INPUT          0x01  /* Gamepad axes + buttons (IN)        */
#define REPORT_ID_SET_EFFECT     0x02  /* PID Set Effect (OUT)               */
#define REPORT_ID_SET_ENVELOPE   0x03  /* PID Set Envelope (OUT)             */
#define REPORT_ID_SET_CONDITION  0x04  /* PID Set Condition (OUT)            */
#define REPORT_ID_SET_PERIODIC   0x05  /* PID Set Periodic (OUT)             */
#define REPORT_ID_SET_CONSTANT   0x06  /* PID Set Constant Force (OUT)       */
#define REPORT_ID_OPERATION      0x07  /* PID Effect Operation (OUT)         */
#define REPORT_ID_DEVICE_CTRL    0x08  /* PID Device Control (OUT)           */
#define REPORT_ID_DEVICE_GAIN    0x09  /* PID Device Gain (OUT)              */
#define REPORT_ID_CREATE_EFFECT  0x0A  /* PID Create New Effect (FEATURE)    */
#define REPORT_ID_BLOCK_LOAD     0x0B  /* PID Block Load Report (FEATURE IN) */
#define REPORT_ID_PID_STATE      0x0C  /* PID State Report (IN)              */
#define REPORT_ID_PID_POOL       0x0D  /* PID Pool Report (FEATURE IN)       */
#define REPORT_ID_BLOCK_FREE     0x0E  /* PID Block Free (OUT)               */
#define REPORT_ID_SET_RAMP       0x0F  /* PID Set Ramp Force (OUT)           */

/* ── "Array" selector values ─────────────────────────────────────────────────
 * HID array fields carry the 1-based POSITION of the chosen usage in the
 * descriptor's usage list (see usb_hid_desc.c), not the usage code itself.   */
#define PID_ET_CONSTANT   1
#define PID_ET_RAMP       2
#define PID_ET_SQUARE     3
#define PID_ET_SINE       4
#define PID_ET_TRIANGLE   5
#define PID_ET_SAW_UP     6
#define PID_ET_SAW_DOWN   7
#define PID_ET_SPRING     8
#define PID_ET_DAMPER     9
#define PID_ET_INERTIA   10
#define PID_ET_FRICTION  11

#define PID_OP_START       1
#define PID_OP_START_SOLO  2
#define PID_OP_STOP        3

#define PID_DC_ENABLE_ACTUATORS   1
#define PID_DC_DISABLE_ACTUATORS  2
#define PID_DC_STOP_ALL_EFFECTS   3
#define PID_DC_DEVICE_RESET       4
#define PID_DC_DEVICE_PAUSE       5
#define PID_DC_DEVICE_CONTINUE    6

#define PID_LOAD_SUCCESS  1
#define PID_LOAD_FULL     2
#define PID_LOAD_ERROR    3

/* Durations/periods use 1 ms units; this value (the descriptor's logical maximum) means "infinite". */
#define PID_DURATION_INFINITE  0x7FFFU

/* ── Input Report (sent to PC) ───────────────────────────────────────────── */
typedef struct __attribute__((packed)) {
    uint8_t  report_id;     /* always REPORT_ID_INPUT                        */
    int16_t  steering;      /* -32767 to +32767                              */
    int16_t  throttle;      /* 0 to +32767 (0 = released)                    */
    int16_t  brake;         /* 0 to +32767 (0 = released)                    */
    int16_t  clutch;        /* 0 to +32767 (0 = released)                    */
    uint8_t  buttons;       /* bit 0-7 = button 1-8                         */
    uint8_t  gear;          /* 0=N 1-6=gears 7=R                            */
} HID_InputReport_t;

/* PID State Report (input, REPORT_ID_PID_STATE) */
typedef struct __attribute__((packed)) {
    uint8_t  report_id;
    uint8_t  flags;         /* bit0 paused, bit1 actuators enabled, bit2 safety switch,
                               bit3 actuator override, bit4 actuator power          */
    uint8_t  playing_ebi;   /* bit0 effect playing, bits1..7 effect block index     */
} PID_State_t;

/* ── PID Feature Reports (EP0 control transfers) ─────────────────────────── */
typedef struct __attribute__((packed)) {
    uint8_t  report_id;     /* REPORT_ID_CREATE_EFFECT (0x0A)               */
    uint8_t  effect_type;   /* PID_ET_* (position in the effect type list)   */
    uint16_t byte_count;    /* 10 bits used: parameter block size            */
} PID_CreateEffectFeature_t;

/* Block load response (read back by the PC after Create New Effect) */
typedef struct __attribute__((packed)) {
    uint8_t  report_id;          /* REPORT_ID_BLOCK_LOAD (0x0B)             */
    uint8_t  effect_block_index; /* 1..FFB_MAX_EFFECTS, 0 if failed          */
    uint8_t  load_status;        /* PID_LOAD_SUCCESS / FULL / ERROR           */
    uint16_t ram_pool_avail;     /* Free effect slots                         */
} PID_BlockLoad_t;

/* PID Pool feature report (IN feature 0x0D) */
typedef struct __attribute__((packed)) {
    uint8_t  report_id;          /* REPORT_ID_PID_POOL (0x0D)               */
    uint16_t ram_pool_size;      /* Total pool capacity                       */
    uint8_t  max_simultaneous;   /* Max simultaneous effects                  */
    uint8_t  memory_management;  /* bit0: device managed pool, bit1: shared parameter blocks */
} PID_PoolReport_t;

/* ── PID Out Reports (received from PC / game) ───────────────────────────── */
typedef struct __attribute__((packed)) {
    uint8_t  report_id;
    uint8_t  effect_block_index;   /* 1-based slot number                   */
    uint8_t  effect_type;          /* PID_ET_* position                     */
    uint16_t duration;             /* ms, >= PID_DURATION_INFINITE = infinite */
    uint16_t trigger_repeat_int;   /* ms                                    */
    uint16_t sample_period;        /* ms                                    */
    uint8_t  gain;                 /* 0..255                                */
    uint8_t  trigger_button;
    uint8_t  axes_dir_enable;      /* bit0 X enable, bit1 Y enable, bit2 direction enable */
    uint8_t  direction[2];         /* 0..255 = 0..360 deg, per axis         */
    uint16_t type_specific_offset[2]; /* parameter block offsets (unused: device managed pool) */
} PID_SetEffect_t;

typedef struct __attribute__((packed)) {
    uint8_t  report_id;
    uint8_t  effect_block_index;
    uint16_t attack_level;         /* 0..10000                              */
    uint16_t fade_level;           /* 0..10000                              */
    uint32_t attack_time;          /* ms                                    */
    uint32_t fade_time;            /* ms                                    */
} PID_SetEnvelope_t;

typedef struct __attribute__((packed)) {
    uint8_t  report_id;
    uint8_t  effect_block_index;
    uint8_t  block_offsets;        /* bits0-3 parameter block offset (axis), bits4-7 type specific offsets */
    int16_t  cp_offset;            /* -10000..10000                         */
    int16_t  positive_coeff;       /* -10000..10000                         */
    int16_t  negative_coeff;       /* -10000..10000                         */
    uint16_t positive_saturation;  /* 0..10000                              */
    uint16_t negative_saturation;  /* 0..10000                              */
    uint16_t dead_band;            /* 0..10000                              */
} PID_SetCondition_t;

typedef struct __attribute__((packed)) {
    uint8_t  report_id;
    uint8_t  effect_block_index;
    uint16_t magnitude;            /* 0..10000                              */
    int16_t  offset;               /* -10000..10000                         */
    uint16_t phase;                /* 0..35999 (0.01 deg)                   */
    uint32_t period;               /* ms                                    */
} PID_SetPeriodic_t;

typedef struct __attribute__((packed)) {
    uint8_t  report_id;
    uint8_t  effect_block_index;
    int16_t  magnitude;            /* -10000..10000                         */
} PID_SetConstant_t;

typedef struct __attribute__((packed)) {
    uint8_t  report_id;
    uint8_t  effect_block_index;
    int16_t  ramp_start;           /* -10000..10000                         */
    int16_t  ramp_end;             /* -10000..10000                         */
} PID_SetRamp_t;

typedef struct __attribute__((packed)) {
    uint8_t  report_id;
    uint8_t  effect_block_index;
    uint8_t  operation;            /* PID_OP_*                              */
    uint8_t  loop_count;
} PID_EffectOperation_t;

typedef struct __attribute__((packed)) {
    uint8_t  report_id;
    uint8_t  control;              /* PID_DC_*                              */
} PID_DeviceControl_t;

typedef struct __attribute__((packed)) {
    uint8_t  report_id;
    uint8_t  gain;                 /* 0..255                                */
} PID_DeviceGain_t;

typedef struct __attribute__((packed)) {
    uint8_t  report_id;
    uint8_t  effect_block_index;
} PID_BlockFree_t;

/* The structs above MUST match the report sizes declared in usb_hid_desc.c
   (byte counts include the report ID). */
_Static_assert(sizeof(HID_InputReport_t)          == 11, "input report size");
_Static_assert(sizeof(PID_State_t)                ==  3, "PID state size");
_Static_assert(sizeof(PID_CreateEffectFeature_t)  ==  4, "create effect size");
_Static_assert(sizeof(PID_BlockLoad_t)            ==  5, "block load size");
_Static_assert(sizeof(PID_PoolReport_t)           ==  5, "pool report size");
_Static_assert(sizeof(PID_SetEffect_t)            == 18, "set effect size");
_Static_assert(sizeof(PID_SetEnvelope_t)          == 14, "set envelope size");
_Static_assert(sizeof(PID_SetCondition_t)         == 15, "set condition size");
_Static_assert(sizeof(PID_SetPeriodic_t)          == 12, "set periodic size");
_Static_assert(sizeof(PID_SetConstant_t)          ==  4, "set constant size");
_Static_assert(sizeof(PID_SetRamp_t)              ==  6, "set ramp size");
_Static_assert(sizeof(PID_EffectOperation_t)      ==  4, "effect operation size");
_Static_assert(sizeof(PID_DeviceControl_t)        ==  2, "device control size");
_Static_assert(sizeof(PID_DeviceGain_t)           ==  2, "device gain size");
_Static_assert(sizeof(PID_BlockFree_t)            ==  2, "block free size");

/* ── HID report descriptor (usb_hid_desc.c) ──────────────────────────────── */
extern const uint8_t  HID_ReportDescriptor[];
extern const uint16_t HID_ReportDescriptorSize;

#endif /* USB_HID_DESC_H */
