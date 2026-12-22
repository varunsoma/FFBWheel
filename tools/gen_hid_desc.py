#!/usr/bin/env python3
"""Generates Core/Src/usb_hid_desc.c : joystick + standard USB PID (force feedback) report descriptor."""
import struct, sys

D = []   # (bytes, comment)
def _s(v):
    if -128 <= v <= 127: return struct.pack('<b', v)
    if -32768 <= v <= 32767: return struct.pack('<h', v)
    return struct.pack('<i', v)
def _u(v):
    if v <= 0xFF: return bytes([v])
    if v <= 0xFFFF: return struct.pack('<H', v)
    return struct.pack('<I', v)
def item(tag, data, c=''):
    n = {0:0,1:1,2:2,4:3}[len(data)]
    D.append((bytes([tag | n]) + data, c))
def UP(v,c=''):   item(0x04, _u(v), c or f'Usage Page (0x{v:02X})')
def U(v,c=''):    item(0x08, _u(v) if v <= 0xFFFF else struct.pack('<I', v), c or f'Usage (0x{v:02X})')
def ORD(n):       item(0x08, struct.pack('<I', (0x0A << 16) | n), f'Usage (Ordinal {n})')
def UMIN(v):      item(0x18, _u(v), f'Usage Minimum ({v})')
def UMAX(v):      item(0x28, _u(v), f'Usage Maximum ({v})')
def LMIN(v):      item(0x14, _s(v), f'Logical Minimum ({v})')
def LMAX(v):      item(0x24, _s(v), f'Logical Maximum ({v})')
def PMIN(v):      item(0x34, _s(v), f'Physical Minimum ({v})')
def PMAX(v):      item(0x44, _s(v), f'Physical Maximum ({v})')
def UNIT(v):      item(0x64, _u(v) if v else b'\x00', f'Unit (0x{v:X})')
def EXP(v):       item(0x54, struct.pack('<b', v), f'Unit Exponent ({v})')
def RSIZE(v):     item(0x74, _u(v), f'Report Size ({v})')
def RCNT(v):      item(0x94, _u(v), f'Report Count ({v})')
def RID(v):       item(0x84, _u(v), f'Report ID ({v})')
def IN(v):        item(0x80, bytes([v]), f'Input (0x{v:02X})')
def OUT(v):       item(0x90, bytes([v]), f'Output (0x{v:02X})')
def FEAT(v):      item(0xB0, bytes([v]), f'Feature (0x{v:02X})')
def COLL(v,c=''): item(0xA0, bytes([v]), c or f'Collection (0x{v:02X})')
def END(c=''):    D.append((b'\xC0', c or 'End Collection'))
def comment(c):   D.append((b'', c))

def range_(lo, hi, size, count=1, plo=None, phi=None, phys=True):
    """Logical range + physical range (DirectInput needs explicit physical ranges on PID fields)."""
    LMIN(lo); LMAX(hi)
    if phys:
        PMIN(lo if plo is None else plo); PMAX(hi if phi is None else phi)
    RSIZE(size); RCNT(count)

TIME_MS = lambda: (UNIT(0x1003), EXP(-3))
NO_UNIT = lambda: (EXP(0), UNIT(0))

EFFECT_TYPES = [(0x26,'ET Constant Force'),(0x27,'ET Ramp'),(0x30,'ET Square'),(0x31,'ET Sine'),(0x32,'ET Triangle'),
                (0x33,'ET Sawtooth Up'),(0x34,'ET Sawtooth Down'),
                (0x40,'ET Spring'),(0x41,'ET Damper'),(0x42,'ET Inertia'),(0x43,'ET Friction')]
def effect_type_field(kind):
    U(0x25,'Usage (Effect Type)')
    COLL(0x02)
    for u,n in EFFECT_TYPES: U(u,f'Usage ({n})')
    range_(1, len(EFFECT_TYPES), 8, 1)
    kind(0x00)
    END()

def ebi(kind, lo=1, size=8):
    U(0x22,'Usage (Effect Block Index)')
    range_(lo, 8, size, 1)
    kind(0x02)

