//! Working out which numbers an AST can stand for.
//!
//! Symbols are replaced by their definitions, one alternative at a time and all
//! symbols of a scope or call together, so that values which belong to the same
//! path stay paired. Conditions collected along the way discard alternatives
//! that contradict them. What is left at the end is either a number or an
//! unknown input; a lone 8-bit unknown is tried with every value it can have.

use crate::analysis::*;
use crate::decode::{decode, Flow};
use crate::expr::*;
use crate::rom::*;
use crate::state::State;
use std::collections::{BTreeMap, BTreeSet, VecDeque};

/// Values stored to each memory cell anywhere in the program.
pub type Stores = FxMap<Key, Vec<E>>;

#[derive(Default)]
pub struct Solved {
    /// Values of the requested trees, and whether they come from trying every
    /// value of an unknown that nothing limits.
    pub rows: BTreeMap<Vec<u16>, bool>,
    /// Symbols that could not be resolved.
    pub stuck: BTreeSet<E>,
    pub truncated: bool,
    /// Assumes interrupts arrive while the program waits for one.
    pub assumed: bool,
    pub halts: usize,
    /// Constant part of the table address, if there is one.
    pub base: Option<u16>,
    /// Distance between the entries the index can select, if known.
    pub stride: u32,
}

/// Trees that grow beyond this while being filled in are given up on.
pub const MAX_TREE: u16 = 600;
/// Conditions larger than this are ignored; they rarely decide anything.
const MAX_COND: u16 = 60;

impl Analyzer {
    pub fn stores(&mut self) -> Stores {
        let mut out = Stores::default();
        for s in self.live_scopes() {
            for &(k, e) in &self.sc[s as usize].writes {
                out.entry(k).or_default().push(e);
            }
        }
        for (&k, vals) in &self.run_writes {
            for &v in vals {
                out.entry(k).or_default().push(self.ar.k(v as u16));
            }
        }
        for v in out.values_mut() {
            v.sort_unstable();
            v.dedup();
        }
        out
    }

    /// Replace symbols of one origin with the values in `st`.
    fn fill_from(&mut self, tuple: &[E], conds: &Conds, op: Op, id: u32, f: FuncId, st: &State) -> (Vec<E>, Conds) {
        let origin = self.origin(f);
        let cgb = self.opt.cgb;
        let mut memo = FxMap::default();
        let mut one = |ar: &mut Arena, e: E| {
            ar.subst(e, &mut memo, &mut |ar, _, n| {
                (n.op == op && n.a == id && n.b != KEY_RET).then(|| st.get(ar, origin, cgb, n.b))
            })
        };
        let t = tuple.iter().map(|&e| one(&mut self.ar, e)).collect();
        let c = conds.iter().map(|&(e, v)| (one(&mut self.ar, e), v)).collect();
        (t, c)
    }

    fn replace(&mut self, tuple: &[E], conds: &Conds, sym: E, by: E) -> (Vec<E>, Conds) {
        let mut memo = FxMap::default();
        let mut one = |ar: &mut Arena, e: E| {
            ar.subst(e, &mut memo, &mut |_, e, _| (e == sym).then_some(by))
        };
        let t = tuple.iter().map(|&e| one(&mut self.ar, e)).collect();
        let c = conds.iter().map(|&(e, v)| (one(&mut self.ar, e), v)).collect();
        (t, c)
    }

