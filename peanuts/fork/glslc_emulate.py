#!/usr/bin/env python3
"""PEANUTS (fork): a game's run-time GLSLC outputs without a device. Runs the game's own subsdk0 (GLSLC) and sdk in an AArch64 emulator (Unicorn 2, Python binding) and
compiles GLSL sources from main the way main's own wrapper calls GLSLC, writing each output as <out dir>/<FNV-1a 64 of the output>.glslc, the name dm/host/hle_glslc.c gives a
device capture. shader_split.py reads that folder (<RomFS>/../glslc_capture) like a capture.

Usage: glslc_emulate.py <ExeFS dir> <out dir> <stage>:<source slot>:<length slot> ...
  stage 0 vertex, 1 fragment (NVNshaderStage); a slot is main's offset of a pointer (a relative relocation) to the source text or to its u32 length, and the source is that
  many bytes. glslcFinalize after each compile, as main calls it, resets the state an output's debug text and hash depend on (without it the second output of a
  process differs), so the order does not matter.
  Crash Bandicoot N. Sane Trilogy 1.0.0 (dm/games/0100D1B006744000/README.md): 1:0x3ba8fb8:0x3bd65f8 0:0x3be29e8:0x3bf9ce8 (the Bink pixel shader, then the vertex shader).

The call, as main+0x9f5088 of that game makes it: glslcSetAllocator once, then per shader glslcInitialize(obj), the input at obj+0xa8 {sources, stages} and its count byte at
+0xb8, the options word at +0x20 set to (defaults & ~0x1ffd) | 0x21d, glslcCompile(obj); the output is results (obj+0) → +8, its length at +0x44; then glslcFinalize(obj). Another game's wrapper
can set other options: read it before using this. Only subsdk0's init_array runs; sdk's nn::os and nn::diag functions return 0, libc's allocator is a bump allocator here.
Not a repository tool (it needs Unicorn): the fork's record of how its rows were made."""
import os, struct, sys
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'dm', 'tools'))
import nso
from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE, UC_HOOK_MEM_UNMAPPED
from unicorn.arm64_const import UC_ARM64_REG_X0, UC_ARM64_REG_X1, UC_ARM64_REG_SP, UC_ARM64_REG_LR, UC_ARM64_REG_PC, UC_ARM64_REG_CPACR_EL1, UC_ARM64_REG_TPIDRRO_EL0, UC_ARM64_REG_TPIDR_EL0


class Mod:
    def __init__(self, path):
        m = nso.read(path); self.img = bytes(m.image); self.size = (len(self.img) + m.bss + 0xfff) & ~0xfff
        mod0 = struct.unpack_from('<I', self.img, 4)[0]; d = mod0 + struct.unpack_from('<i', self.img, mod0 + 4)[0]; t = {}
        for i in range(8192):
            k, v = struct.unpack_from('<qQ', self.img, d + i * 16)
            if k == 0: break
            t.setdefault(k, v)
        self.tags = t; symtab, strtab = t[6], t[5]
        n = struct.unpack_from('<I', self.img, t[4] + 4)[0] if 4 in t else (strtab - symtab) // 24
        self.syms = []
        for i in range(n):
            nm, info, _, shn, val, _ = struct.unpack_from('<IBBHQQ', self.img, symtab + i * 24)
            self.syms.append((self.img[strtab + nm:self.img.index(b'\0', strtab + nm)].decode('latin1'), shn, val))
        self.exports = {nm: v for nm, shn, v in self.syms if shn and nm and v}
        self.relocs = []
        for off, ln in ((t.get(7), t.get(8)), (t.get(0x17), t.get(2))):   # DT_RELA, DT_JMPREL
            if off is None: continue
            for k in range(0, ln, 24):
                o, info, add = struct.unpack_from('<QQq', self.img, off + k); self.relocs.append((o, info & 0xffffffff, info >> 32, add))


