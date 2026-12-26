//! Lanes, scopes and routines.
//!
//! A lane walks code from some location until it returns, meets code that has
//! already been walked, or cannot tell where to go next. What it walks is cut
//! into scopes: straight runs that begin at an entry point, a jump target or a
//! merge point. A scope's parents are the scopes control can come from.
//!
//! Where parents disagree about a register or memory cell, that cell becomes a
//! symbol in the scope's table, and the scope and everything after it is walked
//! again with the symbol in place. A cell turns into a symbol at most once per
//! scope, so this settles.
//!
//! Each routine is walked once with symbols for its inputs. Every call then
//! applies the routine's results with the caller's own values filled in.

use crate::decode::{decode, Flow, Instr};
use crate::eval::{Solved, Stores};
use crate::expr::*;
use crate::pmap::PMap;
use crate::rom::*;
use crate::state::*;
use std::collections::{BTreeMap, BTreeSet};
use std::rc::Rc;

pub type FuncId = u32;
pub type ScopeId = u32;
pub type SiteId = u32;
pub type LaneId = u32;
/// Index into `Analyzer::frames`; 0 means "not inside an inlined routine".
pub type Ctx = u32;
/// Conditions known to hold: a 1-bit AST and its value.
pub type Conds = Vec<(E, bool)>;

pub const MAIN: FuncId = 0;
/// Walks after which a scope's entry values are forced to settle.
const RESTLESS: u32 = 16;
/// Location of the virtual scope where a routine's returns merge.
pub const EXIT: Loc = u32::MAX;

pub struct Options {
    pub cgb: bool,
    /// Instructions to execute before giving up on a loop with known values.
    pub run_cap: usize,
    pub max_passes: usize,
    pub guess: bool,
    pub entries: Vec<Loc>,
    /// Stop here and report what is known so far.
    pub time_limit: Option<std::time::Duration>,
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Kind { Main, Routine, Interrupt(u8), Extra }

pub struct Func {
    pub entry: Loc,
    pub kind: Kind,
    pub init: State,
    pub starts: FxMap<(Ctx, Loc), ScopeId>,
    /// Which scope walked each instruction.
    pub owner: FxMap<(Ctx, Loc), ScopeId>,
    pub scopes: Vec<ScopeId>,
    pub exit: ScopeId,
    /// Scopes to process, in control-flow order.
    work: BTreeSet<(u64, ScopeId)>,
    /// Number of scopes when that order was last computed.
    ordered: usize,
    /// State on return, or `None` if no return has been reached.
    pub summary: Option<State>,
    /// The part of `summary` that is the same for every caller, and the rest.
    constant: PMap,
    varying: Rc<Vec<(Key, E)>>,
    /// Cells whose result depends on more than the inputs; each call site gets
    /// its own symbol for them.
    named: Rc<Vec<(Key, E)>>,
    /// Calls executed outright that worked, and that did not.
    ran: (u32, u32),
    pub callers: BTreeSet<SiteId>,
    /// Uses its return address or jumps where its caller tells it to, so it is
    /// walked again inside each caller.
    pub inline: bool,
    /// The instruction that made it so.
    pub inline_why: Option<Loc>,
    pub ime_on: bool,
    has_loop: bool,
    resets: u8,
    pub retired: bool,
    /// Position in callee-first order; new routines come first.
    rank: u32,
    /// When its results or callers last changed, in walks.
    pub changed_at: u64,
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum EdgeKind { Fall, Taken, Jump, Indirect, Call, AfterCall, Return }

pub struct Edge {
    pub to: ScopeId,
    pub kind: EdgeKind,
    /// The instruction that transfers control.
    pub from: Loc,
    pub state: State,
    pub conds: Conds,
    /// The branch condition is a known constant that rules this edge out.
    pub dead: bool,
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum End { Edges, NeverReturns, Illegal, NoCode, Restart(Loc), Unresolved, GaveUp,
    /// Returns to a value that was pushed to save a register, which only
    /// happens on paths the program never takes.
    Unbalanced }

pub struct Loop {
    pub body: BTreeSet<ScopeId>,
    /// Instructions of the body, as of when the loop was found.
    code: Rc<FxSet<Loc>>,
    tried: Option<State>,
    runs: u32,
    pub fixed: Option<Fixed>,
}

/// Outcome of running a loop whose values are all known.
pub struct Fixed { from: Loc, to: Loc, state: State, conds: Conds, pub iterations: u32 }

pub struct Scope {
    pub func: FuncId,
    pub ctx: Ctx,
    pub loc: Loc,
    pub lane: LaneId,
    pub entry: Option<State>,
    pub conds: Conds,
    pub dead: bool,
    /// Symbol table: cells the parents disagree about.
    pub phi: BTreeSet<Key>,
    /// The memory cells among them with their symbols, ready to overlay.
    phi_cells: PMap,
    pub parents: Vec<ScopeId>,
    pub succ: Vec<Edge>,
    pub instrs: Vec<Instr>,
    /// State after each call in `instrs`, by index.
    pub after_call: Vec<(usize, State)>,
    /// Operands of instructions in RAM that are filled in at run time.
    pub computed: Vec<(usize, E)>,
    pub reads: FxSet<Key>,
    pub writes: Vec<(Key, E)>,
    pub wild: Vec<(Loc, E)>,
    pub wild_values: Vec<(E, E)>,
    pub halts: Vec<[E; NREG]>,
    pub sites: Vec<SiteId>,
    pub jump: Option<JumpId>,
    /// Where it looked at its routine's return address.
    touched: Option<Loc>,
    pub end: End,
    pub lp: Option<Loop>,
    force: bool,
    /// Position in control-flow order.
    order: u64,
    pub walks: u32,
    /// How often symbols were turned back into values; bounded so that this
    /// cannot go back and forth forever.
    unstuck: u8,
    /// When it was last walked or lost a parent, in walks.
    pub changed_at: u64,
}

pub struct Site {
    pub func: FuncId,
    pub loc: Loc,
    pub scope: ScopeId,
    pub callees: Vec<FuncId>,
    /// State on entry to the callee.
    pub state: State,
    pub conds: Conds,
    /// Result of executing the call outright: the state it was tried with, and
    /// the state afterwards if that worked.
    run: Option<(State, Option<State>)>,
    /// How often that failed.
    failures: u8,
    changed_at: u64,
}

/// An inlined call: where control goes back to its caller.
pub struct Frame { pub parent: Ctx, pub site: Loc, pub func: FuncId, slot: E }

pub type JumpId = u32;

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum JumpKind {
    Hl,
    /// A return to something other than the caller.
    Ret,
    /// A jump into `$4000-$7FFF` while the bank is unknown.
    BankedJump,
    BankedCall,
    /// A `jp` instruction in RAM whose operand is computed.
    Vector,
}

#[derive(Clone, Copy, PartialEq, Eq, PartialOrd, Ord, Debug)]
pub enum Proof {
    /// Every value the address can take is a usable target.
    Proven,
    /// Read from a table whose slots all hold code addresses, but the index was
    /// not pinned down.
    Likely,
    Guess,
}

pub struct Jump {
    pub func: FuncId,
    pub loc: Loc,
    pub scope: ScopeId,
    pub kind: JumpKind,
    pub dest: E,
    pub bank: E,
    pub conds: Conds,
    pub targets: BTreeMap<Loc, Proof>,
    /// Why some targets may be missing.
    pub problem: Option<String>,
    revised: u8,
    solved: Option<Cached>,
    /// Path-by-path evaluation ran out of steps before; do not spend as much
    /// on it again.
    hard: bool,
}

/// The values a jump was found to take, and what that was derived from.
struct Cached { key: (E, E, Conds), result: Rc<Solved>, deps: Deps, at: u64 }

/// Everything consulted while evaluating an AST.
#[derive(Default)]
pub struct Deps {
    pub scopes: FxSet<ScopeId>,
    pub funcs: FxSet<FuncId>,
    /// Cells whose stored values were used, with how many there were.
    pub cells: FxMap<Key, usize>,
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum LaneKind { Start, Branch, Indirect, Routine, Interrupt }

pub struct Lane {
    pub kind: LaneKind,
    pub start: Loc,
    pub from: Option<Loc>,
    pub cond: Option<(E, bool)>,
}

pub struct Analyzer {
    pub ar: Arena,
    pub rom: Rc<Rom>,
    pub opt: Options,
    pub f: Vec<Func>,
    pub sc: Vec<Scope>,
    pub sites: Vec<Site>,
    site_ids: FxMap<(FuncId, Ctx, Loc), SiteId>,
    pub jumps: Vec<Jump>,
    jump_ids: FxMap<(FuncId, Ctx, Loc), JumpId>,
    pub frames: Vec<Frame>,
    frame_ids: FxMap<(Ctx, Loc, E), Ctx>,
    pub lanes: Vec<Lane>,
    pub by_entry: FxMap<Loc, FuncId>,
    /// Routines with work to do, callees before their callers.
    queue: BTreeSet<(u32, FuncId)>,
    /// Number of routines when that order was last computed.
    ranked: usize,
    /// Scopes that were just split and have to be walked again at once.
    redo: Vec<ScopeId>,
    pub vol: Volatile,
    /// Cells that stores through computed pointers can hit.
    pub loose: Volatile,
    /// Results of calls with nothing hidden behind `Out`, by site and callee,
    /// with when they were computed.
    outcomes: FxMap<(SiteId, FuncId), (u64, State)>,
    /// Symbols for a callee's results at a site, ready to overlay.
    named_cells: FxMap<(SiteId, FuncId), (u64, PMap)>,
    /// Bytes that code copied into RAM, once known.
    pub ram_code: BTreeMap<u16, u8>,
    /// Values stored while executing fixed loops.
    pub run_writes: FxMap<Key, Vec<u8>>,
    /// The same for adjacent cells, by the address of the first.
    pub run_words: FxMap<Key, Vec<u16>>,
    /// Locations found to set up the stack, or not to.
    resets: FxMap<Loc, bool>,
    #[allow(clippy::type_complexity)]
    ran_past: FxMap<(FuncId, Ctx, Loc), (State, Option<(Loc, State)>)>,
    /// Computed targets that turned out not to be code.
    pub rejected: FxSet<Loc>,
    /// Addresses the program stores to RAM as a whole word.
    pub stored_words: FxSet<u16>,
    pub looks_like_code: FxMap<Loc, bool>,
    /// Where each jump table starts, by jump. A guess never reads past the
    /// start of the next table.
    pub tables: BTreeMap<JumpId, Loc>,
    /// Cells that some instruction reads at a known address.
    pub read_cells: FxSet<Key>,
    keep_all: bool,
    newly_read: Vec<Key>,
    /// Where cells were merged without a symbol because nothing read them.
    collapsed: FxMap<Key, Vec<ScopeId>>,
    /// Scopes that can be reached without relying on a guess.
    pub certain: FxSet<ScopeId>,
    pub wram_bank: Option<u8>,
    pub deps: Deps,
    pub assumed: bool,
    pub max_steps: usize,
    pub walks: u64,
    pub runs: u64,
    started: std::time::Instant,
    /// Why the analysis ended before everything was settled, if it did.
    pub stopped: Option<String>,
    pub passes: usize,
}

/// State of one walk over a scope.
struct Walk {
    f: FuncId,
    sid: ScopeId,
    ctx: Ctx,
    at: Loc,
    dead: bool,
    conds: Conds,
    log: Log,
    /// Words this scope itself has pushed and not popped yet.
    pushed: u32,
    edges: Vec<Edge>,
    sites: Vec<SiteId>,
    jump: Option<JumpId>,
    end: End,
    /// The scope turned out to contain a jump target and must be split.
    split: bool,
}

/// Where control goes when a called routine returns.
#[derive(Clone, Copy)]
enum Back { Next(Loc), To(E) }

macro_rules! env {
    ($s:expr, $f:expr, $at:expr, $log:expr) => {
        Env {
            origin: $s.origin($f),
            ime_on_entry: $s.f[$f as usize].ime_on,
            cgb: $s.opt.cgb,
            wram_bank: $s.wram_bank,
            at: $at,
            operand: None,
            log: &mut $log,
            vol: &$s.vol,
            loose: &$s.loose,
            read_cells: &$s.read_cells,
            keep_all: $s.keep_all,
            ar: &mut $s.ar,
        }
    };
}

fn add_cond(conds: &Conds, e: E, v: bool) -> Conds {
    let mut c = conds.clone();
    if let Err(i) = c.binary_search_by_key(&e, |x| x.0) {
        c.insert(i, (e, v));
        if c.len() > 24 {
            c.remove(0);
        }
    }
    c
}

impl Analyzer {
    pub fn new(rom: Rom, opt: Options) -> Analyzer {
        let rom = Rc::new(rom);
        let mut ar = Arena::new(rom.clone());
        let init = State::at_reset(&mut ar, opt.cgb);
        let zero = ar.k(0);
        let mut a = Analyzer {
            ar, rom, opt,
            f: vec![], sc: vec![], sites: vec![], site_ids: Default::default(),
            jumps: vec![], jump_ids: Default::default(),
            frames: vec![Frame { parent: 0, site: 0, func: 0, slot: zero }],
            frame_ids: Default::default(), lanes: vec![], by_entry: Default::default(),
            queue: BTreeSet::new(), ranked: 0, redo: vec![], vol: Default::default(), loose: Default::default(), outcomes: Default::default(), named_cells: Default::default(), ram_code: BTreeMap::new(),
            run_writes: Default::default(), run_words: Default::default(), resets: Default::default(), ran_past: Default::default(),
            rejected: Default::default(), stored_words: Default::default(), looks_like_code: Default::default(),
            tables: BTreeMap::new(), certain: Default::default(),
            started: std::time::Instant::now(), stopped: None, read_cells: Default::default(), keep_all: false, newly_read: vec![], collapsed: Default::default(), wram_bank: Some(1), deps: Deps::default(), assumed: false, max_steps: 1500, walks: 0, runs: 0, passes: 0,
        };
        a.add_func(0x0100, Kind::Main, init);
        for e in std::mem::take(&mut a.opt.entries) {
            let id = a.func_at(e, None);
            a.f[id as usize].kind = Kind::Extra;
        }
        a
    }

