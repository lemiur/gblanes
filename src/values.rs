//! Whole-program value sets.
//!
//! `eval` follows paths and keeps related values together, which is precise but
//! can run out of steps. This module trades that for speed: every symbol gets
//! the set of all values it can have, memory cells collect everything ever
//! stored to them, and stores through computed pointers land on every cell the
//! pointer can reach. Sets only grow, so a worklist runs this to completion.

use crate::analysis::*;
use crate::eval::{Solved, Stores};
use crate::expr::*;
use crate::rom::*;
use std::collections::{BTreeMap, BTreeSet, VecDeque};
use std::rc::Rc;

/// Sorted values, or `None` for "could be anything".
type Set = Option<Rc<Vec<u16>>>;

const MAX_SET: usize = 1024;
/// Most assignments to try one by one before falling back to set arithmetic.
const MAX_PRODUCT: usize = 1024;
/// A set that has grown this often is a counter; assume it takes every value.
const MAX_GROWTH: u32 = 20;

#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug, PartialOrd, Ord)]
enum Atom {
    /// A register symbol, or a pair of them that belong together.
    Sym(E),
    Cell(Key),
    /// Two adjacent cells written together, by the address of the first.
    Word(Key),
    /// The address of computed store number `n`.
    Pointer(usize),
    /// A stored tree, kept so that one change does not re-evaluate them all.
    Tree(E),
}

#[derive(Default)]
pub struct Values {
    sets: FxMap<Atom, Set>,
    users: FxMap<Atom, FxSet<Atom>>,
    defs: FxMap<Atom, Vec<(E, Conds)>>,
    queue: VecDeque<Atom>,
    queued: FxSet<Atom>,
    /// Computed stores: address, value, and the scope's conditions.
    pointers: Vec<(E, E, Conds)>,
    growth: FxMap<Atom, u32>,
    pub steps: usize,
    /// Nodes evaluated and cells looked up; bounds the total effort.
    pub work: usize,
}

const MAX_WORK: usize = 30_000_000;

fn small(v: Vec<u16>) -> Set {
    let mut v = v;
    v.sort_unstable();
    v.dedup();
    if v.len() > MAX_SET { None } else { Some(Rc::new(v)) }
}

fn everything(bits: u32) -> Set {
    if bits > 8 { None } else { Some(Rc::new((0..1u16 << bits).collect())) }
}

impl Analyzer {
    /// The symbol or symbol pair an expression node stands for, if any.
    fn atom(&self, e: E) -> Option<Atom> {
        let n = self.ar.node(e);
        match n.op {
            Op::In | Op::Phi | Op::Out | Op::Vol | Op::Opaque if is_mem(n.b) && n.b != MEM => Some(Atom::Cell(n.b)),
            Op::Load => None,
            op if op.is_symbol() => Some(Atom::Sym(e)),
            Op::Concat => {
                let (h, l) = (self.ar.node(n.a), self.ar.node(n.b));
                let pair = matches!(h.op, Op::In | Op::Phi | Op::Out) && h.op == l.op && h.a == l.a
                    && matches!((h.b as usize, l.b as usize), (B, C) | (D, EE) | (H, L));
                pair.then_some(Atom::Sym(e))
            }
            _ => None,
        }
    }

    fn atoms(&self, roots: &[E]) -> Vec<(E, Atom)> {
        let mut seen = FxSet::default();
        let mut out = vec![];
        let mut todo = roots.to_vec();
        while let Some(e) = todo.pop() {
            if !seen.insert(e) { continue; }
            match self.atom(e) {
                Some(a) => out.push((e, a)),
                None => todo.extend(self.ar.operands(e)),
            }
        }
        out
    }

