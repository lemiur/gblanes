//! Annotated disassembly, JSON and summary.

use crate::analysis::*;
use crate::decode::{Flow, Instr};
use crate::expr::*;
use crate::rom::*;
use crate::state::{Env, Log};
use std::collections::{BTreeMap, BTreeSet};
use std::fmt::Write;

const REGS: [&str; NREG] = [
    "A", "B", "C", "D", "E", "H", "L", "Zf", "Nf", "Hf", "Cf", "SP", "IME", "ROMbank", "ROMbankHi",
    "RAMbank",
];
const INTERRUPTS: [&str; 5] = ["VBlank", "LCD", "Timer", "Serial", "Joypad"];

/// Hardware register names from the Pan Docs.
fn hardware(a: u16) -> Option<&'static str> {
    Some(match a {
        0xFF00 => "P1", 0xFF01 => "SB", 0xFF02 => "SC", 0xFF04 => "DIV", 0xFF05 => "TIMA",
        0xFF06 => "TMA", 0xFF07 => "TAC", 0xFF0F => "IF", 0xFF10 => "NR10", 0xFF11 => "NR11",
        0xFF12 => "NR12", 0xFF13 => "NR13", 0xFF14 => "NR14", 0xFF16 => "NR21", 0xFF17 => "NR22",
        0xFF18 => "NR23", 0xFF19 => "NR24", 0xFF1A => "NR30", 0xFF1B => "NR31", 0xFF1C => "NR32",
        0xFF1D => "NR33", 0xFF1E => "NR34", 0xFF20 => "NR41", 0xFF21 => "NR42", 0xFF22 => "NR43",
        0xFF23 => "NR44", 0xFF24 => "NR50", 0xFF25 => "NR51", 0xFF26 => "NR52", 0xFF40 => "LCDC",
        0xFF41 => "STAT", 0xFF42 => "SCY", 0xFF43 => "SCX", 0xFF44 => "LY", 0xFF45 => "LYC",
        0xFF46 => "DMA", 0xFF47 => "BGP", 0xFF48 => "OBP0", 0xFF49 => "OBP1", 0xFF4A => "WY",
        0xFF4B => "WX", 0xFF4D => "KEY1", 0xFF4F => "VBK", 0xFF51 => "HDMA1", 0xFF52 => "HDMA2",
        0xFF53 => "HDMA3", 0xFF54 => "HDMA4", 0xFF55 => "HDMA5", 0xFF56 => "RP", 0xFF68 => "BCPS",
        0xFF69 => "BCPD", 0xFF6A => "OCPS", 0xFF6B => "OCPD", 0xFF70 => "SVBK", 0xFFFF => "IE",
        _ => return None,
    })
}

impl Analyzer {
    pub fn key_name(&self, k: Key) -> String {
        if (k as usize) < NREG {
            return REGS[k as usize].into();
        }
        if (KEY_PAIR..KEY_PAIR + 3).contains(&k) {
            return ["BC", "DE", "HL"][(k - KEY_PAIR) as usize].into();
        }
        if k == KEY_RET {
            return "return address".into();
        }
        if is_sym(k) {
            return format!("[{}]", self.show(k & !SYM, None));
        }
        let (bank, a) = ((k >> 16) as u8, k as u16);
        match (hardware(a), bank) {
            (Some(n), _) => format!("[{n}]"),
            (None, 0) => format!("[${a:04X}]"),
            (None, 0xFF) => format!("[?:${a:04X}]"),
            (None, b) => format!("[{b:X}:${a:04X}]"),
        }
    }

    /// Text for an AST. Inputs of routine `within` are shown without its name.
    pub fn show(&self, e: E, within: Option<FuncId>) -> String {
        self.ar.show(e, &|_, n| match n.op {
            Op::In if Some(n.a) == within => format!("{}_in", self.key_name(n.b)),
            Op::In => format!("{}_in@{}", self.key_name(n.b), show_loc(self.f[n.a as usize].entry)),
            Op::Phi => {
                let s = &self.sc[n.a as usize];
                let inl = if s.ctx == 0 { String::new() } else { format!("'{}", s.ctx) };
                let at = if s.loc == EXIT {
                    format!("end of {}", show_loc(self.f[s.func as usize].entry))
                } else {
                    show_loc(s.loc)
                };
                format!("{}@{at}{inl}", self.key_name(n.b))
            }
            Op::Out => format!("{}_after@{}", self.key_name(n.b), show_loc(self.sites[n.a as usize].loc)),
            Op::Vol => format!("{}_now@{}", self.key_name(n.b), show_loc(n.c)),
            Op::Hw => format!("{}@{}", self.key_name(mem_key(0, n.a as u16)), show_loc(n.b)),
            Op::Init => format!("{}_powerup", self.key_name(n.a)),
            Op::Opaque if n.a == EXIT => format!("{}_any", self.key_name(n.b)),
            _ => format!("unknown@{}", show_loc(n.a)),
        })
    }

