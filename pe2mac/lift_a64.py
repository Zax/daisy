"""Lift a 32-bit x86 PE module to C for arm64, ahead of time. The C is compiled with clang for arm64-apple-macos.

Discovery is the x86-64 rewriter's (rewrite.py): the same recursive descent, relocation candidates and prologue scan,
so both paths see exactly the same code. Emission differs:

  * Every basic block becomes one C function `void blk(cpu_t *c)`. Blocks end in a guaranteed tail call to the next
    block (direct branches) or to a64_go (indirect branches, returns), so guest control flow never grows the host
    stack and a guest call is just a push of its return address and a jump.
  * Code addresses stay the ORIGINAL guest addresses everywhere: a call pushes the original return address, vtables
    and callbacks keep their values, and an indirect branch looks its target up in the block map. Nothing is patched.
  * Guest registers are C locals inside a block (loaded at entry, stored at every exit), so the compiler keeps them
    in arm64 registers and drops what a block never changes.
  * Flags are lazy (runtime/arm64/x86cpu.h): an instruction records (op, result, a, b) and a reader asks for one
    condition. op is a constant at the reader in nearly every block, and the compiler folds the read to one compare.
  * Guest memory is pe2_mem + the 32-bit address (a 4 GB window), so wraparound at 4 GB is the same as on x86.

What cannot be lifted is not guessed at: an instruction this file does not know becomes a call to a64_unimpl, which
stops the program and names it, and the lift reports every such mnemonic with its count.
"""
import os
import sys
from collections import defaultdict

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from pe2mac.rewrite import PE, Rewriter, flow_mn, JCC, LOOPS, UNSUPPORTED  # noqa: E402
from capstone import x86_const as X  # noqa: E402

R32 = ['eax', 'ecx', 'edx', 'ebx', 'esp', 'ebp', 'esi', 'edi']
R16 = {'ax': 'eax', 'cx': 'ecx', 'dx': 'edx', 'bx': 'ebx', 'sp': 'esp', 'bp': 'ebp', 'si': 'esi', 'di': 'edi'}
R8L = {'al': 'eax', 'cl': 'ecx', 'dl': 'edx', 'bl': 'ebx'}
R8H = {'ah': 'eax', 'ch': 'ecx', 'dh': 'edx', 'bh': 'ebx'}
CC = {'o': 0, 'no': 1, 'b': 2, 'ae': 3, 'e': 4, 'ne': 5, 'be': 6, 'a': 7, 's': 8, 'ns': 9, 'p': 10, 'np': 11,
      'l': 12, 'ge': 13, 'le': 14, 'g': 15}
SZ = {1: 0, 2: 1, 4: 2}
MASK = {1: '0xffu', 2: '0xffffu', 4: '0xffffffffu'}
CT = {1: 'uint8_t', 2: 'uint16_t', 4: 'uint32_t', 8: 'uint64_t'}
ST = {1: 'int8_t', 2: 'int16_t', 4: 'int32_t', 8: 'int64_t'}
LOAD = ('uint32_t eax = c->r[0], ecx = c->r[1], edx = c->r[2], ebx = c->r[3], esp = c->r[4], ebp = c->r[5], '
        'esi = c->r[6], edi = c->r[7]; uint32_t fop = c->fop, fres = c->fres, fa = c->fa, fb = c->fb, fcf = c->fcf; '
        'uint8_t *const M = pe2_mem; (void)M;')
SYNC = ('c->r[0] = eax; c->r[1] = ecx; c->r[2] = edx; c->r[3] = ebx; c->r[4] = esp; c->r[5] = ebp; c->r[6] = esi; '
        'c->r[7] = edi; c->fop = fop; c->fres = fres; c->fa = fa; c->fb = fb; c->fcf = fcf;')
RELOAD = ('eax = c->r[0]; ecx = c->r[1]; edx = c->r[2]; ebx = c->r[3]; esp = c->r[4]; ebp = c->r[5]; esi = c->r[6]; '
          'edi = c->r[7]; fop = c->fop; fres = c->fres; fa = c->fa; fb = c->fb; fcf = c->fcf;')
COND = 'f_cond({cc}, fop, fres, fa, fb, fcf)'
EFL = 'f_all(fop, fres, fa, fb, fcf)'
CF = 'f_cf(fop, fres, fa, fb, fcf)'


class Unlifted(Exception):
    pass


def hx(v):
    return f'{v & 0xffffffff:#x}u'