    pub fn origin(&self, f: FuncId) -> Origin {
        if self.f[f as usize].kind == Kind::Main { Origin::Reset } else { Origin::Routine(f) }
    }

    pub fn value(&mut self, f: FuncId, st: &State, k: Key) -> E {
        let origin = self.origin(f);
        st.get(&mut self.ar, origin, self.opt.cgb, k)
    }

    // ----- Tables ---------------------------------------------------------

    fn add_func(&mut self, entry: Loc, kind: Kind, mut init: State) -> FuncId {
        let id = self.f.len() as FuncId;
        if is_banked(entry) {
            init.set_bank(&mut self.ar, bank_of(entry));
        } else if self.rom.mbc == Mbc::None {
            init.set_bank(&mut self.ar, 1);
        }
        if !self.rom.has_high_bank() {
            init.r[BANK_HI] = self.ar.k(0);
        }
        self.f.push(Func {
            entry, kind, init,
            starts: Default::default(), owner: Default::default(), scopes: vec![], exit: 0,
            work: BTreeSet::new(), ordered: 0, summary: None, constant: PMap::default(), varying: Rc::new(vec![]), named: Rc::new(vec![]), ran: (0, 0), callers: BTreeSet::new(), inline: false, inline_why: None,
            ime_on: false, has_loop: false, resets: 0, retired: false, rank: 0, changed_at: 0,
        });
        let lane = self.lanes.len() as LaneId;
        let lane_kind = match kind {
            Kind::Main => LaneKind::Start,
            Kind::Interrupt(_) => LaneKind::Interrupt,
            _ => LaneKind::Routine,
        };
        self.lanes.push(Lane { kind: lane_kind, start: entry, from: None, cond: None });
        self.by_entry.entry(entry).or_insert(id);
        let first = self.add_scope(id, 0, entry, lane);
        self.f[id as usize].exit = self.add_scope(id, 0, EXIT, lane);
        self.enqueue(first);
        id
    }

    fn func_at(&mut self, entry: Loc, from: Option<Loc>) -> FuncId {
        if let Some(&f) = self.by_entry.get(&entry) {
            return f;
        }
        let id = self.f.len() as FuncId;
        let init = State::at_entry(&mut self.ar, id);
        let id = self.add_func(entry, Kind::Routine, init);
        self.lanes.last_mut().unwrap().from = from;
        id
    }

    fn add_scope(&mut self, func: FuncId, ctx: Ctx, loc: Loc, lane: LaneId) -> ScopeId {
        let id = self.sc.len() as ScopeId;
        self.sc.push(Scope {
            func, ctx, loc, lane,
            entry: None, conds: vec![], dead: false, phi: BTreeSet::new(), phi_cells: PMap::default(), parents: vec![],
            succ: vec![], instrs: vec![], after_call: vec![], computed: vec![], reads: Default::default(),
            writes: vec![], wild: vec![], wild_values: vec![], halts: vec![], sites: vec![], jump: None, touched: None, end: End::Edges, lp: None,
            force: true, order: if loc == EXIT { u64::MAX } else { 0 }, walks: 0, unstuck: 0, changed_at: 0,
        });
        self.f[func as usize].starts.insert((ctx, loc), id);
        self.f[func as usize].scopes.push(id);
        id
    }

    /// Schedule a scope to have its entry state recomputed.
    fn enqueue(&mut self, s: ScopeId) {
        let (f, order) = (self.sc[s as usize].func, self.sc[s as usize].order);
        self.f[f as usize].work.insert((order, s));
        self.queue.insert((self.f[f as usize].rank, f));
    }

    /// Schedule a scope to be walked again even if its entry state is the same.
    pub fn rewalk(&mut self, s: ScopeId) {
        self.sc[s as usize].force = true;
        self.enqueue(s);
    }

    // ----- Main loop ------------------------------------------------------

    /// Order routines so that callees come before their callers, recursion aside.
    /// Then most routines are final by the time a caller uses their results.
    fn rank_routines(&mut self) {
        let mut calls: Vec<Vec<FuncId>> = vec![vec![]; self.f.len()];
        for s in &self.sites {
            calls[s.func as usize].extend(&s.callees);
        }
        let mut seen = vec![false; self.f.len()];
        let mut rank = 1;
        for root in 0..self.f.len() {
            if self.f[root].kind == Kind::Routine || seen[root] { continue; }
            seen[root] = true;
            let mut stack = vec![(root, 0)];
            while let Some((f, i)) = stack.pop() {
                match calls[f].get(i) {
                    Some(&g) => {
                        stack.push((f, i + 1));
                        if !std::mem::replace(&mut seen[g as usize], true) { stack.push((g as usize, 0)); }
                    }
                    None => {
                        self.f[f].rank = rank;
                        rank += 1;
                    }
                }
            }
        }
        self.queue = self.queue.iter().map(|&(_, f)| (self.f[f as usize].rank, f)).collect();
        self.ranked = self.f.len();
    }

    fn out_of_time(&mut self) -> bool {
        if self.stopped.is_none() && self.opt.time_limit.is_some_and(|l| self.started.elapsed() > l) {
            self.stopped = Some(format!("the time limit of {} s was reached in pass {}", self.opt.time_limit.unwrap().as_secs(), self.passes));
        }
        self.stopped.is_some()
    }

    /// Walk until nothing changes, or time runs out.
    pub fn settle(&mut self) {
        while !self.out_of_time() {
            if self.f.len() > self.ranked + self.ranked / 16 + 4 {
                self.rank_routines();
            }
            let Some((_, f)) = self.queue.pop_first() else { break };
            loop {
                loop {
                    let func = &self.f[f as usize];
                    if func.scopes.len() > func.ordered + func.ordered / 8 {
                        self.sort_scopes(f);
                    }
                    let Some((_, s)) = self.f[f as usize].work.pop_first() else { break };
                    self.process(s);
                    if self.out_of_time() { return; }
                }
                if !self.accelerate(f) {
                    break;
                }
            }
            self.publish(f);
        }
    }

    /// Number scopes so that each comes after the ones that lead to it, loops
    /// aside. Loop bodies come before what follows the loop.
    fn sort_scopes(&mut self, f: FuncId) {
        let func = &self.f[f as usize];
        let entry = func.starts[&(0, func.entry)];
        let mut done = vec![];
        let mut seen = FxSet::default();
        let next = |s: ScopeId| {
            let mut to: Vec<ScopeId> = self.sc[s as usize].succ.iter().map(|e| e.to).collect();
            to.sort_by_key(|&t| self.sc[t as usize].loc);
            to
        };
        seen.insert(entry);
        let mut stack = vec![(entry, next(entry))];
        while let Some((s, to)) = stack.last_mut() {
            match to.pop() {
                Some(t) => if seen.insert(t) { stack.push((t, next(t))); },
                None => {
                    done.push(*s);
                    stack.pop();
                }
            }
        }
        for (n, &s) in done.iter().rev().enumerate() {
            if self.sc[s as usize].loc != EXIT { self.sc[s as usize].order = (n as u64 + 1) << 16; }
        }
        let work: Vec<ScopeId> = self.f[f as usize].work.iter().map(|x| x.1).collect();
        let work = work.into_iter().map(|s| (self.sc[s as usize].order, s)).collect();
        let func = &mut self.f[f as usize];
        func.work = work;
        func.ordered = func.scopes.len();
    }

    fn process(&mut self, s: ScopeId) {
        let changed = self.merge_parents(s);
        let forced = std::mem::take(&mut self.sc[s as usize].force);
        if self.sc[s as usize].entry.is_none() {
            self.unwalk(s);
        } else if (changed || forced) && self.sc[s as usize].loc != EXIT {
            if self.sc[s as usize].walks >= 400 {
                self.sc[s as usize].end = End::GaveUp;
                return;
            }
            self.sc[s as usize].walks += 1;
            self.walks += 1;
            self.sc[s as usize].changed_at = self.walks;
            self.walk(s);
            // Finish splitting scopes before anything else sees them.
            while let Some(x) = self.redo.pop() {
                if self.sc[x as usize].entry.is_some() {
                    self.walks += 1;
                    self.sc[x as usize].changed_at = self.walks;
                    self.walk(x);
                }
            }
        }
    }

    /// Drop everything a scope contributed.
    fn unwalk(&mut self, s: ScopeId) {
        self.walks += 1;
        self.sc[s as usize].changed_at = self.walks;
        let old = std::mem::take(&mut self.sc[s as usize].succ);
        for e in &old {
            self.sc[e.to as usize].parents.retain(|&p| p != s);
            self.enqueue(e.to);
        }
        let (f, ctx) = (self.sc[s as usize].func, self.sc[s as usize].ctx);
        for i in std::mem::take(&mut self.sc[s as usize].instrs) {
            if self.f[f as usize].owner.get(&(ctx, i.loc)) == Some(&s) {
                self.f[f as usize].owner.remove(&(ctx, i.loc));
            }
        }
        for site in std::mem::take(&mut self.sc[s as usize].sites) {
            self.drop_site(site, s);
        }
        let sc = &mut self.sc[s as usize];
        sc.after_call.clear();
        sc.computed.clear();
        sc.reads.clear();
        sc.writes.clear();
        sc.wild.clear();
        sc.wild_values.clear();
        sc.halts.clear();
        sc.jump = None;
        sc.touched = None;
        sc.force = true;
    }

    fn drop_site(&mut self, site: SiteId, owner: ScopeId) {
        if self.sites[site as usize].scope == owner {
            for g in std::mem::take(&mut self.sites[site as usize].callees) {
                self.f[g as usize].callers.remove(&site);
                self.f[g as usize].changed_at = self.walks;
            }
        }
    }

    // ----- Merging --------------------------------------------------------