    /// All alternatives for one symbol, or `None` if it is a true unknown.
    fn expand(&mut self, t: &[E], c: &Conds, sym: E, stores: &Stores) -> Option<Vec<(Vec<E>, Conds)>> {
        let n = self.ar.node(sym);
        let mut out = vec![];
        match n.op {
            Op::Phi => {
                let s = &self.sc[n.a as usize];
                let (f, all_dead) = (s.func, s.dead);
                let is_entry = s.ctx == 0 && s.loc == self.f[f as usize].entry;
                let parents = s.parents.clone();
                self.deps.scopes.insert(n.a);
                self.deps.scopes.extend(&parents);
                let mut from: Vec<(State, Conds)> = vec![];
                for p in parents {
                    for e in &self.sc[p as usize].succ {
                        if e.to == n.a && (all_dead || !e.dead) {
                            from.push((e.state.clone(), e.conds.clone()));
                        }
                    }
                }
                if is_entry {
                    from.push((self.f[f as usize].init.clone(), vec![]));
                }
                for (st, extra) in from {
                    let (t2, mut c2) = self.fill_from(t, c, Op::Phi, n.a, f, &st);
                    c2.extend(extra);
                    out.push((t2, c2));
                }
            }
            Op::Out => {
                if is_sym(n.b) {
                    return None;
                }
                let site = &self.sites[n.a as usize];
                let (caller, extra) = (site.func, site.conds.clone());
                self.deps.scopes.insert(site.scope);
                self.deps.funcs.extend(&site.callees);
                for g in site.callees.clone() {
                    let Some(st) = self.outcome(n.a, g) else { continue };
                    let (t2, mut c2) = self.fill_from(t, c, Op::Out, n.a, caller, &st);
                    c2.extend(extra.iter().copied());
                    out.push((t2, c2));
                }
            }
            Op::In => {
                if n.b == KEY_RET {
                    return None;
                }
                self.deps.funcs.insert(n.a);
                let func = &self.f[n.a as usize];
                if func.kind != Kind::Routine {
                    // Entered from anywhere: a cell can hold anything ever
                    // stored there.
                    if !is_mem(n.b) {
                        if !matches!(func.kind, Kind::Interrupt(_)) { return None; }
                        for (f, r) in self.waiting() {
                            let st = State { r, mem: Default::default() };
                            out.push(self.fill_from(t, c, Op::In, n.a, f, &st));
                        }
                        self.assumed = true;
                        return if out.is_empty() { None } else { Some(out) };
                    }
                    let vals = stores.get(&n.b).cloned().unwrap_or_default();
                    self.used_cell(n.b, stores);
                    if vals.is_empty() || vals.len() > 64 {
                        return None;
                    }
                    for v in vals {
                        out.push(self.replace(t, c, sym, v));
                    }
                    return Some(out);
                }
                for site in func.callers.clone() {
                    let site = &self.sites[site as usize];
                    let (caller, st, extra) = (site.func, site.state.clone(), site.conds.clone());
                    self.deps.scopes.insert(site.scope);
                    let (t2, mut c2) = self.fill_from(t, c, Op::In, n.a, caller, &st);
                    c2.extend(extra);
                    out.push((t2, c2));
                }
            }
            Op::Vol => {
                self.used_cell(n.b, stores);
                let mut vals = vec![n.a];
                vals.extend(self.vol.get(&n.b).into_iter().flatten());
                vals.extend(self.loose.get(&n.b).into_iter().flatten());
                vals.dedup();
                for v in vals {
                    out.push(self.replace(t, c, sym, v));
                }
            }
            Op::Opaque if n.a == EXIT => {
                let vals = stores.get(&n.b).cloned().unwrap_or_default();
                self.used_cell(n.b, stores);
                if vals.is_empty() || vals.len() > 64 { return None; }
                for v in vals { out.push(self.replace(t, c, sym, v)); }
            }
            Op::Load => {
                // Reached RAM through a pointer that is known by now.
                let Some(a) = self.ar.as_const(n.a).filter(|&a| a >= 0x8000) else { return None };
                for b in 0..8 { self.used_cell(mem_key(b, a), stores); }
                let mut vals: Vec<E> = (0..8)
                    .filter_map(|b| stores.get(&mem_key(b, a))).flatten().copied().collect();
                vals.sort_unstable();
                vals.dedup();
                if vals.is_empty() || vals.len() > 64 {
                    return None;
                }
                for v in vals {
                    out.push(self.replace(t, c, sym, v));
                }
            }
            _ => return None,
        }
        Some(out)
    }