class Lifter:
    def __init__(self, rw):
        self.rw, self.pe = rw, rw.pe
        self.reg = rw.cs.reg_name
        self.unimpl = defaultdict(list)

    # ---------- block structure ----------
    def leaders(self):
        """block starts: every address the map needs (entries, return sites) and every branch target or join"""
        ins, pe = self.rw.insns, self.pe
        L = {r for r in self.rw.entries if r in ins}
        for rva, i in ins.items():
            m = flow_mn(i.mnemonic)
            nxt = rva + i.size
            if m in JCC or m in LOOPS or m in ('jecxz', 'jmp', 'call'):
                op = i.operands[0]
                if op.type == X.X86_OP_IMM and op.imm - pe.base in ins:
                    L.add(op.imm - pe.base)
                if m != 'jmp' and nxt in ins:
                    L.add(nxt)                # a call's return site, a conditional branch's fall-through
            elif m in ('ret', 'int3', 'hlt', 'ud2') and nxt in ins:
                L.add(nxt)
            if i.mnemonic.startswith(('rep', 'repne', 'repe')) and nxt in ins:
                L.add(nxt)
        # an instruction whose predecessor by address does not fall into it starts a block
        prev_end = None
        for rva in sorted(ins):
            if prev_end != rva:
                L.add(rva)
            i = ins[rva]
            prev_end = rva + i.size if flow_mn(i.mnemonic) not in ('ret', 'jmp') else None
        return L

    def B(self, rva):
        return f'{self.prefix}_B{rva + self.pe.base:08x}'

    # ---------- operands ----------
    def ea(self, op, lea=False):
        m = op.mem
        parts = []
        if m.base:
            parts.append(self.r32(self.reg(m.base)))
        if m.index:
            parts.append(f'{self.r32(self.reg(m.index))} * {m.scale}u' if m.scale != 1 else self.r32(self.reg(m.index)))
        if m.disp or not parts:
            parts.append(hx(m.disp))
        if m.segment == X.X86_REG_FS and not lea:
            parts.append('c->fsbase')
        elif m.segment == X.X86_REG_GS and not lea:
            raise Unlifted('gs: segment')
        return '(uint32_t)(' + ' + '.join(parts) + ')'

    def r32(self, name):
        if name in R32:
            return name
        raise Unlifted(f'address register {name}')

    def rd(self, op, size=None):
        """C expression for an integer operand's value (unsigned, zero-extended)"""
        size = size or op.size
        if op.type == X.X86_OP_REG:
            n = self.reg(op.reg)
            if n in R32: return n
            if n in R16: return f'({R16[n]} & 0xffffu)'
            if n in R8L: return f'({R8L[n]} & 0xffu)'
            if n in R8H: return f'(({R8H[n]} >> 8) & 0xffu)'
            raise Unlifted(f'register {n}')
        if op.type == X.X86_OP_IMM:
            return hx(op.imm & {1: 0xff, 2: 0xffff, 4: 0xffffffff, 8: 0xffffffff}[size])
        if op.type == X.X86_OP_MEM:
            return f'LD{8 * size}(M, {self.ea(op)})'
        raise Unlifted('operand')

    def wr(self, op, v, ea=None):
        """C statement storing v into an integer operand (ea: an address already computed)"""
        if op.type == X.X86_OP_REG:
            n = self.reg(op.reg)
            if n in R32: return f'{n} = (uint32_t)({v});'
            if n in R16: return f'{R16[n]} = ({R16[n]} & 0xffff0000u) | ((uint32_t)({v}) & 0xffffu);'
            if n in R8L: return f'{R8L[n]} = ({R8L[n]} & 0xffffff00u) | ((uint32_t)({v}) & 0xffu);'
            if n in R8H: return f'{R8H[n]} = ({R8H[n]} & 0xffff00ffu) | (((uint32_t)({v}) & 0xffu) << 8);'
            raise Unlifted(f'register {n}')
        if op.type == X.X86_OP_MEM:
            return f'ST{8 * op.size}(M, {ea or self.ea(op)}, ({CT[op.size]})({v}));'
        raise Unlifted('destination')

    def rmw(self, op):
        """(prelude, read expr, writer) for an operand read and then written, its address computed once"""
        if op.type == X.X86_OP_MEM:
            return [f'uint32_t ea = {self.ea(op)};'], f'LD{8 * op.size}(M, ea)', lambda v: self.wr(op, v, 'ea')
        return [], self.rd(op), lambda v: self.wr(op, v)

    def setf(self, kind, size, res, a='0', b='0'):
        return f'fop = FOP({kind}, {SZ[size]}); fres = (uint32_t)({res}); fa = (uint32_t)({a}); fb = (uint32_t)({b});'

    def raw(self, fl):
        return f'fop = FOP(F_RAW, 2); fres = (uint32_t)({fl}); fa = 0; fb = 0;'

    def sx(self, v, size):
        return f'(uint32_t)(int32_t)({ST[size]})({v})'

    def xr(self, op):
        n = self.reg(op.reg)
        if not n.startswith('xmm'): raise Unlifted(f'register {n}')
        return f'c->x[{n[3:]}]'

    # ---------- exits ----------
    def goto(self, rva):
        if rva in self.blocks:
            return [SYNC, f'MUSTTAIL return {self.B(rva)}(c);']
        return [f'c->eip = {hx(rva + self.pe.base)};', SYNC, 'MUSTTAIL return a64_go(c);']

    def go_ind(self, target):
        return [f'c->eip = {target};', SYNC, 'MUSTTAIL return a64_go(c);']

    def push(self, v):
        return [f'{{ uint32_t pv = {v}; esp -= 4; ST32(M, esp, pv); }}']

    # ---------- one instruction: (lines, ends the block) ----------
    def insn(self, rva, i):
        m = flow_mn(i.mnemonic)
        ops = i.operands
        nxt = rva + i.size
        base = self.pe.base
        if m in UNSUPPORTED or m in ('int3', 'hlt', 'int', 'ud2', 'int1', 'into'):
            return [SYNC, f'a64_trap(c, {hx(rva + base)}, 0);'], True
        if i.prefix[3] == 0x67:
            raise Unlifted('16-bit addressing')
        # control flow
        if m in JCC or m == 'jecxz' or m in LOOPS:
            t = ops[0].imm - base
            if t not in self.rw.insns:
                return [SYNC, f'a64_trap(c, {hx(rva + base)}, 1);'], True
            if m == 'jecxz': cond = 'ecx == 0'
            elif m == 'loop': cond = '--ecx != 0'
            elif m == 'loope': cond = f'--ecx != 0 && f_zf(fop, fres)'
            elif m == 'loopne': cond = f'--ecx != 0 && !f_zf(fop, fres)'
            else: cond = COND.format(cc=CC[m[1:]])
            return [f'if ({cond}) {{'] + self.goto(t) + ['}'] + self.goto(nxt), True
        if m == 'jmp':
            if ops[0].type == X.X86_OP_IMM:
                t = ops[0].imm - base
                if t not in self.rw.insns:
                    return [SYNC, f'a64_trap(c, {hx(rva + base)}, 1);'], True
                return self.goto(t), True
            if ops[0].type == X.X86_OP_MEM and ops[0].size == 6:
                return [SYNC, f'a64_trap(c, {hx(rva + base)}, 2);'], True
            return self.go_ind(self.rd(ops[0])), True
        if m == 'call':
            if ops[0].type == X.X86_OP_IMM:
                t = ops[0].imm - base
                if t not in self.rw.insns and t not in self.rw.import_targets:
                    return [SYNC, f'a64_trap(c, {hx(rva + base)}, 1);'], True
                return self.push(hx(nxt + base)) + self.goto(t), True
            if ops[0].type == X.X86_OP_MEM and ops[0].size == 6:
                return [SYNC, f'a64_trap(c, {hx(rva + base)}, 2);'], True
            # the target is read before esp moves ("call [esp + 4]" reads the old esp)
            return [f'{{ uint32_t t = {self.rd(ops[0])};'] + self.push(hx(nxt + base)) + self.go_ind('t') + ['}'], True
        if m == 'ret':
            n = ops[0].imm if ops else 0
            return [f'{{ uint32_t t = LD32(M, esp); esp += {4 + n}u;'] + self.go_ind('t') + ['}'], True
        h = getattr(self, 'i_' + m.replace(' ', '_'), None)
        if h is None:
            raise Unlifted(m)
        out = h(i, ops)
        if out is None:
            raise Unlifted(m)
        return out, False

    # ---------- integer ----------
    def i_nop(self, i, o): return []
    i_pause = i_fwait = i_wait = i_lfence = i_prefetchnta = i_prefetcht0 = i_prefetcht1 = i_prefetcht2 = i_prefetchw = i_nop
    i_prefetch = i_endbr32 = i_fnop = i_nop
    def i_mfence(self, i, o): return ['__atomic_thread_fence(__ATOMIC_SEQ_CST);']
    i_sfence = i_mfence

    def i_mov(self, i, o):
        if o[0].type == X.X86_OP_REG and self.reg(o[0].reg) in ('cs', 'ds', 'es', 'ss', 'fs', 'gs'):
            return []                         # loading a segment register: flat memory, nothing to do
        if o[1].type == X.X86_OP_REG and self.reg(o[1].reg) in ('cs', 'ds', 'es', 'ss', 'fs', 'gs'):
            sel = {'cs': 0x1b, 'ds': 0x23, 'es': 0x23, 'ss': 0x23, 'fs': 0x3b, 'gs': 0}[self.reg(o[1].reg)]
            return [self.wr(o[0], hx(sel))]   # the selectors a Windows program sees
        return [self.wr(o[0], self.rd(o[1], o[0].size))]

    def i_movzx(self, i, o): return [self.wr(o[0], self.rd(o[1]))]
    def i_movsx(self, i, o): return [self.wr(o[0], self.sx(self.rd(o[1]), o[1].size))]
    def i_lea(self, i, o): return [self.wr(o[0], self.ea(o[1], lea=True))]
    def i_movbe(self, i, o): return [self.wr(o[0], f'__builtin_bswap{8 * o[0].size}({self.rd(o[1])})')]

    def i_xchg(self, i, o):
        if o[0].type == X.X86_OP_MEM or o[1].type == X.X86_OP_MEM:
            mo, ro = (o[0], o[1]) if o[0].type == X.X86_OP_MEM else (o[1], o[0])
            return [f'{{ uint32_t ea = {self.ea(mo)}; {CT[mo.size]} v = __atomic_exchange_n(({CT[mo.size]} *)MEM(ea), ({CT[mo.size]}){self.rd(ro)}, __ATOMIC_SEQ_CST);',
                    self.wr(ro, 'v'), '}']
        return [f'{{ uint32_t a = {self.rd(o[0])}, b = {self.rd(o[1])};', self.wr(o[0], 'b'), self.wr(o[1], 'a'), '}']

    def alu(self, i, o, kind, expr, store=True, carry=False):
        s = o[0].size
        pre, a, w = self.rmw(o[0]) if store else ([], self.rd(o[0]), None)
        b = self.rd(o[1], s)
        lock = i.prefix[0] == 0xf0 and o[0].type == X.X86_OP_MEM
        out = ['{'] + pre + [f'uint32_t b = {b};']
        if carry:
            out.append(f'uint32_t ci = {CF};')
        if lock and not carry and kind in ('F_ADD', 'F_SUB', 'F_LOGIC'):
            fn = {'+': 'add', '-': 'sub', '&': 'and', '|': 'or', '^': 'xor'}[expr]
            out.append(f'uint32_t a = __atomic_fetch_{fn}(({CT[s]} *)MEM(ea), ({CT[s]})b, __ATOMIC_SEQ_CST); uint32_t r = a {expr} b;')
        else:
            out.append(f'uint32_t a = {a}; uint32_t r = a {expr} b' + (' + ci' if carry and expr == '+' else ' - ci' if carry else '') + ';')
            if store:
                out.append(w('r'))
        out.append(self.setf(kind, s, 'r', 'a', 'b'))
        if carry:
            out.append('fcf = ci;')
        out.append('}')
        return out

    def i_add(self, i, o): return self.alu(i, o, 'F_ADD', '+')
    def i_sub(self, i, o): return self.alu(i, o, 'F_SUB', '-')
    def i_and(self, i, o): return self.alu(i, o, 'F_LOGIC', '&')
    def i_or(self, i, o): return self.alu(i, o, 'F_LOGIC', '|')
    def i_xor(self, i, o):
        if o[0].type == X.X86_OP_REG and o[1].type == X.X86_OP_REG and o[0].reg == o[1].reg:
            return [self.wr(o[0], '0'), self.setf('F_LOGIC', o[0].size, '0')]
        return self.alu(i, o, 'F_LOGIC', '^')
    def i_cmp(self, i, o): return self.alu(i, o, 'F_SUB', '-', store=False)
    def i_test(self, i, o): return self.alu(i, o, 'F_LOGIC', '&', store=False)
    def i_adc(self, i, o): return self.alu(i, o, 'F_ADC', '+', carry=True)
    def i_sbb(self, i, o): return self.alu(i, o, 'F_SBB', '-', carry=True)

    def incdec(self, i, o, kind, d):
        s = o[0].size
        pre, a, w = self.rmw(o[0])
        out = ['{'] + pre + [f'fcf = {CF};']
        if i.prefix[0] == 0xf0 and o[0].type == X.X86_OP_MEM:
            out.append(f'uint32_t r = (uint32_t)__atomic_{"add" if d > 0 else "sub"}_fetch(({CT[s]} *)MEM(ea), 1, __ATOMIC_SEQ_CST);')
        else:
            out += [f'uint32_t r = {a} {"+" if d > 0 else "-"} 1u;', w('r')]
        return out + [f'fop = FOP({kind}, {SZ[s]}); fres = r; fa = 0; fb = 0; }}']

    def i_inc(self, i, o): return self.incdec(i, o, 'F_INC', 1)
    def i_dec(self, i, o): return self.incdec(i, o, 'F_DEC', -1)

    def i_neg(self, i, o):
        pre, a, w = self.rmw(o[0])
        return ['{'] + pre + [f'uint32_t b = {a}; uint32_t r = 0u - b;', w('r'), self.setf('F_SUB', o[0].size, 'r', '0', 'b'), '}']

    def i_not(self, i, o):
        pre, a, w = self.rmw(o[0])
        return ['{'] + pre + [w(f'~{a}'), '}']

    def i_mul(self, i, o):
        s, b = o[0].size, self.rd(o[0])
        if s == 4:
            return [f'{{ uint64_t p = (uint64_t)eax * {b}; eax = (uint32_t)p; edx = (uint32_t)(p >> 32);', self.setf('F_MUL', 4, 'eax', '0', 'edx != 0'), '}']
        if s == 2:
            return [f'{{ uint32_t p = (eax & 0xffffu) * {b};', self.wr(self.fake('ax'), 'p'), self.wr(self.fake('dx'), 'p >> 16'), self.setf('F_MUL', 2, 'p', '0', '(p >> 16) != 0'), '}']
        return [f'{{ uint32_t p = (eax & 0xffu) * {b}; eax = (eax & 0xffff0000u) | (p & 0xffffu);', self.setf('F_MUL', 1, 'p', '0', '(p >> 8) != 0'), '}']

    def fake(self, name):
        class R:  # a register operand built by hand
            type = X.X86_OP_REG
        r = R(); r.reg = {'ax': X.X86_REG_AX, 'dx': X.X86_REG_DX, 'al': X.X86_REG_AL, 'eax': X.X86_REG_EAX}[name]
        r.size = 2 if name in ('ax', 'dx') else 1 if name == 'al' else 4
        return r

    def i_imul(self, i, o):
        if len(o) == 1:
            s, b = o[0].size, self.rd(o[0])
            if s == 4:
                return [f'{{ int64_t p = (int64_t)(int32_t)eax * (int32_t){b}; eax = (uint32_t)p; edx = (uint32_t)((uint64_t)p >> 32);', self.setf('F_MUL', 4, 'eax', '0', 'p != (int32_t)p'), '}']
            if s == 2:
                return [f'{{ int32_t p = (int16_t)eax * (int16_t){b};', self.wr(self.fake('ax'), 'p'), self.wr(self.fake('dx'), '(uint32_t)p >> 16'), self.setf('F_MUL', 2, 'p', '0', 'p != (int16_t)p'), '}']
            return [f'{{ int32_t p = (int8_t)eax * (int8_t){b}; eax = (eax & 0xffff0000u) | ((uint32_t)p & 0xffffu);', self.setf('F_MUL', 1, 'p', '0', 'p != (int8_t)p'), '}']
        s = o[0].size
        a, b = (self.rd(o[0]), self.rd(o[1], s)) if len(o) == 2 else (self.rd(o[1]), self.rd(o[2], s))
        if s == 2 and len(o) == 3:
            b = hx(o[2].imm & 0xffff)
        return [f'{{ int64_t p = (int64_t)({ST[s]}){a} * ({ST[s]}){b};', self.wr(o[0], 'p'), self.setf('F_MUL', s, 'p', '0', f'p != ({ST[s]})p'), '}']

    def i_div(self, i, o):
        s, d = o[0].size, self.rd(o[0])
        trap = f'{{ {SYNC} a64_trap(c, {hx(i.address)}, 3); }}'
        if s == 4:
            return [f'{{ uint32_t d = {d}; uint64_t n = (uint64_t)edx << 32 | eax; if (!d || n / d > 0xffffffffu) {trap} eax = (uint32_t)(n / d); edx = (uint32_t)(n % d); }}']
        if s == 2:
            return [f'{{ uint32_t d = {d}; uint32_t n = (edx & 0xffffu) << 16 | (eax & 0xffffu); if (!d || n / d > 0xffffu) {trap}',
                    self.wr(self.fake('ax'), 'n / d'), self.wr(self.fake('dx'), 'n % d'), '}']
        return [f'{{ uint32_t d = {d}; uint32_t n = eax & 0xffffu; if (!d || n / d > 0xffu) {trap} eax = (eax & 0xffff0000u) | (n % d) << 8 | (n / d); }}']

    def i_idiv(self, i, o):
        s, d = o[0].size, self.rd(o[0])
        trap = f'{{ {SYNC} a64_trap(c, {hx(i.address)}, 3); }}'
        if s == 4:
            return [f'{{ int64_t d = (int32_t){d}; int64_t n = (int64_t)((uint64_t)edx << 32 | eax); if (!d || (n == INT64_MIN && d == -1)) {trap} int64_t q = n / d; if (q != (int32_t)q) {trap} eax = (uint32_t)q; edx = (uint32_t)(n % d); }}']
        if s == 2:
            return [f'{{ int32_t d = (int16_t){d}; int32_t n = (int32_t)((edx & 0xffffu) << 16 | (eax & 0xffffu)); if (!d) {trap} int32_t q = n / d; if (q != (int16_t)q) {trap}',
                    self.wr(self.fake('ax'), 'q'), self.wr(self.fake('dx'), 'n % d'), '}']
        return [f'{{ int32_t d = (int8_t){d}; int32_t n = (int16_t)eax; if (!d) {trap} int32_t q = n / d; if (q != (int8_t)q) {trap} eax = (eax & 0xffff0000u) | ((uint32_t)(n % d) & 0xff) << 8 | ((uint32_t)q & 0xff); }}']

    def shift(self, i, o, kind):
        s, bits = o[0].size, 8 * o[0].size
        pre, a, w = self.rmw(o[0])
        cnt = '1u' if len(o) == 1 else self.rd(o[1], 1) if o[1].type != X.X86_OP_IMM else hx(o[1].imm & 0x1f)
        if kind == 'F_SHL': e = f'(uint32_t)((uint64_t)a << n)'
        elif kind == 'F_SHR': e = 'a >> n'
        else: e = f'(uint32_t)((int64_t)({ST[s]})a >> n)'
        body = [f'uint32_t a = {a}; uint32_t r = {e};', w('r'), self.setf(kind, s, 'r', 'a', 'n')]
        if bits < 32 and kind == 'F_SHR':
            body[0] = f'uint32_t a = {a} & {MASK[s]}; uint32_t r = {e};'
        return ['{'] + pre + [f'uint32_t n = ({cnt}) & 31u; if (n) {{'] + body + ['} }']

    def i_shl(self, i, o): return self.shift(i, o, 'F_SHL')
    i_sal = i_shl
    def i_shr(self, i, o): return self.shift(i, o, 'F_SHR')
    def i_sar(self, i, o): return self.shift(i, o, 'F_SAR')

    def rot(self, i, o, left, through):
        s, bits = o[0].size, 8 * o[0].size
        pre, a, w = self.rmw(o[0])
        cnt = '1u' if len(o) == 1 else self.rd(o[1], 1) if o[1].type != X.X86_OP_IMM else hx(o[1].imm & 0x1f)
        msb = f'(r >> {bits - 1}) & 1u'
        if not through:
            nn = f'n % {bits}u' if bits < 32 else 'n'
            e = f'(a << k | a >> ({bits}u - k)) & {MASK[s]}' if left else f'(a >> k | a << ({bits}u - k)) & {MASK[s]}'
            cf = 'r & 1u' if left else msb
            of = f'({msb}) ^ (r & 1u)' if left else f'(({msb}) ^ ((r >> {bits - 2}) & 1u))'
            body = [f'uint32_t a = {a} & {MASK[s]}; uint32_t k = {nn}; uint32_t r = k ? {e} : a;', w('r'),
                    f'uint32_t fl = {EFL}; fl = (fl & ~(FL_CF | FL_OF)) | ({cf}) | ({of}) << 11;', self.raw('fl')]
        else:
            step = (f'uint32_t o = (r >> {bits - 1}) & 1u; r = ((r << 1) | cf) & {MASK[s]}; cf = o;' if left else
                    f'uint32_t o = r & 1u; r = (r >> 1) | (cf << {bits - 1}); cf = o;')
            nn = f'n % {bits + 1}u' if bits < 32 else 'n'
            body = [f'uint32_t r = {a} & {MASK[s]}; uint32_t cf = {CF}; for (uint32_t k = {nn}; k; k--) {{ {step} }}', w('r'),
                    f'uint32_t fl = {EFL}; fl = (fl & ~(FL_CF | FL_OF)) | cf | ((({msb}) ^ cf) << 11);', self.raw('fl')]
        return ['{'] + pre + [f'uint32_t n = ({cnt}) & 31u; if (n) {{'] + body + ['} }']

    def i_rol(self, i, o): return self.rot(i, o, True, False)
    def i_ror(self, i, o): return self.rot(i, o, False, False)
    def i_rcl(self, i, o): return self.rot(i, o, True, True)
    def i_rcr(self, i, o): return self.rot(i, o, False, True)

    def dshift(self, i, o, left):
        s, bits = o[0].size, 8 * o[0].size
        pre, a, w = self.rmw(o[0])
        b = self.rd(o[1])
        cnt = self.rd(o[2], 1) if o[2].type != X.X86_OP_IMM else hx(o[2].imm & 0x1f)
        if bits == 32:
            e = '(uint32_t)((((uint64_t)a << 32 | b) << n) >> 32)' if left else '(uint32_t)(((uint64_t)b << 32 | a) >> n)'
        else:
            e = f'(uint32_t)((((uint64_t)a << 16 | b) << n) >> 16)' if left else f'(uint32_t)(((uint64_t)b << 16 | a) >> n)'
        return ['{'] + pre + [f'uint32_t n = ({cnt}) & 31u; if (n) {{ uint32_t a = {a}, b = {b}; uint32_t r = {e};', w('r'),
                              self.setf('F_SHL' if left else 'F_SHR', s, 'r', 'a', 'n'), '} }']

    def i_shld(self, i, o): return self.dshift(i, o, True)
    def i_shrd(self, i, o): return self.dshift(i, o, False)

    def bitop(self, i, o, how):
        s = o[0].size
        if o[0].type == X.X86_OP_MEM:
            if o[1].type == X.X86_OP_IMM:
                pre = [f'uint32_t ea = {self.ea(o[0])}; uint32_t k = {hx(o[1].imm & (8 * s - 1))};']
            else:   # a register bit offset addresses memory beyond the operand
                pre = [f'int32_t off = (int32_t){self.rd(o[1])}; uint32_t ea = {self.ea(o[0])} + (uint32_t)((off >> {3 + SZ[s]}) * {s}); uint32_t k = (uint32_t)off & {8 * s - 1}u;']
            a, w = f'LD{8 * s}(M, ea)', (lambda v: self.wr(o[0], v, 'ea'))
        else:
            pre = [f'uint32_t k = {self.rd(o[1])} & {8 * s - 1}u;']
            a, w = self.rd(o[0]), (lambda v: self.wr(o[0], v))
        out = ['{'] + pre + [f'uint32_t a = {a}; uint32_t bit = (a >> k) & 1u;']
        if how == 's': out.append(w('a | (1u << k)'))
        if how == 'r': out.append(w('a & ~(1u << k)'))
        if how == 'c': out.append(w('a ^ (1u << k)'))
        return out + [f'uint32_t fl = ({EFL} & ~FL_CF) | bit;', self.raw('fl'), '}']

    def i_bt(self, i, o): return self.bitop(i, o, '')
    def i_bts(self, i, o): return self.bitop(i, o, 's')
    def i_btr(self, i, o): return self.bitop(i, o, 'r')
    def i_btc(self, i, o): return self.bitop(i, o, 'c')

    def i_bsf(self, i, o):
        return [f'{{ uint32_t v = {self.rd(o[1])}; if (v) {{', self.wr(o[0], '__builtin_ctz(v)'), '}', self.setf('F_LOGIC', 4, 'v'), '}']

    def i_bsr(self, i, o):
        return [f'{{ uint32_t v = {self.rd(o[1])}; if (v) {{', self.wr(o[0], '31 - __builtin_clz(v)'), '}', self.setf('F_LOGIC', 4, 'v'), '}']

    def i_tzcnt(self, i, o):
        s = o[0].size
        return [f'{{ uint32_t v = {self.rd(o[1])}; uint32_t r = v ? (uint32_t)__builtin_ctz(v) : {8 * s}u;', self.wr(o[0], 'r'),
                self.raw(f'(v == 0 ? FL_CF : 0) | (r == 0 ? FL_ZF : 0)'), '}']

    def i_lzcnt(self, i, o):
        s = o[0].size
        return [f'{{ uint32_t v = {self.rd(o[1])}; uint32_t r = v ? (uint32_t)__builtin_clz(v) - {32 - 8 * s}u : {8 * s}u;', self.wr(o[0], 'r'),
                self.raw(f'(v == 0 ? FL_CF : 0) | (r == 0 ? FL_ZF : 0)'), '}']

    def i_popcnt(self, i, o):
        return [f'{{ uint32_t v = {self.rd(o[1])};', self.wr(o[0], '__builtin_popcount(v)'), self.raw('v == 0 ? FL_ZF : 0'), '}']

    def i_bswap(self, i, o): return [self.wr(o[0], f'__builtin_bswap32({self.rd(o[0])})')]
    def i_cdq(self, i, o): return ['edx = (uint32_t)((int32_t)eax >> 31);']
    def i_cwde(self, i, o): return ['eax = (uint32_t)(int32_t)(int16_t)eax;']
    def i_cbw(self, i, o): return ['eax = (eax & 0xffff0000u) | ((uint32_t)(int16_t)(int8_t)eax & 0xffffu);']
    def i_cwd(self, i, o): return ['edx = (edx & 0xffff0000u) | (((int16_t)eax < 0) ? 0xffffu : 0u);']

    def i_xadd(self, i, o):
        s = o[0].size
        if o[0].type == X.X86_OP_MEM:
            return [f'{{ uint32_t ea = {self.ea(o[0])}; uint32_t b = {self.rd(o[1])}; uint32_t a = __atomic_fetch_add(({CT[s]} *)MEM(ea), ({CT[s]})b, __ATOMIC_SEQ_CST);',
                    self.wr(o[1], 'a'), self.setf('F_ADD', s, 'a + b', 'a', 'b'), '}']
        return [f'{{ uint32_t a = {self.rd(o[0])}, b = {self.rd(o[1])};', self.wr(o[1], 'a'), self.wr(o[0], 'a + b'), self.setf('F_ADD', s, 'a + b', 'a', 'b'), '}']

    def i_cmpxchg(self, i, o):
        s = o[0].size
        acc = self.fake({1: 'al', 2: 'ax', 4: 'eax'}[s])
        if o[0].type == X.X86_OP_MEM:
            return [f'{{ uint32_t ea = {self.ea(o[0])}; {CT[s]} exp = ({CT[s]}){self.rd(acc)};',
                    f'__atomic_compare_exchange_n(({CT[s]} *)MEM(ea), &exp, ({CT[s]}){self.rd(o[1])}, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);',
                    f'uint32_t a = {self.rd(acc)};', self.setf('F_SUB', s, 'a - exp', 'a', 'exp'), self.wr(acc, 'exp'), '}']
        return [f'{{ uint32_t a = {self.rd(acc)}, d = {self.rd(o[0])};', self.setf('F_SUB', s, 'a - d', 'a', 'd'),
                f'if ((a & {MASK[s]}) == d) {{', self.wr(o[0], self.rd(o[1])), '} else {', self.wr(acc, 'd'), '} }']

    def i_cmpxchg8b(self, i, o):
        return [f'{{ uint32_t ea = {self.ea(o[0])}; uint64_t exp = (uint64_t)edx << 32 | eax;',
                'int ok = __atomic_compare_exchange_n((uint64_t *)MEM(ea), &exp, (uint64_t)ecx << 32 | ebx, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);',
                f'eax = (uint32_t)exp; edx = (uint32_t)(exp >> 32); uint32_t fl = ({EFL} & ~FL_ZF) | (ok ? FL_ZF : 0);', self.raw('fl'), '}']

    def i_lahf(self, i, o): return [f'eax = (eax & 0xffff00ffu) | ((({EFL}) & 0xd5u) | 2u) << 8;']
    def i_sahf(self, i, o): return [f'{{ uint32_t fl = ({EFL} & ~0xd5u) | ((eax >> 8) & 0xd5u);', self.raw('fl'), '}']
    def i_clc(self, i, o): return [f'{{ uint32_t fl = {EFL} & ~FL_CF;', self.raw('fl'), '}']
    def i_stc(self, i, o): return [f'{{ uint32_t fl = {EFL} | FL_CF;', self.raw('fl'), '}']
    def i_cmc(self, i, o): return [f'{{ uint32_t fl = {EFL} ^ FL_CF;', self.raw('fl'), '}']
    def i_cld(self, i, o): return ['c->df = 0;']
    def i_std(self, i, o): return ['c->df = 1;']

    def i_push(self, i, o):
        if o[0].type == X.X86_OP_REG and self.reg(o[0].reg) in ('cs', 'ds', 'es', 'ss', 'fs', 'gs'):
            return self.push(hx({'cs': 0x1b, 'fs': 0x3b, 'gs': 0}.get(self.reg(o[0].reg), 0x23)))
        if o[0].size == 2:
            return [f'{{ uint32_t pv = {self.rd(o[0])}; esp -= 2; ST16(M, esp, (uint16_t)pv); }}']
        return self.push(self.rd(o[0], 4))

    def i_pop(self, i, o):
        if o[0].type == X.X86_OP_REG and self.reg(o[0].reg) in ('cs', 'ds', 'es', 'ss', 'fs', 'gs'):
            return ['esp += 4;']
        if o[0].size == 2:
            return ['{ uint32_t v = LD16(M, esp); esp += 2;', self.wr(o[0], 'v'), '}']
        # pop [esp + x] addresses memory with the esp after the pop, as on x86
        return ['{ uint32_t v = LD32(M, esp); esp += 4;', self.wr(o[0], 'v'), '}']

    def i_pushal(self, i, o):
        return ['{ uint32_t s0 = esp; esp -= 32; ST32(M, esp + 28, eax); ST32(M, esp + 24, ecx); ST32(M, esp + 20, edx); ST32(M, esp + 16, ebx);',
                'ST32(M, esp + 12, s0); ST32(M, esp + 8, ebp); ST32(M, esp + 4, esi); ST32(M, esp, edi); }']

    def i_popal(self, i, o):
        return ['edi = LD32(M, esp); esi = LD32(M, esp + 4); ebp = LD32(M, esp + 8); ebx = LD32(M, esp + 16);',
                'edx = LD32(M, esp + 20); ecx = LD32(M, esp + 24); eax = LD32(M, esp + 28); esp += 32;']

    def i_pushfd(self, i, o): return self.push(f'({EFL}) | 0x202u | (c->df << 10)')
    def i_popfd(self, i, o):
        return [f'{{ uint32_t fl = LD32(M, esp); esp += 4; c->df = (fl >> 10) & 1u;', self.raw('fl & FL_ARITH'), '}']

    def i_leave(self, i, o): return ['esp = ebp; ebp = LD32(M, esp); esp += 4;']

    def i_enter(self, i, o):
        if o[1].imm != 0:
            return None
        return self.push('ebp') + [f'ebp = esp; esp -= {hx(o[0].imm)};']

    def i_xlatb(self, i, o): return ['eax = (eax & 0xffffff00u) | LD8(M, ebx + (eax & 0xffu));']

    def i_cpuid(self, i, o): return [SYNC, 'a64_cpuid(c);', RELOAD]
    def i_rdtsc(self, i, o): return ['{ uint64_t t = a64_rdtsc(); eax = (uint32_t)t; edx = (uint32_t)(t >> 32); }']

    def setcc(self, cc): return lambda i, o: [self.wr(o[0], COND.format(cc=cc))]
    def cmovcc(self, cc): return lambda i, o: [f'if ({COND.format(cc=cc)}) {{', self.wr(o[0], self.rd(o[1])), '}']

    def __getattr__(self, name):
        if name.startswith('i_set') and name[5:] in CC: return self.setcc(CC[name[5:]])
        if name.startswith('i_cmov') and name[6:] in CC: return self.cmovcc(CC[name[6:]])
        if name.startswith('i_') and name[2:] in STRING_OPS: return lambda i, o: self.string(i, o)
        if name.startswith('i_') and name[2:] in FCMOV: return lambda i, o: self.fcmov(i, o, FCMOV[name[2:]])
        if name.startswith('i_') and name[2:] in X87_ARITH or name[2:-1] in X87_ARITH:
            return lambda i, o: self.farith(i, o)
        if name.startswith('i_cmp') and name[-2:] in ('ss', 'sd', 'ps', 'pd') and name[5:-2] in SSE_PRED:
            return lambda i, o: self.ssecmp(i, o, SSE_PRED[name[5:-2]], name[-2:])
        raise AttributeError(name)

    # ---------- string instructions ----------
    def string(self, i, o):
        mn = i.mnemonic.split()
        rep = mn[0] if len(mn) > 1 else ''
        base, s = mn[-1][:-1], {'b': 1, 'w': 2, 'd': 4}[mn[-1][-1]]
        step = f'(c->df ? -{s} : {s})'
        acc = self.fake({1: 'al', 2: 'ax', 4: 'eax'}[s])
        if base == 'movs': body = f'ST{8 * s}(M, edi, LD{8 * s}(M, esi)); esi += {step}; edi += {step};'
        elif base == 'stos': body = f'ST{8 * s}(M, edi, ({CT[s]})eax); edi += {step};'
        elif base == 'lods': body = self.wr(acc, f'LD{8 * s}(M, esi)') + f' esi += {step};'
        elif base == 'cmps': body = f'{{ uint32_t a = LD{8 * s}(M, esi), b = LD{8 * s}(M, edi); {self.setf("F_SUB", s, "a - b", "a", "b")} }} esi += {step}; edi += {step};'
        elif base == 'scas': body = f'{{ uint32_t a = eax & {MASK[s]}, b = LD{8 * s}(M, edi); {self.setf("F_SUB", s, "a - b", "a", "b")} }} edi += {step};'
        else: return None
        if not rep:
            return [body]
        if base == 'stos' and s == 1:      # the common memset: one native call, same result
            return ['if (ecx && !c->df) { memset(MEM(edi), (int)(eax & 0xff), ecx); edi += ecx; ecx = 0; }',
                    f'while (ecx) {{ {body} ecx--; }}']
        if base == 'movs' and s in (1, 4):  # the common memcpy: forward copies that do not overlap the source ahead
            n = 'ecx' if s == 1 else 'ecx * 4u'
            return [f'if (ecx && !c->df && (edi - esi >= {n})) {{ memmove(MEM(edi), MEM(esi), {n}); esi += {n}; edi += {n}; ecx = 0; }}',
                    f'while (ecx) {{ {body} ecx--; }}']
        if base in ('cmps', 'scas'):
            stop = '!f_zf(fop, fres)' if rep in ('rep', 'repe', 'repz') else 'f_zf(fop, fres)'
            return [f'while (ecx) {{ {body} ecx--; if ({stop}) break; }}']
        return [f'while (ecx) {{ {body} ecx--; }}']

    # ---------- x87 ----------
    def fsrc(self, op):
        """value of an x87 source operand as a double"""
        if op.type == X.X86_OP_REG:
            return f'ST({self.reg(op.reg)[3]})'
        return {4: 'LDF(M, {a})', 8: 'LDD(M, {a})', 10: 'f80_load(MEM({a}))'}[op.size].format(a=self.ea(op))

    def isrc(self, op):
        return {2: '(double)(int16_t)LD16(M, {a})', 4: '(double)(int32_t)LD32(M, {a})', 8: '(double)(int64_t)LD64(M, {a})'}[op.size].format(a=self.ea(op))

    def i_fld(self, i, o): return [f'{{ double v = {self.fsrc(o[0])}; fpush(c, v); }}']
    def i_fild(self, i, o): return [f'fpush(c, {self.isrc(o[0])});']

    def fstore(self, op, v):
        if op.type == X.X86_OP_REG:
            return f'ST({self.reg(op.reg)[3]}) = {v};'
        a = self.ea(op)
        return {4: f'STF(M, {a}, (float){v});', 8: f'STD_(M, {a}, {v});', 10: f'f80_store(MEM({a}), {v});'}[op.size]

    def i_fst(self, i, o): return [self.fstore(o[0], 'ST(0)')]
    def i_fstp(self, i, o): return [self.fstore(o[0], 'ST(0)'), 'fpop(c);']

    def i_fist(self, i, o, pop=False, tr=False):
        s = o[0].size
        v = 'ST(0)' if not tr else 'trunc(ST(0))'
        st = f'ST{8 * s}(M, {self.ea(o[0])}, ({CT[s]})fist{8 * s}(c, {v}));'
        return [st] + (['fpop(c);'] if pop else [])

    def i_fistp(self, i, o): return self.i_fist(i, o, True)
    def i_fisttp(self, i, o): return self.i_fist(i, o, True, True)

    def i_fld1(self, i, o): return ['fpush(c, 1.0);']
    def i_fldz(self, i, o): return ['fpush(c, 0.0);']
    def i_fldpi(self, i, o): return ['fpush(c, M_PI);']
    def i_fldl2e(self, i, o): return ['fpush(c, M_LOG2E);']
    def i_fldl2t(self, i, o): return ['fpush(c, 3.321928094887362347870319429489390175864831393);']
    def i_fldlg2(self, i, o): return ['fpush(c, 0.301029995663981195213738894724493026768189881);']
    def i_fldln2(self, i, o): return ['fpush(c, M_LN2);']

    def i_fxch(self, i, o):
        k = self.reg(o[-1].reg)[3] if o else '1'
        return [f'{{ double t = ST(0); ST(0) = ST({k}); ST({k}) = t; }}']

    def farith(self, i, o):
        m = i.mnemonic
        base = m[1:]
        pop = base.endswith('p') and 'f' + base[:-1] in X87_ARITH
        if pop: base = base[:-1]
        integer = base.startswith('i')
        if integer: base = base[1:]
        rev = base.endswith('r')
        opn = {'add': '+', 'sub': '-', 'subr': '-', 'mul': '*', 'div': '/', 'divr': '/'}[base]
        if not o:                                   # faddp with no operands = faddp st(1), st(0)
            dst, src = 'ST(1)', 'ST(0)'; pop = True
        elif o[0].type == X.X86_OP_MEM:
            dst, src = 'ST(0)', self.isrc(o[0]) if integer else self.fsrc(o[0])
        elif len(o) == 2:
            dst, src = f'ST({self.reg(o[0].reg)[3]})', f'ST({self.reg(o[1].reg)[3]})'
        elif pop:
            dst, src = f'ST({self.reg(o[0].reg)[3]})', 'ST(0)'
        else:
            dst, src = 'ST(0)', f'ST({self.reg(o[0].reg)[3]})'
        e = f'{src} {opn} {dst}' if rev else f'{dst} {opn} {src}'
        return [f'{{ double v = {e}; {dst} = v; }}'] + (['fpop(c);'] if pop else [])

    def i_fchs(self, i, o): return ['ST(0) = -ST(0);']
    def i_fabs(self, i, o): return ['ST(0) = fabs(ST(0));']
    def i_fsqrt(self, i, o): return ['ST(0) = sqrt(ST(0));']
    def i_fsin(self, i, o): return ['ST(0) = sin(ST(0)); c->fsw &= ~0x400;']
    def i_fcos(self, i, o): return ['ST(0) = cos(ST(0)); c->fsw &= ~0x400;']
    def i_fsincos(self, i, o): return ['{ double v = ST(0); ST(0) = sin(v); fpush(c, cos(v)); c->fsw &= ~0x400; }']
    def i_fptan(self, i, o): return ['ST(0) = tan(ST(0)); fpush(c, 1.0); c->fsw &= ~0x400;']
    def i_fpatan(self, i, o): return ['{ double v = atan2(ST(1), ST(0)); fpop(c); ST(0) = v; }']
    def i_frndint(self, i, o): return ['ST(0) = frnd(c, ST(0));']
    def i_fscale(self, i, o): return ['ST(0) = ldexp(ST(0), (int)trunc(ST(1)));']
    def i_f2xm1(self, i, o): return ['ST(0) = exp2(ST(0)) - 1.0;']
    def i_fyl2x(self, i, o): return ['{ double v = ST(1) * log2(ST(0)); fpop(c); ST(0) = v; }']
    def i_fyl2xp1(self, i, o): return ['{ double v = ST(1) * log2(ST(0) + 1.0); fpop(c); ST(0) = v; }']
    def i_fprem(self, i, o): return ['ST(0) = fmod(ST(0), ST(1)); c->fsw &= ~0x400;']
    def i_fprem1(self, i, o): return ['ST(0) = remainder(ST(0), ST(1)); c->fsw &= ~0x400;']
    def i_fxtract(self, i, o): return ['{ double v = ST(0); int e = 0; double f = frexp(v, &e); ST(0) = (double)(e - 1); fpush(c, f * 2.0); }']

    def fcompare(self, i, o, pops, integer=False):
        if not o: src = 'ST(1)'
        elif o[0].type == X.X86_OP_MEM: src = self.isrc(o[0]) if integer else self.fsrc(o[0])
        else: src = f'ST({self.reg(o[-1].reg)[3]})'
        return [f'fcom_set(c, ST(0), {src});'] + ['fpop(c);'] * pops

    def i_fcom(self, i, o): return self.fcompare(i, o, 0)
    def i_fcomp(self, i, o): return self.fcompare(i, o, 1)
    def i_fcompp(self, i, o): return self.fcompare(i, o, 2)
    i_fucom, i_fucomp, i_fucompp = i_fcom, i_fcomp, i_fcompp
    def i_ficom(self, i, o): return self.fcompare(i, o, 0, True)
    def i_ficomp(self, i, o): return self.fcompare(i, o, 1, True)
    def i_ftst(self, i, o): return ['fcom_set(c, ST(0), 0.0);']

    def fcomi(self, i, o, pop):
        src = f'ST({self.reg(o[-1].reg)[3]})' if o else 'ST(1)'
        return [self.raw(f'fcomi_flags(ST(0), {src})')] + (['fpop(c);'] if pop else [])

    def i_fcomi(self, i, o): return self.fcomi(i, o, False)
    def i_fucomi(self, i, o): return self.fcomi(i, o, False)
    def i_fcomip(self, i, o): return self.fcomi(i, o, True)
    def i_fucomip(self, i, o): return self.fcomi(i, o, True)
    i_fcompi, i_fucompi = i_fcomip, i_fucomip

    def i_fxam(self, i, o):
        # C3 C2 C0: 101 empty, 001 nan, 011 infinity, 010 normal, 100 zero, 110 denormal; C1 = sign
        return ['{ double v = ST(0); uint16_t cc = c->ftag[c->top] ? 0x4100 : isnan(v) ? 0x0100 : isinf(v) ? 0x0500 : v == 0 ? 0x4000 : fpclassify(v) == FP_SUBNORMAL ? 0x4400 : 0x0400;',
                'if (signbit(v)) cc |= 0x200; c->fsw = (uint16_t)((c->fsw & ~0x4700u) | cc); }']

    def i_fnstsw(self, i, o):
        if o and o[0].type == X.X86_OP_MEM:
            return [f'ST16(M, {self.ea(o[0])}, fsw_read(c));']
        return ['eax = (eax & 0xffff0000u) | fsw_read(c);']
    i_fstsw = i_fnstsw

    def i_fnstcw(self, i, o): return [f'ST16(M, {self.ea(o[0])}, c->fcw);']
    i_fstcw = i_fnstcw
    def i_fldcw(self, i, o): return [f'c->fcw = LD16(M, {self.ea(o[0])});']
    def i_fnclex(self, i, o): return ['c->fsw &= 0x4700u;']
    i_fclex = i_fnclex
    def i_fninit(self, i, o): return ['c->fcw = 0x37f; c->fsw = 0; c->top = 0; memset(c->ftag, 1, 8);']
    i_finit = i_fninit
    def i_ffree(self, i, o): return [f'c->ftag[(c->top + {self.reg(o[0].reg)[3]}) & 7] = 1;']
    def i_fincstp(self, i, o): return ['c->top = (c->top + 1) & 7;']
    def i_fdecstp(self, i, o): return ['c->top = (c->top - 1) & 7;']

    def fcmov(self, i, o, cc):
        return [f'if ({COND.format(cc=cc)}) ST(0) = ST({self.reg(o[1].reg)[3]});']

    def fenv(self, i, o, save):
        # the 28-byte protected-mode environment: control, status, tag words (each in a dword), pointers zero
        a = self.ea(o[0])
        if save:
            return [f'{{ uint32_t ea = {a}; uint32_t tw = 0; for (int k = 0; k < 8; k++) tw |= (c->ftag[k] ? 3u : 0u) << (2 * k);',
                    'ST32(M, ea, c->fcw | 0xffff0000u); ST32(M, ea + 4, fsw_read(c) | 0xffff0000u); ST32(M, ea + 8, tw | 0xffff0000u);',
                    'for (int k = 12; k < 28; k += 4) ST32(M, ea + k, 0); }']
        return [f'{{ uint32_t ea = {a}; c->fcw = LD16(M, ea); uint16_t sw = LD16(M, ea + 4); c->fsw = sw & 0xc7ffu; c->top = (sw >> 11) & 7;',
                'uint16_t tw = LD16(M, ea + 8); for (int k = 0; k < 8; k++) c->ftag[k] = ((tw >> (2 * k)) & 3) == 3; }']

    def i_fnstenv(self, i, o): return self.fenv(i, o, True)
    i_fstenv = i_fnstenv
    def i_fldenv(self, i, o): return self.fenv(i, o, False)

    def i_fnsave(self, i, o):
        a = self.ea(o[0])
        return self.fenv(i, o, True) + [f'{{ uint32_t ea = {a} + 28; for (int k = 0; k < 8; k++) f80_store(MEM(ea + 10 * k), ST(k)); }}',
                                        'c->fcw = 0x37f; c->fsw = 0; c->top = 0; memset(c->ftag, 1, 8);']
    i_fsave = i_fnsave

    def i_frstor(self, i, o):
        a = self.ea(o[0])
        return self.fenv(i, o, False) + [f'{{ uint32_t ea = {a} + 28; for (int k = 0; k < 8; k++) ST(k) = f80_load(MEM(ea + 10 * k)); }}']

    # ---------- SSE ----------
    def xsrc(self, op, size=16):
        """(prelude, C name of an xmm_t holding the operand)"""
        if op.type == X.X86_OP_REG:
            return [], self.xr(op)
        a = self.ea(op)
        if size == 16:
            return [f'xmm_t s_; LDX(M, {a}, &s_);'], 's_'
        return [f'xmm_t s_ = {{0}}; memcpy(&s_, MEM({a}), {size});'], 's_'

    def xbin(self, o, lanes, expr, msize=16):
        """dst.lane[k] = expr(d, s) for each lane; expr uses {d} and {s}"""
        pre, s = self.xsrc(o[1], msize)
        d = self.xr(o[0])
        fld, n = lanes
        body = expr.format(d=f'd_.{fld}[k]', s=f'{s}.{fld}[k]')
        return ['{'] + pre + [f'xmm_t d_ = {d}; for (int k = 0; k < {n}; k++) d_.{fld}[k] = {body}; {d} = d_; }}']

    def xscalar(self, o, fld, expr, size):
        pre, s = self.xsrc(o[1], size)
        d = self.xr(o[0])
        return ['{'] + pre + [f'{d}.{fld}[0] = {expr.format(d=f"{d}.{fld}[0]", s=f"{s}.{fld}[0]")}; }}']

    def i_movaps(self, i, o):
        if o[0].type == X.X86_OP_MEM:
            return [f'STX(M, {self.ea(o[0])}, &{self.xr(o[1])});']
        pre, s = self.xsrc(o[1])
        return ['{'] + pre + [f'{self.xr(o[0])} = {s}; }}']
    i_movups = i_movapd = i_movupd = i_movdqa = i_movdqu = i_movntps = i_movntpd = i_movntdq = i_lddqu = i_movaps

    def i_movss(self, i, o):
        if o[0].type == X.X86_OP_MEM:
            return [f'ST32(M, {self.ea(o[0])}, {self.xr(o[1])}.d[0]);']
        if o[1].type == X.X86_OP_MEM:
            return [f'{{ xmm_t v = {{0}}; v.d[0] = LD32(M, {self.ea(o[1])}); {self.xr(o[0])} = v; }}']
        return [f'{self.xr(o[0])}.d[0] = {self.xr(o[1])}.d[0];']

    def i_movsd(self, i, o):
        if o[0].type == X.X86_OP_REG and self.reg(o[0].reg).startswith('xmm') or o[1].type == X.X86_OP_REG and self.reg(o[1].reg).startswith('xmm'):
            if o[0].type == X.X86_OP_MEM:
                return [f'ST64(M, {self.ea(o[0])}, {self.xr(o[1])}.q[0]);']
            if o[1].type == X.X86_OP_MEM:
                return [f'{{ xmm_t v = {{0}}; v.q[0] = LD64(M, {self.ea(o[1])}); {self.xr(o[0])} = v; }}']
            return [f'{self.xr(o[0])}.q[0] = {self.xr(o[1])}.q[0];']
        return self.string(i, o)

    def i_movd(self, i, o):
        if o[0].type == X.X86_OP_REG and self.reg(o[0].reg).startswith('xmm'):
            return [f'{{ xmm_t v = {{0}}; v.d[0] = {self.rd(o[1])}; {self.xr(o[0])} = v; }}']
        if o[0].type == X.X86_OP_REG and self.reg(o[0].reg).startswith('mm') or o[1].type == X.X86_OP_REG and self.reg(o[1].reg).startswith('mm'):
            return None
        return [self.wr(o[0], f'{self.xr(o[1])}.d[0]')]

    def i_movq(self, i, o):
        if any(op.type == X.X86_OP_REG and self.reg(op.reg).startswith('mm') for op in o):
            return None
        if o[0].type == X.X86_OP_MEM:
            return [f'ST64(M, {self.ea(o[0])}, {self.xr(o[1])}.q[0]);']
        pre, s = self.xsrc(o[1], 8)
        return ['{'] + pre + [f'xmm_t v = {{0}}; v.q[0] = {s}.q[0]; {self.xr(o[0])} = v; }}']

    def i_movlps(self, i, o):
        if o[0].type == X.X86_OP_MEM:
            return [f'ST64(M, {self.ea(o[0])}, {self.xr(o[1])}.q[0]);']
        return [f'{self.xr(o[0])}.q[0] = LD64(M, {self.ea(o[1])});']
    i_movlpd = i_movlps

    def i_movhps(self, i, o):
        if o[0].type == X.X86_OP_MEM:
            return [f'ST64(M, {self.ea(o[0])}, {self.xr(o[1])}.q[1]);']
        return [f'{self.xr(o[0])}.q[1] = LD64(M, {self.ea(o[1])});']
    i_movhpd = i_movhps

    def i_movhlps(self, i, o): return [f'{self.xr(o[0])}.q[0] = {self.xr(o[1])}.q[1];']
    def i_movlhps(self, i, o): return [f'{self.xr(o[0])}.q[1] = {self.xr(o[1])}.q[0];']

    def i_movmskps(self, i, o):
        x = self.xr(o[1])
        return [self.wr(o[0], f'({x}.d[0] >> 31) | ({x}.d[1] >> 31) << 1 | ({x}.d[2] >> 31) << 2 | ({x}.d[3] >> 31) << 3')]

    def i_movmskpd(self, i, o):
        x = self.xr(o[1])
        return [self.wr(o[0], f'(uint32_t)({x}.q[0] >> 63) | (uint32_t)({x}.q[1] >> 63) << 1')]

    def i_pmovmskb(self, i, o):
        x = self.xr(o[1])
        return [f'{{ uint32_t r = 0; for (int k = 0; k < 16; k++) r |= (uint32_t)({x}.b[k] >> 7) << k;', self.wr(o[0], 'r'), '}']

    def i_sqrtss(self, i, o): return self.xscalar(o, 'f', 'sqrtf({s})', 4)
    def i_sqrtsd(self, i, o): return self.xscalar(o, 'g', 'sqrt({s})', 8)
    def i_sqrtps(self, i, o): return self.xbin(o, ('f', 4), 'sqrtf({s})')
    def i_sqrtpd(self, i, o): return self.xbin(o, ('g', 2), 'sqrt({s})')
    def i_rcpss(self, i, o): return self.xscalar(o, 'f', '1.0f / {s}', 4)
    def i_rcpps(self, i, o): return self.xbin(o, ('f', 4), '1.0f / {s}')
    def i_rsqrtss(self, i, o): return self.xscalar(o, 'f', '1.0f / sqrtf({s})', 4)
    def i_rsqrtps(self, i, o): return self.xbin(o, ('f', 4), '1.0f / sqrtf({s})')

    def i_andps(self, i, o): return self.xbin(o, ('q', 2), '{d} & {s}')
    def i_andnps(self, i, o): return self.xbin(o, ('q', 2), '~{d} & {s}')
    def i_orps(self, i, o): return self.xbin(o, ('q', 2), '{d} | {s}')
    def i_xorps(self, i, o):
        if o[1].type == X.X86_OP_REG and o[0].reg == o[1].reg:
            return [f'memset(&{self.xr(o[0])}, 0, 16);']
        return self.xbin(o, ('q', 2), '{d} ^ {s}')
    i_andpd = i_pand = i_andps
    i_andnpd = i_pandn = i_andnps
    i_orpd = i_por = i_orps
    i_xorpd = i_pxor = i_xorps

    def comis(self, i, o, dbl):
        pre, s = self.xsrc(o[1], 8 if dbl else 4)
        f = 'g' if dbl else 'f'
        return ['{'] + pre + [self.raw(f'fcomi_flags({self.xr(o[0])}.{f}[0], {s}.{f}[0])'), '}']

    def i_comiss(self, i, o): return self.comis(i, o, False)
    def i_ucomiss(self, i, o): return self.comis(i, o, False)
    def i_comisd(self, i, o): return self.comis(i, o, True)
    def i_ucomisd(self, i, o): return self.comis(i, o, True)

    def ssecmp(self, i, o, pred, kind):
        f, n, sz, w = {'ss': ('f', 1, 4, 'd'), 'sd': ('g', 1, 8, 'q'), 'ps': ('f', 4, 16, 'd'), 'pd': ('g', 2, 16, 'q')}[kind]
        pre, s = self.xsrc(o[1], sz)
        d = self.xr(o[0])
        ones = '0xffffffffu' if w == 'd' else '~0ull'
        return ['{'] + pre + [f'xmm_t d_ = {d}; for (int k = 0; k < {n}; k++) d_.{w}[k] = sse_cmp({pred}, {d}.{f}[k], {s}.{f}[k]) ? {ones} : 0; {d} = d_; }}']

    # conversions
    def i_cvtsi2ss(self, i, o): return [f'{self.xr(o[0])}.f[0] = (float)(int32_t){self.rd(o[1])};']
    def i_cvtsi2sd(self, i, o): return [f'{self.xr(o[0])}.g[0] = (double)(int32_t){self.rd(o[1])};']
    def i_cvtss2sd(self, i, o):
        pre, s = self.xsrc(o[1], 4)
        return ['{'] + pre + [f'{self.xr(o[0])}.g[0] = (double){s}.f[0]; }}']
    def i_cvtsd2ss(self, i, o):
        pre, s = self.xsrc(o[1], 8)
        return ['{'] + pre + [f'{self.xr(o[0])}.f[0] = (float){s}.g[0]; }}']
    def cvt2si(self, o, dbl, tr):
        pre, s = self.xsrc(o[1], 8 if dbl else 4)
        return ['{'] + pre + [self.wr(o[0], f'cvt_i32({s}.{"g" if dbl else "f"}[0], {int(tr)}, c->mxcsr)'), '}']
    def i_cvtss2si(self, i, o): return self.cvt2si(o, False, False)
    def i_cvttss2si(self, i, o): return self.cvt2si(o, False, True)
    def i_cvtsd2si(self, i, o): return self.cvt2si(o, True, False)
    def i_cvttsd2si(self, i, o): return self.cvt2si(o, True, True)
    def i_cvtdq2ps(self, i, o): return self.xconv(o, 'f', 4, 'sd', '(float)')
    def xconv(self, o, df, n, sf, cast, ssize=16):
        pre, s = self.xsrc(o[1], ssize)
        d = self.xr(o[0])
        return ['{'] + pre + [f'xmm_t d_ = {{0}}; for (int k = 0; k < {n}; k++) d_.{df}[k] = {cast}{s}.{sf}[k]; {d} = d_; }}']
    def i_cvtps2dq(self, i, o):
        pre, s = self.xsrc(o[1])
        return ['{'] + pre + [f'xmm_t d_; for (int k = 0; k < 4; k++) d_.sd[k] = cvt_i32({s}.f[k], 0, c->mxcsr); {self.xr(o[0])} = d_; }}']
    def i_cvttps2dq(self, i, o):
        pre, s = self.xsrc(o[1])
        return ['{'] + pre + [f'xmm_t d_; for (int k = 0; k < 4; k++) d_.sd[k] = cvt_i32({s}.f[k], 1, 0); {self.xr(o[0])} = d_; }}']
    def i_cvtps2pd(self, i, o): return self.xconv(o, 'g', 2, 'f', '(double)', 8)
    def i_cvtpd2ps(self, i, o): return self.xconv(o, 'f', 2, 'g', '(float)')
    def i_cvtdq2pd(self, i, o): return self.xconv(o, 'g', 2, 'sd', '(double)', 8)
    def i_cvttpd2dq(self, i, o):
        pre, s = self.xsrc(o[1])
        return ['{'] + pre + [f'xmm_t d_ = {{0}}; for (int k = 0; k < 2; k++) d_.sd[k] = cvt_i32({s}.g[k], 1, 0); {self.xr(o[0])} = d_; }}']
    def i_cvtpd2dq(self, i, o):
        pre, s = self.xsrc(o[1])
        return ['{'] + pre + [f'xmm_t d_ = {{0}}; for (int k = 0; k < 2; k++) d_.sd[k] = cvt_i32({s}.g[k], 0, c->mxcsr); {self.xr(o[0])} = d_; }}']

    # shuffles
    def i_shufps(self, i, o):
        pre, s = self.xsrc(o[1]); d = self.xr(o[0]); k = o[2].imm
        return ['{'] + pre + [f'xmm_t d_; d_.d[0] = {d}.d[{k & 3}]; d_.d[1] = {d}.d[{(k >> 2) & 3}]; d_.d[2] = {s}.d[{(k >> 4) & 3}]; d_.d[3] = {s}.d[{(k >> 6) & 3}]; {d} = d_; }}']
    def i_shufpd(self, i, o):
        pre, s = self.xsrc(o[1]); d = self.xr(o[0]); k = o[2].imm
        return ['{'] + pre + [f'xmm_t d_; d_.q[0] = {d}.q[{k & 1}]; d_.q[1] = {s}.q[{(k >> 1) & 1}]; {d} = d_; }}']
    def i_pshufd(self, i, o):
        pre, s = self.xsrc(o[1]); d = self.xr(o[0]); k = o[2].imm
        return ['{'] + pre + [f'xmm_t d_; ' + ' '.join(f'd_.d[{j}] = {s}.d[{(k >> (2 * j)) & 3}];' for j in range(4)) + f' {d} = d_; }}']
    def i_pshuflw(self, i, o):
        pre, s = self.xsrc(o[1]); d = self.xr(o[0]); k = o[2].imm
        return ['{'] + pre + [f'xmm_t d_ = {s}; ' + ' '.join(f'd_.w[{j}] = {s}.w[{(k >> (2 * j)) & 3}];' for j in range(4)) + f' {d} = d_; }}']
    def i_pshufhw(self, i, o):
        pre, s = self.xsrc(o[1]); d = self.xr(o[0]); k = o[2].imm
        return ['{'] + pre + [f'xmm_t d_ = {s}; ' + ' '.join(f'd_.w[{4 + j}] = {s}.w[{4 + ((k >> (2 * j)) & 3)}];' for j in range(4)) + f' {d} = d_; }}']

    def unpck(self, o, fld, n, hi):
        pre, s = self.xsrc(o[1]); d = self.xr(o[0]); h = n if hi else 0
        return ['{'] + pre + [f'xmm_t d_; for (int k = 0; k < {n}; k++) {{ d_.{fld}[2 * k] = {d}.{fld}[{h} + k]; d_.{fld}[2 * k + 1] = {s}.{fld}[{h} + k]; }} {d} = d_; }}']
    def i_unpcklps(self, i, o): return self.unpck(o, 'd', 2, False)
    def i_unpckhps(self, i, o): return self.unpck(o, 'd', 2, True)
    def i_unpcklpd(self, i, o): return self.unpck(o, 'q', 1, False)
    def i_unpckhpd(self, i, o): return self.unpck(o, 'q', 1, True)
    def i_punpcklbw(self, i, o): return self.unpck(o, 'b', 8, False)
    def i_punpckhbw(self, i, o): return self.unpck(o, 'b', 8, True)
    def i_punpcklwd(self, i, o): return self.unpck(o, 'w', 4, False)
    def i_punpckhwd(self, i, o): return self.unpck(o, 'w', 4, True)
    def i_punpckldq(self, i, o): return self.unpck(o, 'd', 2, False)
    def i_punpckhdq(self, i, o): return self.unpck(o, 'd', 2, True)
    i_punpcklqdq, i_punpckhqdq = i_unpcklpd, i_unpckhpd

    def pack(self, o, sfld, n, dfld, sat):
        pre, s = self.xsrc(o[1]); d = self.xr(o[0])
        return ['{'] + pre + [f'xmm_t d_; for (int k = 0; k < {n}; k++) {{ d_.{dfld}[k] = {sat}({d}.{sfld}[k]); d_.{dfld}[{n} + k] = {sat}({s}.{sfld}[k]); }} {d} = d_; }}']
    def i_packuswb(self, i, o): return self.pack(o, 'sw', 8, 'b', 'sat_u8')
    def i_packsswb(self, i, o): return self.pack(o, 'sw', 8, 'sb', 'sat_s8')
    def i_packssdw(self, i, o): return self.pack(o, 'sd', 4, 'sw', 'sat_s16')
    def i_packusdw(self, i, o): return self.pack(o, 'sd', 4, 'w', 'sat_u16')

    def pshift(self, i, o, fld, n, bits, kind):
        d = self.xr(o[0])
        if o[1].type == X.X86_OP_IMM:
            cnt = hx(o[1].imm & 0xff)
            pre = []
        else:
            pre, s = self.xsrc(o[1])
            cnt = f'({s}.q[0] > 255 ? 255u : (uint32_t){s}.q[0])'
        if kind == 'l': e = f'k_ >= {bits} ? 0 : {d}.{fld}[k] << k_'
        elif kind == 'r': e = f'k_ >= {bits} ? 0 : {d}.{fld}[k] >> k_'
        else: e = f'{d}.s{fld}[k] >> (k_ >= {bits} ? {bits - 1} : k_)'
        return ['{'] + pre + [f'uint32_t k_ = {cnt}; for (int k = 0; k < {n}; k++) {d}.{fld}[k] = {e}; }}']
    def i_psllw(self, i, o): return self.pshift(i, o, 'w', 8, 16, 'l')
    def i_pslld(self, i, o): return self.pshift(i, o, 'd', 4, 32, 'l')
    def i_psllq(self, i, o): return self.pshift(i, o, 'q', 2, 64, 'l')
    def i_psrlw(self, i, o): return self.pshift(i, o, 'w', 8, 16, 'r')
    def i_psrld(self, i, o): return self.pshift(i, o, 'd', 4, 32, 'r')
    def i_psrlq(self, i, o): return self.pshift(i, o, 'q', 2, 64, 'r')
    def i_psraw(self, i, o): return self.pshift(i, o, 'w', 8, 16, 'a')
    def i_psrad(self, i, o): return self.pshift(i, o, 'd', 4, 32, 'a')
    def i_pslldq(self, i, o):
        d, k = self.xr(o[0]), min(o[1].imm, 16)
        return [f'{{ xmm_t d_ = {{0}}; memcpy(d_.b + {k}, {d}.b, {16 - k}); {d} = d_; }}']
    def i_psrldq(self, i, o):
        d, k = self.xr(o[0]), min(o[1].imm, 16)
        return [f'{{ xmm_t d_ = {{0}}; memcpy(d_.b, {d}.b + {k}, {16 - k}); {d} = d_; }}']

    def i_pmullw(self, i, o): return self.xbin(o, ('sw', 8), '(int16_t)({d} * {s})')
    def i_pmulhw(self, i, o): return self.xbin(o, ('sw', 8), '(int16_t)(((int32_t){d} * {s}) >> 16)')
    def i_pmulhuw(self, i, o): return self.xbin(o, ('w', 8), '(uint16_t)(((uint32_t){d} * {s}) >> 16)')
    def i_pmulld(self, i, o): return self.xbin(o, ('d', 4), '{d} * {s}')
    def i_pmuludq(self, i, o):
        pre, s = self.xsrc(o[1]); d = self.xr(o[0])
        return ['{'] + pre + [f'xmm_t d_; d_.q[0] = (uint64_t){d}.d[0] * {s}.d[0]; d_.q[1] = (uint64_t){d}.d[2] * {s}.d[2]; {d} = d_; }}']
    def i_pmaddwd(self, i, o):
        pre, s = self.xsrc(o[1]); d = self.xr(o[0])
        return ['{'] + pre + [f'xmm_t d_; for (int k = 0; k < 4; k++) d_.sd[k] = (int32_t){d}.sw[2 * k] * {s}.sw[2 * k] + (int32_t){d}.sw[2 * k + 1] * {s}.sw[2 * k + 1]; {d} = d_; }}']
    def i_psadbw(self, i, o):
        pre, s = self.xsrc(o[1]); d = self.xr(o[0])
        return ['{'] + pre + [f'xmm_t d_ = {{0}}; for (int h = 0; h < 2; h++) {{ uint32_t t = 0; for (int k = 0; k < 8; k++) {{ int v = (int){d}.b[8 * h + k] - {s}.b[8 * h + k]; t += (uint32_t)(v < 0 ? -v : v); }} d_.q[h] = t; }} {d} = d_; }}']

    def i_ldmxcsr(self, i, o): return [f'c->mxcsr = LD32(M, {self.ea(o[0])});']
    def i_stmxcsr(self, i, o): return [f'ST32(M, {self.ea(o[0])}, c->mxcsr);']
    def i_movnti(self, i, o): return [self.wr(o[0], self.rd(o[1]))]

    def i_pinsrw(self, i, o):
        return [f'{self.xr(o[0])}.w[{o[2].imm & 7}] = (uint16_t){self.rd(o[1], 2)};']
    def i_pextrw(self, i, o):
        return [self.wr(o[0], f'{self.xr(o[1])}.w[{o[2].imm & 7}]')]

    # ---------- emission ----------
    def emit(self, prefix, outdir, shard_blocks=4000):
        self.prefix = prefix
        pe, ins = self.pe, self.rw.insns
        self.blocks = self.leaders()
        order = sorted(self.blocks)
        os.makedirs(outdir, exist_ok=True)
        hdr = os.path.join(outdir, f'{prefix}.h')
        with open(hdr, 'w') as f:
            f.write('/* generated by pe2mac/lift_a64.py - do not edit */\n#pragma once\n#include "x86cpu.h"\n')
            for r in order:
                f.write(f'__attribute__((visibility("hidden"))) void {self.B(r)}(cpu_t *c);\n')
        files, nblk = [], 0
        for k in range(0, len(order), shard_blocks):
            path = os.path.join(outdir, f'{prefix}_{k // shard_blocks:03d}.c')
            files.append(path)
            with open(path, 'w') as f:
                f.write(f'/* generated by pe2mac/lift_a64.py - do not edit */\n#include "{prefix}.h"\n')
                for r in order[k:k + shard_blocks]:
                    f.write(self.block(r))
                    nblk += 1
        # the block map: every block start, sorted by guest address
        with open(os.path.join(outdir, f'{prefix}_map.c'), 'w') as f:
            f.write(f'/* generated by pe2mac/lift_a64.py - do not edit */\n#include "{prefix}.h"\n'
                    '#include "pe2.h"\n')
            f.write(f'static const pe2_entry map[] = {{\n')
            for r in order:
                f.write(f'    {{{r + pe.base:#x}u, 0, (uint64_t)(uintptr_t){self.B(r)}}},\n')
            f.write('};\n')
            f.write(f'const pe2_moddesc {prefix}_mod = {{{pe.base:#x}u, {len(order)}u, map, 0, 0}};\n')
        self.stats = dict(blocks=len(order), instructions=len(ins), shards=len(files))
        return files

    def block(self, start):
        ins = self.rw.insns
        out = [f'void {self.B(start)}(cpu_t *restrict c) {{', '    ' + LOAD]
        rva = start
        while True:
            i = ins[rva]
            out.append(f'    /* {i.address:08x} {i.mnemonic} {i.op_str} */')
            try:
                lines, ends = self.insn(rva, i)
            except Unlifted as e:
                key = str(e)
                self.unimpl[key].append(i.address)
                lines, ends = [SYNC, f'a64_unimpl(c, {hx(i.address)}, "{i.mnemonic} {i.op_str}");'], True
            except (KeyError, IndexError, AttributeError, ValueError) as e:
                self.unimpl[f'{i.mnemonic}:{type(e).__name__}'].append(i.address)
                lines, ends = [SYNC, f'a64_unimpl(c, {hx(i.address)}, "{i.mnemonic} {i.op_str}");'], True
            out += ['    ' + ln for ln in lines]
            if ends:
                break
            nxt = rva + i.size
            if nxt in self.blocks or nxt not in ins:
                out += ['    ' + ln for ln in self.goto(nxt)]
                break
            rva = nxt
        out.append('}\n')
        return '\n'.join(out) + '\n'


