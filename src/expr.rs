//! Abstract syntax trees for register and memory contents.
//!
//! Nodes live in an arena and are hash-consed: structurally equal trees share
//! one id, so "do these two lanes disagree about register A?" is an integer
//! comparison. Trees whose operands are all known collapse to a constant.

use crate::rom::{loc, Loc, Rom};
use std::collections::HashMap;
use std::hash::{BuildHasherDefault, Hasher};
use std::rc::Rc;

/// Index of a node in the arena.
pub type E = u32;

/// Names a register, flag, controller register or memory cell.
///
/// `0..16` are the machine registers, `KEY_RET` is the return address a routine
/// was called with, `MEM | bank << 16 | addr` is a memory cell, and
/// `SYM | expr` is the cell at a symbolic address.
pub type Key = u32;

pub const A: usize = 0;
pub const B: usize = 1;
pub const C: usize = 2;
pub const D: usize = 3;
pub const EE: usize = 4;
pub const H: usize = 5;
pub const L: usize = 6;
pub const FZ: usize = 7;
pub const FN: usize = 8;
pub const FH: usize = 9;
pub const FC: usize = 10;
pub const SP: usize = 11;
pub const IME: usize = 12;
pub const BANK_LO: usize = 13;
pub const BANK_HI: usize = 14;
pub const RAM_BANK: usize = 15;
pub const NREG: usize = 16;
pub const KEY_RET: Key = 16;
/// Register pairs, used only to name things: BC, DE, HL.
pub const KEY_PAIR: Key = 17;
pub const MEM: Key = 0x0100_0000;
pub const SYM: Key = 0x8000_0000;

pub fn mem_key(bank: u8, addr: u16) -> Key { MEM | (bank as u32) << 16 | addr as u32 }
pub fn is_mem(k: Key) -> bool { k >> 24 == 1 }
pub fn is_sym(k: Key) -> bool { k & SYM != 0 }

fn key_bits(k: Key) -> u32 {
    match k as usize {
        FZ..=FC | IME => 1,
        SP => 16,
        _ if k == KEY_RET => 16,
        _ => 8,
    }
}

#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug)]
#[repr(u8)]
pub enum Op {
    /// `a` is the value.
    Const,
    // Symbols. Their definitions live in the analyzer's tables.
    /// Value of key `b` when routine `a` is entered.
    In,
    /// Value of key `b` where the parents of scope `a` disagree.
    Phi,
    /// Value of key `b` after call site `a` returns.
    Out,
    /// Read of key `b` at `c`, where an interrupt handler may have replaced `a`.
    Vol,
    /// Read of hardware register `a` at `b`.
    Hw,
    /// Power-up contents of key `a`.
    Init,
    /// Read of address `a` with ROM bank registers `b` (high:low) at `c`.
    Load,
    /// A tree too large to keep, for key `b` at `a`.
    Opaque,
    // 16-bit
    Concat, Add16, Hi, Lo,
    // 8-bit
    Add, Sub, And, Or, Xor, Not, Swap, Rlc, Rrc, Shl, Shr, Sra, Rl, Rr, Daa,
    /// `(z << 1 | n) << 6 | (h << 1 | c) << 4`: the F register.
    PackF,
    // 1-bit, except `Pair`, which is two bits
    IsZero, NotB, Bit, Pair,
    CarryAdd, HalfAdd, Borrow, HalfBorrow, CarryAdd16, HalfAdd16, DaaCarry,
}

#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug)]
pub struct Node { pub op: Op, pub a: u32, pub b: u32, pub c: u32 }

#[derive(Clone, Copy)]
struct Meta {
    /// Number of nodes in the tree, saturating.
    weight: u16,
    /// Built only from constants and `In` symbols, so a caller can substitute
    /// its own values and get an exact result.
    pure_: bool,
}

/// FxHash; the default hasher dominates profiles here.
#[derive(Default, Clone, Copy)]
pub struct Fx(u64);
impl Hasher for Fx {
    fn write(&mut self, bytes: &[u8]) { for &b in bytes { self.write_u64(b as u64); } }
    fn write_u8(&mut self, v: u8) { self.write_u64(v as u64); }
    fn write_u16(&mut self, v: u16) { self.write_u64(v as u64); }
    fn write_u32(&mut self, v: u32) { self.write_u64(v as u64); }
    fn write_usize(&mut self, v: usize) { self.write_u64(v as u64); }
    fn write_u64(&mut self, v: u64) {
        self.0 = (self.0.rotate_left(5) ^ v).wrapping_mul(0x517c_c1b7_2722_0a95);
    }
    fn finish(&self) -> u64 { self.0 ^ self.0 >> 29 }
}
pub type FxMap<K, V> = HashMap<K, V, BuildHasherDefault<Fx>>;
pub type FxSet<K> = std::collections::HashSet<K, BuildHasherDefault<Fx>>;