    pub fn routine_name(&self, f: FuncId) -> String {
        let func = &self.f[f as usize];
        match func.kind {
            Kind::Main => "Main".into(),
            Kind::Interrupt(n) => format!("{}Interrupt", INTERRUPTS[n as usize]),
            _ => self.sub_name(func.entry),
        }
    }

    fn sub_name(&self, l: Loc) -> String {
        if addr_of(l) >= 0x8000 { format!("Sub_RAM_{:04X}", addr_of(l)) }
        else { format!("Sub_{:02X}_{:04X}", bank_of(l), addr_of(l)) }
    }
}

/// What one instruction stored: by register, and as pairs where the instruction
/// works on a pair.
#[derive(Default)]
struct Effects { writes: Vec<(Key, E)>, shown: Vec<(Key, E)>, cond: Option<(E, bool)> }

/// The register pair an instruction writes: 0 BC, 1 DE, 2 HL.
fn pair_written(i: &Instr) -> Option<usize> {
    if i.cb { return None; }
    match i.op {
        0x22 | 0x32 | 0x2A | 0x3A | 0x09 | 0x19 | 0x29 | 0x39 | 0xF8 => Some(2),
        op if op < 0x40 && matches!(op & 0x0F, 0x01 | 0x03 | 0x0B) && op < 0x30 => Some((op >> 4) as usize),
        0xC1 | 0xD1 | 0xE1 => Some((i.op >> 4 & 3) as usize),
        _ => None,
    }
}

/// A loop in the final graph.
struct LoopInfo { func: FuncId, header: ScopeId, body: BTreeSet<ScopeId>, iterations: Option<u32> }

pub struct Report<'a> {
    a: &'a Analyzer,
    live: Vec<ScopeId>,
    effects: FxMap<ScopeId, Vec<Effects>>,
    /// Every symbol the results refer to, with its possible definitions.
    symbols: BTreeMap<E, Vec<E>>,
    loops: Vec<LoopInfo>,
    jumps: Vec<JumpId>,
}

fn replay(a: &mut Analyzer, s: ScopeId) -> Vec<Effects> {
    let sc = &a.sc[s as usize];
    let (f, mut st) = (sc.func, sc.entry.clone().unwrap());
    let (instrs, after) = (sc.instrs.clone(), sc.after_call.clone());
    let computed = sc.computed.clone();
    let origin = a.origin(f);
    let mut out = vec![];
    for (n, i) in instrs.iter().enumerate() {
        let mut fx = Effects::default();
        if let Flow::JumpIf(c, _) | Flow::CallIf(c, _) | Flow::RetIf(c) = i.flow() {
            fx.cond = Some(st.condition(c));
        }
        if i.flow() == Flow::Next {
            let before = st.clone();
            let mut log = Log::default();
            st.exec(
                &mut Env {
                    ar: &mut a.ar, log: &mut log, origin, vol: &a.vol, loose: &a.loose,
                    ime_on_entry: a.f[f as usize].ime_on, cgb: a.opt.cgb,
                    read_cells: &a.read_cells, keep_all: false,
                    wram_bank: a.wram_bank, at: i.loc,
                    operand: computed.iter().find(|x| x.0 == n).map(|x| x.1),
                },
                i,
            );
            if is_banked(i.loc) && st.bank(&a.ar).is_none() {
                st.set_bank(&mut a.ar, bank_of(i.loc));
            }
            for r in 0..NREG {
                if st.r[r] != before.r[r] { fx.writes.push((r as Key, st.r[r])); }
            }
            let push = !i.cb && i.op & 0xCF == 0xC5;
            if !push {
                fx.writes.extend(log.writes);
                st.mem.diff(&before.mem, |k, new, _| if let (true, Some(v)) = (is_sym(k), new) { fx.writes.push((k, v)) });
            }
            fx.shown = fx.writes.clone();
            if let Some(p) = pair_written(i) {
                let regs = [B as Key + 2 * p as Key, C as Key + 2 * p as Key];
                fx.shown.retain(|x| !regs.contains(&x.0));
                let v = st.pair(&mut a.ar, p);
                fx.shown.insert(0, (KEY_PAIR + p as Key, v));
            }
        } else if let Some((_, s)) = after.iter().find(|x| x.0 == n) {
            st = s.clone();
        }
        out.push(fx);
    }
    out
}

fn quote(s: &str) -> String {
    let mut o = String::from("\"");
    for c in s.chars() {
        match c {
            '"' => o.push_str("\\\""),
            '\\' => o.push_str("\\\\"),
            c if (c as u32) < 0x20 => { let _ = write!(o, "\\u{:04x}", c as u32); }
            c => o.push(c),
        }
    }
    o.push('"');
    o
}