    /// Merge edge states. Disagreements become symbols of scope `s`; `sticky`
    /// remembers them so that a cell never turns back.
    fn merge(
        &mut self,
        s: ScopeId,
        states: &[(State, Conds)],
        mut sticky: Option<&mut BTreeSet<Key>>,
    ) -> (State, Conds) {
        let (mut st, mut conds) = states[0].clone();
        let mut differ: BTreeSet<Key> = BTreeSet::new();
        for (other, c) in &states[1..] {
            for r in 0..NREG {
                if st.r[r] != other.r[r] {
                    differ.insert(r as Key);
                }
            }
            let known = &self.sc[s as usize].phi_cells;
            let skip = sticky.is_some();
            st.mem.diff(&other.mem, |k, _, _| {
                if !(skip && known.get(k).is_some()) { differ.insert(k); }
            });
            conds.retain(|x| c.contains(x));
        }
        // An unresolved pointer's cell is only worth keeping if every parent
        // agrees on it; stack cells are tracked like any other.
        differ.retain(|&k| {
            let keep = !is_sym(k) || self.ar.is_stack_addr(k & !SYM);
            if !keep { st.mem.remove(k); }
            keep
        });
        // A cell that is either `v` or its own symbol (unchanged around a loop)
        // is just `v`.
        let f = self.sc[s as usize].func;
        for k in differ.clone() {
            if sticky.as_ref().is_some_and(|x| x.contains(&k)) {
                continue;
            }
            let own = self.ar.sym(Op::Phi, s, k, 0);
            let mut only = None;
            let mut same = true;
            for (other, _) in states {
                let v = self.value(f, other, k);
                same &= v == own || *only.get_or_insert(v) == v;
            }
            if let (true, Some(v)) = (same, only) {
                differ.remove(&k);
                st.set(k, v);
            }
        }
        if let Some(set) = &mut sticky {
            set.extend(&differ);
        }
        // Nobody reads most cells by name. Giving those a symbol per merge point
        // would make them differ again at the next one, so they share one.
        if let Some(set) = &mut sticky {
            let unread: Vec<Key> = differ.iter().copied().filter(|k| is_mem(*k) && !self.read_cells.contains(k)).collect();
            for k in unread {
                set.remove(&k);
                let e = self.ar.sym(Op::Opaque, EXIT, k, 0);
                st.set(k, e);
                let users = self.collapsed.entry(k).or_default();
                if users.last() != Some(&s) { users.push(s); }
            }
        }
        if let Some(set) = &sticky {
            let mut cells = std::mem::take(&mut self.sc[s as usize].phi_cells);
            for &k in set.range(..NREG as Key) {
                st.r[k as usize] = self.ar.sym(Op::Phi, s, k, 0);
            }
            for &k in differ.iter().filter(|&&k| k as usize >= NREG && set.contains(&k)) {
                cells.insert(k, self.ar.sym(Op::Phi, s, k, 0));
            }
            st.mem.overlay(&cells);
            self.sc[s as usize].phi_cells = cells;
        } else {
            for &k in &differ {
                let e = self.ar.sym(Op::Phi, s, k, 0);
                st.set(k, e);
            }
        }
        (st, conds)
    }

    /// Recompute a scope's entry state. Returns whether it changed.
    fn merge_parents(&mut self, s: ScopeId) -> bool {
        let sc = &self.sc[s as usize];
        let f = sc.func;
        let is_entry = sc.ctx == 0 && sc.loc == self.f[f as usize].entry;
        let mut live = vec![];
        let mut dead = vec![];
        for &p in &sc.parents {
            for e in &self.sc[p as usize].succ {
                if e.to == s {
                    if e.dead { dead.push((p, (e.state.clone(), e.conds.clone()))) }
                    else { live.push((p, (e.state.clone(), e.conds.clone()))) }
                }
            }
        }
        let all_dead = live.is_empty() && !is_entry;
        let mut edges = if all_dead { dead } else { live };
        if is_entry {
            edges.insert(0, (ScopeId::MAX, (self.f[f as usize].init.clone(), vec![])));
        }
        if edges.is_empty() {
            let sc = &mut self.sc[s as usize];
            return sc.entry.take().is_some();
        }
        if self.sc[s as usize].lp.is_some() {
            self.try_fixed_loop(s, &edges);
        }
        let states: Vec<_> = edges.into_iter().map(|e| e.1).collect();
        let mut phi = std::mem::take(&mut self.sc[s as usize].phi);
        let (st, conds) = self.merge(s, &states, Some(&mut phi));
        let sc = &mut self.sc[s as usize];
        sc.phi = phi;
        // Something keeps changing around a loop without the parents ever
        // disagreeing at the same time. A symbol for it settles the matter.
        let mut st = st;
        if sc.walks > RESTLESS {
            if let Some(old) = sc.entry.clone() {
                let mut moving: Vec<Key> = (0..NREG).filter(|&r| old.r[r] != st.r[r]).map(|r| r as Key).collect();
                old.mem.diff(&st.mem, |k, _, _| moving.push(k));
                for k in moving {
                    if is_sym(k) && !self.ar.is_stack_addr(k & !SYM) {
                        st.mem.remove(k);
                        continue;
                    }
                    let e = self.ar.sym(Op::Phi, s, k, 0);
                    st.set(k, e);
                    sc.phi.insert(k);
                    if k as usize >= NREG { sc.phi_cells.insert(k, e); }
                }
            }
        }
        if sc.entry.as_ref() == Some(&st) && sc.conds == conds && sc.dead == all_dead {
            return false;
        }
        (sc.entry, sc.conds, sc.dead) = (Some(st), conds, all_dead);
        true
    }

    // ----- Walking --------------------------------------------------------

    fn fetch(&self, st: &State, at: Loc) -> Option<Instr> {
        let addr = addr_of(at);
        decode(at, |n| {
            let a = addr.checked_add(n)?;
            if addr < 0x8000 {
                if a >= 0x8000 { return None; }
                return Some(self.rom.byte(beside(at, a, st.bank(&self.ar))));
            }
            if !matches!(a, 0xA000..=0xDFFF | 0xFF80..=0xFFFE) {
                return None;
            }
            let bank = (self.opt.cgb && (0xD000..0xE000).contains(&a)) as u8;
            let known = st.mem.get(mem_key(bank, a)).and_then(|e| self.ar.as_const(e));
            known.map(|v| v as u8).or_else(|| self.ram_code.get(&a).copied())
        })
    }

    /// Where a jump to `addr` lands, unless that depends on an unknown bank.
    fn resolve(&self, w: &Walk, st: &State, addr: u16) -> Option<Loc> {
        if !(0x4000..0x8000).contains(&addr) {
            Some(loc(0, addr))
        } else if is_banked(w.at) {
            Some(loc(bank_of(w.at), addr))
        } else {
            st.bank(&self.ar).map(|b| loc(b, addr))
        }
    }

    fn walk(&mut self, sid: ScopeId) {
        let old = std::mem::take(&mut self.sc[sid as usize].succ);
        for e in &old {
            self.sc[e.to as usize].parents.retain(|&p| p != sid);
        }
        let old_sites = std::mem::take(&mut self.sc[sid as usize].sites);
        let (f, ctx, start) = {
            let sc = &self.sc[sid as usize];
            (sc.func, sc.ctx, sc.loc)
        };
        for i in std::mem::take(&mut self.sc[sid as usize].instrs) {
            if self.f[f as usize].owner.get(&(ctx, i.loc)) == Some(&sid) {
                self.f[f as usize].owner.remove(&(ctx, i.loc));
            }
        }
        let sc = &self.sc[sid as usize];
        let mut st = sc.entry.clone().unwrap();
        let mut w = Walk {
            f, sid, ctx, at: start, dead: sc.dead, conds: sc.conds.clone(), log: Log::default(), pushed: 0,
            edges: vec![], sites: vec![], jump: None, end: End::Edges, split: false,
        };
        let mut instrs: Vec<Instr> = vec![];
        let mut after_call = vec![];
        let mut computed = vec![];
        loop {
            let here = (ctx, w.at);
            if w.at != start || !instrs.is_empty() {
                let func = &self.f[f as usize];
                if func.starts.contains_key(&here) || func.owner.contains_key(&here) {
                    self.edge(&mut w, ctx, here.1, EdgeKind::Fall, st, None);
                    break;
                }
            }
            if addr_of(w.at) >= 0x8000 {
                // Executing a cell reads it, so its value has to be tracked.
                let bank = (self.opt.cgb && (0xD000..0xE000).contains(&addr_of(w.at))) as u8;
                for n in 0..3 {
                    w.log.reads.push(mem_key(bank, addr_of(w.at).wrapping_add(n)));
                }
            }
            let Some(i) = self.fetch(&st, w.at) else {
                w.end = End::NoCode;
                // Code in RAM is often patched: the opcode is known, but the
                // operand is computed.
                let a = addr_of(w.at);
                let bank = (self.opt.cgb && (0xD000..0xE000).contains(&a)) as u8;
                let op = st.mem.get(mem_key(bank, a)).and_then(|e| self.ar.as_const(e))
                    .or_else(|| self.ram_code.get(&a).map(|&v| v as u16));
                let op = op.unwrap_or(0) as u8;
                let len = crate::decode::length(op);
                if a >= 0x8000 && len >= 2 && op != 0xCB {
                    let i = Instr { loc: w.at, op, cb: false, imm: 0, len };
                    instrs.push(i);
                    self.f[f as usize].owner.insert(here, sid);
                    let (lo, hi) = (self.ar.k(a.wrapping_add(1)), self.ar.k(a.wrapping_add(2)));
                    let lo = st.read8(&mut env!(self, f, w.at, w.log), lo);
                    let hi = if len == 3 { st.read8(&mut env!(self, f, w.at, w.log), hi) } else { self.ar.k(0) };
                    let operand = self.ar.bin(Op::Concat, hi, lo);
                    computed.push((instrs.len() - 1, operand));
                    let next = loc(0, i.next_addr());
                    match i.flow() {
                        Flow::Next => {
                            let mut env = env!(self, f, w.at, w.log);
                            env.operand = Some(operand);
                            st.exec(&mut env, &i);
                            w.end = End::Edges;
                            w.at = next;
                            continue;
                        }
                        Flow::Jump(_) if len == 3 => self.transfer(&mut w, st, operand, JumpKind::Vector, None),
                        Flow::Call(_) => {
                            let after = self.call_to(&mut w, st, operand, next, None);
                            if let Some(after) = after {
                                after_call.push((instrs.len() - 1, after.clone()));
                                st = after;
                                w.at = next;
                                w.end = End::Edges;
                                continue;
                            }
                        }
                        _ => {}
                    }
                }
                break;
            };
            let flow = i.flow();
            instrs.push(i);
            self.f[f as usize].owner.insert(here, sid);
            let next = beside(w.at, i.next_addr(), st.bank(&self.ar));
            match flow {
                Flow::Illegal => {
                    w.end = End::Illegal;
                    break;
                }
                Flow::Next => {
                    st.exec(&mut env!(self, f, w.at, w.log), &i);
                    if !i.cb && i.op & 0xCF == 0xC5 { w.pushed += 1; }
                    if !i.cb && i.op & 0xCF == 0xC1 { w.pushed = w.pushed.saturating_sub(1); }
                    if is_banked(w.at) {
                        match st.bank(&self.ar) {
                            Some(b) if b == bank_of(w.at) => {}
                            Some(b) => {
                                self.go(&mut w, st, loc(b, i.next_addr()), EdgeKind::Jump, None);
                                break;
                            }
                            // Whatever was selected, this code is still running.
                            None => st.set_bank(&mut self.ar, bank_of(w.at)),
                        }
                    }
                    w.at = next;
                }
                Flow::Jump(a) => {
                    self.jump(&mut w, st, a, EdgeKind::Jump, None);
                    break;
                }
                Flow::JumpIf(c, a) => {
                    let cond = st.condition(c);
                    self.jump(&mut w, st.clone(), a, EdgeKind::Taken, Some(cond));
                    self.edge(&mut w, ctx, next, EdgeKind::Fall, st, Some((cond.0, !cond.1)));
                    break;
                }
                Flow::Call(a) => match self.call(&mut w, st, a, next, None) {
                    Some(after) => {
                        after_call.push((instrs.len() - 1, after.clone()));
                        st = after;
                        w.at = next;
                    }
                    None => break,
                },
                Flow::CallIf(c, a) => {
                    let cond = st.condition(c);
                    if let Some(after) = self.call(&mut w, st.clone(), a, next, Some(cond)) {
                        self.edge(&mut w, ctx, next, EdgeKind::AfterCall, after, Some(cond));
                    }
                    self.edge(&mut w, ctx, next, EdgeKind::Fall, st, Some((cond.0, !cond.1)));
                    w.end = End::Edges;
                    break;
                }
                Flow::Ret | Flow::Reti => {
                    if flow == Flow::Reti {
                        st.r[IME] = self.ar.k(1);
                    }
                    self.ret(&mut w, st, None);
                    break;
                }
                Flow::RetIf(c) => {
                    let cond = st.condition(c);
                    self.ret(&mut w, st.clone(), Some(cond));
                    self.edge(&mut w, ctx, next, EdgeKind::Fall, st, Some((cond.0, !cond.1)));
                    w.end = End::Edges;
                    break;
                }
                Flow::JumpHl => {
                    let dest = st.pair(&mut self.ar, 2);
                    self.transfer(&mut w, st, dest, JumpKind::Hl, None);
                    break;
                }
            }
        }
        for s in old_sites {
            if !w.sites.contains(&s) {
                self.drop_site(s, sid);
            }
        }
        self.use_fixed_loops(&mut w);
        if w.split {
            w.edges.clear();
        }
        for e in &w.edges {
            if !self.sc[e.to as usize].parents.contains(&sid) {
                self.sc[e.to as usize].parents.push(sid);
            }
        }
        // Wake up targets that see something new, and ones no longer reached.
        let same = |a: &Edge, b: &Edge| {
            a.to == b.to && a.from == b.from && a.kind == b.kind && a.dead == b.dead
                && a.conds == b.conds && a.state == b.state
        };
        let mut wake = BTreeSet::new();
        for (xs, ys) in [(&w.edges, &old), (&old, &w.edges)] {
            wake.extend(xs.iter().filter(|x| !ys.iter().any(|y| same(x, y))).map(|x| x.to));
        }
        let sc = &mut self.sc[sid as usize];
        sc.succ = w.edges;
        sc.instrs = instrs;
        sc.after_call = after_call;
        sc.computed = computed;
        self.mark_read(&w.log.reads);
        self.mark_dropped(sid, std::mem::take(&mut w.log.dropped));
        let sc = &mut self.sc[sid as usize];
        sc.reads = w.log.reads.into_iter().collect();
        sc.writes = w.log.writes;
        sc.wild = w.log.wild;
        sc.wild_values = w.log.wild_values;
        sc.halts = w.log.halts;
        sc.sites = w.sites;
        sc.jump = w.jump;
        sc.touched = w.log.touched_return;
        sc.end = w.end;
        for t in wake {
            self.enqueue(t);
        }
        if w.split {
            self.redo.push(sid);
        }
    }