pub struct Arena {
    nodes: Vec<Node>,
    meta: Vec<Meta>,
    ids: FxMap<Node, E>,
    pub rom: Rc<Rom>,
}

impl Op {
    pub fn is_symbol(self) -> bool {
        matches!(self, Op::In | Op::Phi | Op::Out | Op::Vol | Op::Hw | Op::Init | Op::Load | Op::Opaque)
    }

    /// How many of `a`, `b`, `c` are operand trees.
    fn arity(self) -> usize {
        use Op::*;
        match self {
            Const | In | Phi | Out | Vol | Hw | Init | Opaque => 0,
            Load => 2,
            Hi | Lo | Not | Swap | Rlc | Rrc | Shl | Shr | Sra | IsZero | NotB => 1,
            CarryAdd | HalfAdd | Borrow | HalfBorrow => 3,
            _ => 2,
        }
    }
}

fn daa(a: u16, f: u16) -> (u16, u16) {
    let (n, h, c) = (f >> 6 & 1, f >> 5 & 1, f >> 4 & 1);
    if n == 1 {
        let adj = h * 0x06 + c * 0x60;
        (a.wrapping_sub(adj) & 0xFF, c)
    } else {
        let low = if h == 1 || a & 0x0F > 9 { 0x06 } else { 0 };
        let (high, carry) = if c == 1 || a > 0x99 { (0x60, 1) } else { (0, 0) };
        (a.wrapping_add(low + high) & 0xFF, carry)
    }
}

/// Evaluate an operator on known operands.
pub fn apply(op: Op, a: u16, b: u16, c: u16) -> u16 {
    use Op::*;
    match op {
        Concat => a << 8 | b,
        Add16 => a.wrapping_add(b),
        Hi => a >> 8,
        Lo => a & 0xFF,
        Add => a.wrapping_add(b) & 0xFF,
        Sub => a.wrapping_sub(b) & 0xFF,
        And => a & b,
        Or => a | b,
        Xor => a ^ b,
        Not => !a & 0xFF,
        Swap => (a << 4 | a >> 4) & 0xFF,
        Rlc => (a << 1 | a >> 7) & 0xFF,
        Rrc => (a >> 1 | a << 7) & 0xFF,
        Shl => a << 1 & 0xFF,
        Shr => a >> 1,
        Sra => a >> 1 | a & 0x80,
        Rl => (a << 1 | b) & 0xFF,
        Rr => a >> 1 | b << 7,
        Daa => daa(a, b).0,
        DaaCarry => daa(a, b).1,
        PackF => a << 6 | b << 4,
        IsZero => (a == 0) as u16,
        NotB => a ^ 1,
        Bit => a >> b & 1,
        Pair => a << 1 | b,
        CarryAdd => (a + b + c > 0xFF) as u16,
        HalfAdd => ((a & 15) + (b & 15) + c > 15) as u16,
        Borrow => (a < b + c) as u16,
        HalfBorrow => ((a & 15) < (b & 15) + c) as u16,
        CarryAdd16 => (a as u32 + b as u32 > 0xFFFF) as u16,
        HalfAdd16 => ((a & 0xFFF) + (b & 0xFFF) > 0xFFF) as u16,
        Const | In | Phi | Out | Vol | Hw | Init | Load | Opaque => unreachable!(),
    }
}

impl Arena {
    pub fn new(rom: Rc<Rom>) -> Arena {
        Arena { nodes: vec![], meta: vec![], ids: FxMap::default(), rom }
    }

    pub fn len(&self) -> usize { self.nodes.len() }

    pub fn node(&self, e: E) -> Node { self.nodes[e as usize] }

    pub fn weight(&self, e: E) -> u16 { self.meta[e as usize].weight }

    pub fn is_pure(&self, e: E) -> bool { self.meta[e as usize].pure_ }

    pub fn as_const(&self, e: E) -> Option<u16> {
        let n = self.nodes[e as usize];
        (n.op == Op::Const).then_some(n.a as u16)
    }