    fn used_cell(&mut self, k: Key, stores: &Stores) {
        let n = stores.get(&k).map_or(0, |v| v.len()) + self.vol.get(&k).map_or(0, |v| v.len())
            + self.loose.get(&k).map_or(0, |v| v.len());
        self.deps.cells.insert(k, n);
    }

    /// Later definitions are replaced before earlier ones, inputs last.
    fn rank(&self, sym: E) -> (u8, Loc) {
        let n = self.ar.node(sym);
        match n.op {
            Op::Vol => (3, n.c),
            Op::Phi => (2, self.sc[n.a as usize].loc),
            Op::Out => (2, self.sites[n.a as usize].loc),
            Op::In => (1, 0),
            _ => (0, 0),
        }
    }

    /// The table address of the outermost memory read in a tree.
    pub fn table_read(&self, e: E) -> Option<E> {
        let mut todo = vec![e];
        let mut seen = FxSet::default();
        while let Some(e) = todo.pop() {
            if !seen.insert(e) { continue; }
            let n = self.ar.node(e);
            match n.op {
                Op::Load => return Some(n.a),
                Op::Concat => todo.extend([n.a, n.b]),
                Op::Add16 | Op::Hi | Op::Lo | Op::Add => todo.push(n.a),
                _ => {}
            }
        }
        None
    }

    /// Find every value of `roots` together. If `table` is set, the last root
    /// is replaced by the address the first one is read from, once known.
    pub fn solve(&mut self, roots: Vec<E>, conds: Conds, stores: &Stores, table: bool) -> Solved {
        let mut out = Solved::default();
        let mut queue = VecDeque::from([(roots, conds)]);
        // Conditions each tuple was already tried under. Fewer conditions allow
        // more, so a superset adds nothing.
        let mut seen: FxMap<Vec<E>, Vec<Conds>> = Default::default();
        let mut steps = 0;
        self.assumed = false;
        if let Some(a) = table.then(|| self.table_read(queue[0].0[0])).flatten() {
            out.base = self.table_base(a);
            out.stride = self.ar.base_offset(a).0.map_or(0, |b| self.ar.scale(b));
        }
        while let Some((mut t, c)) = queue.pop_front() {
            if table && self.ar.as_const(*t.last().unwrap()) == Some(0) {
                if let Some(a) = self.table_read(t[0]) {
                    *t.last_mut().unwrap() = a;
                }
            }
            if t.iter().any(|&e| self.ar.weight(e) > MAX_TREE) {
                out.truncated = true;
                continue;
            }
            let syms = self.ar.symbols(&t);
            let mut possible = true;
            let mut kept: Conds = vec![];
            for (e, v) in c {
                match self.ar.as_const(e) {
                    Some(k) => possible &= (k == 1) == v,
                    None if self.ar.weight(e) > MAX_COND => {}
                    None => {
                        if self.ar.symbols(&[e]).iter().all(|s| syms.contains(s)) {
                            kept.push((e, v));
                        }
                    }
                }
            }
            kept.sort_unstable();
            kept.dedup();
            possible &= !kept.windows(2).any(|w| w[0].0 == w[1].0);
            if !possible {
                continue;
            }
            if syms.is_empty() {
                let vals = t.iter().map(|&e| self.ar.as_const(e).unwrap()).collect();
                out.rows.entry(vals).or_insert(false);
                continue;
            }
            let tried = seen.entry(t.clone()).or_default();
            if tried.iter().any(|c| c.iter().all(|x| kept.contains(x))) {
                continue;
            }
            tried.push(kept.clone());
            steps += 1;
            if steps > self.max_steps || out.rows.len() > 4096 {
                out.truncated = true;
                break;
            }
            let mut order = syms.clone();
            order.sort_by_key(|&s| std::cmp::Reverse(self.rank(s)));
            let next = order.into_iter().find_map(|s| self.expand(&t, &kept, s, stores));
            match next {
                Some(alts) => queue.extend(alts),
                None => self.try_all(&t, &kept, &syms, &mut out),
            }
        }
        out.assumed = self.assumed;
        out.halts = self.waiting().len();
        out
    }