    /// Alternatives for a register symbol or pair, with the conditions under
    /// which each arises. `None` if it is unknown.
    fn sources(&mut self, e: E) -> Option<Vec<(E, Conds)>> {
        let n = self.ar.node(e);
        let (first, keys) = if n.op == Op::Concat {
            let (h, l) = (self.ar.node(n.a), self.ar.node(n.b));
            (h, vec![h.b, l.b])
        } else {
            (n, vec![n.b])
        };
        if keys[0] == KEY_RET || is_sym(keys[0]) {
            return None;
        }
        let mut from: Vec<(FuncId, crate::state::State, Conds)> = vec![];
        match first.op {
            Op::Phi => {
                let s = &self.sc[first.a as usize];
                for &p in &s.parents {
                    for x in self.sc[p as usize].succ.iter().filter(|x| x.to == first.a && (s.dead || !x.dead)) {
                        from.push((s.func, x.state.clone(), x.conds.clone()));
                    }
                }
                if s.ctx == 0 && s.loc == self.f[s.func as usize].entry {
                    from.push((s.func, self.f[s.func as usize].init.clone(), vec![]));
                }
            }
            Op::In => {
                let func = &self.f[first.a as usize];
                if let Kind::Interrupt(_) = func.kind {
                    for (f, r) in self.waiting() {
                        from.push((f, crate::state::State { r, mem: Default::default() }, vec![]));
                    }
                    if from.is_empty() { return None; }
                } else if func.kind != Kind::Routine {
                    return None;
                } else {
                    for &x in &func.callers {
                        let x = &self.sites[x as usize];
                        from.push((x.func, x.state.clone(), x.conds.clone()));
                    }
                }
            }
            Op::Out => {
                let caller = self.sites[first.a as usize].func;
                for g in self.sites[first.a as usize].callees.clone() {
                    if let Some(st) = self.registers_after(first.a, g, &keys) {
                        from.push((caller, st, vec![]));
                    }
                }
            }
            _ => return None,
        }
        Some(from.into_iter().map(|(f, st, c)| {
            let a = self.value(f, &st, keys[0]);
            let v = match keys.get(1) {
                Some(&k) => {
                    let b = self.value(f, &st, k);
                    self.ar.bin(Op::Concat, a, b)
                }
                None => a,
            };
            (v, c)
        }).collect())
    }

    /// Start from every store in the program.
    pub fn new_values(&mut self, stores: &Stores) -> Values {
        let mut v = Values::default();
        for (&k, vals) in stores {
            v.defs.insert(Atom::Cell(k), vals.iter().map(|&e| (e, vec![])).collect());
        }
        for (&k, words) in &self.run_words {
            for &w in words {
                self.stored_words.insert(w);
                let e = self.ar.k(w);
                v.defs.entry(Atom::Word(k)).or_default().push((e, vec![]));
            }
        }
        let ran: FxSet<ScopeId> = self.sc.iter()
            .filter_map(|s| s.lp.as_ref()).filter(|l| l.fixed.is_some())
            .flat_map(|l| l.body.iter().copied()).collect();
        for s in self.live_scopes() {
            let sc = &self.sc[s as usize];
            if sc.dead { continue; }
            // Pointers and addresses are written in halves; remember which
            // halves were written together.
            let writes = sc.writes.clone();
            let wild = if ran.contains(&s) { vec![] } else { sc.wild_values.clone() };
            let conds = sc.conds.clone();
            for (i, &(k, lo)) in writes.iter().enumerate() {
                let near = &writes[i.saturating_sub(2)..(i + 3).min(writes.len())];
                if let Some(&(_, hi)) = near.iter().find(|x| x.0 == k + 1) {
                    let w = self.ar.bin(Op::Concat, hi, lo);
                    if let Some(w) = self.ar.as_const(w) { self.stored_words.insert(w); }
                    v.defs.entry(Atom::Word(k)).or_default().push((w, vec![]));
                }
            }
            for (i, &(a, lo)) in wild.iter().enumerate() {
                let near = wild[i.saturating_sub(2)..(i + 3).min(wild.len())].to_vec();
                let word = near.iter().find(|x| self.ar.follows(a, x.0)).map(|x| x.1);
                let val = match word {
                    Some(hi) => self.ar.bin(Op::Concat, hi, lo),
                    None => lo,
                };
                for val in [Some(lo), word.map(|_| val)].into_iter().flatten() {
                    let p = (a, val, conds.clone());
                    if !v.pointers.contains(&p) { v.pointers.push(p); }
                }
            }
        }
        for n in 0..v.pointers.len() {
            v.wake(Atom::Pointer(n));
        }
        v.pointers.shrink_to_fit();
        v
    }