    /// The scope starting at `at`, creating or splitting one if needed.
    fn scope_at(&mut self, w: &mut Walk, ctx: Ctx, at: Loc, kind: EdgeKind, cond: Option<(E, bool)>) -> ScopeId {
        let func = &self.f[w.f as usize];
        if let Some(&s) = func.starts.get(&(ctx, at)) {
            return s;
        }
        if let Some(&s) = func.owner.get(&(ctx, at)) {
            let lane = self.sc[s as usize].lane;
            if s == w.sid { w.split = true } else { self.redo.push(s) }
            let new = self.add_scope(w.f, ctx, at, lane);
            self.sc[new as usize].order = self.sc[s as usize].order + 1;
            return new;
        }
        let mut lane = self.sc[w.sid as usize].lane;
        if matches!(kind, EdgeKind::Taken | EdgeKind::Indirect) {
            lane = self.lanes.len() as LaneId;
            let kind = if kind == EdgeKind::Taken { LaneKind::Branch } else { LaneKind::Indirect };
            self.lanes.push(Lane { kind, start: at, from: Some(w.at), cond });
        }
        let new = self.add_scope(w.f, ctx, at, lane);
        self.sc[new as usize].order = self.sc[w.sid as usize].order + 1;
        new
    }

    /// Record an edge out of the scope being walked. `cond` is what has to hold
    /// for control to take it.
    fn edge(&mut self, w: &mut Walk, ctx: Ctx, to: Loc, kind: EdgeKind, st: State, cond: Option<(E, bool)>) {
        let to = if to == EXIT { self.f[w.f as usize].exit } else { self.scope_at(w, ctx, to, kind, cond) };
        let (dead, conds) = self.under(w, cond);
        w.edges.push(Edge { to, kind, from: w.at, state: st, conds, dead });
    }

    /// Whether a condition is ruled out, and the conditions including it.
    fn under(&self, w: &Walk, cond: Option<(E, bool)>) -> (bool, Conds) {
        let Some((e, v)) = cond else { return (w.dead, w.conds.clone()) };
        if let Some(k) = self.ar.as_const(e) {
            return (w.dead || (k == 1) != v, w.conds.clone());
        }
        (w.dead || w.conds.contains(&(e, !v)), add_cond(&w.conds, e, v))
    }

    /// Leave inlined routines whose return address has been popped.
    fn leave_frames(&self, mut ctx: Ctx, st: &State) -> Ctx {
        while ctx != 0 {
            let frame = &self.frames[ctx as usize];
            let (b1, o1) = self.ar.base_offset(st.r[SP]);
            let (b2, o2) = self.ar.base_offset(frame.slot);
            if b1 != b2 || (o1.wrapping_sub(o2) as i16) <= 0 {
                break;
            }
            ctx = frame.parent;
        }
        ctx
    }

    fn jump(&mut self, w: &mut Walk, st: State, addr: u16, kind: EdgeKind, cond: Option<(E, bool)>) {
        match self.resolve(w, &st, addr) {
            Some(to) => self.go(w, st, to, kind, cond),
            None => {
                let dest = self.ar.k(addr);
                self.transfer(w, st, dest, JumpKind::BankedJump, cond);
            }
        }
    }

    /// Jump to a known location: another scope of this routine, or a tail call.
    fn go(&mut self, w: &mut Walk, mut st: State, to: Loc, kind: EdgeKind, cond: Option<(E, bool)>) {
        let ctx = self.leave_frames(w.ctx, &st);
        if is_banked(to) {
            st.set_bank(&mut self.ar, bank_of(to));
        }
        let func = &self.f[w.f as usize];
        let ours = func.starts.contains_key(&(ctx, to)) || func.owner.contains_key(&(ctx, to));
        if !ours {
            if w.f != MAIN && kind != EdgeKind::Indirect && self.sets_stack(to) {
                w.end = End::Restart(to);
                return;
            }
            let known = self.by_entry.get(&to).copied();
            if known.is_some_and(|g| g != w.f && !self.f[g as usize].inline) {
                if let Some(back) = self.return_address(w, &st) {
                    self.tail_call(w, st, &[to], back, cond);
                    return;
                }
            }
        }
        self.edge(w, ctx, to, kind, st, cond);
    }

    /// Whether the code at `to` points the stack somewhere new before using it.
    /// Jumping there from a routine abandons the call stack: it is a soft
    /// reset, not part of the routine.
    fn sets_stack(&mut self, to: Loc) -> bool {
        if let Some(&r) = self.resets.get(&to) {
            return r;
        }
        let mut at = to;
        let mut found = false;
        for _ in 0..64 {
            if addr_of(at) >= 0x8000 {
                break;
            }
            let here = at;
            let i = decode(at, |n| {
                let a = addr_of(here).checked_add(n).filter(|&a| a < 0x8000)?;
                Some(self.rom.byte(beside(here, a, None)))
            });
            let Some(i) = i else { break };
            at = match i.flow() {
                Flow::Jump(a) if (0x4000..0x8000).contains(&a) && !is_banked(at) => break,
                Flow::Jump(a) => loc(bank_of(at), a),
                Flow::Ret | Flow::Reti | Flow::JumpHl | Flow::Illegal => break,
                // These use the old stack.
                Flow::RetIf(_) | Flow::Call(_) | Flow::CallIf(..) => break,
                _ => beside(at, i.next_addr(), None),
            };
            if !i.cb && i.op == 0x31 {
                found = true;
                break;
            }
            if !i.cb && matches!(i.op & 0xCF, 0xC1 | 0xC5) {
                break;
            }
        }
        self.resets.insert(to, found);
        found
    }

    /// The word on top of the stack, if it looks like a return address.
    fn return_address(&mut self, w: &mut Walk, st: &State) -> Option<E> {
        let mut log = Log::default();
        let top = st.top(&mut env!(self, w.f, w.at, log));
        let n = self.ar.node(top);
        let ok = match n.op {
            Op::Const => (0x100..0x8000).contains(&n.a) || n.a >= 0xFF80,
            Op::In => n.a == w.f && n.b == KEY_RET,
            _ => false,
        };
        ok.then_some(top)
    }

    fn tail_call(&mut self, w: &mut Walk, st: State, to: &[Loc], back: E, cond: Option<(E, bool)>) {
        if let Some(after) = self.enter(w, st, to, Back::To(back), cond) {
            self.arrive(w, after, back, cond, true);
        }
    }

    /// Continue at the address `v` just popped off the stack. `trusted` means a
    /// routine was already entered with `v` as its return address.
    fn arrive(&mut self, w: &mut Walk, st: State, v: E, cond: Option<(E, bool)>, trusted: bool) {
        // With the stack pointer itself loaded from memory, anything goes.
        let switched = self.ar.base_offset(st.r[SP]).0.is_some_and(|b| !self.ar.is_stack_addr(b));
        let n = self.ar.node(v);
        if n.op == Op::In && n.a == w.f && n.b == KEY_RET {
            self.edge(w, 0, EXIT, EdgeKind::Return, st, cond);
        } else if let Some(a) = self.ar.as_const(v) {
            // Returning into switchable code: it must be the code that called.
            let mut ctx = w.ctx;
            let mut caller = None;
            while ctx != 0 && caller.is_none() {
                let frame = &self.frames[ctx as usize];
                let near = addr_of(frame.site).wrapping_add(3).wrapping_sub(a) <= 2;
                caller = (near && is_banked(frame.site)).then(|| loc(bank_of(frame.site), a));
                ctx = frame.parent;
            }
            match caller.or_else(|| self.resolve(w, &st, a)) {
                Some(to) if trusted || self.follows_call(to) => self.go(w, st, to, EdgeKind::Jump, cond),
                _ if w.pushed == 0 => w.end = End::Unbalanced,
                _ => self.transfer(w, st, v, JumpKind::Ret, cond),
            }
        } else if w.pushed == 0 && !trusted && !switched {
            w.end = End::Unbalanced;
        } else {
            self.transfer(w, st, v, JumpKind::Ret, cond);
        }
    }

    /// Whether the instruction before `at` is a call, so that `at` is where that
    /// call returns to rather than an address pushed by hand.
    fn follows_call(&self, at: Loc) -> bool {
        let a = addr_of(at);
        let byte = |back: u16| {
            let a = a.checked_sub(back)?;
            if a < 0x8000 { Some(self.rom.byte(loc(bank_of(at), a))) } else { self.ram_code.get(&a).copied() }
        };
        matches!(byte(3), Some(0xCD | 0xC4 | 0xCC | 0xD4 | 0xDC)) || byte(1).is_some_and(|b| b & 0xC7 == 0xC7)
    }

    fn ret(&mut self, w: &mut Walk, mut st: State, cond: Option<(E, bool)>) {
        let before = w.log.touched_return;
        let (base, off) = self.ar.base_offset(st.r[SP]);
        let v = st.pop(&mut env!(self, w.f, w.at, w.log));
        let n = self.ar.node(v);
        if n.op == Op::In && n.b == KEY_RET {
            w.log.touched_return = before;
        }
        // If the stack depth is not known here, assume pushes and pops balance.
        if let (Some(b), Origin::Routine(f)) = (base, self.origin(w.f)) {
            let own = self.ar.sym(Op::In, f, SP as Key, 0);
            let untracked = self.ar.symbols(&[v]).iter().any(|&s| self.ar.node(s).op == Op::Load);
            if b != own && untracked {
                // A stack pointer loaded from memory is a task switch: control
                // goes to wherever the other stack says, and in time comes back
                // here as if by a normal return.
                if !self.ar.is_stack_addr(b) {
                    for to in self.indirect(w, &st, v, JumpKind::Ret, cond) {
                        // Where a call returns to is covered by the normal return.
                        if self.follows_call(to) { continue; }
                        self.go(w, st.clone(), to, EdgeKind::Indirect, cond);
                    }
                    w.end = End::Edges;
                }
                let two = self.ar.k(2);
                st.r[SP] = self.ar.bin(Op::Add16, own, two);
                self.edge(w, 0, EXIT, EdgeKind::Return, st, cond);
                return;
            }
            if b == own && (2..0x8000).contains(&off) && untracked {
                // Returns past its caller; only meaningful once inlined.
                w.end = End::NeverReturns;
                return;
            }
        }
        self.arrive(w, st, v, cond, false);
    }

