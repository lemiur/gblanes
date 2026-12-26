//! Virtual machine state and the effect of one instruction on it.

use crate::decode::{Cond, Instr};
use crate::expr::*;
use crate::pmap::PMap;
use crate::rom::{Loc, Mbc};

/// ASTs for every register, plus the memory cells written so far. A cell that
/// is absent still holds whatever it held when the routine was entered.
#[derive(Clone, PartialEq)]
pub struct State {
    pub r: [E; NREG],
    pub mem: PMap,
}

/// What the machine state means by "whatever it held on entry".
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Origin {
    /// The program itself: absent cells hold their power-up contents.
    Reset,
    /// Routine number `n`: absent cells are its inputs.
    Routine(u32),
}

/// Memory cells interrupt handlers write, with the ASTs they leave there.
pub type Volatile = FxMap<Key, Vec<E>>;

/// Everything `exec` needs besides the state.
pub struct Env<'a> {
    pub ar: &'a mut Arena,
    pub log: &'a mut Log,
    pub origin: Origin,
    pub vol: &'a Volatile,
    /// Cells that stores through computed pointers can hit.
    pub loose: &'a Volatile,
    /// Whether the routine can be entered with interrupts on.
    pub ime_on_entry: bool,
    pub cgb: bool,
    /// Cells some instruction reads at a known address. Writes to others are
    /// logged but not kept in the state, which keeps states small.
    pub read_cells: &'a FxSet<Key>,
    /// Keep all writes anyway.
    pub keep_all: bool,
    /// The Color WRAM bank, if the program only ever uses one.
    pub wram_bank: Option<u8>,
    pub at: Loc,
    /// Operand of the instruction, if it is in RAM and computed at run time.
    pub operand: Option<E>,
}

/// Side effects of execution that are not part of the state.
#[derive(Default)]
pub struct Log {
    pub reads: Vec<Key>,
    pub writes: Vec<(Key, E)>,
    /// Cells written but not kept.
    pub dropped: Vec<Key>,
    /// Writes through pointers that could not be resolved.
    pub wild: Vec<(Loc, E)>,
    /// The same writes: address and value.
    pub wild_values: Vec<(E, E)>,
    /// Registers at each `halt`, which is where interrupts usually arrive.
    pub halts: Vec<[E; NREG]>,
    /// Where the code looked at its own return address or above it.
    pub touched_return: Option<Loc>,
}

const HL: usize = 8;

/// Trees with more nodes than this are cut off and treated as unknown.
const MAX_WEIGHT: u16 = 400;

/// Registers whose value changes without the CPU writing them.
fn is_live_hardware(a: u16) -> bool {
    matches!(a, 0xFF00..=0xFF02 | 0xFF04 | 0xFF05 | 0xFF0F | 0xFF26 | 0xFF41 | 0xFF44
        | 0xFF55 | 0xFF69 | 0xFF6B | 0xFF76 | 0xFF77)
}

/// I/O register contents when the boot ROM hands over, for a DMG.
fn io_after_boot(a: u16, cgb: bool) -> Option<u8> {
    Some(match a {
        0xFF06 | 0xFF17 | 0xFF21 | 0xFF22 | 0xFF42 | 0xFF43 | 0xFF45 | 0xFF4A | 0xFF4B => 0x00,
        0xFF07 => 0xF8,
        0xFF10 => 0x80,
        0xFF11 | 0xFF14 | 0xFF19 | 0xFF1E | 0xFF23 => 0xBF,
        0xFF12 | 0xFF25 => 0xF3,
        0xFF13 | 0xFF18 | 0xFF1B | 0xFF1D | 0xFF20 => 0xFF,
        0xFF16 => 0x3F,
        0xFF1A => 0x7F,
        0xFF1C => 0x9F,
        0xFF24 => 0x77,
        0xFF40 => 0x91,
        0xFF46 => if cgb { 0x00 } else { 0xFF },
        0xFF47 => 0xFC,
        0xFF4F => if cgb { 0xFE } else { 0xFF },
        0xFF70 => if cgb { 0xF8 } else { 0xFF },
        0xFFFF => 0x00,
        _ => return None,
    })
}