    /// Where a table starts, if its address is a constant plus an index.
    pub fn table_base(&self, addr: E) -> Option<u16> {
        let (b, off) = self.ar.base_offset(addr);
        (b.is_some() && ((0x100..0x8000).contains(&off) || self.ram_code.contains_key(&off))).then_some(off)
    }

    /// Only unknowns are left. If it is a single byte, try all its values.
    fn try_all(&mut self, t: &[E], conds: &Conds, syms: &[E], out: &mut Solved) {
        // Reads through a table count as unknown until their address is known,
        // so look at what the addresses depend on.
        let atoms: Vec<E> = syms.iter().copied().filter(|&s| self.ar.node(s).op != Op::Load).collect();
        let [sym] = atoms[..] else {
            out.stuck.extend(syms);
            return;
        };
        let bits = self.ar.bits(sym);
        if bits > 8 {
            out.stuck.insert(sym);
            return;
        }
        let mut rows = vec![];
        for v in 0..1u16 << bits {
            let mut memo = FxMap::default();
            if conds.iter().any(|&(e, want)| {
                self.ar.eval_with(e, sym, v, &mut memo).is_some_and(|k| (k == 1) != want)
            }) {
                continue;
            }
            let vals: Option<Vec<u16>> =
                t.iter().map(|&e| self.ar.eval_with(e, sym, v, &mut memo)).collect();
            match vals {
                Some(vals) => rows.push(vals),
                None => {
                    out.stuck.insert(sym);
                }
            }
        }
        rows.sort_unstable();
        rows.dedup();
        let unlimited = rows.len() > 64;
        for r in rows {
            out.rows.entry(r).and_modify(|u| *u &= unlimited).or_insert(unlimited);
        }
    }

    /// Every bit that could be set in a byte.
    pub fn possible_bits(&mut self, e: E) -> u16 {
        let stores = self.stores();
        self.max_steps = 1500;
        let s = self.solve(vec![e], vec![], &stores, false);
        if !s.stuck.is_empty() || s.truncated {
            return 0x1F;
        }
        s.rows.keys().fold(0, |m, r| m | r[0])
    }

    /// Whether the bytes at `at` could be the start of a routine: nothing it
    /// jumps to runs into an illegal opcode. Calls end the search, because data
    /// may follow them.
    pub fn plausible(&mut self, at: Loc) -> bool {
        if self.rejected.contains(&at) {
            return false;
        }
        if addr_of(at) >= 0x8000 {
            return self.starts_well(at) && self.leads_nowhere_bad(at);
        }
        if let Some(&r) = self.looks_like_code.get(&at) {
            return r;
        }
        let r = self.starts_well(at) && self.leads_nowhere_bad(at);
        self.looks_like_code.insert(at, r);
        r
    }

    /// The byte `k` after `at`, in ROM or in code copied to RAM.
    fn byte_near(&self, at: Loc, k: u16) -> Option<u8> {
        let a = addr_of(at).checked_add(k)?;
        if addr_of(at) >= 0x8000 { return self.ram_code.get(&a).copied(); }
        (a < 0x8000).then(|| self.rom.byte(beside(at, a, None)))
    }

    fn leads_nowhere_bad(&self, at: Loc) -> bool {
        let mut seen = FxSet::default();
        let mut todo = vec![at];
        while let Some(at) = todo.pop() {
            if seen.len() > 300 || !seen.insert(at) {
                continue;
            }
            let i = decode(at, |k| {
                self.byte_near(at, k)
            });
            let Some(i) = i else { return false };
            let next = beside(at, i.next_addr(), None);
            let known = |a: u16| is_banked(at) || !(0x4000..0x8000).contains(&a);
            match i.flow() {
                Flow::Illegal => return false,
                Flow::Next | Flow::RetIf(_) => todo.push(next),
                Flow::Jump(a) if known(a) => todo.push(loc(bank_of(at), a)),
                Flow::JumpIf(_, a) => {
                    todo.push(next);
                    if known(a) { todo.push(loc(bank_of(at), a)); }
                }
                _ => {}
            }
        }
        true
    }