    /// Call an address held in an AST.
    fn call_to(&mut self, w: &mut Walk, mut st: State, dest: E, next: Loc, cond: Option<(E, bool)>) -> Option<State> {
        let (hi, lo) = (self.ar.k(addr_of(next) >> 8), self.ar.k(addr_of(next) & 0xFF));
        st.push(&mut env!(self, w.f, w.at, w.log), hi, lo);
        let targets = self.indirect(w, &st, dest, JumpKind::BankedCall, cond);
        if targets.is_empty() { None } else { self.enter(w, st, &targets, Back::Next(next), cond) }
    }

    fn call(&mut self, w: &mut Walk, mut st: State, addr: u16, next: Loc, cond: Option<(E, bool)>) -> Option<State> {
        let (hi, lo) = (self.ar.k(addr_of(next) >> 8), self.ar.k(addr_of(next) & 0xFF));
        st.push(&mut env!(self, w.f, w.at, w.log), hi, lo);
        match self.resolve(w, &st, addr) {
            Some(to) => self.enter(w, st, &[to], Back::Next(next), cond),
            None => {
                let dest = self.ar.k(addr);
                let targets = self.indirect(w, &st, dest, JumpKind::BankedCall, cond);
                if targets.is_empty() { None } else { self.enter(w, st, &targets, Back::Next(next), cond) }
            }
        }
    }

    /// Register an indirect jump and return the targets known so far.
    fn indirect(&mut self, w: &mut Walk, st: &State, dest: E, kind: JumpKind, cond: Option<(E, bool)>) -> Vec<Loc> {
        let bank = st.bank_expr(&mut self.ar);
        let conds = self.under(w, cond).1;
        let key = (w.f, w.ctx, w.at);
        let id = *self.jump_ids.entry(key).or_insert_with(|| {
            self.jumps.push(Jump {
                func: w.f, loc: w.at, scope: w.sid, kind, dest, bank, conds: vec![],
                targets: BTreeMap::new(), problem: None, revised: 0, solved: None, hard: false,
            });
            self.jumps.len() as JumpId - 1
        });
        let now = match self.ar.as_const(dest) {
            Some(a) => self.resolve(w, st, a),
            None => None,
        };
        let fine = now.is_some_and(|to| {
            let known = addr_of(to) >= 0x8000 && self.fetch(st, to).is_some_and(|i| i.op != 0 && i.op != 0xFF);
            known || self.plausible(to)
        });
        let j = &mut self.jumps[id as usize];
        (j.scope, j.kind, j.dest, j.bank, j.conds) = (w.sid, kind, dest, bank, conds);
        if let Some(to) = now {
            j.targets.clear();
            j.problem = None;
            if fine {
                j.targets.insert(to, Proof::Proven);
            } else {
                j.problem = Some(format!("{} does not look like code", show_loc(to)));
            }
        }
        w.jump = Some(id);
        w.end = if j.targets.is_empty() { End::Unresolved } else { End::Edges };
        j.targets.keys().copied().collect()
    }

    /// Jump to an address held in an AST.
    fn transfer(&mut self, w: &mut Walk, st: State, dest: E, kind: JumpKind, cond: Option<(E, bool)>) {
        let targets = self.indirect(w, &st, dest, kind, cond);
        let ctx = self.leave_frames(w.ctx, &st);
        let back = self.return_address(w, &st);
        let mut routines = vec![];
        for to in targets {
            let func = &self.f[w.f as usize];
            let ours = func.starts.contains_key(&(ctx, to)) || func.owner.contains_key(&(ctx, to));
            if back.is_some() && !ours {
                routines.push(to);
            } else {
                self.go(w, st.clone(), to, EdgeKind::Indirect, cond);
            }
        }
        if let (Some(back), false) = (back, routines.is_empty()) {
            self.tail_call(w, st, &routines, back, cond);
        }
    }

    // ----- Calls ----------------------------------------------------------

    fn can_inline(&self, mut ctx: Ctx, g: FuncId) -> bool {
        let mut depth = 0;
        while ctx != 0 {
            let frame = &self.frames[ctx as usize];
            if frame.func == g || depth >= 8 {
                return false;
            }
            ctx = frame.parent;
            depth += 1;
        }
        true
    }

    fn set_inline(&mut self, f: FuncId, why: Loc) {
        if !std::mem::replace(&mut self.f[f as usize].inline, true) {
            self.f[f as usize].inline_why = Some(why);
            self.wake_callers(f);
        }
    }

    fn wake_callers(&mut self, f: FuncId) {
        for s in self.f[f as usize].callers.clone() {
            self.rewalk(self.sites[s as usize].scope);
        }
    }

    /// Call the routines at `to` with their return address on top of the stack.
    /// Returns the state after they return, or `None` if none does. Routines
    /// that must be inlined get an edge instead.
    fn enter(&mut self, w: &mut Walk, st: State, to: &[Loc], back: Back, cond: Option<(E, bool)>) -> Option<State> {
        let mut callees = vec![];
        let mut inlined = false;
        for &t in to {
            let g = self.func_at(t, Some(w.at));
            // A routine that walks over data after the call, such as "print the
            // following string", can simply be executed.
            if let (true, true, [_], Back::Next(_)) = (self.f[g as usize].inline, self.f[g as usize].has_loop, to, back) {
                if let Some((next, after)) = self.run_past(w, &st, g) {
                    self.link_site(w, &st, &[g], cond);
                    self.go(w, after, next, EdgeKind::AfterCall, cond);
                    return None;
                }
            }
            if self.f[g as usize].inline && g != w.f && self.can_inline(w.ctx, g) {
                let ctx = match back {
                    Back::To(_) => self.leave_frames(w.ctx, &st),
                    Back::Next(_) => {
                        let key = (w.ctx, w.at, st.r[SP]);
                        *self.frame_ids.entry(key).or_insert_with(|| {
                            self.frames.push(Frame { parent: w.ctx, site: w.at, func: g, slot: st.r[SP] });
                            self.frames.len() as Ctx - 1
                        })
                    }
                };
                let mut st = st.clone();
                if is_banked(t) {
                    st.set_bank(&mut self.ar, bank_of(t));
                }
                self.edge(w, ctx, t, EdgeKind::Call, st, cond);
                inlined = true;
            } else if !callees.contains(&g) {
                callees.push(g);
            }
        }
        if callees.is_empty() {
            return None;
        }
        let site = self.link_site(w, &st, &callees, cond);
        let mut after = self.run_call(site, &callees, back);
        if after.is_none() {
            after = self.apply(site, &callees);
        }
        let mut after = match after {
            Some(a) => a,
            None => {
                if !inlined && w.edges.is_empty() { w.end = End::NeverReturns; }
                return None;
            }
        };
        match back {
            // The caller's code is what is mapped when control comes back.
            Back::Next(n) if is_banked(n) => after.set_bank(&mut self.ar, bank_of(n)),
            _ => {}
        }
        if let (true, Back::Next(n)) = (inlined, back) {
            self.edge(w, w.ctx, n, EdgeKind::AfterCall, after, cond);
            return None;
        }
        Some(after)
    }

    /// Execute a call to a routine that returns somewhere other than right
    /// after the call. Returns where that is, and the state there.
    fn run_past(&mut self, w: &Walk, st: &State, g: FuncId) -> Option<(Loc, State)> {
        let key = (w.f, w.ctx, w.at);
        if let Some((tried, result)) = self.ran_past.get(&key) {
            if tried == st { return result.clone(); }
        }
        let entry = self.f[g as usize].entry;
        let result = self.run(w.f, st.clone(), entry, Stop::Anywhere, w.sid).map(|r| (r.to, r.state));
        self.ran_past.insert(key, (st.clone(), result.clone()));
        result
    }

    /// Record that the scope being walked calls `callees` in state `st`.
    fn link_site(&mut self, w: &mut Walk, st: &State, callees: &[FuncId], cond: Option<(E, bool)>) -> SiteId {
        let callees = callees.to_vec();
        let conds = self.under(w, cond).1;
        let site = match self.site_ids.get(&(w.f, w.ctx, w.at)) {
            Some(&s) => s,
            None => {
                let s = self.sites.len() as SiteId;
                self.sites.push(Site {
                    func: w.f, loc: w.at, scope: w.sid, callees: vec![], state: st.clone(),
                    conds: vec![], run: None, failures: 0, changed_at: self.walks,
                });
                self.site_ids.insert((w.f, w.ctx, w.at), s);
                s
            }
        };
        w.sites.push(site);
        let old = std::mem::replace(&mut self.sites[site as usize].callees, callees.clone());
        for g in old.into_iter().filter(|g| !callees.contains(g)) {
            self.f[g as usize].callers.remove(&site);
        }
        {
            let s = &mut self.sites[site as usize];
            (s.scope, s.conds) = (w.sid, conds);
            if s.state != *st {
                s.changed_at = self.walks;
                s.state = st.clone();
            }
        }
        let ime = {
            let n = self.ar.node(st.r[IME]);
            match n.op {
                Op::Const => n.a != 0,
                Op::In => self.f[w.f as usize].ime_on,
                _ => true,
            }
        };
        for &g in &callees {
            if self.f[g as usize].callers.insert(site) {
                self.f[g as usize].changed_at = self.walks;
            }
            if std::mem::take(&mut self.f[g as usize].retired) {
                let first = self.f[g as usize].starts[&(0, self.f[g as usize].entry)];
                self.rewalk(first);
            }
            if ime && !self.f[g as usize].ime_on {
                self.f[g as usize].ime_on = true;
                for s in self.f[g as usize].scopes.clone() {
                    if self.sc[s as usize].reads.iter().any(|k| self.vol.contains_key(k)) || !self.sc[s as usize].sites.is_empty() {
                        self.rewalk(s);
                    }
                }
            }
        }
        site
    }

    /// Fill a call site's values into its callees' results.
    fn apply(&mut self, site: SiteId, callees: &[FuncId]) -> Option<State> {
        let mut results = vec![];
        for &g in callees {
            results.extend(self.apply_one(site, g, true));
        }
        if results.len() <= 1 {
            return results.pop();
        }
        // Several possible callees: cells they leave alike stay as they are.
        let mut st = results[0].clone();
        let mut differ = BTreeSet::new();
        for other in &results[1..] {
            for r in 0..NREG {
                if st.r[r] != other.r[r] { differ.insert(r as Key); }
            }
            st.mem.diff(&other.mem, |k, _, _| { differ.insert(k); });
        }
        for k in differ {
            if is_sym(k) && !self.ar.is_stack_addr(k & !SYM) {
                st.mem.remove(k);
            } else {
                let e = self.ar.sym(Op::Out, site, k, 0);
                st.set(k, e);
            }
        }
        Some(st)
    }

    /// Fill a call site's values into the results of one callee. With `name`,
    /// results that depend on more than the inputs are named after the site;
    /// otherwise they keep referring to the callee's own symbols.
    fn apply_one(&mut self, site: SiteId, g: FuncId, name: bool) -> Option<State> {
        let sum = self.f[g as usize].summary.clone()?;
        let s = &self.sites[site as usize];
        let (caller, before) = (s.func, s.state.clone());
        let mut memo = FxMap::default();
        let mut st = before.clone();
        for r in 0..NREG {
            st.r[r] = self.fill(name.then_some(site), caller, g, &before, r as Key, sum.r[r], &mut memo);
        }
        st.mem.overlay(&self.f[g as usize].constant);
        let varying = self.f[g as usize].varying.clone();
        if name {
            let at = self.f[g as usize].changed_at;
            let cells = match self.named_cells.get(&(site, g)) {
                Some((when, cells)) if *when == at => cells.clone(),
                _ => {
                    let mut cells = PMap::default();
                    for &(k, _) in self.f[g as usize].named.clone().iter() {
                        cells.insert(k, self.ar.sym(Op::Out, site, k, 0));
                    }
                    self.named_cells.insert((site, g), (at, cells.clone()));
                    cells
                }
            };
            st.mem.overlay(&cells);
        } else {
            for &(k, v) in self.f[g as usize].named.clone().iter() {
                let v = self.fill(None, caller, g, &before, k, v, &mut memo);
                st.mem.insert(k, v);
            }
        }
        for &(k, v) in varying.iter() {
            let to = if is_sym(k) {
                let addr = self.fill(None, caller, g, &before, SP as Key, k & !SYM, &mut memo);
                match self.ar.as_const(addr) {
                    Some(a) if a >= 0x8000 => {
                        mem_key((self.opt.cgb && (0xD000..0xE000).contains(&a)) as u8, a)
                    }
                    Some(_) => continue,
                    None => SYM | addr,
                }
            } else {
                k
            };
            let v = self.fill(name.then_some(site), caller, g, &before, to, v, &mut memo);
            st.mem.insert(to, v);
        }
        Some(st)
    }