/// Which copy of a banked RAM area `addr` refers to: its bank, or `$FF` if the
/// selecting register is not known.
pub fn ram_bank(st: &State, env: &mut Env, a: u16) -> u8 {
    let select = |env: &Env, e: E, mask: u16| env.ar.as_const(e).map_or(0xFF, |v| (v & mask) as u8);
    match a {
        0xA000..=0xBFFF => match env.ar.rom.mbc {
            Mbc::None | Mbc::Mbc2 => 0,
            _ => select(env, st.r[RAM_BANK], 0x0F),
        },
        0x8000..=0x9FFF if env.cgb => {
            let e = st.cell(env, mem_key(0, 0xFF4F));
            select(env, e, 1)
        }
        0xD000..=0xDFFF if env.cgb => {
            if let Some(b) = env.wram_bank {
                return b;
            }
            let e = st.cell(env, mem_key(0, 0xFF70));
            select(env, e, 7).max(1)
        }
        _ => 0,
    }
}

/// The value a key has before anything writes it.
pub fn initial(ar: &mut Arena, origin: Origin, cgb: bool, k: Key) -> E {
    match origin {
        Origin::Routine(f) => ar.sym(Op::In, f, k, 0),
        Origin::Reset => {
            let known = if is_mem(k) { io_after_boot(k as u16, cgb) } else { None };
            match known {
                Some(v) => ar.k(v as u16),
                None => ar.sym(Op::Init, k, 0, 0),
            }
        }
    }
}

impl State {
    /// Registers as the boot ROM leaves them.
    pub fn at_reset(ar: &mut Arena, cgb: bool) -> State {
        let (af, bc, de, hl) =
            if cgb { (0x1180, 0x0000, 0xFF56, 0x000D) } else { (0x01B0, 0x0013, 0x00D8, 0x014D) };
        // A DMG leaves H and C clear if the header checksum byte is zero.
        let af: u16 = if !cgb && ar.rom.data[0x14D] == 0 { 0x0180 } else { af };
        let vals: [u16; NREG] = [
            af >> 8, bc >> 8, bc & 0xFF, de >> 8, de & 0xFF, hl >> 8, hl & 0xFF,
            af >> 7 & 1, af >> 6 & 1, af >> 5 & 1, af >> 4 & 1, 0xFFFE, 0, 1, 0, 0,
        ];
        State { r: vals.map(|v| ar.k(v)), mem: PMap::default() }
    }

    /// Everything unknown: each register is an input of routine `f`.
    pub fn at_entry(ar: &mut Arena, f: u32) -> State {
        let mut r = [0; NREG];
        for (i, e) in r.iter_mut().enumerate() {
            *e = ar.sym(Op::In, f, i as Key, 0);
        }
        State { r, mem: PMap::default() }
    }

    pub fn get(&self, ar: &mut Arena, origin: Origin, cgb: bool, k: Key) -> E {
        if (k as usize) < NREG {
            return self.r[k as usize];
        }
        self.mem.get(k).unwrap_or_else(|| initial(ar, origin, cgb, k))
    }

    pub fn set(&mut self, k: Key, v: E) {
        if (k as usize) < NREG { self.r[k as usize] = v } else { self.mem.insert(k, v) }
    }

    fn cell(&self, env: &mut Env, k: Key) -> E {
        self.get(env.ar, env.origin, env.cgb, k)
    }

    pub fn bank_expr(&self, ar: &mut Arena) -> E {
        ar.bin(Op::Concat, self.r[BANK_HI], self.r[BANK_LO])
    }

    /// The ROM bank mapped at `$4000`, if known.
    pub fn bank(&self, ar: &Arena) -> Option<u16> {
        let (lo, hi) = (ar.as_const(self.r[BANK_LO])?, ar.as_const(self.r[BANK_HI])?);
        Some(ar.rom.effective_bank(lo as u8, hi as u8))
    }

    pub fn set_bank(&mut self, ar: &mut Arena, bank: u16) {
        let (lo, hi) = ar.rom.bank_regs(bank);
        self.r[BANK_LO] = ar.k(lo as u16);
        self.r[BANK_HI] = ar.k(hi as u16);
    }

    fn interrupts_possible(&self, env: &Env) -> bool {
        let n = env.ar.node(self.r[IME]);
        match n.op {
            Op::Const => n.a != 0,
            Op::In => env.ime_on_entry,
            _ => true,
        }
    }