fn list<T>(items: impl IntoIterator<Item = T>, f: impl Fn(T) -> String) -> String {
    format!("[{}]", items.into_iter().map(f).collect::<Vec<_>>().join(","))
}

impl<'a> Report<'a> {
    pub fn new(a: &'a mut Analyzer) -> Report<'a> {
        let live = a.live_scopes();
        let mut effects = FxMap::default();
        for &s in &live {
            let fx = replay(a, s);
            effects.insert(s, fx);
        }
        let mut todo: Vec<E> = vec![];
        let mut jumps = vec![];
        for &s in &live {
            for fx in &effects[&s] {
                todo.extend(fx.writes.iter().filter(|x| !matches!(x.0 as usize, FZ..=SP)).map(|x| x.1));
            }
            let sc = &a.sc[s as usize];
            todo.extend(sc.succ.iter().flat_map(|e| &e.conds).map(|c| c.0));
            if let Some(j) = sc.jump {
                todo.extend([a.jumps[j as usize].dest, a.jumps[j as usize].bank]);
                jumps.push(j);
            }
        }
        let mut symbols = BTreeMap::new();
        while let Some(e) = todo.pop() {
            for s in a.ar.symbols(&[e]) {
                if symbols.contains_key(&s) { continue; }
                let vals = definitions(a, s);
                todo.extend(&vals);
                symbols.insert(s, vals);
            }
        }
        jumps.sort_by_key(|&j| (a.jumps[j as usize].loc, j));
        let mut loops = vec![];
        for f in 0..a.f.len() as FuncId {
            if a.f[f as usize].retired { continue; }
            for (header, body) in a.find_loops(f) {
                let lp = a.sc[header as usize].lp.as_ref().filter(|l| l.body == body);
                let iterations = lp.and_then(|l| l.fixed.as_ref()).map(|x| x.iterations);
                loops.push(LoopInfo { func: f, header, body, iterations });
            }
        }
        Report { a, live, effects, symbols, loops, jumps }
    }

    /// Final AST of everything the instructions of a scope wrote.
    fn defs(&self, s: ScopeId) -> BTreeMap<Key, E> {
        self.effects[&s].iter().flat_map(|x| &x.writes).copied().collect()
    }

    fn cond(&self, c: (E, bool), f: FuncId) -> String {
        if let Some(k) = self.a.ar.as_const(c.0) {
            return if (k == 1) == c.1 { "always" } else { "never" }.into();
        }
        // Show "x is false" as the negated comparison.
        let n = self.a.ar.node(c.0);
        let text = self.a.show(c.0, Some(f));
        if c.1 { return text; }
        match n.op {
            Op::IsZero => match text.split_once(" == ") {
                Some((l, r)) if !r.contains(" == ") => format!("{l} != {r}"),
                _ => format!("!({text})"),
            },
            Op::Borrow => match text.split_once(" < ") {
                Some((l, r)) if !r.contains(" < ") => format!("{l} >= {r}"),
                _ => format!("!({text})"),
            },
            _ => format!("!({text})"),
        }
    }

    fn end_text(&self, s: ScopeId) -> Option<String> {
        Some(match self.a.sc[s as usize].end {
            End::Edges => return None,
            End::NeverReturns => "the routine called here never returns".into(),
            End::Illegal => "illegal opcode: probably not code".into(),
            End::NoCode => "code in RAM that was never seen being written".into(),
            End::Restart(to) => format!("restarts the main program at {}", show_loc(to)),
            End::Unresolved => "destination unknown".into(),
            End::Unbalanced => "returns to a saved register: the program never takes this path".into(),
            End::GaveUp => "did not settle; results here are incomplete".into(),
        })
    }

    /// Why a lane stopped, from where its last scope leads.
    fn lane_ends(&self) -> Vec<String> {
        let mut ends = vec![String::new(); self.a.lanes.len()];
        let headers: BTreeMap<ScopeId, &BTreeSet<ScopeId>> =
            self.loops.iter().map(|l| (l.header, &l.body)).collect();
        for &s in &self.live {
            let sc = &self.a.sc[s as usize];
            let out = &mut ends[sc.lane as usize];
            let mut note = |t: String| if !out.contains(&t) {
                if !out.is_empty() { out.push_str("; "); }
                out.push_str(&t);
            };
            if let Some(t) = self.end_text(s) { note(t); }
            for e in &sc.succ {
                let to = &self.a.sc[e.to as usize];
                if to.loc == EXIT {
                    note("returned".into());
                } else if headers.get(&e.to).is_some_and(|b| b.contains(&s)) {
                    note(format!("looped to {}", show_loc(to.loc)));
                } else if to.lane != sc.lane && !matches!(e.kind, EdgeKind::Taken | EdgeKind::Indirect) {
                    note(format!("joined lane {} at {}", to.lane, show_loc(to.loc)));
                }
            }
        }
        ends
    }

    /// Bytes decoded as instructions, by location.
    fn code(&self) -> BTreeMap<Loc, (ScopeId, usize)> {
        let mut code: BTreeMap<Loc, (ScopeId, usize)> = BTreeMap::new();
        let mut order = self.live.clone();
        order.sort_by_key(|&s| {
            let sc = &self.a.sc[s as usize];
            (sc.dead, sc.ctx != 0, sc.func, s)
        });
        for s in order {
            for (n, i) in self.a.sc[s as usize].instrs.iter().enumerate() {
                code.entry(i.loc).or_insert((s, n));
            }
        }
        code
    }

    fn values(&self, e: E, f: Option<FuncId>, max: usize) -> String {
        let vals = &self.symbols[&e];
        let mut out: Vec<String> = vals.iter().take(max).map(|&v| self.a.show(v, f)).collect();
        if vals.len() > max { out.push(format!("{} more", vals.len() - max)); }
        if out.is_empty() { "unknown".into() } else { out.join(" | ") }
    }

    // ----- Disassembly ----------------------------------------------------

    pub fn disassembly(&self) -> String {
        let a = self.a;
        let code = self.code();
        let mut out = String::new();
        let _ = writeln!(out, "; {} - annotated by gblanes", a.rom.title);
        let _ = writeln!(out, "; X_in: value on entry to the routine.  X@loc: symbol where paths merge.");
        let _ = writeln!(out, "; Jump targets: 01:4000 proven, 01:4000~ likely (every table slot is code), 01:4000? a guess.");
        let _ = writeln!(out, "; X_after@loc: result of the call there.  X_now@loc: an interrupt or a pointer may have changed it.");
        for line in self.summary().lines() { let _ = writeln!(out, "; {line}"); }
        let starts: BTreeSet<Loc> = self.live.iter().map(|&s| a.sc[s as usize].loc).collect();
        let routines: BTreeMap<Loc, FuncId> = (0..a.f.len() as FuncId).rev()
            .filter(|&f| !a.f[f as usize].retired || starts.contains(&a.f[f as usize].entry))
            .map(|f| (a.f[f as usize].entry, f)).collect();
        let label = |l: Loc| match routines.get(&l) {
            Some(&f) => a.routine_name(f),
            None if addr_of(l) >= 0x8000 => format!("L_RAM_{:04X}", addr_of(l)),
            None => format!("L_{:02X}_{:04X}", bank_of(l), addr_of(l)),
        };
        let mut at: Loc = 0;
        let mut region = u32::MAX;
        let mut prev = ScopeId::MAX;
        for (&l, &(s, n)) in &code {
            let sc = &a.sc[s as usize];
            let i = &sc.instrs[n];
            let r = if addr_of(l) >= 0x8000 { 0x1_0000 } else { bank_of(l) as u32 + is_banked(l) as u32 * 0x2_0000 };
            if r != region {
                self.gap(&mut out, at, None);
                let name = if r == 0x1_0000 { "Code in RAM".into() } else { format!("ROM bank ${:02X}", bank_of(l)) };
                let _ = writeln!(out, "\n; {0}\n; {name}\n; {0}", "#".repeat(70));
                region = r;
                at = if r == 0x1_0000 { l } else { loc(bank_of(l), if is_banked(l) { 0x4000 } else { 0 }) };
            }
            if l > at { self.gap(&mut out, at, Some(l)); }
            if l < at { let _ = writeln!(out, "; overlaps the instruction above"); }
            if starts.contains(&l) || s != prev {
                self.scope_header(&mut out, s, l, routines.get(&l).copied(), &label(l), n == 0);
            }
            prev = s;
            at = at.max(l + i.len as u32);
            let target = |t: u16| {
                let e = sc.succ.iter().map(|e| a.sc[e.to as usize].loc)
                    .chain(sc.sites.iter().flat_map(|&x| &a.sites[x as usize].callees).map(|&g| a.f[g as usize].entry))
                    .find(|&x| x != EXIT && addr_of(x) == t);
                let to = e.unwrap_or(loc(if is_banked(l) { bank_of(l) } else { a.rom.banks - 1 }, t));
                if e.is_some() || code.contains_key(&to) { label(to) } else { format!("${t:04X}") }
            };
            let text = match sc.computed.iter().find(|x| x.0 == n) {
                Some(_) => i.text(&|_| "<computed>".into()),
                None => i.text(&target),
            };
            let note = self.instr_note(s, n);
            let _ = if note.is_empty() {
                writeln!(out, "    {:<26} ; {}", text, show_loc(l))
            } else {
                writeln!(out, "    {:<26} ; {}  {note}", text, show_loc(l))
            };
            if n + 1 == sc.instrs.len() {
                if let Some(t) = self.end_text(s) { let _ = writeln!(out, "    ; lane ends: {t}"); }
            }
        }
        self.gap(&mut out, at, None);
        out
    }

    /// Mention bytes between two locations that no lane reached.
    fn gap(&self, out: &mut String, from: Loc, to: Option<Loc>) {
        let a = addr_of(from) as u32;
        let end = match to {
            Some(t) => addr_of(t) as u32,
            None if a == 0 || a > 0x8000 => return,
            None if bank_of(from) == 0 && a <= 0x4000 => 0x4000,
            None => 0x8000,
        };
        if end > a && a < 0x8000 {
            let _ = writeln!(out, "\n; {} - ${:04X} not reached ({} bytes)", show_loc(from), end - 1, end - a);
        }
    }

    fn scope_header(&self, out: &mut String, s: ScopeId, l: Loc, routine: Option<FuncId>, label: &str, first: bool) {
        let a = self.a;
        let sc = &a.sc[s as usize];
        out.push('\n');
        if let Some(f) = routine {
            let func = &a.f[f as usize];
            let _ = writeln!(out, "; {}", "=".repeat(70));
            let from: BTreeSet<Loc> = func.callers.iter().map(|&x| a.sites[x as usize].loc).collect();
            if !from.is_empty() {
                let shown: Vec<_> = from.iter().take(10).map(|&x| show_loc(x)).collect();
                let more = if from.len() > 10 { format!(" and {} more", from.len() - 10) } else { String::new() };
                let _ = writeln!(out, "; called from {}{more}", shown.join(" "));
            }
            if let Some(at) = func.inline_why {
                let _ = writeln!(out, "; depends on its caller at {} (return address or jump target): walked inside each caller", show_loc(at));
            }
            for (&e, _) in self.symbols.iter().filter(|(&e, _)| {
                let n = a.ar.node(e);
                n.op == Op::In && n.a == f && func.kind == Kind::Routine && !matches!(n.b as usize, SP | IME | BANK_LO | BANK_HI | RAM_BANK)
            }).take(16) {
                let _ = writeln!(out, "; takes   {} = {}", a.key_name(a.ar.node(e).b), self.values(e, None, 6));
            }
            for (k, v) in self.results(f).into_iter().filter(|x| !matches!(x.0 as usize, FZ..=RAM_BANK)).take(16) {
                let _ = writeln!(out, "; returns {} = {}", a.key_name(k), a.show(v, Some(f)));
            }
        }
        let _ = writeln!(out, "{label}:");
        let mut info = format!("scope {s}, lane {}", sc.lane);
        if !first { info += " (continued)"; }
        let from: BTreeSet<String> = sc.parents.iter()
            .filter_map(|&p| a.sc[p as usize].instrs.last()).map(|i| show_loc(i.loc)).collect();
        if !from.is_empty() { info += &format!(", from {}", from.into_iter().collect::<Vec<_>>().join(" ")); }
        if !sc.dead && !a.certain.contains(&s) { info += ", reached only through a guess"; }
        if sc.dead { info += ", only if a condition that is always the same went the other way"; }
        for lp in self.loops.iter().filter(|x| x.header == s) {
            info += &match lp.iterations {
                Some(n) => format!(", loop: runs {n} times"),
                None => ", loop".into(),
            };
        }
        let _ = writeln!(out, "    ; {info}");
        if first && l == sc.loc {
            let syms = self.scope_symbols(s);
            for &e in syms.iter().take(12) {
                let _ = writeln!(out, "    ; {} = {}", a.show(e, Some(sc.func)), self.values(e, Some(sc.func), 5));
            }
            if syms.len() > 12 { let _ = writeln!(out, "    ; and {} more symbols", syms.len() - 12); }
        }
    }

    fn scope_symbols(&self, s: ScopeId) -> Vec<E> {
        self.a.sc[s as usize].phi.iter()
            .filter_map(|&k| self.a.ar.find_symbol(Op::Phi, s, k))
            .filter(|e| self.symbols.contains_key(e)).collect()
    }

    fn results(&self, f: FuncId) -> Vec<(Key, E)> {
        let Some(sum) = &self.a.f[f as usize].summary else { return vec![] };
        let mut out: Vec<(Key, E)> = (0..NREG).map(|r| (r as Key, sum.r[r]))
            .filter(|&(k, e)| {
                let n = self.a.ar.node(e);
                k != SP as Key && !(n.op == Op::In && n.a == f && n.b == k)
            }).collect();
        sum.mem.each(|k, v| out.push((k, v)));
        out
    }

    fn instr_note(&self, s: ScopeId, n: usize) -> String {
        let a = self.a;
        let sc = &a.sc[s as usize];
        let last = n + 1 == sc.instrs.len();
        let mut parts: Vec<String> = self.effects[&s][n].shown.iter()
            .filter(|x| !matches!(x.0 as usize, FZ..=IME))
            .map(|&(k, v)| {
                let mut t = a.show(v, Some(sc.func));
                if t.chars().count() > 120 { t = t.chars().take(119).collect::<String>() + "…"; }
                format!("{} = {t}", a.key_name(k))
            }).collect();
        if let Some(c) = self.effects[&s][n].cond {
            parts.push(format!("if {}", self.cond(c, sc.func)));
        }
        if let (true, Some(j)) = (last, sc.jump) {
            let j = &a.jumps[j as usize];
            // Inlined code jumps somewhere else for each caller; list them all.
            let mut targets: BTreeMap<Loc, Proof> = BTreeMap::new();
            let first = self.jumps.partition_point(|&x| a.jumps[x as usize].loc < j.loc);
            let mut copies = 0;
            for &x in self.jumps[first..].iter().take_while(|&&x| a.jumps[x as usize].loc == j.loc) {
                targets.extend(&a.jumps[x as usize].targets);
                copies += 1;
            }
            if j.kind != JumpKind::BankedCall && j.kind != JumpKind::BankedJump {
                parts.push(format!("to {}", a.show(j.dest, Some(sc.func))));
            }
            let t: Vec<String> = targets.iter().take(24).map(|(&t, &p)| {
                show_loc(t) + match p { Proof::Proven => "", Proof::Likely => "~", Proof::Guess => "?" }
            }).collect();
            if copies > 1 { parts.push(format!("in all {copies} copies: {}", t.join(" "))); }
            else if !t.is_empty() && a.ar.as_const(j.dest).is_none() { parts.push(format!("= {}", t.join(" "))); }
            if let Some(p) = &j.problem { parts.push(format!("({p})")); }
        }
        parts.join(", ")
    }

    // ----- JSON -----------------------------------------------------------

    pub fn json(&self) -> String {
        let a = self.a;
        let at = |l: Loc| quote(&show_loc(l));
        let mut o = String::from("{\n");
        let _ = writeln!(o, "\"rom\":{{\"title\":{},\"controller\":\"{:?}\",\"banks\":{},\"model\":\"{}\"}},",
            quote(&a.rom.title), a.rom.mbc, a.rom.banks, if a.opt.cgb { "cgb" } else { "dmg" });
        let _ = writeln!(o, "\"incomplete\":{},", a.stopped.as_ref().map_or("null".into(), |s| quote(s)));
        let mut section = |name: &str, rows: Vec<String>, last: bool| {
            let _ = writeln!(o, "\"{name}\":[\n{}\n]{}", rows.join(",\n"), if last { "" } else { "," });
        };
        let ends = self.lane_ends();
        section("lanes", a.lanes.iter().enumerate().map(|(n, l)| {
            let cond = l.cond.map_or("null".into(), |c| quote(&self.cond(c, FuncId::MAX)));
            format!("{{\"id\":{n},\"kind\":\"{:?}\",\"start\":{},\"from\":{},\"condition\":{cond},\"end\":{}}}",
                l.kind, at(l.start), l.from.map_or("null".into(), at), quote(&ends[n]))
        }).collect(), false);
        section("routines", (0..a.f.len() as FuncId).filter(|&f| !a.f[f as usize].retired).map(|f| {
            let func = &a.f[f as usize];
            let calls: BTreeSet<Loc> = func.callers.iter().map(|&s| a.sites[s as usize].loc).collect();
            let scopes: Vec<_> = func.scopes.iter().filter(|s| self.effects.contains_key(s)).collect();
            format!("{{\"id\":{f},\"name\":{},\"entry\":{},\"kind\":\"{:?}\",\"returns\":{},\"inlined\":{},\"called_from\":{},\"results\":{{{}}},\"scopes\":{}}}",
                quote(&a.routine_name(f)), at(func.entry), func.kind, func.summary.is_some(), func.inline,
                list(calls, at),
                self.results(f).iter().map(|&(k, v)| format!("{}:{}", quote(&a.key_name(k)), quote(&a.show(v, Some(f))))).collect::<Vec<_>>().join(","),
                list(scopes, |s| s.to_string()))
        }).collect(), false);
        section("scopes", self.live.iter().map(|&s| {
            let sc = &a.sc[s as usize];
            let f = Some(sc.func);
            let mut chain = vec![];
            let mut c = sc.ctx;
            while c != 0 {
                chain.push(a.frames[c as usize].site);
                c = a.frames[c as usize].parent;
            }
            let exits = list(&sc.succ, |e| {
                let to = &a.sc[e.to as usize];
                format!("{{\"to\":{},\"kind\":\"{:?}\",\"possible\":{}}}", if to.loc == EXIT { "null".into() } else { e.to.to_string() }, e.kind, !e.dead)
            });
            format!("{{\"id\":{s},\"start\":{},\"end\":{},\"routine\":{},\"lane\":{},\"inlined_at\":{},\"possible\":{},\"guess\":{},\"parents\":{},\"conditions\":{},\"symbols\":{{{}}},\"writes\":{{{}}},\"exits\":{exits},\"problem\":{}}}",
                at(sc.loc), sc.instrs.last().map_or("null".into(), |i| at(i.loc)), sc.func, sc.lane, list(chain, at), !sc.dead, !a.certain.contains(&s),
                list(&sc.parents, |p| p.to_string()),
                list(&sc.conds, |&c| quote(&self.cond(c, sc.func))),
                self.scope_symbols(s).iter().map(|&e| format!("{}:{}", quote(&a.key_name(a.ar.node(e).b)), list(&self.symbols[&e], |&v| quote(&a.show(v, f))))).collect::<Vec<_>>().join(","),
                self.defs(s).iter().map(|(&k, &v)| format!("{}:{}", quote(&a.key_name(k)), quote(&a.show(v, f)))).collect::<Vec<_>>().join(","),
                self.end_text(s).map_or("null".into(), |t| quote(&t)))
        }).collect(), false);
        section("loops", self.loops.iter().map(|l| {
            format!("{{\"routine\":{},\"header\":{},\"at\":{},\"scopes\":{},\"iterations\":{}}}",
                l.func, l.header, at(a.sc[l.header as usize].loc), list(&l.body, |s| s.to_string()),
                l.iterations.map_or("null".into(), |n| n.to_string()))
        }).collect(), false);
        section("indirect_jumps", self.jumps.iter().map(|&j| {
            let j = &a.jumps[j as usize];
            format!("{{\"at\":{},\"scope\":{},\"routine\":{},\"kind\":\"{:?}\",\"destination\":{},\"bank\":{},\"targets\":{},\"problem\":{}}}",
                at(j.loc), j.scope, j.func, j.kind, quote(&a.show(j.dest, None)), quote(&a.show(j.bank, None)),
                list(&j.targets, |(&t, p)| format!("{{\"to\":{},\"proof\":\"{p:?}\"}}", at(t))),
                j.problem.as_ref().map_or("null".into(), |p| quote(p)))
        }).collect(), false);
        // Inputs, call results and interrupt-changed cells; scope symbols are
        // listed with their scopes.
        section("symbols", self.symbols.iter().filter(|(&e, _)| a.ar.node(e).op != Op::Phi).map(|(&e, v)| {
            format!("{{\"name\":{},\"kind\":\"{:?}\",\"values\":{}}}", quote(&a.show(e, None)), a.ar.node(e).op, list(v, |&v| quote(&a.show(v, None))))
        }).collect(), false);
        let wild: BTreeMap<Loc, BTreeSet<String>> = self.live.iter()
            .flat_map(|&s| a.sc[s as usize].wild.iter().map(move |w| (s, w)))
            .fold(BTreeMap::new(), |mut m, (_, &(l, e))| { m.entry(l).or_insert_with(BTreeSet::new).insert(a.show(e, None)); m });
        section("unresolved_writes", wild.iter().map(|(&l, v)| {
            format!("{{\"at\":{},\"addresses\":{}}}", at(l), list(v.iter().take(16), |s| quote(s)))
        }).collect(), true);
        o.push_str("}\n");
        o
    }

    // ----- Summary --------------------------------------------------------

    pub fn summary(&self) -> String {
        let a = self.a;
        let code = self.code();
        let mut bytes = BTreeSet::new();
        for (&l, &(s, n)) in code.iter().filter(|x| addr_of(*x.0) < 0x8000) {
            bytes.extend(l..l + a.sc[s as usize].instrs[n].len as u32);
        }
        let mut o = String::new();
        let routines = a.f.iter().filter(|f| !f.retired).count();
        let inlined: BTreeSet<FuncId> = a.frames[1..].iter().map(|f| f.func).collect();
        let _ = writeln!(o, "{}: {:?}, {} banks, analysed as {}", a.rom.title, a.rom.mbc, a.rom.banks, if a.opt.cgb { "Color" } else { "DMG" });
        let _ = writeln!(o, "{} passes, {} lanes, {} scopes, {} routines ({} walked inside their callers)",
            a.passes, a.lanes.len(), self.live.len(), routines, inlined.len());
        let _ = writeln!(o, "{} bytes of ROM are code ({:.1}%), {} instructions",
            bytes.len(), bytes.len() as f64 * 100.0 / a.rom.data.len() as f64, code.len());
        if let Some(why) = &a.stopped {
            let _ = writeln!(o, "INCOMPLETE: {why}; code, values and symbols may be missing or wrong");
        }
        let fixed = self.loops.iter().filter(|l| l.iterations.is_some()).count();
        let _ = writeln!(o, "{} loops, {fixed} of them run in full", self.loops.len());
        let ints: Vec<&str> = a.f.iter().filter_map(|f| match f.kind { Kind::Interrupt(n) => Some(INTERRUPTS[n as usize]), _ => None }).collect();
        let _ = writeln!(o, "Interrupts that can be enabled: {}", if ints.is_empty() { "none".into() } else { ints.join(", ") });
        // The same instruction can appear once per caller it was inlined into.
        let mut by_loc: BTreeMap<Loc, (BTreeMap<Loc, Proof>, Option<&String>)> = BTreeMap::new();
        for &j in &self.jumps {
            let j = &a.jumps[j as usize];
            // A routine walked inside its callers is judged there.
            let own = a.sc[j.scope as usize].ctx == 0 && a.f[j.func as usize].inline;
            if own && j.targets.is_empty() { continue; }
            let x = by_loc.entry(j.loc).or_default();
            x.0.extend(&j.targets);
            if j.targets.is_empty() { x.1 = x.1.or(j.problem.as_ref()); }
        }
        let guessed = by_loc.values().filter(|x| x.0.values().any(|&p| p == Proof::Guess)).count();
        let likely = by_loc.values().filter(|x| x.0.values().any(|&p| p == Proof::Likely) && !x.0.values().any(|&p| p == Proof::Guess)).count();
        let lost: Vec<_> = by_loc.iter().filter(|x| x.1.0.is_empty()).collect();
        let _ = writeln!(o, "{} indirect jumps: {} proven, {likely} likely, {guessed} guessed, {} unresolved",
            by_loc.len(), by_loc.len() - guessed - likely - lost.len(), lost.len());
        for (l, x) in lost.iter().take(12) {
            let _ = writeln!(o, "  unresolved at {}: {}", show_loc(**l), x.1.map_or("not evaluated", |s| s));
        }
        if lost.len() > 12 { let _ = writeln!(o, "  and {} more", lost.len() - 12); }
        for (what, text) in [(End::Illegal, "lanes ran into illegal opcodes"), (End::GaveUp, "scopes did not settle"), (End::NoCode, "lanes ran into RAM with unknown contents")] {
            let at: BTreeSet<Loc> = self.live.iter().filter(|&&s| a.sc[s as usize].end == what && !a.sc[s as usize].dead)
                .map(|&s| a.sc[s as usize].instrs.last().map_or(a.sc[s as usize].loc, |i| i.loc)).collect();
            if !at.is_empty() {
                let shown: Vec<_> = at.iter().take(8).map(|&l| show_loc(l)).collect();
                let _ = writeln!(o, "{} {text}: {}{}", at.len(), shown.join(" "), if at.len() > 8 { " ..." } else { "" });
            }
        }
        o
    }
}

/// The alternatives a symbol stands for.
fn definitions(a: &mut Analyzer, sym: E) -> Vec<E> {
    let n = a.ar.node(sym);
    let mut from: Vec<(FuncId, crate::state::State)> = vec![];
    let mut out = vec![];
    match n.op {
        Op::Phi => {
            let s = &a.sc[n.a as usize];
            for &p in &s.parents {
                for e in a.sc[p as usize].succ.iter().filter(|e| e.to == n.a && (s.dead || !e.dead)) {
                    from.push((s.func, e.state.clone()));
                }
            }
            if s.ctx == 0 && s.loc == a.f[s.func as usize].entry && !is_sym(n.b) {
                from.push((s.func, a.f[s.func as usize].init.clone()));
            }
        }
        Op::In if n.b != KEY_RET => {
            for &s in &a.f[n.a as usize].callers {
                from.push((a.sites[s as usize].func, a.sites[s as usize].state.clone()));
            }
        }
        Op::Out => {
            let caller = a.sites[n.a as usize].func;
            for g in a.sites[n.a as usize].callees.clone() {
                if let Some(s) = a.outcome(n.a, g) { from.push((caller, s)); }
            }
        }
        Op::Vol => {
            out.push(n.a);
            out.extend(a.vol.get(&n.b).into_iter().flatten());
            out.extend(a.loose.get(&n.b).into_iter().flatten());
        }
        _ => {}
    }
    for (f, st) in from {
        out.push(a.value(f, &st, n.b));
    }
    out.sort_unstable();
    out.dedup();
    out.retain(|&e| e != sym);
    out
}