    /// State after routine `g` returns to a call site, in terms of the caller's
    /// values and `g`'s own symbols.
    pub fn outcome(&mut self, site: SiteId, g: FuncId) -> Option<State> {
        let at = self.f[g as usize].changed_at.max(self.sites[site as usize].changed_at);
        if let Some((when, st)) = self.outcomes.get(&(site, g)) {
            if *when > at { return Some(st.clone()); }
        }
        let st = self.apply_one(site, g, false)?;
        self.outcomes.insert((site, g), (self.walks, st.clone()));
        Some(st)
    }

    /// Like `outcome`, but only for the registers in `keys`.
    pub fn registers_after(&mut self, site: SiteId, g: FuncId, keys: &[Key]) -> Option<State> {
        let regs = self.f[g as usize].summary.as_ref()?.r;
        let (caller, mut st) = (self.sites[site as usize].func, self.sites[site as usize].state.clone());
        let before = st.clone();
        let mut memo = FxMap::default();
        for &k in keys {
            st.r[k as usize] = self.fill(None, caller, g, &before, k, regs[k as usize], &mut memo);
        }
        Some(st)
    }

    /// Registers wherever the program waits for an interrupt.
    pub fn waiting(&self) -> Vec<(FuncId, [E; NREG])> {
        let mut out = vec![];
        for s in self.live_scopes() {
            let sc = &self.sc[s as usize];
            if !sc.dead { out.extend(sc.halts.iter().map(|&r| (sc.func, r))); }
            // So is a short loop that only looks at memory.
            let spins = sc.instrs.len() <= 8 && sc.writes.is_empty() && sc.wild.is_empty()
                && sc.reads.iter().any(|&k| is_mem(k)) && sc.succ.iter().any(|e| e.to == s);
            if let (true, false, Some(st)) = (spins, sc.dead, &sc.entry) {
                if self.ar.as_const(st.r[IME]) != Some(0) { out.push((sc.func, st.r)); }
            }
        }
        // A handler's own results are what the next interrupt finds.
        for (id, f) in self.f.iter().enumerate() {
            if let (Kind::Interrupt(_), Some(s), false) = (f.kind, &f.summary, out.is_empty()) {
                out.push((id as FuncId, s.r));
            }
        }
        out
    }

    /// One result of routine `g`, in the caller's terms. A result that depends
    /// on anything besides the inputs is named after the call site instead.
    #[allow(clippy::too_many_arguments)]
    fn fill(&mut self, site: Option<SiteId>, caller: FuncId, g: FuncId, before: &State, k: Key, v: E, memo: &mut FxMap<E, E>) -> E {
        if self.ar.as_const(v).is_some() {
            return v;
        }
        if let (false, Some(site)) = (self.ar.is_pure(v), site) {
            return self.ar.sym(Op::Out, site, k, 0);
        }
        let origin = self.origin(caller);
        let cgb = self.opt.cgb;
        self.ar.subst(v, memo, &mut |ar, _, n| {
            if n.op != Op::In || n.a != g {
                return None;
            }
            if n.b == KEY_RET {
                return None;
            }
            Some(before.get(ar, origin, cgb, n.b))
        })
    }

    /// Update a routine's results and tell its callers if they changed.
    fn publish(&mut self, f: FuncId) {
        let func = &self.f[f as usize];
        let Some(exit) = &self.sc[func.exit as usize].entry else {
            if self.f[f as usize].summary.take().is_some() {
                self.wake_callers(f);
            }
            return;
        };
        let mut mem = PMap::default();
        let ar = &self.ar;
        exit.mem.each(|k, v| {
            let n = ar.node(v);
            let untouched = n.op == Op::In && n.a == f && n.b == k;
            let foreign = is_sym(k) && {
                let addr = k & !SYM;
                let (_, off) = ar.base_offset(addr);
                !ar.is_pure(addr) || (ar.is_stack_addr(addr) && !(2..0x8000).contains(&off))
            };
            if !untouched && !foreign {
                mem.insert(k, v);
            }
        });
        let new = State { r: exit.r, mem };
        if func.summary.as_ref() != Some(&new) {
            let mut constant = PMap::default();
            let (mut varying, mut named) = (vec![], vec![]);
            new.mem.each(|k, v| {
                if is_sym(k) { varying.push((k, v)) }
                else if self.ar.as_const(v).is_some() { constant.insert(k, v) }
                else if self.ar.is_pure(v) { varying.push((k, v)) }
                else { named.push((k, v)) }
            });
            let func = &mut self.f[f as usize];
            // Keep the old map if it is equal, so that callers still share it.
            if func.constant != constant { func.constant = constant; }
            func.varying = Rc::new(varying);
            func.named = Rc::new(named);
            func.summary = Some(new);
            func.changed_at = self.walks;
            self.wake_callers(f);
        }
    }

    // ----- Loops ----------------------------------------------------------

    /// Natural loops of a routine: header and body. An edge back to a scope on
    /// the walker's own path is what makes a loop.
    pub fn find_loops(&self, f: FuncId) -> BTreeMap<ScopeId, BTreeSet<ScopeId>> {
        let func = &self.f[f as usize];
        let entry = func.starts[&(0, func.entry)];
        let mut loops: BTreeMap<ScopeId, BTreeSet<ScopeId>> = BTreeMap::new();
        let mut state: FxMap<ScopeId, bool> = FxMap::default(); // true while on the path
        let mut stack = vec![(entry, 0usize)];
        state.insert(entry, true);
        while let Some((s, i)) = stack.pop() {
            let Some(e) = self.sc[s as usize].succ.get(i) else {
                state.insert(s, false);
                continue;
            };
            stack.push((s, i + 1));
            match state.get(&e.to) {
                None => {
                    state.insert(e.to, true);
                    stack.push((e.to, 0));
                }
                Some(true) => {
                    let body = loops.entry(e.to).or_insert_with(|| BTreeSet::from([e.to]));
                    let mut todo = vec![s];
                    while let Some(x) = todo.pop() {
                        if body.insert(x) {
                            todo.extend(&self.sc[x as usize].parents);
                        }
                    }
                }
                Some(false) => {}
            }
        }
        loops
    }

    /// Look for loops whose values are all known. Returns whether the routine
    /// has to be walked again.
    fn accelerate(&mut self, f: FuncId) -> bool {
        let loops = self.find_loops(f);
        let mut again = false;
        let calls_loop = self.f[f as usize].scopes.iter().any(|&s| {
            self.sc[s as usize].sites.iter().any(|&x| {
                self.sites[x as usize].callees.iter().any(|&g| self.f[g as usize].has_loop)
            })
        });
        self.f[f as usize].has_loop = !loops.is_empty() || calls_loop;
        for (h, body) in loops {
            let known = self.sc[h as usize].lp.as_ref().is_some_and(|l| l.body == body);
            if known {
                continue;
            }
            let runs = self.sc[h as usize].lp.as_ref().map_or(0, |l| l.runs);
            let code = body.iter()
                .flat_map(|&s| self.sc[s as usize].instrs.iter().map(|i| i.loc)).collect();
            self.sc[h as usize].lp = Some(Loop { body, code: Rc::new(code), tried: None, runs, fixed: None });
            if self.merge_parents(h) { self.rewalk(h); }
            again |= self.sc[h as usize].lp.as_ref().unwrap().fixed.is_some();
        }
        if again && self.f[f as usize].resets < 6 {
            // Start over, so that nothing stays a symbol only because the loop
            // had not been run yet.
            self.f[f as usize].resets += 1;
            self.reset(f);
            let first = self.f[f as usize].starts[&(0, self.f[f as usize].entry)];
            self.rewalk(first);
        }
        !self.f[f as usize].work.is_empty()
    }

    fn reset(&mut self, f: FuncId) {
        for s in self.f[f as usize].scopes.clone() {
            self.unwalk(s);
            let sc = &mut self.sc[s as usize];
            sc.phi.clear();
            sc.phi_cells = PMap::default();
            sc.parents.clear();
            sc.entry = None;
        }
        self.f[f as usize].work.clear();
    }

    /// Execute the loop at `h` if its values are all known on entry.
    fn try_fixed_loop(&mut self, h: ScopeId, edges: &[(ScopeId, (State, Conds))]) {
        let mut lp = self.sc[h as usize].lp.take().unwrap();
        let outside: Vec<_> =
            edges.iter().filter(|e| !lp.body.contains(&e.0)).map(|e| e.1.clone()).collect();
        if !outside.is_empty() && lp.runs < 40 {
            let (st, conds) = self.merge(h, &outside, None);
            if lp.tried.as_ref() != Some(&st) {
                lp.runs += 1;
                let sc = &self.sc[h as usize];
                let (f, at) = (sc.func, sc.loc);
                let code = lp.code.clone();
                let old = lp.fixed.take();
                lp.fixed = self.run(f, st.clone(), at, Stop::Leaves(&code), h).map(|r| Fixed {
                    from: r.from, to: r.to, state: r.state, conds, iterations: r.iterations,
                });
                lp.tried = Some(st);
                for x in [&old, &lp.fixed].into_iter().flatten() {
                    let exit = lp.body.iter().copied().find(|&s| {
                        self.sc[s as usize].instrs.last().is_some_and(|i| i.loc == x.from)
                    });
                    if let Some(s) = exit {
                        self.rewalk(s);
                    }
                }
            }
        }
        self.sc[h as usize].lp = Some(lp);
    }

    /// Replace the state on edges that leave a loop that was run in full.
    fn use_fixed_loops(&mut self, w: &mut Walk) {
        let mut best: Option<(usize, ScopeId)> = None;
        for &h in &self.f[w.f as usize].scopes {
            if let Some(lp) = &self.sc[h as usize].lp {
                if let Some(x) = &lp.fixed {
                    if x.from == w.at && lp.body.contains(&w.sid) && best.is_none_or(|b| b.0 < lp.body.len()) {
                        best = Some((lp.body.len(), h));
                    }
                }
            }
        }
        let Some((_, h)) = best else { return };
        let x = self.sc[h as usize].lp.as_ref().unwrap().fixed.as_ref().unwrap();
        for e in &mut w.edges {
            if self.sc[e.to as usize].loc == x.to {
                (e.state, e.conds, e.dead) = (x.state.clone(), x.conds.clone(), false);
            }
        }
    }

    // ----- Execution ------------------------------------------------------

    /// Execute a call to a looping routine outright, if everything it depends
    /// on is known. This is what makes `CopyData`-style helpers precise.
    fn run_call(&mut self, site: SiteId, callees: &[FuncId], back: Back) -> Option<State> {
        let [g] = callees else { return None };
        if !self.f[*g as usize].has_loop || self.f[*g as usize].summary.is_none() {
            return None;
        }
        let s = &self.sites[site as usize];
        if let Some((tried, result)) = &s.run {
            if *tried == s.state {
                return result.clone();
            }
        }
        let (worked, failed) = self.f[*g as usize].ran;
        if s.failures >= 3 || (failed >= 12 && worked * 4 < failed) { return None; }
        let (f, st, user) = (s.func, s.state.clone(), s.scope);
        let back = match back {
            Back::Next(n) => self.ar.k(addr_of(n)),
            Back::To(e) => e,
        };
        let entry = self.f[*g as usize].entry;
        let result = self.run(f, st.clone(), entry, Stop::Returns(back), user).map(|r| r.state);
        self.sites[site as usize].failures += result.is_none() as u8;
        let ran = &mut self.f[*g as usize].ran;
        if result.is_some() { ran.0 += 1 } else { ran.1 += 1 }
        self.sites[site as usize].run = Some((st, result.clone()));
        result
    }