STRING_OPS = {f'{p}{b}{s}' for p in ('', 'rep ', 'repe ', 'repne ') for b in ('movs', 'stos', 'lods', 'cmps', 'scas') for s in 'bwd'}
STRING_OPS = {s.replace(' ', '_') for s in STRING_OPS}
FCMOV = {'fcmovb': 2, 'fcmove': 4, 'fcmovbe': 6, 'fcmovu': 10, 'fcmovnb': 3, 'fcmovne': 5, 'fcmovnbe': 7, 'fcmovnu': 11}
X87_ARITH = {'fadd', 'fsub', 'fsubr', 'fmul', 'fdiv', 'fdivr', 'fiadd', 'fisub', 'fisubr', 'fimul', 'fidiv', 'fidivr'}
SSE_PRED = {'eq': 0, 'lt': 1, 'le': 2, 'unord': 3, 'neq': 4, 'nlt': 5, 'nle': 6, 'ord': 7}


def _arith():
    # add/sub/mul/div/min/max for ss/sd/ps/pd
    ops = {'add': '{d} + {s}', 'sub': '{d} - {s}', 'mul': '{d} * {s}', 'div': '{d} / {s}'}
    for n, e in ops.items():
        for k, (fld, lanes, size) in {'ss': ('f', 1, 4), 'sd': ('g', 1, 8), 'ps': ('f', 4, 16), 'pd': ('g', 2, 16)}.items():
            if lanes == 1:
                setattr(Lifter, f'i_{n}{k}', lambda self, i, o, e=e, fld=fld, size=size: self.xscalar(o, fld, e, size))
            else:
                setattr(Lifter, f'i_{n}{k}', lambda self, i, o, e=e, fld=fld, lanes=lanes: self.xbin(o, (fld, lanes), e))
    for n, (fn, gn) in {'min': ('sse_minf', 'sse_min'), 'max': ('sse_maxf', 'sse_max')}.items():
        setattr(Lifter, f'i_{n}ss', lambda self, i, o, fn=fn: self.xscalar(o, 'f', fn + '({d}, {s})', 4))
        setattr(Lifter, f'i_{n}sd', lambda self, i, o, gn=gn: self.xscalar(o, 'g', gn + '({d}, {s})', 8))
        setattr(Lifter, f'i_{n}ps', lambda self, i, o, fn=fn: self.xbin(o, ('f', 4), fn + '({d}, {s})'))
        setattr(Lifter, f'i_{n}pd', lambda self, i, o, gn=gn: self.xbin(o, ('g', 2), gn + '({d}, {s})'))
    # packed integer add/sub/compare/min/max/avg
    lanes = {'b': ('b', 16, 'sb'), 'w': ('w', 8, 'sw'), 'd': ('d', 4, 'sd'), 'q': ('q', 2, 'sq')}
    for s, (u, n, sg) in lanes.items():
        setattr(Lifter, f'i_padd{s}', lambda self, i, o, u=u, n=n: self.xbin(o, (u, n), '{d} + {s}'))
        setattr(Lifter, f'i_psub{s}', lambda self, i, o, u=u, n=n: self.xbin(o, (u, n), '{d} - {s}'))
        if s != 'q':
            setattr(Lifter, f'i_pcmpeq{s}', lambda self, i, o, u=u, n=n: self.xbin(o, (u, n), '{d} == {s} ? -1 : 0'))
            setattr(Lifter, f'i_pcmpgt{s}', lambda self, i, o, sg=sg, n=n: self.xbin(o, (sg, n), '{d} > {s} ? -1 : 0'))
    sat = {'paddusb': ('b', 16, 'sat_u8({d} + {s})'), 'paddusw': ('w', 8, 'sat_u16({d} + {s})'),
           'psubusb': ('b', 16, 'sat_u8({d} - {s})'), 'psubusw': ('w', 8, 'sat_u16({d} - {s})'),
           'paddsb': ('sb', 16, 'sat_s8({d} + {s})'), 'paddsw': ('sw', 8, 'sat_s16({d} + {s})'),
           'psubsb': ('sb', 16, 'sat_s8({d} - {s})'), 'psubsw': ('sw', 8, 'sat_s16({d} - {s})'),
           'pminub': ('b', 16, '{d} < {s} ? {d} : {s}'), 'pmaxub': ('b', 16, '{d} > {s} ? {d} : {s}'),
           'pminsw': ('sw', 8, '{d} < {s} ? {d} : {s}'), 'pmaxsw': ('sw', 8, '{d} > {s} ? {d} : {s}'),
           'pavgb': ('b', 16, '(uint8_t)(({d} + {s} + 1) >> 1)'), 'pavgw': ('w', 8, '(uint16_t)(({d} + {s} + 1) >> 1)')}
    for n, (u, cnt, e) in sat.items():
        setattr(Lifter, f'i_{n}', lambda self, i, o, u=u, cnt=cnt, e=e: self.xbin(o, (u, cnt), e))