# ───────────────────────────── joystick input (report 1) ─────────────────────────────
comment('INPUT REPORT (ID 0x01): steering, throttle, brake, clutch, 8 buttons, gear')
UP(0x01,'Usage Page (Generic Desktop)'); U(0x04,'Usage (Joystick)'); COLL(0x01,'Collection (Application)')
RID(1)
U(0x30,'Usage (X) steering');   range_(-32767,32767,16,phys=False); IN(0x02)
U(0x31,'Usage (Y) throttle');   range_(0,32767,16,phys=False);      IN(0x02)
U(0x32,'Usage (Z) brake');      range_(0,32767,16,phys=False);      IN(0x02)
U(0x33,'Usage (Rx) clutch');    range_(0,32767,16,phys=False);      IN(0x02)
UP(0x09,'Usage Page (Button)'); UMIN(1); UMAX(8); range_(0,1,1,8,phys=False); IN(0x02)
UP(0x01,'Usage Page (Generic Desktop)'); U(0x39,'Usage (Hat switch) - used for gear'); range_(0,7,8,1,phys=False); IN(0x42)

# ───────────────────────────── PID (modelled on the vJoy descriptor, which DirectInput accepts) ─────────────────────────────
UP(0x0F,'Usage Page (Physical Interface Device)')

comment('PID State Report (INPUT, ID 0x0C)')
U(0x92,'Usage (PID State Report)'); COLL(0x02); RID(0x0C)
U(0x9F); U(0xA0); U(0xA4); U(0xA5); U(0xA6)
range_(0,1,1,5); IN(0x02)
RCNT(3); IN(0x03)
U(0x94,'Usage (Effect Playing)'); range_(0,1,1,1); IN(0x02)
ebi(IN, size=7)
END()

comment('Set Effect Report (OUTPUT, ID 0x02)')
U(0x21,'Usage (Set Effect Report)'); COLL(0x02); RID(0x02)
ebi(OUT)
effect_type_field(OUT)
U(0x50,'Usage (Duration)'); U(0x54,'Usage (Trigger Repeat Interval)'); U(0x51,'Usage (Sample Period)')
TIME_MS(); range_(0,32767,16,3); OUT(0x02); NO_UNIT()
U(0x52,'Usage (Gain)'); range_(0,255,8,1,0,10000); OUT(0x02)
U(0x53,'Usage (Trigger Button)'); range_(1,8,8,1); OUT(0x02)
U(0x55,'Usage (Axes Enable)'); COLL(0x02)
UP(0x01); U(0x30,'Usage (X)'); U(0x31,'Usage (Y)'); LMIN(0); LMAX(1); RSIZE(1); RCNT(2); OUT(0x02)
END()
UP(0x0F); U(0x56,'Usage (Direction Enable)'); RCNT(1); OUT(0x02)
RCNT(5); OUT(0x03)
U(0x57,'Usage (Direction)'); COLL(0x02)
ORD(1); ORD(2)
UNIT(0x14); EXP(-2); range_(0,255,8,2,0,36000); OUT(0x02); NO_UNIT()
END()
UP(0x0F); U(0x58,'Usage (Type Specific Block Offset)'); COLL(0x02)
ORD(1); ORD(2)
range_(0,32765,16,2); OUT(0x02)
END()
END()

comment('Set Envelope Report (OUTPUT, ID 0x03)')
U(0x5A,'Usage (Set Envelope Report)'); COLL(0x02); RID(0x03)
ebi(OUT)
U(0x5B,'Usage (Attack Level)'); U(0x5D,'Usage (Fade Level)'); range_(0,10000,16,2); OUT(0x02)
U(0x5C,'Usage (Attack Time)'); U(0x5E,'Usage (Fade Time)')
TIME_MS(); range_(0,32767,32,2); OUT(0x02); NO_UNIT()
END()

comment('Set Condition Report (OUTPUT, ID 0x04)')
U(0x5F,'Usage (Set Condition Report)'); COLL(0x02); RID(0x04)
ebi(OUT)
U(0x23,'Usage (Parameter Block Offset)'); range_(0,3,4,1); OUT(0x02)
U(0x58,'Usage (Type Specific Block Offset)'); COLL(0x02); ORD(1); ORD(2); range_(0,3,2,2); OUT(0x02); END()
U(0x60,'Usage (CP Offset)'); range_(-10000,10000,16,1); OUT(0x02)
U(0x61,'Usage (Positive Coefficient)'); U(0x62,'Usage (Negative Coefficient)'); range_(-10000,10000,16,2); OUT(0x02)
U(0x63,'Usage (Positive Saturation)'); U(0x64,'Usage (Negative Saturation)'); range_(0,10000,16,2); OUT(0x02)
U(0x65,'Usage (Dead Band)'); range_(0,10000,16,1); OUT(0x02)
END()

