#!/usr/bin/env python3
"""
Software model of how a Windows/DirectInput PID host drives a force-feedback HID device, run against the
firmware's real report descriptor and its real FFB engine (compiled as a shared library).

The report sequence follows Wine's dinput implementation (dlls/dinput/joystick_hid.c, which mirrors Windows) and
the exact effects Forza EmuWheel creates (ConstantForce, Sine, Spring, Damper - see EmuWheel FFB.cs).

Build the engine library and run (from the repository root):
  gcc -std=gnu11 -O1 -shared -fPIC -Itools/host_test/inc -ICore/Inc -IDrivers/CMSIS/Include \
      -IDrivers/CMSIS/Device/ST/STM32F4xx/Include -IDrivers/STM32F4xx_HAL_Driver/Inc \
      tools/host_test/sim_lib.c Core/Src/ffb_engine.c -lm -o /tmp/libffbsim.so
  python3 tools/host_test/pid_host_sim.py /tmp/libffbsim.so
"""
import ctypes, math, os, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..'))
import gen_hid_desc                       # provides RAW (the descriptor bytes)

PID, GD = 0x0F, 0x01

# ───────────────────────── descriptor parser ─────────────────────────
class Field:
    pass

def parse(raw):
    fields, colls, offs = [], [], {}
    g = dict(page=0, lmin=0, lmax=0, pmin=0, pmax=0, unit=0, exp=0, size=0, count=0, rid=None)
    usages, umin, umax = [], None, None
    p = 0
    while p < len(raw):
        h = raw[p]; sz = {0: 0, 1: 1, 2: 2, 3: 4}[h & 3]; t = h & 0xFC
        d = raw[p + 1:p + 1 + sz]; p += 1 + sz
        u = int.from_bytes(d, 'little'); s = int.from_bytes(d, 'little', signed=True) if sz else 0
        if   t == 0x04: g['page'] = u
        elif t == 0x14: g['lmin'] = s
        elif t == 0x24: g['lmax'] = s
        elif t == 0x34: g['pmin'] = s
        elif t == 0x44: g['pmax'] = s
        elif t == 0x64: g['unit'] = u
        elif t == 0x54: g['exp'] = s
        elif t == 0x74: g['size'] = u
        elif t == 0x94: g['count'] = u
        elif t == 0x84: g['rid'] = u
        elif t == 0x08: usages.append((g['page'], u) if sz < 4 else (u >> 16, u & 0xFFFF))
        elif t == 0x18: umin = (g['page'], u)
        elif t == 0x28: umax = u
        elif t == 0xA0: colls.append(usages[-1] if usages else None); usages = []
        elif t == 0xC0: colls.pop()
        elif t in (0x80, 0x90, 0xB0):
            rtype = {0x80: 'IN', 0x90: 'OUT', 0xB0: 'FEAT'}[t]
            if umin is not None: usages = [(umin[0], x) for x in range(umin[1], umax + 1)]
            f = Field()
            f.rid, f.rtype, f.flags = g['rid'], rtype, u
            f.const, f.var = bool(u & 1), bool(u & 2)
            f.size, f.count = g['size'], g['count']
            f.lmin, f.lmax, f.pmin, f.pmax, f.unit, f.exp = g['lmin'], g['lmax'], g['pmin'], g['pmax'], g['unit'], g['exp']
            f.usages, f.colls = list(usages), list(colls)
            key = (g['rid'], rtype); f.off = offs.get(key, 8)
            offs[key] = f.off + f.size * f.count
            fields.append(f); usages, umin, umax = [], None, None
        if t in (0x80, 0x90, 0xB0):
            pass
    assert not colls, 'unbalanced collections'
    lens = {}
    for (rid, rtype), bits in offs.items():
        lens[rtype] = max(lens.get(rtype, 0), (bits + 7) // 8)
    return fields, lens

FIELDS, LENS = parse(gen_hid_desc.RAW)

def find(rtype, usage, coll, page=PID, rid=None):
    for f in FIELDS:
        if f.rtype != rtype or f.const: continue
        if rid is not None and f.rid != rid: continue
        if coll is not None and (PID, coll) not in f.colls: continue
        for i, u in enumerate(f.usages):
            if u == (page, usage): return f, i
    raise KeyError(f'field usage 0x{usage:02X} in collection 0x{coll:02X} ({rtype}) not found in descriptor')

def tdiv(a, b): return int(a / b)          # C-style truncating division

def to_logical(v, f, phys=None):
    pmin, pmax = (f.pmin, f.pmax) if phys is None else phys
    if pmin or pmax:
        v = max(min(v, pmax), pmin)
        return f.lmin + tdiv((v - pmin) * (f.lmax - f.lmin), (pmax - pmin))
    return v

def put(buf, f, idx, value):
    bits = f.size
    pos = f.off + idx * bits
    value &= (1 << bits) - 1
    for b in range(bits):
        if (value >> b) & 1: buf[(pos + b) // 8] |= 1 << ((pos + b) % 8)

def get(buf, f, idx, signed=False):
    pos = f.off + idx * f.size; v = 0
    for b in range(f.size):
        if buf[(pos + b) // 8] >> ((pos + b) % 8) & 1: v |= 1 << b
    if signed and v >> (f.size - 1): v -= 1 << f.size
    return v

# ───────────────────────── engine library ─────────────────────────
lib = ctypes.CDLL(sys.argv[1] if len(sys.argv) > 1 else '/tmp/libffbsim.so')
lib.sim_calc.restype = ctypes.c_int32; lib.sim_calc.argtypes = [ctypes.c_float, ctypes.c_float]
lib.sim_set_tick.argtypes = [ctypes.c_uint32]
lib.sim_process.argtypes = [ctypes.c_char_p, ctypes.c_uint16]
lib.sim_get_feature.argtypes = [ctypes.c_uint8, ctypes.c_char_p]

fails = 0
def check(cond, msg):
    global fails
    print(('  PASS  ' if cond else '  FAIL  ') + msg)
    if not cond: fails += 1

class Host:
    """What the Windows PID stack does, in the order it does it."""
    def __init__(self, physical_mode):
        self.mode = physical_mode           # 'descriptor' or 'directinput' (DirectInput's native units, like Wine)
        lib.sim_init()
        self.now = 1000

    def phys(self, di_range):               # None -> use the descriptor's own physical range
        return None if self.mode == 'descriptor' else di_range

    def new_buf(self, rtype, rid):
        b = bytearray(LENS[rtype]); b[0] = rid; return b

    def send_out(self, buf):  lib.sim_process(bytes(buf), len(buf))      # WriteFile on the interrupt OUT pipe
    def send_feature(self, buf): lib.sim_process(bytes(buf), len(buf))   # HidD_SetFeature (control pipe)
    def get_feature(self, rid):
        out = ctypes.create_string_buffer(32)
        n = lib.sim_get_feature(rid, out); assert n > 0
        b = bytearray(LENS['FEAT']); b[:n] = out.raw[:n]; return b

    def tick(self, ms): self.now = ms; lib.sim_set_tick(ms)

    # --- Pool report (read first) ---
    def read_pool(self):
        rid = find('FEAT', 0x80, 0x7F)[0].rid
        b = self.get_feature(rid)
        f, _ = find('FEAT', 0x80, 0x7F); size = get(b, f, 0)
        f, _ = find('FEAT', 0x83, 0x7F); simul = get(b, f, 0)
        f, i = find('FEAT', 0xA9, 0x7F); managed = get(b, f, i)
        return size, simul, managed

    # --- Create New Effect + Block Load ---
    def create_effect(self, type_usage):
        f, idx = find('FEAT', type_usage, 0xAB)
        b = self.new_buf('FEAT', f.rid)
        put(b, f, 0, f.lmin + idx)
        self.send_feature(b)
        bl = self.get_feature(find('FEAT', 0xAC, 0x89)[0].rid)
        fe, _ = find('FEAT', 0x22, 0x89); ebi = get(bl, fe, 0)
        fs, _ = find('FEAT', 0x8C, 0x89)
        status = fs.usages[get(bl, fs, 0) - fs.lmin][1]
        return ebi, status

    def _ebi(self, buf, coll, ebi):
        f, _ = find('OUT', 0x22, coll); put(buf, f, 0, ebi)

    def type_specific_constant(self, ebi, magnitude):
        f, _ = find('OUT', 0x70, 0x73); b = self.new_buf('OUT', f.rid)
        self._ebi(b, 0x73, ebi); put(b, f, 0, to_logical(magnitude, f, self.phys((-10000, 10000)))); self.send_out(b)

    def type_specific_periodic(self, ebi, magnitude, offset, phase, period_us):
        fm, _ = find('OUT', 0x70, 0x6E); b = self.new_buf('OUT', fm.rid); self._ebi(b, 0x6E, ebi)
        put(b, fm, 0, to_logical(magnitude, fm, self.phys((0, 10000))))
        fo, _ = find('OUT', 0x6F, 0x6E); put(b, fo, 0, to_logical(offset, fo, self.phys((-10000, 10000))))
        fp, _ = find('OUT', 0x71, 0x6E); put(b, fp, 0, to_logical(phase, fp, self.phys((0, 35999))))
        fd, _ = find('OUT', 0x72, 0x6E); assert fd.exp == -3, 'period must be in ms'
        put(b, fd, 0, period_us // 1000); self.send_out(b)

    def type_specific_condition(self, ebi, axis, offset, pos, neg, possat, negsat, deadband):
        f, i0 = find('OUT', 0x60, 0x5F); b = self.new_buf('OUT', f.rid); self._ebi(b, 0x5F, ebi)
        fp, _ = find('OUT', 0x23, 0x5F); put(b, fp, 0, axis)
        sym = self.phys((-10000, 10000)); pos_ = self.phys((0, 10000))
        put(b, f, i0, to_logical(offset, f, sym))
        f1, i1 = find('OUT', 0x61, 0x5F); put(b, f1, i1, to_logical(pos, f1, sym))
        f2, i2 = find('OUT', 0x62, 0x5F); put(b, f2, i2, to_logical(neg, f2, sym))
        f3, i3 = find('OUT', 0x63, 0x5F); put(b, f3, i3, to_logical(possat, f3, pos_))
        f4, i4 = find('OUT', 0x64, 0x5F); put(b, f4, i4, to_logical(negsat, f4, pos_))
        f5, i5 = find('OUT', 0x65, 0x5F); put(b, f5, i5, to_logical(deadband, f5, pos_))
        self.send_out(b)

    def set_effect(self, ebi, type_usage, gain_di=10000):
        f, _ = find('OUT', 0x22, 0x21); b = self.new_buf('OUT', f.rid); put(b, f, 0, ebi)
        ft, it = find('OUT', type_usage, 0x21); put(b, ft, 0, ft.lmin + it)
        fd, _ = find('OUT', 0x50, 0x21); assert fd.exp == -3
        put(b, fd, 0, fd.pmin - 1)                      # INFINITE duration: DirectInput writes physical_min - 1
        fg, _ = find('OUT', 0x52, 0x21); put(b, fg, 0, to_logical(gain_di, fg, self.phys((0, 10000))))
        fa, ia = find('OUT', 0x30, 0x55, page=GD); put(b, fa, ia, 1)        # axes enable: X
        fe, _ = find('OUT', 0x56, 0x21); put(b, fe, 0, 1)                   # direction enable
        fr, ir = find('OUT', 0x01, 0x57, page=0x0A); put(b, fr, ir, to_logical(9000, fr, self.phys((0, 35900))))
        self.send_out(b)

    def operation(self, ebi, op_usage, loops=1):
        f, _ = find('OUT', 0x22, 0x77); b = self.new_buf('OUT', f.rid); put(b, f, 0, ebi)
        fo, io = find('OUT', op_usage, 0x78); put(b, fo, 0, fo.lmin + io)
        fl, _ = find('OUT', 0x7C, 0x77); put(b, fl, 0, loops); self.send_out(b)

    def device_control(self, usage):
        f, i = find('OUT', usage, 0x96); b = self.new_buf('OUT', f.rid); put(b, f, 0, f.lmin + i); self.send_out(b)

    def block_free(self, ebi):
        f, _ = find('OUT', 0x22, 0x90); b = self.new_buf('OUT', f.rid); put(b, f, 0, ebi); self.send_out(b)

    def device_gain(self, di):
        f, _ = find('OUT', 0x7E, 0x7D); b = self.new_buf('OUT', f.rid); put(b, f, 0, to_logical(di, f, self.phys((0, 10000)))); self.send_out(b)

    def torque(self, angle=0.0, vel=0.0): return lib.sim_calc(angle, vel)

def scenario(mode):
    print(f'\n=== scenario: physical ranges taken from the {mode} ===')
    h = Host(mode)
    size, simul, managed = h.read_pool()
    check(size >= 4 and simul >= 4 and managed == 1, f'Pool report: pool={size} simultaneous={simul} device-managed={managed} (Windows needs a device-managed pool with >=4 effects)')

    # EmuWheel's LoadEffects(): ConstantForce, Sine, Spring, Damper
    ids = {}
    for name, usage in (('Constant', 0x26), ('Sine', 0x31), ('Spring', 0x40), ('Damper', 0x41)):
        ebi, status = h.create_effect(usage)
        ok = status == 0x8C and ebi >= 1
        check(ok, f'Create {name}: block {ebi}, status usage 0x{status:02X} (0x8C = success)')
        ids[name] = ebi
    # initial download (EmuWheel passes zeroed type-specific parameters): type-specific report first, then Set Effect
    h.type_specific_constant(ids['Constant'], 0);  h.set_effect(ids['Constant'], 0x26)
    h.type_specific_periodic(ids['Sine'], 0, 0, 0, 0); h.set_effect(ids['Sine'], 0x31)
    h.type_specific_condition(ids['Spring'], 0, 0, 0, 0, 0, 0, 0); h.set_effect(ids['Spring'], 0x40)
    h.type_specific_condition(ids['Damper'], 0, 0, 0, 0, 0, 0, 0); h.set_effect(ids['Damper'], 0x41)
    check(h.torque() == 0, 'all four effects downloaded, nothing playing -> zero torque')

    # runtime: ConstantForce
    h.tick(2000); h.type_specific_constant(ids['Constant'], 4000); h.operation(ids['Constant'], 0x79)
    t1 = h.torque()
    h.type_specific_constant(ids['Constant'], -4000); t2 = h.torque()
    check(t1 > 0 and t2 < 0 and abs(t1) == abs(t2), f'ConstantForce +4000 -> {t1}, -4000 -> {t2} (sign follows magnitude)')
    h.operation(ids['Constant'], 0x7B); check(h.torque() == 0, 'ConstantForce stop -> zero torque')

    # runtime: Sine (period 200 ms, magnitude 5000)
    h.type_specific_periodic(ids['Sine'], 5000, 0, 0, 200000); h.tick(3000); h.operation(ids['Sine'], 0x79)
    vals = []
    for ms in range(0, 400, 10):
        h.tick(3000 + ms); vals.append(h.torque())
    check(min(vals) < -300 and max(vals) > 300, f'Sine oscillates: min {min(vals)}, max {max(vals)} over 2 periods')
    h.operation(ids['Sine'], 0x7B)

    # runtime: Spring (coefficient 6000, saturation 10000)
    h.type_specific_condition(ids['Spring'], 0, 0, 6000, 6000, 10000, 10000, 0); h.operation(ids['Spring'], 0x79)
    right, left, mid = h.torque(90.0), h.torque(-90.0), h.torque(0.0)
    check(right < 0 and left > 0 and mid == 0, f'Spring restoring: +90deg -> {right}, -90deg -> {left}, centre -> {mid}')
    h.operation(ids['Spring'], 0x7B)

    # runtime: Damper (coefficient 6000)
    h.type_specific_condition(ids['Damper'], 0, 0, 6000, 6000, 10000, 10000, 0); h.operation(ids['Damper'], 0x79)
    a, b = h.torque(0, 200.0), h.torque(0, -200.0)
    check(a < 0 and b > 0, f'Damper opposes motion: +200deg/s -> {a}, -200deg/s -> {b}')

    # SendForceFeedbackCommand: stop all, reset, pause/continue, disable/enable
    h.device_control(0x99); check(h.torque(0, 200.0) == 0, 'DISFFC_STOPALL -> effects stopped')
    h.operation(ids['Damper'], 0x79); check(h.torque(0, 200.0) != 0, 'effect restarts after stop-all')
    h.device_control(0x9B); check(h.torque(0, 200.0) == 0, 'DISFFC_PAUSE -> no torque')
    h.device_control(0x9C); check(h.torque(0, 200.0) != 0, 'DISFFC_CONTINUE -> torque again')
    h.device_control(0x98); check(h.torque(0, 200.0) == 0, 'DISFFC_SETACTUATORSOFF -> no torque')
    h.device_control(0x97); check(h.torque(0, 200.0) != 0, 'DISFFC_SETACTUATORSON -> torque again')
    h.device_control(0x9A)
    check(h.torque(0, 200.0) == 0, 'DISFFC_RESET -> all effects cleared')
    ebi, status = h.create_effect(0x26)
    check(status == 0x8C and ebi == 1, f'after reset a new effect gets block {ebi}')
    # unload + device gain
    h.block_free(ebi)
    h.device_gain(5000)
    h.type_specific_constant(ids['Constant'], 4000)   # (slot was freed by reset; must not crash)
    check(True, 'block free / device gain accepted')

for mode in ('descriptor', 'directinput'):
    scenario(mode)
print('\n' + ('ALL SIMULATION CHECKS PASSED' if not fails else f'{fails} CHECK(S) FAILED'))
sys.exit(1 if fails else 0)