    /// Run until no set grows.
    pub fn spread(&mut self, v: &mut Values) {
        while let Some(a) = v.queue.pop_front() {
            v.queued.remove(&a);
            v.steps += 1;
            if v.work > MAX_WORK { break; }
            if v.sets.get(&a) == Some(&None) { continue; }
            let defs = match a {
                Atom::Pointer(n) => vec![(v.pointers[n].0, v.pointers[n].2.clone())],
                Atom::Sym(e) => {
                    if !v.defs.contains_key(&a) {
                        match self.sources(e) {
                            Some(d) => { v.defs.insert(a, d); }
                            None => {
                                v.set(a, everything(self.ar.bits(e)));
                                continue;
                            }
                        }
                    }
                    v.defs[&a].clone()
                }
                Atom::Tree(e) => vec![(e, vec![])],
                _ => v.defs.get(&a).cloned().unwrap_or_default(),
            };
            let mut all: BTreeSet<u16> = BTreeSet::new();
            let mut top = false;
            for (e, c) in defs {
                let shared = c.is_empty() && !matches!(a, Atom::Tree(_) | Atom::Pointer(_)) && self.ar.as_const(e).is_none();
                let s = if shared {
                    v.get(self.atom(e).unwrap_or(Atom::Tree(e)), a)
                } else {
                    self.value_set(v, a, e, &c)
                };
                match s {
                    Some(s) => all.extend(s.iter()),
                    None => top = true,
                }
                if top || all.len() > MAX_SET { top = true; break; }
            }
            let mut set = if top { None } else { small(all.into_iter().collect()) };
            let grown = v.growth.entry(a).or_default();
            *grown += 1;
            if *grown > MAX_GROWTH && set.as_ref().is_some_and(|s| s.len() > 8) {
                let bits = match a {
                    Atom::Sym(e) | Atom::Tree(e) => self.ar.bits(e),
                    Atom::Cell(_) => 8,
                    _ => 16,
                };
                set = everything(bits);
            }
            let fresh = v.set(a, set.clone());
            if let (Atom::Pointer(n), true, Some(s)) = (a, fresh, set) {
                // Block copies reach everything; following them says nothing.
                if s.len() > 256 { continue; }
                let val = v.pointers[n].1;
                let wide = self.ar.bits(val) > 8;
                for &x in s.iter().filter(|&&x| x >= 0x8000) {
                    let k = mem_key((self.opt.cgb && (0xD000..0xE000).contains(&x)) as u8, x);
                    let cell = if wide { Atom::Word(k) } else { Atom::Cell(k) };
                    let d = v.defs.entry(cell).or_default();
                    if !d.iter().any(|y| y.0 == val) {
                        d.push((val, vec![]));
                        if v.sets.contains_key(&cell) { v.wake(cell); }
                    }
                }
            }
        }
    }

    /// Values of `e` given the current sets. `user` is evaluated again when any
    /// of them grows.
    fn value_set(&mut self, v: &mut Values, user: Atom, e: E, conds: &Conds) -> Set {
        if let Some(k) = self.ar.as_const(e) {
            return Some(Rc::new(vec![k]));
        }
        let rows = self.rows(v, user, &[e], conds);
        match rows {
            Some(r) => small(r.into_iter().map(|x| x[0]).collect()),
            None => {
                let s = self.combine(v, user, e, &[]);
                match s { None => everything(self.ar.bits(e)), s => s }
            }
        }
    }