    /// Execute from `at` for as long as every branch is decided.
    /// Cells nobody reads are left out of the result; `user` is walked again if
    /// that changes.
    fn run(&mut self, f: FuncId, st: State, at: Loc, stop: Stop, user: ScopeId) -> Option<Ran> {
        self.keep_all = true;
        let start = st.mem.clone();
        let mut log = Log::default();
        let mut r = self.run_from(f, st, at, stop, &mut log);
        self.keep_all = false;
        self.mark_read(&log.reads);
        if let Some(r) = &mut r {
            let mut extra = vec![];
            start.diff(&r.state.mem, |k, old, _| {
                if is_mem(k) && old.is_none() && !self.read_cells.contains(&k) { extra.push(k); }
            });
            for &k in &extra { r.state.mem.remove(k); }
            self.mark_dropped(user, extra);
            self.note_run(&log);
        }
        r
    }

    fn run_from(&mut self, f: FuncId, mut st: State, mut at: Loc, stop: Stop, log: &mut Log) -> Option<Ran> {
        self.runs += 1;
        let start = at;
        let mut stack: Vec<E> = vec![];
        let mut iterations = 0;
        let mut checkpoint: Option<(Loc, State)> = None;
        let (mut backs, mut limit) = (0u32, 1u32);
        for _ in 0..self.opt.run_cap {
            if at == start && stack.is_empty() {
                iterations += 1;
            }
            let i = self.fetch(&st, at)?;
            let flow = i.flow();
            let next = beside(at, i.next_addr(), st.bank(&self.ar));
            let land = |a: &Self, st: &State, addr: u16| -> Option<Loc> {
                if !(0x4000..0x8000).contains(&addr) {
                    Some(loc(0, addr))
                } else if is_banked(at) {
                    Some(loc(bank_of(at), addr))
                } else {
                    st.bank(&a.ar).map(|b| loc(b, addr))
                }
            };
            let decide = |a: &Self, st: &State, c| {
                let (e, want) = st.condition(c);
                a.ar.as_const(e).map(|v| (v == 1) == want)
            };
            let mut to = next;
            let (mut calls, mut returns) = (None, false);
            match flow {
                Flow::Illegal => return None,
                Flow::Next => {
                    st.exec(&mut env!(self, f, at, *log), &i);
                    if is_banked(at) {
                        to = loc(st.bank(&self.ar)?, i.next_addr());
                    }
                }
                Flow::Jump(a) => to = land(self, &st, a)?,
                Flow::JumpIf(c, a) => match decide(self, &st, c) {
                    Some(true) => to = land(self, &st, a)?,
                    Some(false) => {}
                    // Polling a hardware register: it ends at some point.
                    None => {
                        let (e, _) = st.condition(c);
                        let back = land(self, &st, a)?;
                        let polls = back < at && at - back <= 8 && self.ar.symbols(&[e]).iter().all(|&s| {
                            let n = self.ar.node(s);
                            n.op == Op::Hw && (back..at).contains(&n.b)
                        });
                        if !polls { return None; }
                    }
                },
                Flow::Call(a) => calls = Some(a),
                Flow::CallIf(c, a) => if decide(self, &st, c)? { calls = Some(a) },
                Flow::Ret => returns = true,
                Flow::Reti => {
                    st.r[IME] = self.ar.k(1);
                    returns = true;
                }
                Flow::RetIf(c) => returns = decide(self, &st, c)?,
                Flow::JumpHl => {
                    let hl = st.pair(&mut self.ar, 2);
                    to = land(self, &st, self.ar.as_const(hl)?)?;
                }
            }
            if let Some(a) = calls {
                let ret = addr_of(next);
                let (hi, lo) = (self.ar.k(ret >> 8), self.ar.k(ret & 0xFF));
                st.push(&mut env!(self, f, at, *log), hi, lo);
                stack.push(self.ar.k(ret));
                to = land(self, &st, a)?;
            }
            let mut done = false;
            if returns {
                let own = log.touched_return;
                let v = st.pop(&mut env!(self, f, at, *log));
                match (stack.pop(), &stop) {
                    (Some(want), _) => {
                        if v != want { return None; }
                        to = land(self, &st, self.ar.as_const(v)?)?;
                    }
                    (None, Stop::Returns(want)) => {
                        if v != *want { return None; }
                        log.touched_return = own;
                        done = true;
                    }
                    (None, Stop::Anywhere) => {
                        to = land(self, &st, self.ar.as_const(v)?)?;
                        done = true;
                    }
                    (None, Stop::Leaves(_)) => {
                        let n = self.ar.node(v);
                        if n.op != Op::In || n.b != KEY_RET { return None; }
                        log.touched_return = own;
                        to = EXIT;
                        done = true;
                    }
                }
            }
            if let Stop::Leaves(code) = &stop {
                done |= stack.is_empty() && !code.contains(&to);
            }
            if log.touched_return.is_some() || log.wild.len() > 512 {
                return None;
            }
            if done {
                return Some(Ran { from: at, to, state: st, iterations });
            }
            if to <= at {
                // Waiting for something that never changes? Compare against a
                // checkpoint taken at exponentially growing distances.
                if checkpoint.as_ref().is_some_and(|(l, s)| *l == to && *s == st) {
                    return None;
                }
                backs += 1;
                if backs == limit {
                    limit *= 2;
                    checkpoint = Some((to, st.clone()));
                }
            }
            at = to;
        }
        None
    }

    fn note_run(&mut self, log: &Log) {
        let last: FxMap<Key, E> = log.writes.iter().copied().collect();
        for (&k, &e) in &last {
            if let Some(v) = self.ar.as_const(e) {
                let hi = last.get(&(k + 1)).and_then(|&h| self.ar.as_const(h));
                if let Some(word) = hi.map(|h| h << 8 | v).filter(|&w| w != 0) {
                    let seen = self.run_words.entry(k).or_default();
                    if !seen.contains(&word) && seen.len() < 64 { seen.push(word); }
                }
                let seen = self.run_writes.entry(k).or_default();
                if !seen.contains(&(v as u8)) { seen.push(v as u8); }
            }
        }
    }

    // ----- Between passes -------------------------------------------------

    /// Forget scopes that nothing leads to any more, and routines that are only
    /// ever inlined.
    fn sweep(&mut self) {
        loop {
            let mut changed = false;
            for f in 0..self.f.len() as FuncId {
                let func = &self.f[f as usize];
                if func.kind == Kind::Routine && !func.retired && func.callers.is_empty() {
                    self.reset(f);
                    self.f[f as usize].retired = true;
                    self.f[f as usize].summary = None;
                    changed = true;
                    continue;
                }
                if func.retired {
                    continue;
                }
                let mut seen = FxSet::default();
                let mut todo = vec![func.starts[&(0, func.entry)], func.exit];
                while let Some(s) = todo.pop() {
                    if seen.insert(s) {
                        todo.extend(self.sc[s as usize].succ.iter().map(|e| e.to));
                    }
                }
                for s in self.f[f as usize].scopes.clone() {
                    if !seen.contains(&s) && self.sc[s as usize].entry.is_some() {
                        self.sc[s as usize].entry = None;
                        self.unwalk(s);
                        self.sc[s as usize].parents.clear();
                        changed = true;
                    }
                }
            }
            if !changed {
                break;
            }
            self.settle();
        }
    }

    pub fn live_scopes(&self) -> Vec<ScopeId> {
        (0..self.sc.len() as ScopeId)
            .filter(|&s| self.sc[s as usize].entry.is_some() && self.sc[s as usize].loc != EXIT)
            .collect()
    }

    /// Bytes stored to RAM that could be code: prefer what copy loops stored,
    /// and ignore clearing to zero if anything else was stored too. A cell that
    /// received several values is left out; only the state on the path that
    /// executes it can tell which one is there.
    fn collect_ram_code(&mut self) -> BTreeMap<u16, u8> {
        let mut seen: BTreeMap<u16, (Vec<u8>, bool)> = BTreeMap::new();
        for (&k, vals) in &self.run_writes {
            // Clearing memory does not count as copying code there.
            seen.insert(k as u16, (vals.clone(), vals.iter().any(|&v| v != 0)));
        }
        for s in self.live_scopes() {
            for &(k, e) in &self.sc[s as usize].writes {
                if let Some(v) = self.ar.as_const(e) {
                    let x = seen.entry(k as u16).or_default();
                    if !x.1 && !x.0.contains(&(v as u8)) { x.0.push(v as u8); }
                }
            }
        }
        seen.into_iter()
            .filter(|(a, _)| matches!(a, 0xA000..=0xDFFF | 0xFF80..=0xFFFE))
            .filter_map(|(a, (vals, _))| {
                let mut other = vals.iter().copied().filter(|&v| v != 0);
                match (other.next(), other.next()) {
                    (Some(v), None) => Some((a, v)),
                    (None, _) => Some((a, 0)),
                    _ => None,
                }
            })
            .collect()
    }

    pub fn run_passes(&mut self, mut progress: impl FnMut(&Analyzer)) {
        while self.passes < self.opt.max_passes {
            self.passes += 1;
            self.rank_routines();
            self.settle();
            self.sweep();
            if self.stopped.is_some() { break; }
            let mut changed = self.add_interrupts();
            changed |= self.revive_cells();
            changed |= self.find_wram_bank();
            self.find_certain();
            changed |= self.inline_stack_tricks();
            let code = self.collect_ram_code();
            if code != self.ram_code {
                self.ram_code = code;
                for s in self.live_scopes() {
                    if addr_of(self.sc[s as usize].loc) >= 0x8000 {
                        self.rewalk(s);
                    }
                }
            }
            changed |= self.reject_bad_targets();
            changed |= self.resolve_jumps();
            changed |= self.simplify();
            if !changed && self.queue.is_empty() {
                changed |= self.follow_pointers();
            }
            progress(self);
            if !changed && self.queue.is_empty() {
                break;
            }
            if self.passes == self.opt.max_passes {
                self.stopped = Some(format!("the limit of {} passes was reached", self.passes));
            }
        }
        self.settle();
        self.sweep();
        self.find_certain();
    }

    /// Start a lane for each interrupt that could be enabled, and note which
    /// memory their handlers change.
    fn add_interrupts(&mut self) -> bool {
        let live = self.live_scopes();
        let ei = live.iter().any(|&s| {
            self.sc[s as usize].instrs.iter().any(|i| !i.cb && matches!(i.op, 0xFB | 0xD9))
        });
        let mut changed = false;
        if ei {
            let ie = mem_key(0, 0xFFFF);
            let mut mask = 0u16;
            for v in self.run_writes.get(&ie).cloned().unwrap_or_default() {
                mask |= v as u16;
            }
            let exprs: BTreeSet<E> = live.iter()
                .flat_map(|&s| self.sc[s as usize].writes.iter())
                .filter(|w| w.0 == ie).map(|w| w.1).collect();
            for e in exprs {
                mask |= self.possible_bits(e);
            }
            for n in 0..5u8 {
                let entry = 0x40 + 8 * n as Loc;
                if mask >> n & 1 == 1 && !self.f.iter().any(|f| f.kind == Kind::Interrupt(n)) {
                    let id = self.f.len() as FuncId;
                    let mut init = State::at_entry(&mut self.ar, id);
                    init.r[IME] = self.ar.k(0);
                    self.add_func(entry, Kind::Interrupt(n), init);
                    changed = true;
                }
            }
        }
        let mut vol = Volatile::default();
        for f in &self.f {
            if let (Kind::Interrupt(_), Some(sum)) = (f.kind, &f.summary) {
                sum.mem.each(|k, v| if is_mem(k) { vol.entry(k).or_default().push(v) });
            }
        }
        let fresh: FxSet<Key> = vol.keys().filter(|k| !self.vol.contains_key(k)).copied().collect();
        for (k, v) in vol {
            self.vol.insert(k, v);
        }
        if !fresh.is_empty() {
            changed = true;
            for s in live {
                if self.sc[s as usize].reads.iter().any(|k| fresh.contains(k)) {
                    self.rewalk(s);
                }
            }
            for s in &mut self.sites {
                s.run = None;
            }
            self.ran_past.clear();
        }
        changed
    }

    /// Most Color games leave the WRAM bank register alone, or always write the
    /// same bank; then banked WRAM needs no bank tracking.
    fn find_wram_bank(&mut self) -> bool {
        if !self.opt.cgb || self.wram_bank.is_none() {
            return false;
        }
        let stores = self.stores();
        let vals = stores.get(&mem_key(0, 0xFF70)).cloned().unwrap_or_default();
        if vals.iter().all(|&e| self.ar.as_const(e).is_some_and(|v| (v & 7).max(1) == 1)) {
            return false;
        }
        self.wram_bank = None;
        for s in self.live_scopes() {
            self.rewalk(s);
        }
        for s in &mut self.sites {
            s.run = None;
        }
        true
    }