    pub fn read8(&self, env: &mut Env, addr: E) -> E {
        let Some(a) = env.ar.as_const(addr) else {
            if let Some(v) = self.mem.get(SYM | addr) {
                return v;
            }
            let (base, off) = env.ar.base_offset(addr);
            if let (Some(b), Origin::Routine(f)) = (base, env.origin) {
                if env.ar.node(b) == (Node { op: Op::In, a: f, b: SP as u32, c: 0 }) && off < 0x8000 {
                    env.log.touched_return = Some(env.at);
                    let ret = env.ar.sym(Op::In, f, KEY_RET, 0);
                    match off {
                        0 => return env.ar.un(Op::Lo, ret),
                        1 => return env.ar.un(Op::Hi, ret),
                        _ => {}
                    }
                }
            }
            let bank = self.bank_expr(env.ar);
            return env.ar.load(addr, bank, env.at);
        };
        if a < 0x8000 {
            let bank = self.bank_expr(env.ar);
            return env.ar.load(addr, bank, env.at);
        }
        if is_live_hardware(a) || a < 0xA000 {
            return env.ar.sym(Op::Hw, a as u32, env.at, 0);
        }
        let k = mem_key(ram_bank(self, env, a), unecho(a));
        env.log.reads.push(k);
        let v = self.cell(env, k);
        if env.loose.contains_key(&k) || (env.vol.contains_key(&k) && self.interrupts_possible(env)) {
            return env.ar.sym(Op::Vol, v, k, env.at);
        }
        v
    }

    pub fn write8(&mut self, env: &mut Env, addr: E, v: E) {
        self.store(env, addr, v, false);
    }

    fn store(&mut self, env: &mut Env, addr: E, mut v: E, stack: bool) {
        if env.ar.weight(v) > MAX_WEIGHT {
            v = env.ar.sym(Op::Opaque, env.at, MEM, 0);
        }
        let Some(a) = env.ar.as_const(addr) else {
            if !env.ar.is_stack_addr(addr) {
                env.log.wild.push((env.at, addr));
                env.log.wild_values.push((addr, v));
            }
            self.mem.insert(SYM | addr, v);
            return;
        };
        if a < 0x8000 {
            self.write_mbc(env, a, v);
            return;
        }
        let k = mem_key(ram_bank(self, env, a), unecho(a));
        env.log.writes.push((k, v));
        if (0x8000..0xA000).contains(&a) {
            return; // video memory reads are never followed
        }
        if stack || env.keep_all || env.read_cells.contains(&k) || self.mem.get(k).is_some() {
            self.mem.insert(k, v);
        } else {
            env.log.dropped.push(k);
        }
    }

    fn write_mbc(&mut self, env: &mut Env, a: u16, v: E) {
        let reg = match (env.ar.rom.mbc, a) {
            (Mbc::Mbc1 | Mbc::Mbc3, 0x2000..=0x3FFF) => BANK_LO,
            (Mbc::Mbc1, 0x4000..=0x5FFF) => {
                self.r[RAM_BANK] = v;
                BANK_HI
            }
            (Mbc::Mbc2, 0x0000..=0x3FFF) if a & 0x100 != 0 => BANK_LO,
            (Mbc::Mbc5, 0x2000..=0x2FFF) => BANK_LO,
            (Mbc::Mbc5, 0x3000..=0x3FFF) => BANK_HI,
            (Mbc::Mbc3 | Mbc::Mbc5, 0x4000..=0x5FFF) => RAM_BANK,
            _ => return,
        };
        if reg != BANK_HI || env.ar.rom.has_high_bank() {
            self.r[reg] = v;
        }
    }

    /// Read a pair: 0 BC, 1 DE, 2 HL, 3 SP.
    pub fn pair(&self, ar: &mut Arena, i: usize) -> E {
        match i {
            0 => ar.bin(Op::Concat, self.r[B], self.r[C]),
            1 => ar.bin(Op::Concat, self.r[D], self.r[EE]),
            2 => ar.bin(Op::Concat, self.r[H], self.r[L]),
            _ => self.r[SP],
        }
    }

    fn set_pair(&mut self, ar: &mut Arena, i: usize, v: E) {
        if i == 3 {
            self.r[SP] = v;
            return;
        }
        let (hi, lo) = (ar.un(Op::Hi, v), ar.un(Op::Lo, v));
        let (h, l) = [(B, C), (D, EE), (H, L)][i];
        self.r[h] = hi;
        self.r[l] = lo;
    }