_arith()


def lift(path, prefix, outdir, base=None):
    pe = PE(path, base)
    rw = Rewriter(pe, prefix)
    rw.discover()
    lf = Lifter(rw)
    files = lf.emit(prefix, outdir)
    return pe, rw, lf, files


def main():
    import argparse
    ap = argparse.ArgumentParser()
    ap.add_argument('pe')
    ap.add_argument('prefix')
    ap.add_argument('outdir')
    ap.add_argument('--base', type=lambda v: int(v, 0))
    a = ap.parse_args()
    pe, rw, lf, files = lift(a.pe, a.prefix, a.outdir, a.base)
    print(f'{a.pe}: base {pe.base:#x}', ' '.join(f'{k}={v}' for k, v in {**rw.stats, **lf.stats}.items()))
    bad = 0
    for k, v in sorted(rw.problems.items()):
        print(f'  PROBLEM {k}: {len(v)} e.g. ' + ' '.join(f'{x + pe.base:#x}' for x in v[:6]))
        bad += len(v)
    for k, v in sorted(lf.unimpl.items(), key=lambda kv: -len(kv[1])):
        print(f'  UNLIFTED {k}: {len(v)} e.g. ' + ' '.join(f'{x:#x}' for x in v[:6]))
    print(f'  problems total: {bad}, unlifted instructions: {sum(len(v) for v in lf.unimpl.values())}')


if __name__ == '__main__':
    main()