    fn starts_well(&self, at: Loc) -> bool {
        let a = addr_of(at);
        // Only the largest controllers can map bank 0 here, and nobody does.
        if a < 0x61 || (is_banked(at) && bank_of(at) == 0) || (0x104..0x150).contains(&a) {
            return false;
        }
        let mut at = at;
        let mut nops = 0;
        for n in 0..12 {
            let i = decode(at, |k| {
                self.byte_near(at, k)
            });
            let Some(i) = i else { return n > 0 };
            nops += (i.op == 0 && !i.cb) as u32;
            match i.flow() {
                Flow::Illegal => return false,
                _ if i.op == 0xFF && !i.cb => return false,
                Flow::Jump(_) | Flow::Ret | Flow::Reti | Flow::JumpHl => return true,
                _ => {}
            }
            at = beside(at, i.next_addr(), None);
        }
        nops < 6
    }

    /// The last slot of a table of addresses: it ends at the first slot that
    /// cannot point to code, at the first routine it points to, or where another
    /// table starts.
    fn table_end(&mut self, start: Loc) -> Loc {
        let (mut at, mut end, mut last) = (start, u32::MAX, start);
        let mut holes = 0;
        while addr_of(at) < 0x7FFF && at < end && at - start < 0x200 {
            if at != start && self.tables.values().any(|&t| t == at) {
                break;
            }
            let to = self.rom.byte(at) as u16 | (self.rom.byte(at + 1) as u16) << 8;
            let empty = to == 0 || to == 0xFFFF;
            let to = beside(at, to, if is_banked(at) { None } else { Some(1) });
            // From bank 0 the target's bank is not known here; any will do.
            let fine = if is_banked(to) && !is_banked(at) {
                (1..self.rom.banks).any(|b| self.plausible(loc(b, addr_of(to))))
            } else {
                self.plausible(to)
            };
            if fine {
                (last, holes) = (at, 0);
                if to > at && is_banked(to) == is_banked(at) { end = end.min(to); }
            } else if (at == start || empty) && holes < 8 {
                // Unused entries; often the first one.
                holes += 1;
            } else {
                break;
            }
            at += 2;
        }
        last
    }

    /// The same for entries of more than two bytes, whose targets are only known
    /// from the values found so far.
    fn wide_table_end(&mut self, start: Loc, stride: Loc, table: &BTreeMap<Loc, Vec<(Loc, bool)>>) -> Loc {
        let (mut at, mut last, mut holes) = (start, start, 0);
        while at - start < 0x300 && holes < 4 && (at == start || !self.tables.values().any(|&t| t == at)) {
            // Indexes that never occur say nothing.
            let Some(tos) = table.get(&at) else { at += stride; continue };
            if tos.iter().any(|&(to, _)| self.plausible(to)) { (last, holes) = (at, 0) } else { holes += 1 }
            at += stride;
        }
        last
    }

    /// Values of (destination, bank registers, table address) for a jump.
    pub fn solve_target(&mut self, dest: E, bank: E, conds: Conds, stores: &Stores) -> Solved {
        let zero = self.ar.k(0);
        // The bank only matters for destinations in switchable ROM, and for
        // reads from it, which already refer to the bank themselves.
        let fixed = self.ar.as_const(dest).is_some_and(|a| !(0x4000..0x8000).contains(&a));
        let bank = if fixed { zero } else { bank };
        let mut s = self.solve(vec![dest, bank, zero], conds.clone(), stores, true);
        if s.rows.is_empty() && !fixed && self.ar.as_const(bank).is_none() {
            // Perhaps only the bank is unknown; that is fine below $4000.
            let mut t = self.solve(vec![dest, zero, zero], conds, stores, true);
            t.rows.retain(|r, _| !(0x4000..0x8000).contains(&r[0]));
            s.rows = t.rows;
        }
        s
    }