comment('Set Periodic Report (OUTPUT, ID 0x05)')
U(0x6E,'Usage (Set Periodic Report)'); COLL(0x02); RID(0x05)
ebi(OUT)
U(0x70,'Usage (Magnitude)'); range_(0,10000,16,1); OUT(0x02)
U(0x6F,'Usage (Offset)'); range_(-10000,10000,16,1); OUT(0x02)
U(0x71,'Usage (Phase)'); UNIT(0x14); EXP(-2); range_(0,35999,16,1); OUT(0x02); NO_UNIT()
U(0x72,'Usage (Period)'); TIME_MS(); range_(0,32767,32,1); OUT(0x02); NO_UNIT()
END()

comment('Set Constant Force Report (OUTPUT, ID 0x06)')
U(0x73,'Usage (Set Constant Force Report)'); COLL(0x02); RID(0x06)
ebi(OUT)
U(0x70,'Usage (Magnitude)'); range_(-10000,10000,16,1); OUT(0x02)
END()

comment('Set Ramp Force Report (OUTPUT, ID 0x0F)')
U(0x74,'Usage (Set Ramp Force Report)'); COLL(0x02); RID(0x0F)
ebi(OUT)
U(0x75,'Usage (Ramp Start)'); U(0x76,'Usage (Ramp End)'); range_(-10000,10000,16,2); OUT(0x02)
END()

comment('Effect Operation Report (OUTPUT, ID 0x07)')
U(0x77,'Usage (Effect Operation Report)'); COLL(0x02); RID(0x07)
ebi(OUT)
U(0x78,'Usage (Effect Operation)'); COLL(0x02)
U(0x79,'Usage (Op Effect Start)'); U(0x7A,'Usage (Op Effect Start Solo)'); U(0x7B,'Usage (Op Effect Stop)')
LMIN(1); LMAX(3); RSIZE(8); RCNT(1); OUT(0x00)
END()
U(0x7C,'Usage (Loop Count)'); range_(0,255,8,1); OUT(0x02)
END()

comment('PID Block Free Report (OUTPUT, ID 0x0E)')
U(0x90,'Usage (PID Block Free Report)'); COLL(0x02); RID(0x0E)
ebi(OUT)
END()

comment('PID Device Control (OUTPUT, ID 0x08)')
U(0x96,'Usage (PID Device Control)'); COLL(0x02); RID(0x08)
U(0x97,'Usage (DC Enable Actuators)'); U(0x98,'Usage (DC Disable Actuators)'); U(0x99,'Usage (DC Stop All Effects)')
U(0x9A,'Usage (DC Device Reset)'); U(0x9B,'Usage (DC Device Pause)'); U(0x9C,'Usage (DC Device Continue)')
LMIN(1); LMAX(6); PMIN(1); PMAX(6); RSIZE(8); RCNT(1); OUT(0x00)
END()

comment('Device Gain Report (OUTPUT, ID 0x09)')
U(0x7D,'Usage (Device Gain Report)'); COLL(0x02); RID(0x09)
U(0x7E,'Usage (Device Gain)'); range_(0,255,8,1,0,10000); OUT(0x02)
END()

comment('Create New Effect Report (FEATURE, ID 0x0A)')
U(0xAB,'Usage (Create New Effect Report)'); COLL(0x02); RID(0x0A)
effect_type_field(FEAT)
UP(0x01,'Usage Page (Generic Desktop) - Byte Count lives here'); U(0x3B,'Usage (Byte Count)'); range_(0,511,10,1); FEAT(0x02)
RSIZE(6); FEAT(0x01)
END()