    fn is(&self, e: E, v: u16) -> bool { self.as_const(e) == Some(v) }

    fn intern(&mut self, node: Node) -> E {
        if let Some(&e) = self.ids.get(&node) {
            return e;
        }
        let mut meta = Meta { weight: 1, pure_: matches!(node.op, Op::Const | Op::In) };
        let kids = [node.a, node.b, node.c];
        if node.op.arity() > 0 {
            meta.pure_ = node.op != Op::Load;
            for &k in &kids[..node.op.arity()] {
                let m = self.meta[k as usize];
                meta.weight = meta.weight.saturating_add(m.weight);
                meta.pure_ &= m.pure_;
            }
        }
        let e = self.nodes.len() as E;
        assert!(e < SYM, "expression arena is full");
        self.nodes.push(node);
        self.meta.push(meta);
        self.ids.insert(node, e);
        e
    }

    pub fn k(&mut self, v: u16) -> E {
        self.intern(Node { op: Op::Const, a: v as u32, b: 0, c: 0 })
    }

    /// Make a symbol from its raw payload.
    pub fn sym(&mut self, op: Op, a: u32, b: u32, c: u32) -> E {
        debug_assert!(op.is_symbol() && op != Op::Load);
        self.intern(Node { op, a, b, c })
    }

    /// The id of a symbol, if it was ever used.
    pub fn find_symbol(&self, op: Op, a: u32, b: u32) -> Option<E> {
        self.ids.get(&Node { op, a, b, c: 0 }).copied()
    }

    /// A read of `addr`. Reads of known ROM bytes become constants.
    pub fn load(&mut self, addr: E, bank: E, at: Loc) -> E {
        match self.as_const(addr) {
            Some(a) if a < 0x4000 => {
                let v = self.rom.byte(a as Loc);
                self.k(v as u16)
            }
            Some(a) if a < 0x8000 => match self.as_const(bank) {
                Some(regs) => {
                    let b = self.rom.effective_bank(regs as u8, (regs >> 8) as u8);
                    let v = self.rom.byte(loc(b, a));
                    self.k(v as u16)
                }
                None => self.intern(Node { op: Op::Load, a: addr, b: bank, c: at }),
            },
            _ => self.intern(Node { op: Op::Load, a: addr, b: bank, c: at }),
        }
    }

    pub fn un(&mut self, op: Op, a: E) -> E { self.mk(op, a, 0, 0) }

    pub fn bin(&mut self, op: Op, a: E, b: E) -> E { self.mk(op, a, b, 0) }

    /// Build an operator node, folding constants and cancelling inverses.
    pub fn mk(&mut self, op: Op, mut a: E, mut b: E, c: E) -> E {
        use Op::*;
        if op == Load {
            return self.load(a, b, c);
        }
        let arity = op.arity();
        let known = |s: &Self, e: E, i: usize| if i < arity { s.as_const(e) } else { Some(0) };
        if let (Some(x), Some(y), Some(z)) = (known(self, a, 0), known(self, b, 1), known(self, c, 2)) {
            let v = apply(op, x, y, z);
            return self.k(v);
        }
        if matches!(op, Add | Add16 | And | Or | Xor) && self.as_const(a).is_some() {
            std::mem::swap(&mut a, &mut b);
        }
        let na = self.node(a);
        let kb = if arity >= 2 { self.as_const(b) } else { None };
        match (op, kb) {
            (Add | Add16 | Or | Xor, Some(0)) => return a,
            (Add | Add16, Some(v)) if na.op == op => {
                if let Some(w) = self.as_const(na.b) {
                    let sum = apply(op, v, w, 0);
                    let sum = self.k(sum);
                    return self.mk(op, na.a, sum, 0);
                }
            }
            (Sub, Some(v)) => {
                let neg = self.k(v.wrapping_neg() & 0xFF);
                return self.mk(Add, a, neg, 0);
            }
            (And, Some(0)) => return b,
            (And, Some(0xFF)) => return a,
            (Or, Some(0xFF)) => return b,
            (And | Or | Xor, Some(v)) if na.op == op => {
                if let Some(w) = self.as_const(na.b) {
                    let m = apply(op, v, w, 0);
                    let m = self.k(m);
                    return self.mk(op, na.a, m, 0);
                }
            }
            (Bit, Some(n)) if na.op == PackF => {
                let pair = self.node(if n >= 6 { na.a } else { na.b });
                if n < 4 {
                    return self.k(0);
                }
                if pair.op == Pair {
                    return if n & 1 == 1 { pair.a } else { pair.b };
                }
            }
            (CarryAdd | HalfAdd | Borrow | HalfBorrow, Some(0)) if self.is(c, 0) => return self.k(0),
            _ => {}
        }
        match op {
            Sub | Xor if a == b => return self.k(0),
            Sub => if let Some(d) = self.cancel(a, b) { return d },
            And | Or if a == b => return a,
            Borrow | HalfBorrow if a == b && self.is(c, 0) => return self.k(0),
            Concat => {
                let nb = self.node(b);
                if na.op == Hi && nb.op == Lo && na.a == nb.a {
                    return na.a;
                }
                if let Some(e) = self.join_bytes(a, b) { return e; }
            }
            // Keep the constant part of an address outermost.
            Add16 if kb.is_none() => {
                let nb = self.node(b);
                if na.op == Add16 && self.as_const(na.b).is_some() {
                    let x = self.mk(Add16, na.a, b, 0);
                    return self.mk(Add16, x, na.b, 0);
                }
                if nb.op == Add16 && self.as_const(nb.b).is_some() {
                    let x = self.mk(Add16, a, nb.a, 0);
                    return self.mk(Add16, x, nb.b, 0);
                }
            }
            Hi if na.op == Concat => return na.a,
            Lo if na.op == Concat => return na.b,
            NotB if na.op == NotB => return na.a,
            Not if na.op == Not => return na.a,
            Swap if na.op == Swap => return na.a,
            _ => {}
        }
        self.intern(Node { op, a, b: if arity >= 2 { b } else { 0 }, c: if arity >= 3 { c } else { 0 } })
    }