def main(argv):
    exefs, out, jobs = argv[0], argv[1], [tuple(int(x, 0) for x in a.split(':')) for a in argv[2:]]
    BASES = {'subsdk0': 0x10000000, 'sdk': 0x20000000}
    STUB, STACK, STK, HEAP, HEAPSZ, TLS = 0x5000000, 0x70000000, 0x800000, 0x80000000, 0x40000000, 0x6f000000
    uc = Uc(UC_ARCH_ARM64, UC_MODE_ARM); mods = {n: Mod(os.path.join(exefs, n)) for n in BASES}
    for n, m in mods.items(): uc.mem_map(BASES[n], m.size); uc.mem_write(BASES[n], m.img)
    for a, n in ((STUB, 0x100000), (STACK, STK), (HEAP, HEAPSZ), (TLS, 0x10000)): uc.mem_map(a, n)
    X = lambda i: uc.reg_read(UC_ARM64_REG_X0 + i)
    def ret(v): uc.reg_write(UC_ARM64_REG_X0, v & (1 << 64) - 1)
    heap, sizes = [HEAP], {}
    def alloc(n, al=16):
        al = max(al, 16); p = (heap[0] + al - 1) & ~(al - 1); heap[0] = p + max(n, 1)
        if heap[0] > HEAP + HEAPSZ: sys.exit('[RED] glslc_emulate: out of heap')
        sizes[p] = n; return p
    def realloc(o, n):
        p = alloc(n)
        if o: uc.mem_write(p, bytes(uc.mem_read(o, min(sizes.get(o, 0), n))))
        return p
    def calloc(n): p = alloc(n); uc.mem_write(p, bytes(n)); return p
    errno = alloc(16)
    PY = {'malloc': lambda: ret(alloc(X(0))), 'calloc': lambda: ret(calloc(X(0) * X(1))), 'aligned_alloc': lambda: ret(alloc(X(1), X(0))),
          'free': lambda: ret(0), 'realloc': lambda: ret(realloc(X(0), X(1))), '__errno_location': lambda: ret(errno),
          'NvOsMutexCreate': lambda: (uc.mem_write(X(0), struct.pack('<Q', alloc(64))), ret(0)), 'NvOsMutexDestroy': lambda: ret(0),
          'NvOsMutexLock': lambda: ret(0), 'NvOsMutexUnlock': lambda: ret(0), 'NvOsFopen': lambda: ret(4),
          'glslc_DebugPrintf': lambda: ret(0), 'glslc_DebugVprintf': lambda: ret(0), 'glslc_DebugString': lambda: ret(0),
          'exit': lambda: sys.exit(f'[RED] glslc_emulate: GLSLC called exit({X(0)})'),
          'cb_alloc': lambda: ret(alloc(X(0), X(1))), 'cb_free': lambda: ret(0), 'cb_realloc': lambda: ret(realloc(X(0), X(1))),
          'return': lambda: uc.emu_stop()}
    hooks, stubs = {}, {}
    def stub(name):
        if name not in stubs:
            a = STUB + 4 * len(hooks); uc.mem_write(a, struct.pack('<I', 0xd65f03c0)); hooks[a] = name; stubs[name] = a   # ret
        return stubs[name]
    for n, m in mods.items():   # link: subsdk0's imports to sdk's exports, the rest to the stubs above (one not there stops the run when called)
        b = BASES[n]
        for o, t, s, add in m.relocs:
            if t == 1027: v = b + add   # R_AARCH64_RELATIVE
            elif t in (257, 1025, 1026):   # ABS64, GLOB_DAT, JUMP_SLOT
                nm, shn, val = m.syms[s]
                if shn and nm not in PY: v = b + val
                else: v = next((BASES[k] + mods[k].exports[nm] for k in BASES if nm not in PY and nm in mods[k].exports), None) or stub(nm)
                v += add if t == 257 else 0
            else: continue
            uc.mem_write(b + o, struct.pack('<Q', v))
    def on_stub(u, addr, size, _):
        name = hooks.get(addr)
        if name is None: return
        if name not in PY: print(f'[RED] glslc_emulate: {name} called, not provided', file=sys.stderr); u.emu_stop(); return
        PY[name]()
    uc.hook_add(UC_HOOK_CODE, on_stub, begin=STUB, end=STUB + 0x100000)
    OS = {BASES['sdk'] + v: nm for nm, shn, v in mods['sdk'].syms if shn and v and nm.startswith(('_ZN2nn2os', '_ZN2nn4diag'))}
    def on_os(u, addr, size, _):
        if addr in OS:
            if 'Abort' in OS[addr]: print(f'[RED] glslc_emulate: {OS[addr]}', file=sys.stderr); u.emu_stop(); return
            ret(0); u.reg_write(UC_ARM64_REG_PC, u.reg_read(UC_ARM64_REG_LR))
    uc.hook_add(UC_HOOK_CODE, on_os, begin=BASES['sdk'], end=BASES['sdk'] + mods['sdk'].size)
    uc.hook_add(UC_HOOK_MEM_UNMAPPED, lambda u, acc, a, *_: print(f'[RED] glslc_emulate: unmapped access {a:#x} at pc {u.reg_read(UC_ARM64_REG_PC):#x}', file=sys.stderr) and False)
    uc.reg_write(UC_ARM64_REG_CPACR_EL1, 0x300000); uc.reg_write(UC_ARM64_REG_TPIDRRO_EL0, TLS); uc.reg_write(UC_ARM64_REG_TPIDR_EL0, TLS + 0x1000)
    RET = stub('return')
    def call(addr, *args):
        for i, a in enumerate(args): uc.reg_write(UC_ARM64_REG_X0 + i, a)
        uc.reg_write(UC_ARM64_REG_SP, STACK + STK - 0x1000); uc.reg_write(UC_ARM64_REG_LR, RET)
        uc.emu_start(addr, 0xfffffffffff0)   # never reached: the return stub stops it (an until address may be another stub)
        return X(0)
    t = mods['subsdk0'].tags
    for k in range(t.get(27, 0) // 8):   # subsdk0's init_array
        f = struct.unpack('<Q', uc.mem_read(BASES['subsdk0'] + t[25] + 8 * k, 8))[0]
        if f: call(f)
    SUB, ex = BASES['subsdk0'], mods['subsdk0'].exports
    call(SUB + ex['glslcSetAllocator'], stub('cb_alloc'), stub('cb_free'), stub('cb_realloc'), 0)
    M = Mod(os.path.join(exefs, 'main')); rel = {o: a for o, t, s, a in M.relocs if t == 1027}
    os.makedirs(out, exist_ok=True)
    for stage, slot, lenslot in jobs:
        src = M.img[rel[slot]:rel[slot] + struct.unpack_from('<I', M.img, rel[lenslot])[0]]
        obj = alloc(0x200); uc.mem_write(obj, bytes(0x200))
        if not call(SUB + ex['glslcInitialize'], obj) & 0xff: sys.exit('[RED] glslc_emulate: glslcInitialize failed')
        s = alloc(len(src) + 1); uc.mem_write(s, src + b'\0'); ps, pst = alloc(8), alloc(4)
        uc.mem_write(ps, struct.pack('<Q', s)); uc.mem_write(pst, struct.pack('<I', stage))
        uc.mem_write(obj + 0xa8, struct.pack('<QQ', ps, pst)); uc.mem_write(obj + 0xb8, b'\x01')
        w = struct.unpack('<Q', uc.mem_read(obj + 0x20, 8))[0]; uc.mem_write(obj + 0x20, struct.pack('<Q', (w & 0xffffffffffffe002) | 0x21d))
        ok = call(SUB + ex['glslcCompile'], obj) & 0xff
        res = struct.unpack('<Q', uc.mem_read(obj, 8))[0]
        if not ok:
            st = struct.unpack('<Q', uc.mem_read(res, 8))[0]; info = struct.unpack('<Q', uc.mem_read(st, 8))[0]
            sys.exit('[RED] glslc_emulate: compile failed: ' + bytes(uc.mem_read(info, 2000)).split(b'\0')[0].decode(errors='replace'))
        o = struct.unpack('<Q', uc.mem_read(res + 8, 8))[0]; data = bytes(uc.mem_read(o, struct.unpack('<I', uc.mem_read(o + 0x44, 4))[0]))
        h = 0xcbf29ce484222325
        for c in data: h = ((h ^ c) * 0x100000001b3) & (1 << 64) - 1
        p = os.path.join(out, f'{h:016x}.glslc'); open(p, 'wb').write(data); print(f'stage {stage} source main+{rel[slot]:#x}: {len(data)} bytes → {p}')
        call(SUB + ex['glslcFinalize'], obj)   # as main does after each compile: it resets the state the next output's debug text and hash depend on


if __name__ == '__main__': main(sys.argv[1:])