    /// Evaluate several trees together for every assignment of their symbols,
    /// or `None` if there are too many.
    fn rows(&mut self, v: &mut Values, user: Atom, roots: &[E], conds: &Conds) -> Option<Vec<Vec<u16>>> {
        if roots.iter().any(|&e| self.ar.weight(e) > 300) { return None; }
        let atoms = self.atoms(roots);
        let mut sets = vec![];
        let mut product = 1usize;
        for &(e, a) in &atoms {
            let s = v.get(a, user)?;
            product = product.saturating_mul(s.len());
            sets.push((e, s));
        }
        if product > MAX_PRODUCT { return None; }
        let known: Vec<E> = atoms.iter().map(|a| a.0).collect();
        let conds: Vec<(E, bool)> = conds.iter().copied()
            .filter(|c| self.ar.weight(c.0) <= 300 && self.atoms(&[c.0]).iter().all(|a| known.contains(&a.0))).collect();
        let mut out = vec![];
        for mut n in 0..product {
            let env: Vec<(E, u16)> = sets.iter().map(|(e, s)| {
                let x = s[n % s.len()];
                n /= s.len();
                (*e, x)
            }).collect();
            let ruled_out = conds.iter().any(|&(e, want)| {
                v.work += self.ar.weight(e) as usize;
                self.ar.eval_env(e, &env).is_some_and(|x| (x == 1) != want)
            });
            if ruled_out { continue; }
            let direct: Option<Vec<u16>> = roots.iter().map(|&r| self.ar.eval_env(r, &env)).collect();
            v.work += roots.iter().map(|&r| self.ar.weight(r) as usize).sum::<usize>();
            if let Some(row) = direct {
                out.push(row);
                continue;
            }
            // Reading RAM multiplies the values; only try that for a few.
            if product > 64 { return None; }
            let mut partial: Vec<Vec<u16>> = vec![vec![]];
            for &r in roots {
                let s = self.combine(v, user, r, &env)?;
                if partial.len() * s.len() > MAX_PRODUCT { return None; }
                partial = partial.iter().flat_map(|p| s.iter().map(|&x| {
                    let mut p = p.clone();
                    p.push(x);
                    p
                })).collect();
            }
            out.extend(partial);
            if out.len() > 4 * MAX_PRODUCT { return None; }
        }
        out.sort_unstable();
        out.dedup();
        Some(out)
    }

    /// Set arithmetic, with some symbols pinned to one value.
    fn combine(&mut self, v: &mut Values, user: Atom, e: E, env: &[(E, u16)]) -> Set {
        if let Some(k) = self.ar.as_const(e) {
            return Some(Rc::new(vec![k]));
        }
        if let Some(x) = env.iter().find(|x| x.0 == e) {
            return Some(Rc::new(vec![x.1]));
        }
        v.work += 1;
        if self.ar.weight(e) > 300 {
            return everything(self.ar.bits(e));
        }
        if let Some(a) = self.atom(e) {
            return v.get(a, user);
        }
        let n = self.ar.node(e);
        if n.op == Op::Concat {
            let (h, l) = (self.ar.node(n.a), self.ar.node(n.b));
            if h.op == Op::Load && l.op == Op::Load && self.ar.follows(l.a, h.a) {
                let at = self.combine(v, user, l.a, env)?;
                return self.fetch_all(v, user, &at, l.b, env, true);
            }
        }
        if n.op == Op::Load {
            let at = self.combine(v, user, n.a, env)?;
            return self.fetch_all(v, user, &at, n.b, env, false);
        }
        let kids = self.ar.operands(e);
        let mut sets = vec![];
        let mut product = 1usize;
        for &k in &kids {
            let s = self.combine(v, user, k, env)?;
            product = product.saturating_mul(s.len());
            sets.push(s);
        }
        if product > 4096 { return everything(self.ar.bits(e)); }
        v.work += product;
        let mut out: BTreeSet<u16> = BTreeSet::new();
        for mut i in 0..product {
            let mut x = [0u16; 3];
            for (j, s) in sets.iter().enumerate() {
                x[j] = s[i % s.len()];
                i /= s.len();
            }
            out.insert(apply(n.op, x[0], x[1], x[2]));
        }
        small(out.into_iter().collect())
    }