    /// Operand field: B C D E H L [HL] A.
    fn r8(&self, env: &mut Env, i: usize) -> E {
        match [B, C, D, EE, H, L, HL, A][i] {
            HL => {
                let hl = self.pair(env.ar, 2);
                self.read8(env, hl)
            }
            r => self.r[r],
        }
    }

    fn set_r8(&mut self, env: &mut Env, i: usize, v: E) {
        match [B, C, D, EE, H, L, HL, A][i] {
            HL => {
                let hl = self.pair(env.ar, 2);
                self.write8(env, hl, v);
            }
            r => self.r[r] = v,
        }
    }

    fn offset(ar: &mut Arena, e: E, by: u16) -> E {
        let k = ar.k(by);
        ar.bin(Op::Add16, e, k)
    }

    pub fn push(&mut self, env: &mut Env, hi: E, lo: E) {
        let (top, below) = (
            Self::offset(env.ar, self.r[SP], 0xFFFF),
            Self::offset(env.ar, self.r[SP], 0xFFFE),
        );
        self.store(env, top, hi, true);
        self.store(env, below, lo, true);
        self.r[SP] = below;
    }

    /// The word on top of the stack.
    pub fn top(&self, env: &mut Env) -> E {
        let lo = self.read8(env, self.r[SP]);
        let above = Self::offset(env.ar, self.r[SP], 1);
        let hi = self.read8(env, above);
        env.ar.bin(Op::Concat, hi, lo)
    }

    /// Pop a word. The vacated stack cells are forgotten, since nothing reads
    /// below the stack pointer.
    pub fn pop(&mut self, env: &mut Env) -> E {
        let v = self.top(env);
        for _ in 0..2 {
            let sp = self.r[SP];
            match env.ar.as_const(sp) {
                Some(a) if a >= 0x8000 => {
                    let k = mem_key(ram_bank(self, env, a), unecho(a));
                    self.mem.remove(k);
                }
                Some(_) => {}
                None => self.mem.remove(SYM | sp),
            }
            self.r[SP] = Self::offset(env.ar, sp, 1);
        }
        v
    }

    fn set_flags(&mut self, z: E, n: u16, h: E, c: E, ar: &mut Arena) {
        self.r[FZ] = z;
        self.r[FN] = ar.k(n);
        self.r[FH] = h;
        self.r[FC] = c;
    }

    fn alu(&mut self, ar: &mut Arena, y: usize, v: E) {
        let a = self.r[A];
        let zero = ar.k(0);
        let one = ar.k(1);
        let carry = if y == 1 || y == 3 { self.r[FC] } else { zero };
        let (res, n, h, c) = match y {
            0 | 1 => (ar.adc(a, v, carry), 0, ar.mk(Op::HalfAdd, a, v, carry), ar.mk(Op::CarryAdd, a, v, carry)),
            2 | 3 | 7 => (ar.sbc(a, v, carry), 1, ar.mk(Op::HalfBorrow, a, v, carry), ar.mk(Op::Borrow, a, v, carry)),
            4 => (ar.bin(Op::And, a, v), 0, one, zero),
            5 => (ar.bin(Op::Xor, a, v), 0, zero, zero),
            _ => (ar.bin(Op::Or, a, v), 0, zero, zero),
        };
        let z = ar.un(Op::IsZero, res);
        self.set_flags(z, n, h, c, ar);
        if y != 7 {
            self.r[A] = res;
        }
    }

    fn shift(&mut self, ar: &mut Arena, y: usize, v: E) -> E {
        let (b0, b7) = (ar.k(0), ar.k(7));
        let (low, high) = (ar.bin(Op::Bit, v, b0), ar.bin(Op::Bit, v, b7));
        let (res, c) = match y {
            0 => (ar.un(Op::Rlc, v), high),
            1 => (ar.un(Op::Rrc, v), low),
            2 => (ar.bin(Op::Rl, v, self.r[FC]), high),
            3 => (ar.bin(Op::Rr, v, self.r[FC]), low),
            4 => (ar.un(Op::Shl, v), high),
            5 => (ar.un(Op::Sra, v), low),
            6 => (ar.un(Op::Swap, v), b0),
            _ => (ar.un(Op::Shr, v), low),
        };
        let z = ar.un(Op::IsZero, res);
        self.set_flags(z, 0, b0, c, ar);
        res
    }