    /// The terms of a sum of bytes, and its constant part.
    fn terms(&self, e: E) -> Option<(Vec<E>, u16)> {
        let (mut out, mut k, mut todo) = (vec![], 0u16, vec![e]);
        while let Some(e) = todo.pop() {
            let n = self.node(e);
            match n.op {
                Op::Const => k = k.wrapping_add(n.a as u16),
                Op::Add => todo.extend([n.b, n.a]),
                _ => out.push(e),
            }
            if out.len() + todo.len() > 6 { return None; }
        }
        Some((out, k & 0xFF))
    }

    fn sum(&mut self, terms: Vec<E>, k: u16) -> E {
        let mut e = self.k(0);
        for t in terms { e = self.bin(Op::Add, e, t); }
        let k = self.k(k & 0xFF);
        self.bin(Op::Add, e, k)
    }

    /// `a - b` where every term of `b` is also a term of `a`.
    fn cancel(&mut self, a: E, b: E) -> Option<E> {
        let ((mut x, i), (y, j)) = (self.terms(a)?, self.terms(b)?);
        for t in &y {
            x.remove(x.iter().position(|u| u == t)?);
        }
        Some(self.sum(x, i.wrapping_sub(j)))
    }

    /// Recognize 16-bit arithmetic done a byte at a time: `add` then `adc`, and
    /// a doubling that shifts the top bit into the high byte.
    fn join_bytes(&mut self, hi: E, lo: E) -> Option<E> {
        let (h, l) = (self.node(hi), self.node(lo));
        if h.op == Op::Rl && l.op == Op::Shl {
            let c = self.node(h.b);
            if c.op == Op::Bit && c.a == l.a && self.is(c.b, 7) {
                let x = self.bin(Op::Concat, h.a, l.a);
                return Some(self.bin(Op::Add16, x, x));
            }
        }
        if h.op == Op::Add {
            // A whole number of pages further on.
            if let Some(k) = self.as_const(h.b) {
                let x = self.bin(Op::Concat, h.a, lo);
                let k = self.k(k << 8);
                return Some(self.bin(Op::Add16, x, k));
            }
        }
        if l.op != Op::Add { return None; }
        let k = self.as_const(l.b)?;
        let (mut high, top) = self.terms(hi)?;
        let carry = high.iter().position(|&t| {
            let n = self.node(t);
            n.op == Op::CarryAdd && self.is(n.c, 0)
                && ((n.a == l.a && n.b == l.b) || (n.b == l.a && n.a == l.b))
        })?;
        high.remove(carry);
        let high = self.sum(high, 0);
        let x = self.bin(Op::Concat, high, l.a);
        let k = self.k(top << 8 | k);
        Some(self.bin(Op::Add16, x, k))
    }