    fn fetch_all(&mut self, v: &mut Values, user: Atom, at: &[u16], bank: E, env: &[(E, u16)], word: bool) -> Set {
        if at.len() > 1024 { return if word { None } else { everything(8) }; }
        v.work += at.len();
        let mut out: BTreeSet<u16> = BTreeSet::new();
        let banks = if at.iter().any(|a| (0x4000..0x8000).contains(a)) {
            self.combine(v, user, bank, env)?
        } else {
            Rc::new(vec![0])
        };
        for &a in at {
            if a < 0x8000 {
                for &regs in banks.iter() {
                    let b = self.rom.effective_bank(regs as u8, (regs >> 8) as u8);
                    let lo = self.rom.byte(loc(b, a)) as u16;
                    if word && a < 0x7FFF {
                        out.insert(lo | (self.rom.byte(loc(b, a + 1)) as u16) << 8);
                    } else if !word {
                        out.insert(lo);
                    }
                    if a < 0x4000 { break; }
                }
                continue;
            }
            let k = mem_key((self.opt.cgb && (0xD000..0xE000).contains(&a)) as u8, a);
            if !word {
                out.extend(v.get(Atom::Cell(k), user)?.iter());
                continue;
            }
            let whole = v.get(Atom::Word(k), user)?;
            if !whole.is_empty() {
                out.extend(whole.iter());
                continue;
            }
            let (lo, hi) = (v.get(Atom::Cell(k), user)?, v.get(Atom::Cell(k + 1), user)?);
            if lo.len() * hi.len() > 256 { return None; }
            for &h in hi.iter() { out.extend(lo.iter().map(|&l| h << 8 | l)); }
        }
        small(out.into_iter().collect())
    }

    /// Cells that computed stores can hit, and what those stores leave there.
    pub fn reached_by_pointers(&self, v: &Values) -> BTreeMap<Key, Vec<E>> {
        let mut out: BTreeMap<Key, Vec<E>> = BTreeMap::new();
        for (n, &(_, val, _)) in v.pointers.iter().enumerate() {
            let Some(Some(s)) = v.sets.get(&Atom::Pointer(n)) else { continue };
            if s.len() > 256 || self.ar.bits(val) > 8 { continue; }
            for &x in s.iter().filter(|&&x| x >= 0xA000) {
                let k = mem_key((self.opt.cgb && (0xD000..0xE000).contains(&x)) as u8, x);
                out.entry(k).or_default().push(val);
            }
        }
        for vals in out.values_mut() {
            vals.sort_unstable();
            vals.dedup();
        }
        out
    }

    /// Values of a jump's destination, bank and table address.
    pub fn solve_by_sets(&mut self, v: &mut Values, id: JumpId, dest: E, bank: E, conds: &Conds) -> Solved {
        let user = Atom::Pointer(usize::MAX - id as usize);
        let zero = self.ar.k(0);
        let table = self.table_read(dest);
        let mut out = Solved { base: table.and_then(|a| self.table_base(a)), ..Default::default() };
        // Asking once registers what is needed; then let it fill in.
        for _ in 0..12 {
            let before = v.steps;
            let _ = self.rows(v, user, &[dest, bank, table.unwrap_or(zero)], conds);
            let _ = self.value_set(v, user, dest, conds);
            self.spread(v);
            if v.steps == before { break; }
        }
        let rows = self.rows(v, user, &[dest, bank, table.unwrap_or(zero)], conds);
        match rows {
            Some(r) => {
                let tables: BTreeSet<u16> = r.iter().map(|x| x[2]).collect();
                let unlimited = tables.len() > 64;
                for x in r { out.rows.insert(x, unlimited); }
            }
            None => match (self.value_set(v, user, dest, conds), self.value_set(v, user, bank, &vec![])) {
                (Some(d), Some(b)) if d.len() * b.len() <= 512 => {
                    for &d in d.iter() {
                        for &b in b.iter() { out.rows.insert(vec![d, b, 0], false); }
                    }
                }
                _ => out.truncated = true,
            },
        }
        out
    }
}

impl Values {
    fn wake(&mut self, a: Atom) {
        if self.queued.insert(a) { self.queue.push_back(a); }
    }

    /// The current set of an atom, noting who has to know when it grows.
    fn get(&mut self, a: Atom, user: Atom) -> Set {
        self.users.entry(a).or_default().insert(user);
        match self.sets.get(&a) {
            Some(s) => s.clone(),
            None => {
                let empty: Set = Some(Rc::new(vec![]));
                self.sets.insert(a, empty.clone());
                self.wake(a);
                empty
            }
        }
    }

    /// Returns whether the set changed.
    fn set(&mut self, a: Atom, s: Set) -> bool {
        if self.sets.get(&a) == Some(&s) { return false; }
        self.sets.insert(a, s);
        let users: Vec<Atom> = self.users.get(&a).into_iter().flatten().copied().collect();
        for u in users {
            if !matches!(u, Atom::Pointer(n) if n >= self.pointers.len()) { self.wake(u); }
        }
        true
    }
}