    fn mark_read(&mut self, keys: &[Key]) {
        for &k in keys {
            if self.read_cells.insert(k) { self.newly_read.push(k); }
        }
    }

    fn mark_dropped(&mut self, s: ScopeId, keys: Vec<Key>) {
        for k in keys {
            let users = self.collapsed.entry(k).or_default();
            if users.last() != Some(&s) { users.push(s); }
        }
    }

    /// Go back to writes and merges that dropped a cell which turned out to be
    /// read.
    fn revive_cells(&mut self) -> bool {
        let mut again: BTreeSet<ScopeId> = BTreeSet::new();
        for k in std::mem::take(&mut self.newly_read) {
            again.extend(self.collapsed.remove(&k).unwrap_or_default());
        }
        let mut changed = false;
        for s in again {
            if self.sc[s as usize].entry.is_none() { continue; }
            changed = true;
            if let Some(lp) = &mut self.sc[s as usize].lp { lp.tried = None; }
            for x in self.sc[s as usize].sites.clone() {
                self.sites[x as usize].run = None;
            }
            self.rewalk(s);
        }
        if changed { self.ran_past.clear(); }
        changed
    }

    /// Follow the program from its entry points without taking guesses.
    fn find_certain(&mut self) {
        let mut seen: FxSet<ScopeId> = FxSet::default();
        let mut todo: Vec<ScopeId> = self.f.iter().filter(|f| f.kind != Kind::Routine)
            .map(|f| f.starts[&(0, f.entry)]).collect();
        while let Some(s) = todo.pop() {
            let sc = &self.sc[s as usize];
            if sc.entry.is_none() || sc.loc == EXIT || !seen.insert(s) {
                continue;
            }
            let guessed = |to: Loc| {
                sc.jump.is_some_and(|j| self.jumps[j as usize].targets.get(&to) == Some(&Proof::Guess))
            };
            todo.extend(sc.succ.iter().filter(|e| !e.dead && !guessed(self.sc[e.to as usize].loc)).map(|e| e.to));
            for &x in &sc.sites {
                for &g in &self.sites[x as usize].callees {
                    let func = &self.f[g as usize];
                    if !guessed(func.entry) { todo.push(func.starts[&(0, func.entry)]); }
                }
            }
        }
        self.certain = seen;
    }

    /// Routines that use their own return address only make sense together with
    /// their callers. Do not believe that of code that is only a guess.
    fn inline_stack_tricks(&mut self) -> bool {
        let mut changed = false;
        for s in self.live_scopes() {
            let sc = &self.sc[s as usize];
            let f = sc.func;
            if let (Some(at), true) = (sc.touched, self.certain.contains(&s)) {
                if self.f[f as usize].kind == Kind::Routine && !self.f[f as usize].inline {
                    self.set_inline(f, at);
                    changed = true;
                }
            }
        }
        changed
    }

    /// Withdraw computed targets whose code runs into an illegal opcode. A jump
    /// with a single target is kept: there the analysis has no alternative.
    fn reject_bad_targets(&mut self) -> bool {
        let live = self.live_scopes();
        let mut bad: FxSet<ScopeId> = live.iter().copied()
            .filter(|&s| self.sc[s as usize].end == End::Illegal && !self.sc[s as usize].dead).collect();
        if bad.is_empty() {
            return false;
        }
        // Code that leads there without a computed jump in between is bad too.
        let mut todo: Vec<ScopeId> = bad.iter().copied().collect();
        while let Some(s) = todo.pop() {
            let sc = &self.sc[s as usize];
            let mut from: Vec<ScopeId> = sc.parents.iter().copied().filter(|&p| {
                self.sc[p as usize].succ.iter().any(|e| e.to == s && !e.dead && e.kind != EdgeKind::Indirect)
            }).collect();
            let func = &self.f[sc.func as usize];
            if sc.ctx == 0 && sc.loc == func.entry {
                from.extend(func.callers.iter().map(|&x| self.sites[x as usize].scope)
                    .filter(|&p| self.sc[p as usize].jump.is_none()));
            }
            todo.extend(from.into_iter().filter(|&p| bad.insert(p)));
        }
        let mut changed = false;
        for s in live {
            let Some(id) = self.sc[s as usize].jump else { continue };
            let f = self.sc[s as usize].func;
            let all: Vec<Loc> = self.jumps[id as usize].targets.keys().copied().collect();
            if all.len() < 2 {
                continue;
            }
            let doomed: Vec<Loc> = all.into_iter().filter(|&t| {
                let here = self.sc[s as usize].succ.iter().any(|e| {
                    self.sc[e.to as usize].loc == t && bad.contains(&e.to)
                });
                let routine = self.by_entry.get(&t).is_some_and(|&g| {
                    g != f && !self.f[g as usize].retired && bad.contains(&self.f[g as usize].starts[&(0, t)])
                });
                here || routine
            }).collect();
            for t in doomed {
                self.jumps[id as usize].targets.remove(&t);
                self.rejected.insert(t);
                self.rewalk(s);
                changed = true;
            }
        }
        changed
    }

    /// Work out where stores through computed pointers go, and try again on
    /// jumps that could not be evaluated path by path.
    fn follow_pointers(&mut self) -> bool {
        let stores = self.stores();
        let mut v = self.new_values(&stores);
        self.spread(&mut v);
        let mut changed = false;
        let mut fresh: FxSet<Key> = FxSet::default();
        for (k, vals) in self.reached_by_pointers(&v) {
            let old = self.loose.entry(k).or_insert_with(|| { fresh.insert(k); vec![] });
            for e in vals {
                if !old.contains(&e) { old.push(e); }
            }
        }
        if !fresh.is_empty() {
            changed = true;
            for s in self.live_scopes() {
                if self.sc[s as usize].reads.iter().any(|k| fresh.contains(k)) {
                    self.rewalk(s);
                }
            }
            for s in &mut self.sites { s.run = None; }
            self.ran_past.clear();
        }
        let live: Vec<JumpId> =
            self.live_scopes().iter().filter_map(|&s| self.sc[s as usize].jump).collect();
        for id in live {
            if self.out_of_time() { return true; }
            let j = &self.jumps[id as usize];
            let weak = j.solved.as_ref().is_some_and(|c| {
                c.result.truncated || !c.result.stuck.is_empty() || j.targets.is_empty()
            });
            if !weak { continue; }
            let (dest, bank, conds, scope) = (j.dest, j.bank, j.conds.clone(), j.scope);
            let solved = self.solve_by_sets(&mut v, id, dest, bank, &conds);
            if solved.rows.is_empty() { continue; }
            let found = self.find_targets(id, &solved);
            let j = &mut self.jumps[id as usize];
            let n = j.targets.len();
            for (t, p) in found.targets { j.targets.entry(t).or_insert(p); }
            if !solved.truncated { j.problem = found.problem; }
            if j.targets.len() > n {
                changed = true;
                self.rewalk(scope);
            }
        }
        changed
    }

    /// Turn symbols back into plain values where all parents have come to agree.
    fn simplify(&mut self) -> bool {
        let mut changed = false;
        for s in self.live_scopes() {
            if self.sc[s as usize].phi.is_empty() || self.sc[s as usize].unstuck >= 3 || self.sc[s as usize].walks > RESTLESS {
                continue;
            }
            let (f, dead) = (self.sc[s as usize].func, self.sc[s as usize].dead);
            let mut states: Vec<State> = vec![];
            for &p in &self.sc[s as usize].parents {
                states.extend(self.sc[p as usize].succ.iter()
                    .filter(|e| e.to == s && (dead || !e.dead)).map(|e| e.state.clone()));
            }
            if self.sc[s as usize].ctx == 0 && self.sc[s as usize].loc == self.f[f as usize].entry {
                states.push(self.f[f as usize].init.clone());
            }
            let mut settled = vec![];
            for k in self.sc[s as usize].phi.clone() {
                let own = self.ar.sym(Op::Phi, s, k, 0);
                let mut only = None;
                let same = states.iter().all(|st| {
                    let v = self.value(f, st, k);
                    v == own || *only.get_or_insert(v) == v
                });
                if same { settled.push(k); }
            }
            if !settled.is_empty() {
                let sc = &mut self.sc[s as usize];
                sc.unstuck += 1;
                for k in settled {
                    sc.phi.remove(&k);
                    sc.phi_cells.remove(k);
                }
                self.enqueue(s);
                changed = true;
            }
        }
        changed
    }

    fn still_valid(&self, c: &Cached, stores: &Stores) -> bool {
        (!c.result.assumed || c.result.halts == self.waiting().len())
            && c.deps.scopes.iter().all(|&s| self.sc[s as usize].changed_at <= c.at)
            && c.deps.funcs.iter().all(|&f| self.f[f as usize].changed_at <= c.at)
            && c.deps.cells.iter().all(|(k, &n)| stores.get(k).map_or(0, |v| v.len()) + self.vol.get(k).map_or(0, |v| v.len())
                + self.loose.get(k).map_or(0, |v| v.len()) == n)
    }

    fn resolve_jumps(&mut self) -> bool {
        let live: Vec<JumpId> =
            self.live_scopes().iter().filter_map(|&s| self.sc[s as usize].jump).collect();
        let stores = self.stores();
        let mut changed = false;
        for id in live {
            if self.out_of_time() { return true; }
            let j = &self.jumps[id as usize];
            let (f, at, dest, bank, conds, scope) = (j.func, j.loc, j.dest, j.bank, j.conds.clone(), j.scope);
            if self.ar.as_const(dest).is_some_and(|a| !(0x4000..0x8000).contains(&a) || self.ar.as_const(bank).is_some()) {
                continue;
            }
            // A small helper that jumps where its caller says is clearer when
            // walked separately for each caller.
            let func = &self.f[f as usize];
            let steered = matches!(j.kind, JumpKind::Hl | JumpKind::BankedJump | JumpKind::BankedCall)
                && self.sc[scope as usize].ctx == 0;
            if steered && self.certain.contains(&scope) && func.kind == Kind::Routine && !func.inline && func.owner.len() <= 64 {
                let by = if self.ar.as_const(dest).is_some() { bank } else { dest };
                let asks_caller = self.ar.symbols(&[by]).iter().any(|&s| {
                    let n = self.ar.node(s);
                    n.op == Op::In && n.a == f && (n.b as usize) < NREG
                });
                if asks_caller {
                    self.set_inline(f, at);
                    changed = true;
                    continue;
                }
            }
            let key = (dest, bank, conds);
            let cached = self.jumps[id as usize].solved.take().filter(|c| c.key == key && self.still_valid(c, &stores));
            let cached = cached.unwrap_or_else(|| {
                self.deps = Deps::default();
                self.max_steps = if self.jumps[id as usize].hard { 300 } else { 1500 };
                let result = Rc::new(self.solve_target(dest, bank, key.2.clone(), &stores));
                self.jumps[id as usize].hard |= result.truncated;
                Cached { key, result, deps: std::mem::take(&mut self.deps), at: self.walks }
            });
            let found = self.find_targets(id, &cached.result);
            self.jumps[id as usize].solved = Some(cached);
            let j = &mut self.jumps[id as usize];
            j.problem = found.problem;
            let old: Vec<Loc> = j.targets.keys().copied().collect();
            // Later passes know more table boundaries, so guesses can be
            // withdrawn; stop doing so if that does not converge.
            if found.complete && j.revised < 6 {
                j.targets.retain(|t, _| found.targets.contains_key(t));
                j.revised += (j.targets.len() < old.len()) as u8;
            }
            j.targets.extend(found.targets);
            if !j.targets.keys().copied().eq(old) {
                changed = true;
                self.rewalk(scope);
            }
        }
        changed
    }
}

enum Stop<'a> {
    /// Stop at the first instruction outside this set, at the same call depth.
    Leaves(&'a FxSet<Loc>),
    /// Stop when the routine returns to this address.
    Returns(E),
    /// Stop when the routine returns, wherever to.
    Anywhere,
}

struct Ran { from: Loc, to: Loc, state: State, iterations: u32 }