    /// How far an address moves when the index in it grows by one.
    pub fn scale(&self, e: E) -> u32 {
        let n = self.node(e);
        match n.op {
            Op::Const => 0,
            Op::Add | Op::Add16 => self.scale(n.a) + self.scale(n.b),
            Op::Shl | Op::Rlc => 2 * self.scale(n.a),
            Op::Concat => self.scale(n.b),
            Op::Lo | Op::And => self.scale(n.a),
            _ => 1,
        }
    }

    /// `a + b + carry`
    pub fn adc(&mut self, a: E, b: E, carry: E) -> E {
        let sum = self.bin(Op::Add, a, b);
        self.bin(Op::Add, sum, carry)
    }

    /// `a - b - carry`
    pub fn sbc(&mut self, a: E, b: E, carry: E) -> E {
        let diff = self.bin(Op::Sub, a, b);
        self.bin(Op::Sub, diff, carry)
    }

    /// Split an address into a base and a constant offset. The base of a
    /// constant is `None`.
    pub fn base_offset(&self, e: E) -> (Option<E>, u16) {
        let n = self.node(e);
        match n.op {
            Op::Const => (None, n.a as u16),
            Op::Add16 => match self.as_const(n.b) {
                Some(v) => (Some(n.a), v),
                None => (Some(e), 0),
            },
            _ => (Some(e), 0),
        }
    }

    /// Whether address `b` is the byte after `a`.
    pub fn follows(&self, a: E, b: E) -> bool {
        let ((x, i), (y, j)) = (self.base_offset(a), self.base_offset(b));
        x == y && i.wrapping_add(1) == j
    }

    /// Whether a symbolic address is relative to some stack pointer.
    pub fn is_stack_addr(&self, e: E) -> bool {
        match self.base_offset(e).0 {
            Some(b) => {
                let n = self.node(b);
                matches!(n.op, Op::In | Op::Phi | Op::Out) && n.b == SP as Key
            }
            None => false,
        }
    }

    /// Number of bits a value can occupy.
    pub fn bits(&self, e: E) -> u32 {
        use Op::*;
        let n = self.node(e);
        match n.op {
            Const => 16 - (n.a as u16).leading_zeros(),
            In | Phi | Out | Vol => key_bits(n.b),
            Opaque => key_bits(n.b),
            Concat | Add16 => 16,
            IsZero | NotB | Bit | CarryAdd | HalfAdd | Borrow | HalfBorrow | CarryAdd16
            | HalfAdd16 | DaaCarry => 1,
            Pair => 2,
            _ => 8,
        }
    }

    pub fn operands(&self, e: E) -> Vec<E> {
        let n = self.node(e);
        [n.a, n.b, n.c][..n.op.arity()].to_vec()
    }

    /// Distinct symbols in a tree, in depth-first order.
    pub fn symbols(&self, roots: &[E]) -> Vec<E> {
        let mut seen = FxSet::default();
        let mut out = vec![];
        let mut stack: Vec<E> = roots.iter().rev().copied().collect();
        while let Some(e) = stack.pop() {
            if !seen.insert(e) {
                continue;
            }
            let n = self.node(e);
            if n.op.is_symbol() {
                out.push(e);
            }
            let kids = [n.a, n.b, n.c];
            stack.extend(kids[..n.op.arity()].iter().rev());
        }
        out
    }

    /// Rebuild a tree with symbols replaced by `f`. Loads are rebuilt too, so
    /// one whose address becomes known turns into the ROM byte.
    pub fn subst(
        &mut self,
        e: E,
        memo: &mut FxMap<E, E>,
        f: &mut dyn FnMut(&mut Arena, E, Node) -> Option<E>,
    ) -> E {
        let n = self.node(e);
        if n.op == Op::Const {
            return e;
        }
        if let Some(&r) = memo.get(&e) {
            return r;
        }
        let replaced = if n.op.is_symbol() { f(self, e, n) } else { None };
        let r = match (replaced, n.op.arity()) {
            (Some(r), _) => r,
            (None, 0) => e,
            (None, arity) => {
                let a = self.subst(n.a, memo, f);
                let b = if arity >= 2 { self.subst(n.b, memo, f) } else { n.b };
                let c = if arity >= 3 { self.subst(n.c, memo, f) } else { n.c };
                if (a, b, c) == (n.a, n.b, n.c) { e } else { self.mk(n.op, a, b, c) }
            }
        };
        memo.insert(e, r);
        r
    }