comment('PID Block Load Report (FEATURE, ID 0x0B)')
UP(0x0F); U(0x89,'Usage (PID Block Load Report)'); COLL(0x02); RID(0x0B)
ebi(FEAT)
U(0x8B,'Usage (Block Load Status)'); COLL(0x02)
U(0x8C,'Usage (Block Load Success)'); U(0x8D,'Usage (Block Load Full)'); U(0x8E,'Usage (Block Load Error)')
range_(1,3,8,1); FEAT(0x00)
END()
U(0xAC,'Usage (RAM Pool Available)'); range_(0,65535,16,1); FEAT(0x00)
END()

comment('PID Pool Report (FEATURE, ID 0x0D)')
U(0x7F,'Usage (PID Pool Report)'); COLL(0x02); RID(0x0D)
U(0x80,'Usage (RAM Pool Size)'); range_(0,65535,16,1); FEAT(0x02)
U(0x83,'Usage (Simultaneous Effects Max)'); range_(0,255,8,1); FEAT(0x02)
U(0xA9,'Usage (Device Managed Pool)'); U(0xAA,'Usage (Shared Parameter Blocks)'); range_(0,1,1,2); FEAT(0x02)
RSIZE(6); RCNT(1); FEAT(0x03)
END()

END('End Collection (Application)')

RAW = b''.join(b for b,_ in D)

def emit_c():
    out = []
    out.append('''#include "usb_hid_desc.h"

/*
 * USB HID Report Descriptor: joystick/steering wheel + standard USB PID
 * (Physical Interface Device) force feedback, as required by Windows DirectInput.
 *
 * GENERATED by tools/gen_hid_desc.py - edit the generator, not this file.
 *  Regenerate with:  python3 tools/gen_hid_desc.py .   (run from the repository root)
 *
 * Notes that matter for the firmware:
 *  - "Array" fields (Effect Type, Effect Operation, Device Control, Block Load Status) carry the
 *    1-based POSITION of the selected usage in the list below, NOT the usage code itself.
 *      Effect Type : 1=Constant 2=Ramp 3=Square 4=Sine 5=Triangle 6=SawUp 7=SawDown 8=Spring 9=Damper 10=Inertia 11=Friction
 *      Effect Op   : 1=Start 2=Start Solo 3=Stop
 *      Device Ctrl : 1=Enable 2=Disable 3=Stop All 4=Reset 5=Pause 6=Continue
 *      Block Load  : 1=Success 2=Full 3=Error
 *  - Report layouts must match the structs in usb_hid_desc.h (checked by _Static_asserts there).
 */
const uint8_t HID_ReportDescriptor[] = {''')
    for b,c in D:
        if not b:
            out.append(f'\n    /* ── {c} ── */')
            continue
        hexs = ', '.join(f'0x{x:02X}' for x in b) + ','
        out.append(f'    {hexs:<44}/* {c} */')
    out.append('};\n')
    out.append('/* HID_REPORT_DESC_SIZE comes from usb_hid_desc_size.h (generated together with this file).\n   If the two ever disagree the build stops here instead of sending a wrong length to Windows. */')
    out.append('_Static_assert(sizeof(HID_ReportDescriptor) == HID_REPORT_DESC_SIZE,\n               "HID report descriptor length does not match HID_REPORT_DESC_SIZE - rerun tools/gen_hid_desc.py");\n')
    out.append('const uint16_t HID_ReportDescriptorSize = (uint16_t)sizeof(HID_ReportDescriptor);\n')
    return '\n'.join(out)

if __name__ == '__main__':
    import os
    root = sys.argv[1] if len(sys.argv) > 1 else '.'
    with open(os.path.join(root, 'Core', 'Src', 'usb_hid_desc.c'), 'w') as f: f.write(emit_c())
    with open(os.path.join(root, 'Core', 'Inc', 'usb_hid_desc_size.h'), 'w') as f:
        f.write('/* GENERATED by tools/gen_hid_desc.py - do not edit. */\n#ifndef USB_HID_DESC_SIZE_H\n#define USB_HID_DESC_SIZE_H\n\n'
                '#define HID_REPORT_DESC_SIZE  %dU   /* bytes in HID_ReportDescriptor */\n\n#endif\n' % len(RAW))
    if len(sys.argv) > 2:
        open(sys.argv[2], 'wb').write(RAW)
    print('descriptor bytes:', len(RAW), file=sys.stderr)