    /// Where an indirect jump can go, and why that list may be incomplete.
    pub fn find_targets(&mut self, id: JumpId, s: &Solved) -> Found {
        let mut out: BTreeMap<Loc, Proof> = BTreeMap::new();
        let mut table: BTreeMap<Loc, Vec<(Loc, bool)>> = BTreeMap::new();
        let mut nonsense: BTreeSet<Loc> = BTreeSet::new();
        for (r, unlimited) in &s.rows {
            let b = self.rom.effective_bank(r[1] as u8, (r[1] >> 8) as u8);
            let to = loc(b, r[0]);
            if r[2] != 0 && r[2] < 0x8000 {
                table.entry(loc(b, r[2])).or_default().push((to, *unlimited));
            } else if self.plausible(to) {
                out.insert(to, Proof::Proven);
            } else {
                nonsense.insert(to);
            }
        }
        let bad = nonsense.len();
        let unlimited = table.values().flatten().any(|x| x.1);
        let direct = out.len();
        let r_direct: BTreeSet<Loc> = out.keys().copied().collect();
        // When most of the values are nonsense, the rest is luck. Addresses a
        // task switcher takes from a stack are the exception.
        let is_ret = self.jumps[id as usize].kind == JumpKind::Ret;
        // If only the bank is unknown, a handful of banks that fit is still a
        // useful guess: most banks hold something else at that address.
        let one_address = nonsense.iter().chain(out.keys()).map(|&t| addr_of(t)).collect::<BTreeSet<_>>().len() == 1;
        let few_banks = one_address && direct <= 4;
        if bad * 2 > direct && !few_banks {
            out.retain(|t, _| is_ret && self.stored_words.contains(&addr_of(*t)));
        }
        let mut cut = false;
        if let Some((&first, _)) = table.first_key_value() {
            let start = match s.base {
                Some(b) if b <= addr_of(first) && addr_of(first) - b < 0x200 => loc(bank_of(first), b),
                _ => first,
            };
            self.tables.insert(id, start);
        }
        // Entries are two bytes apart, or more if they also hold a bank.
        let stride = {
            let (mut g, mut prev) = (0, None);
            for &at in table.keys() {
                if let Some(p) = prev { if at - p < 0x200 { g = gcd(g, at - p); } }
                prev = Some(at);
            }
            if (3..=8).contains(&s.stride) { s.stride } else if (3..=8).contains(&g) { g } else { 2 }
        };
        // Not every index was found, but where the table starts is known. Read
        // on until its entries stop looking like code.
        let mut read_on = false;
        if stride == 2 && (s.truncated || !s.stuck.is_empty()) {
            let bank = self.ar.as_const(self.jumps[id as usize].bank);
            let start = match (table.first_key_value(), s.base, bank) {
                (Some(_), ..) => self.tables.get(&id).copied(),
                (None, Some(b), _) if (0x150..0x4000).contains(&b) => Some(loc(0, b)),
                (None, Some(b), Some(r)) if b >= 0x4000 => Some(loc(self.rom.effective_bank(r as u8, (r >> 8) as u8), b)),
                _ => None,
            };
            if let Some(start) = start {
                self.tables.insert(id, start);
                for at in (start..=self.table_end(start)).step_by(2) {
                    let to = self.rom.byte(at) as u16 | (self.rom.byte(at + 1) as u16) << 8;
                    let to = match (is_banked(at), bank) {
                        (true, _) => beside(at, to, None),
                        (false, Some(r)) => loc(self.rom.effective_bank(r as u8, (r >> 8) as u8), to),
                        (false, None) if to < 0x4000 => loc(0, to),
                        _ => continue,
                    };
                    let row = table.entry(at).or_default();
                    if row.is_empty() && self.plausible(to) {
                        row.push((to, true));
                        read_on = true;
                    }
                }
                table.retain(|_, tos| !tos.is_empty());
            }
        }
        // The same for a table that was copied to RAM.
        if let (true, Some(b)) = (s.truncated || !s.stuck.is_empty(), s.base.filter(|&b| b >= 0x8000)) {
            for n in 0..0x100u16 {
                let at = b.wrapping_add(n * 2);
                let (Some(&lo), Some(&hi)) = (self.ram_code.get(&at), self.ram_code.get(&(at + 1))) else { break };
                let to = lo as u16 | (hi as u16) << 8;
                let to = loc(0, to);
                if (0x4000..0x8000).contains(&addr_of(to)) || !self.plausible(to) {
                    if n == 0 || to == 0 { continue } else { break }
                }
                out.entry(to).or_insert(Proof::Guess);
            }
        }
        let unlimited = unlimited || read_on;
        let mut limit: Option<(Loc, Loc)> = None; // first and last usable slot
        for (&at, tos) in &table {
            if limit.is_none_or(|l| at > l.0 + 0x200) {
                let start = self.tables[&id];
                let start = if limit.is_none() && at < start + 0x200 { start } else { at };
                let end = if stride == 2 { self.table_end(start) } else { self.wide_table_end(start, stride, &table) };
                limit = Some((start, end));
            }
            let (start, end) = limit.unwrap();
            if at < start || at > end || (at - start) % stride != 0 {
                cut = true;
                continue;
            }
            for &(to, _) in tos {
                if self.plausible(to) { out.entry(to).or_insert(Proof::Proven); } else { cut = true; }
            }
        }
        // The same address in several banks means the bank was not really known.
        let mut count: FxMap<u16, u32> = FxMap::default();
        for t in out.keys() { *count.entry(addr_of(*t)).or_default() += 1; }
        let unsure = count.values().any(|&n| n > 1);
        // A target is only proven if every computed value was a usable one.
        let guess = cut || unlimited || bad > 0 || s.assumed;
        let before = out.len();
        out.retain(|t, p| {
            // An address the program itself stored as a word is not a mix-up of
            // unrelated bytes.
            let stored = is_ret && r_direct.contains(t) && self.stored_words.contains(&addr_of(*t));
            if count[&addr_of(*t)] > 1 || (guess && direct > 0 && !stored) {
                *p = Proof::Guess;
            } else if guess {
                *p = Proof::Likely;
            }
            self.opt.guess || *p != Proof::Guess
        });
        let mut why = vec![];
        if s.assumed { why.push("assumes the interrupt arrives during a halt".into()); }
        if unsure { why.push("several banks are possible".into()); }
        if !s.stuck.is_empty() {
            let names: Vec<String> = s.stuck.iter().take(4).map(|&e| self.show(e, None)).collect();
            why.push(format!("depends on {}", names.join(", ")));
        }
        if s.truncated { why.push("too many combinations to try them all".into()); }
        if unlimited { why.push("nothing limits the table index".into()); }
        if before > out.len() { why.push("guessing is turned off".into()); }
        if bad > 0 { why.push(format!("{bad} computed targets do not look like code")); }
        if cut && !unlimited { why.push("some computed table entries are not code".into()); }
        if out.is_empty() && why.is_empty() { why.push("no value reaches it yet".into()); }
        Found {
            targets: out,
            complete: !s.truncated && s.stuck.is_empty(),
            problem: if why.is_empty() { None } else { Some(why.join("; ")) },
        }
    }
}

fn gcd(a: u32, b: u32) -> u32 { if b == 0 { a } else { gcd(b, a % b) } }

pub struct Found {
    pub targets: BTreeMap<Loc, Proof>,
    /// Every value was tried, so targets that are absent can be withdrawn.
    pub complete: bool,
    pub problem: Option<String>,
}