    /// Evaluate with one symbol set to a number. `None` if anything else in the
    /// tree is unknown.
    pub fn eval_with(&self, e: E, sym: E, val: u16, memo: &mut FxMap<E, Option<u16>>) -> Option<u16> {
        if e == sym {
            return Some(val);
        }
        let n = self.node(e);
        if n.op == Op::Const {
            return Some(n.a as u16);
        }
        if let Some(&r) = memo.get(&e) {
            return r;
        }
        let r = (|| {
            let arity = n.op.arity();
            if arity == 0 {
                return None;
            }
            let a = self.eval_with(n.a, sym, val, memo)?;
            let b = if arity >= 2 { self.eval_with(n.b, sym, val, memo) } else { Some(0) };
            if n.op == Op::Load {
                return match a {
                    0..=0x3FFF => Some(self.rom.byte(a as Loc) as u16),
                    0x4000..=0x7FFF => {
                        let regs = b?;
                        let bank = self.rom.effective_bank(regs as u8, (regs >> 8) as u8);
                        Some(self.rom.byte(loc(bank, a)) as u16)
                    }
                    _ => None,
                };
            }
            let c = if arity >= 3 { self.eval_with(n.c, sym, val, memo)? } else { 0 };
            Some(apply(n.op, a, b?, c))
        })();
        memo.insert(e, r);
        r
    }

    /// Evaluate with several nodes pinned to numbers. `None` if that is not
    /// enough, or if RAM is read.
    pub fn eval_env(&self, e: E, env: &[(E, u16)]) -> Option<u16> {
        let n = self.node(e);
        if n.op == Op::Const { return Some(n.a as u16); }
        if let Some(x) = env.iter().find(|x| x.0 == e) { return Some(x.1); }
        let arity = n.op.arity();
        if arity == 0 { return None; }
        let a = self.eval_env(n.a, env)?;
        if n.op == Op::Load {
            return match a {
                0..=0x3FFF => Some(self.rom.byte(a as Loc) as u16),
                0x4000..=0x7FFF => {
                    let regs = self.eval_env(n.b, env)?;
                    let bank = self.rom.effective_bank(regs as u8, (regs >> 8) as u8);
                    Some(self.rom.byte(loc(bank, a)) as u16)
                }
                _ => None,
            };
        }
        let b = if arity >= 2 { self.eval_env(n.b, env)? } else { 0 };
        let c = if arity >= 3 { self.eval_env(n.c, env)? } else { 0 };
        Some(apply(n.op, a, b, c))
    }

    /// Render a tree. `name` supplies the text for each symbol.
    pub fn show(&self, e: E, name: &dyn Fn(E, Node) -> String) -> String {
        let mut s = String::new();
        self.write(e, 0, name, &mut s);
        s
    }