    /// The 1-bit flag a condition tests, and the value that satisfies it.
    pub fn condition(&self, c: Cond) -> (E, bool) {
        match c {
            Cond::Nz => (self.r[FZ], false),
            Cond::Z => (self.r[FZ], true),
            Cond::Nc => (self.r[FC], false),
            Cond::C => (self.r[FC], true),
        }
    }

    /// Execute an instruction that does not transfer control.
    pub fn exec(&mut self, env: &mut Env, i: &Instr) {
        let (y, z) = ((i.op >> 3 & 7) as usize, (i.op & 7) as usize);
        let p = (i.op >> 4 & 3) as usize;
        if i.cb {
            let v = self.r8(env, z);
            match i.op >> 6 {
                0 => {
                    let res = self.shift(env.ar, y, v);
                    self.set_r8(env, z, res);
                }
                1 => {
                    let n = env.ar.k(y as u16);
                    let bit = env.ar.bin(Op::Bit, v, n);
                    self.r[FZ] = env.ar.un(Op::NotB, bit);
                    self.r[FN] = env.ar.k(0);
                    self.r[FH] = env.ar.k(1);
                }
                2 => {
                    let mask = env.ar.k(!(1u16 << y) & 0xFF);
                    let res = env.ar.bin(Op::And, v, mask);
                    self.set_r8(env, z, res);
                }
                _ => {
                    let mask = env.ar.k(1 << y);
                    let res = env.ar.bin(Op::Or, v, mask);
                    self.set_r8(env, z, res);
                }
            }
            return;
        }
        let imm = match env.operand {
            Some(e) => e,
            None => env.ar.k(i.imm),
        };
        match i.op {
            0x00 | 0x10 => {}
            0x76 => env.log.halts.push(self.r),
            0x01 | 0x11 | 0x21 | 0x31 => self.set_pair(env.ar, p, imm),
            0x02 | 0x12 => {
                let addr = self.pair(env.ar, p);
                self.write8(env, addr, self.r[A]);
            }
            0x0A | 0x1A => {
                let addr = self.pair(env.ar, p);
                self.r[A] = self.read8(env, addr);
            }
            0x22 | 0x32 | 0x2A | 0x3A => {
                let hl = self.pair(env.ar, 2);
                if i.op & 8 == 0 { self.write8(env, hl, self.r[A]) } else { self.r[A] = self.read8(env, hl) }
                let next = Self::offset(env.ar, hl, if i.op < 0x30 { 1 } else { 0xFFFF });
                self.set_pair(env.ar, 2, next);
            }
            0x03 | 0x13 | 0x23 | 0x33 | 0x0B | 0x1B | 0x2B | 0x3B => {
                let v = self.pair(env.ar, p);
                let next = Self::offset(env.ar, v, if i.op & 8 == 0 { 1 } else { 0xFFFF });
                self.set_pair(env.ar, p, next);
            }
            0x08 => {
                let (lo, hi) = (env.ar.un(Op::Lo, self.r[SP]), env.ar.un(Op::Hi, self.r[SP]));
                let above = Self::offset(env.ar, imm, 1);
                self.write8(env, imm, lo);
                self.write8(env, above, hi);
            }
            0x09 | 0x19 | 0x29 | 0x39 => {
                let (hl, v) = (self.pair(env.ar, 2), self.pair(env.ar, p));
                let res = env.ar.bin(Op::Add16, hl, v);
                self.r[FN] = env.ar.k(0);
                self.r[FH] = env.ar.bin(Op::HalfAdd16, hl, v);
                self.r[FC] = env.ar.bin(Op::CarryAdd16, hl, v);
                self.set_pair(env.ar, 2, res);
            }
            0x07 | 0x0F | 0x17 | 0x1F => {
                let res = self.shift(env.ar, y, self.r[A]);
                self.r[A] = res;
                self.r[FZ] = env.ar.k(0);
            }
            0x27 => {
                let f = self.flags_byte(env.ar);
                let a = self.r[A];
                self.r[A] = env.ar.bin(Op::Daa, a, f);
                self.r[FC] = env.ar.bin(Op::DaaCarry, a, f);
                self.r[FZ] = env.ar.un(Op::IsZero, self.r[A]);
                self.r[FH] = env.ar.k(0);
            }
            0x2F => {
                self.r[A] = env.ar.un(Op::Not, self.r[A]);
                self.r[FN] = env.ar.k(1);
                self.r[FH] = env.ar.k(1);
            }
            0x37 | 0x3F => {
                self.r[FC] = if y == 6 { env.ar.k(1) } else { env.ar.un(Op::NotB, self.r[FC]) };
                self.r[FN] = env.ar.k(0);
                self.r[FH] = env.ar.k(0);
            }
            0x04..=0x3D if z == 4 || z == 5 => {
                let v = self.r8(env, y);
                let (zero, one) = (env.ar.k(0), env.ar.k(1));
                let (op, half) = if z == 4 { (Op::Add, Op::HalfAdd) } else { (Op::Sub, Op::HalfBorrow) };
                let res = env.ar.bin(op, v, one);
                self.r[FZ] = env.ar.un(Op::IsZero, res);
                self.r[FN] = env.ar.k((z == 5) as u16);
                self.r[FH] = env.ar.mk(half, v, one, zero);
                self.set_r8(env, y, res);
            }
            0x06..=0x3E if z == 6 => self.set_r8(env, y, imm),
            0x40..=0x7F => {
                let v = self.r8(env, z);
                self.set_r8(env, y, v);
            }
            0x80..=0xBF => {
                let v = self.r8(env, z);
                self.alu(env.ar, y, v);
            }
            0xC1 | 0xD1 | 0xE1 => {
                let v = self.pop(env);
                self.set_pair(env.ar, p, v);
            }
            0xF1 => {
                let v = self.pop(env);
                self.r[A] = env.ar.un(Op::Hi, v);
                let f = env.ar.un(Op::Lo, v);
                for (r, n) in [(FZ, 7), (FN, 6), (FH, 5), (FC, 4)] {
                    let n = env.ar.k(n);
                    self.r[r] = env.ar.bin(Op::Bit, f, n);
                }
            }
            0xC5 | 0xD5 | 0xE5 => {
                let (h, l) = [(B, C), (D, EE), (H, L)][p];
                self.push(env, self.r[h], self.r[l]);
            }
            0xF5 => {
                let f = self.flags_byte(env.ar);
                self.push(env, self.r[A], f);
            }
            0xE0 | 0xF0 => {
                let page = env.ar.k(0xFF);
                let addr = env.ar.bin(Op::Concat, page, imm);
                if i.op == 0xE0 { self.write8(env, addr, self.r[A]) } else { self.r[A] = self.read8(env, addr) }
            }
            0xE2 | 0xF2 => {
                let page = env.ar.k(0xFF);
                let addr = env.ar.bin(Op::Concat, page, self.r[C]);
                if i.op == 0xE2 { self.write8(env, addr, self.r[A]) } else { self.r[A] = self.read8(env, addr) }
            }
            0xEA => self.write8(env, imm, self.r[A]),
            0xFA => self.r[A] = self.read8(env, imm),
            0xE8 | 0xF8 => {
                let sp = self.r[SP];
                let res = Self::offset(env.ar, sp, i.imm as u8 as i8 as i16 as u16);
                let (low, zero) = (env.ar.un(Op::Lo, sp), env.ar.k(0));
                let h = env.ar.mk(Op::HalfAdd, low, imm, zero);
                let c = env.ar.mk(Op::CarryAdd, low, imm, zero);
                self.set_flags(zero, 0, h, c, env.ar);
                self.set_pair(env.ar, if i.op == 0xE8 { 3 } else { 2 }, res);
            }
            0xF9 => self.r[SP] = self.pair(env.ar, 2),
            0xF3 => self.r[IME] = env.ar.k(0),
            0xFB => self.r[IME] = env.ar.k(1),
            _ if z == 6 => self.alu(env.ar, y, imm),
            _ => unreachable!("control flow or illegal opcode {:02X}", i.op),
        }
        for r in 0..NREG {
            if env.ar.weight(self.r[r]) > MAX_WEIGHT {
                self.r[r] = env.ar.sym(Op::Opaque, i.loc, r as u32, 0);
            }
        }
    }

    fn flags_byte(&self, ar: &mut Arena) -> E {
        let hi = ar.bin(Op::Pair, self.r[FZ], self.r[FN]);
        let lo = ar.bin(Op::Pair, self.r[FH], self.r[FC]);
        ar.bin(Op::PackF, hi, lo)
    }
}

/// `$E000-$FDFF` mirrors `$C000-$DDFF`.
fn unecho(a: u16) -> u16 {
    if (0xE000..0xFE00).contains(&a) { a - 0x2000 } else { a }
}