    fn write(&self, e: E, prec: u8, name: &dyn Fn(E, Node) -> String, out: &mut String) {
        use Op::*;
        if out.len() > 600 {
            if !out.ends_with('…') { out.push('…'); }
            return;
        }
        let n = self.node(e);
        let mut infix = |s: &Self, a: E, op: &str, b: E, p: u8| {
            if p < prec { out.push('('); }
            s.write(a, p, name, out);
            out.push_str(op);
            s.write(b, p + 1, name, out);
            if p < prec { out.push(')'); }
        };
        match n.op {
            Const => {
                let v = n.a;
                *out += &if v > 0xFF { format!("${v:04X}") } else { format!("${v:02X}") };
            }
            Load => {
                out.push('[');
                self.write(n.a, 0, name, out);
                *out += &format!("]@{}", crate::rom::show_loc(n.c));
            }
            op if op.is_symbol() => *out += &name(e, n),
            Add | Add16 => {
                let wide = n.op == Add16;
                match self.as_const(n.b) {
                    Some(v) if (wide && v >= 0xFF00) || (!wide && v >= 0xC0) => {
                        let neg = if wide { v.wrapping_neg() } else { 0x100 - v };
                        if 6 < prec { out.push('('); }
                        self.write(n.a, 6, name, out);
                        *out += &format!(" - ${neg:02X}");
                        if 6 < prec { out.push(')'); }
                    }
                    _ if n.a == n.b => {
                        if 7 < prec { out.push('('); }
                        self.write(n.a, 7, name, out);
                        *out += " * 2";
                        if 7 < prec { out.push(')'); }
                    }
                    _ => infix(self, n.a, " + ", n.b, 6),
                }
            }
            Sub => infix(self, n.a, " - ", n.b, 6),
            And => infix(self, n.a, " & ", n.b, 4),
            Xor => infix(self, n.a, " ^ ", n.b, 3),
            Or => infix(self, n.a, " | ", n.b, 2),
            Concat => {
                let (hi, lo) = (self.node(n.a), self.node(n.b));
                let pair = matches!(hi.op, In | Phi | Out) && hi.op == lo.op && hi.a == lo.a
                    && matches!((hi.b as usize, lo.b as usize), (B, C) | (D, EE) | (H, L));
                if pair {
                    *out += &name(e, Node { b: KEY_PAIR + (hi.b - B as u32) / 2, ..hi });
                } else if self.is(n.a, 0) {
                    self.write(n.b, prec, name, out);
                } else if hi.op == Load && lo.op == Load && self.follows(lo.a, hi.a) {
                    *out += "word[";
                    self.write(lo.a, 0, name, out);
                    *out += &format!("]@{}", crate::rom::show_loc(lo.c));
                } else {
                    *out += "word(";
                    self.write(n.a, 0, name, out);
                    *out += ", ";
                    self.write(n.b, 0, name, out);
                    out.push(')');
                }
            }
            Shl | Shr | Sra => {
                let one = if n.op == Shl { " << 1" } else if n.op == Shr { " >> 1" } else { " >>s 1" };
                if 5 < prec { out.push('('); }
                self.write(n.a, 5, name, out);
                *out += one;
                if 5 < prec { out.push(')'); }
            }
            IsZero | NotB => {
                let (inner, eq) = if n.op == IsZero {
                    (self.node(e), true)
                } else {
                    (self.node(n.a), false)
                };
                match inner.op {
                    IsZero => {
                        let x = self.node(inner.a);
                        let sign = if eq { " == " } else { " != " };
                        if 1 < prec { out.push('('); }
                        match (x.op, if x.op == Add { self.as_const(x.b) } else { None }) {
                            (Add, Some(v)) => {
                                self.write(x.a, 2, name, out);
                                *out += &format!("{sign}${:02X}", (0x100 - v) & 0xFF);
                            }
                            (Sub, _) => {
                                self.write(x.a, 2, name, out);
                                *out += sign;
                                self.write(x.b, 2, name, out);
                            }
                            (Or, _) if self.node(x.a) == (Node { op: Hi, a: self.node(x.b).a, b: 0, c: 0 })
                                && self.node(x.b).op == Lo =>
                            {
                                self.write(self.node(x.b).a, 2, name, out);
                                *out += &format!("{sign}$0000");
                            }
                            _ => {
                                self.write(inner.a, 2, name, out);
                                *out += &format!("{sign}$00");
                            }
                        }
                        if 1 < prec { out.push(')'); }
                    }
                    Borrow if self.is(inner.c, 0) => {
                        if 1 < prec { out.push('('); }
                        self.write(inner.a, 2, name, out);
                        *out += " >= ";
                        self.write(inner.b, 2, name, out);
                        if 1 < prec { out.push(')'); }
                    }
                    _ => {
                        out.push('!');
                        self.write(n.a, 9, name, out);
                    }
                }
            }
            Borrow if self.is(n.c, 0) => infix(self, n.a, " < ", n.b, 1),
            Bit => {
                self.write(n.a, 9, name, out);
                *out += &format!(".{}", self.as_const(n.b).unwrap_or(0));
            }
            op => {
                let f = match op {
                    Hi => "hi", Lo => "lo", Not => "~", Swap => "swap", Rlc => "rlc", Rrc => "rrc",
                    Rl => "rl", Rr => "rr", Daa => "daa", PackF => "flags", Pair => "pair",
                    CarryAdd | CarryAdd16 => "carry", HalfAdd | HalfAdd16 => "half",
                    Borrow => "borrow", HalfBorrow => "halfborrow", DaaCarry => "daacarry",
                    _ => unreachable!(),
                };
                *out += f;
                out.push('(');
                let kids = [n.a, n.b, n.c];
                let mut arity = op.arity();
                if arity == 3 && self.is(n.c, 0) { arity = 2; }
                for (i, &k) in kids[..arity].iter().enumerate() {
                    if i > 0 { *out += ", "; }
                    self.write(k, 0, name, out);
                }
                out.push(')');
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use Op::*;

    /// Build random trees and compare them, with constants filled in, to plain
    /// arithmetic. Catches any simplification that changes a value.
    #[test]
    fn simplification_keeps_values() {
        let mut seed = 0x2545_F491_4F6C_DD1Du64;
        let mut rnd = |n: usize| {
            seed ^= seed << 13;
            seed ^= seed >> 7;
            seed ^= seed << 17;
            (seed >> 20) as usize % n
        };
        let rom = std::rc::Rc::new(crate::rom::Rom::new(vec![0; 0x8000]).unwrap());
        for _ in 0..4000 {
            let mut ar = Arena::new(rom.clone());
            let vals: Vec<u16> = (0..3).map(|_| rnd(256) as u16).collect();
            // (tree, value) of bytes, words and bits.
            let mut bytes: Vec<(E, u16)> = (0..3).map(|k| (ar.sym(In, 0, k as Key, 0), vals[k])).collect();
            let mut words: Vec<(E, u16)> = vec![];
            let mut bits: Vec<(E, u16)> = vec![(ar.k(0), 0)];
            for _ in 0..3 {
                let k = [0, 1, 0x7F, 0x80, 0xFF, rnd(256) as u16][rnd(6)];
                bytes.push((ar.k(k), k));
            }
            for _ in 0..14 {
                let (a, b) = (bytes[rnd(bytes.len())], bytes[rnd(bytes.len())]);
                let c = bits[rnd(bits.len())];
                let mut make = |op: Op, x: (E, u16), y: (E, u16), z: (E, u16)| (ar.mk(op, x.0, y.0, z.0), apply(op, x.1, y.1, z.1));
                let none = (0, 0);
                match rnd(9) {
                    0 | 1 => {
                        // The two halves of a 16-bit addition.
                        let lo = make(Add, a, b, none);
                        let carry = make(CarryAdd, a, b, bits[0]);
                        let h = bytes[rnd(bytes.len())];
                        let hi = make(Add, h, carry, none);
                        bytes.extend([lo, hi]);
                        words.push(make(Concat, hi, lo, none));
                    }
                    2 => {
                        // `add a, l; ld l, a; adc a, h; sub l; ld h, a`
                        let lo = make(Add, a, b, none);
                        let carry = make(CarryAdd, a, b, bits[0]);
                        let h = bytes[rnd(bytes.len())];
                        let sum = make(Add, lo, h, none);
                        let sum = make(Add, sum, carry, none);
                        let hi = make(Sub, sum, lo, none);
                        bytes.extend([lo, hi]);
                        words.push(make(Concat, hi, lo, none));
                    }
                    3 => {
                        // `sla l; rl h`
                        let lo = make(Shl, a, none, none);
                        let k = ar.k(7);
                        let top = (ar.mk(Bit, a.0, k, 0), apply(Bit, a.1, 7, 0));
                        let hi = (ar.mk(Rl, b.0, top.0, 0), apply(Rl, b.1, top.1, 0));
                        bytes.push(hi);
                        words.push((ar.mk(Concat, hi.0, lo.0, 0), apply(Concat, hi.1, lo.1, 0)));
                    }
                    4 => bytes.push(make([Add, Sub, And, Or, Xor][rnd(5)], a, b, none)),
                    5 => bytes.push(make([Not, Swap, Rlc, Rrc, Shl, Shr, Sra][rnd(7)], a, none, none)),
                    6 => bits.push(make([CarryAdd, HalfAdd, Borrow, HalfBorrow][rnd(4)], a, b, c)),
                    7 => words.push(make(Concat, a, b, none)),
                    _ => if let Some(&w) = words.last() {
                        let v = words[rnd(words.len())];
                        let s = make(Add16, w, v, none);
                        bytes.extend([make(Hi, s, none, none), make(Lo, s, none, none)]);
                        words.push(s);
                    }
                }
            }
            for &(e, want) in bytes.iter().chain(&words).chain(&bits) {
                let mut memo = FxMap::default();
                let got = ar.subst(e, &mut memo, &mut |ar, _, n| Some(ar.k(vals[n.b as usize])));
                assert_eq!(ar.as_const(got), Some(want), "{:?} with {vals:?}", ar.node(e));
            }
        }
    }
}
