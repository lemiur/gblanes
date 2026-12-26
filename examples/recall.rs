//! Check the analysis against reality: emulate a game with random input, note
//! every ROM instruction it executes, and list those the analysis missed.
//!
//!     cargo run --release --example recall -- <rom> [million instructions]
//!
//! The emulator is only good enough to get games running: instructions,
//! interrupts, timer, LY/STAT timing, joypad, OAM DMA and banking. It shares the
//! instruction decoder with the analyzer but none of its semantics.

use gblanes::analysis::{Analyzer, Options};
use gblanes::decode::{decode, Cond, Flow};
use gblanes::rom::*;
use std::collections::BTreeMap;

struct Cpu<'a> {
    rom: &'a Rom, r: [u8; 8], z: bool, n: bool, h: bool, c: bool, sp: u16, pc: u16, ime: bool, halted: bool,
    lo: u8, hi: u8, ram_bank: u8, ram: Vec<u8>, sram: Vec<u8>, wram: Vec<u8>, vram: Vec<u8>, cgb: bool,
    dot: u32, div: u32, keys: u8, rng: u32,
}
const F: usize = 6; // slot of [HL]; unused as a register

impl Cpu<'_> {
    fn bank(&self) -> u16 { self.rom.effective_bank(self.lo, self.hi) }
    fn read(&self, a: u16) -> u8 {
        let i = a as usize;
        match a {
            0..=0x3FFF => self.rom.byte(a as u32),
            0x4000..=0x7FFF => self.rom.byte(loc(self.bank(), a)),
            0x8000..=0x9FFF => self.vram[(self.cgb as usize & self.ram[0xFF4F] as usize & 1) * 0x2000 + i - 0x8000],
            0xA000..=0xBFFF => self.sram[(self.ram_bank as usize & 15) * 0x2000 + i - 0xA000],
            0xC000..=0xCFFF => self.wram[i - 0xC000],
            0xD000..=0xDFFF => self.wram[self.wbank() * 0x1000 + i - 0xD000],
            0xE000..=0xFDFF => self.read(a - 0x2000),
            0xFF00 => {
                let sel = self.ram[0xFF00];
                let mut v = 0x0F;
                if sel & 0x10 == 0 { v &= !(self.keys & 15); }
                if sel & 0x20 == 0 { v &= !(self.keys >> 4); }
                0xC0 | sel & 0x30 | v & 15
            }
            0xFF02 => self.ram[i] & 0x7F,
            0xFF04 => (self.div >> 8) as u8,
            0xFF44 => if self.ram[0xFF40] & 0x80 == 0 { 0 } else { (self.dot / 456) as u8 },
            0xFF41 => {
                let (ly, x) = (self.dot / 456, self.dot % 456);
                let mode = if self.ram[0xFF40] & 0x80 == 0 { 0 } else if ly >= 144 { 1 } else if x < 80 { 2 } else if x < 252 { 3 } else { 0 };
                0x80 | self.ram[i] & 0x78 | ((ly as u8 == self.ram[0xFF45]) as u8) << 2 | mode
            }
            _ => self.ram[i],
        }
    }
    fn wbank(&self) -> usize { if self.cgb { (self.ram[0xFF70] as usize & 7).max(1) } else { 1 } }
    fn write(&mut self, a: u16, v: u8) {
        let i = a as usize;
        match a {
            0..=0x7FFF => match (self.rom.mbc, a) {
                (Mbc::Mbc1 | Mbc::Mbc3, 0x2000..=0x3FFF) => self.lo = v,
                (Mbc::Mbc1, 0x4000..=0x5FFF) => { self.hi = v; self.ram_bank = v & 3 }
                (Mbc::Mbc2, 0..=0x3FFF) if a & 0x100 != 0 => self.lo = v,
                (Mbc::Mbc5, 0x2000..=0x2FFF) => self.lo = v,
                (Mbc::Mbc5, 0x3000..=0x3FFF) => self.hi = v,
                (Mbc::Mbc3 | Mbc::Mbc5, 0x4000..=0x5FFF) => self.ram_bank = v,
                _ => {}
            },
            0x8000..=0x9FFF => { let b = self.cgb as usize & self.ram[0xFF4F] as usize & 1; self.vram[b * 0x2000 + i - 0x8000] = v }
            0xA000..=0xBFFF => self.sram[(self.ram_bank as usize & 15) * 0x2000 + i - 0xA000] = v,
            0xC000..=0xCFFF => self.wram[i - 0xC000] = v,
            0xD000..=0xDFFF => { let b = self.wbank(); self.wram[b * 0x1000 + i - 0xD000] = v }
            0xE000..=0xFDFF => self.write(a - 0x2000, v),
            0xFF04 => self.div = 0,
            0xFF46 => {
                self.ram[i] = v;
                for k in 0..0xA0 { self.ram[0xFE00 + k] = self.read((v as u16) << 8 | k as u16); }
            }
            // A transfer clocked by this side finishes at once, receiving $FF.
            0xFF02 => { self.ram[i] = v; if v & 0x81 == 0x81 { self.ram[0xFF01] = 0xFF; self.ram[0xFF0F] |= 8; self.ram[i] = v & 0x7F } }
            _ => self.ram[i] = v,
        }
    }
    fn tick(&mut self, m: u32) {
        let t = m * 4;
        let was = self.div;
        self.div = self.div.wrapping_add(t) & 0xFFFF;
        if self.ram[0xFF07] & 4 != 0 {
            let period = [1024, 16, 64, 256][self.ram[0xFF07] as usize & 3];
            for _ in 0..(was + t) / period - was / period {
                let (v, over) = self.ram[0xFF05].overflowing_add(1);
                self.ram[0xFF05] = if over { self.ram[0xFF0F] |= 4; self.ram[0xFF06] } else { v };
            }
        }
        if self.ram[0xFF40] & 0x80 == 0 { self.dot = 0; return; }
        let (l0, x0) = (self.dot / 456, self.dot % 456);
        self.dot = (self.dot + t) % (456 * 154);
        let (l1, x1) = (self.dot / 456, self.dot % 456);
        let stat = self.ram[0xFF41];
        if l1 != l0 {
            if l1 == 144 {
                self.ram[0xFF0F] |= 1;
                if stat & 0x10 != 0 { self.ram[0xFF0F] |= 2; }
                // New buttons every few frames, held for a while.
                self.rng ^= self.rng << 13; self.rng ^= self.rng >> 17; self.rng ^= self.rng << 5;
                if self.rng & 7 == 0 { self.keys = if self.rng & 8 == 0 { 0 } else { 1 << (self.rng >> 8 & 7) }; }
            }
            if l1 as u8 == self.ram[0xFF45] && stat & 0x40 != 0 { self.ram[0xFF0F] |= 2; }
            if l1 < 144 && stat & 0x20 != 0 { self.ram[0xFF0F] |= 2; }
        }
        if l1 < 144 && stat & 0x08 != 0 && x1 >= 252 && (x0 < 252 || l0 != l1) { self.ram[0xFF0F] |= 2; }
    }
    fn hl(&self) -> u16 { (self.r[4] as u16) << 8 | self.r[5] as u16 }
    fn pair(&self, p: usize) -> u16 { if p == 3 { self.sp } else { (self.r[p * 2] as u16) << 8 | self.r[p * 2 + 1] as u16 } }
    fn set_pair(&mut self, p: usize, v: u16) {
        if p == 3 { self.sp = v } else { self.r[p * 2] = (v >> 8) as u8; self.r[p * 2 + 1] = v as u8 }
    }
    fn get(&self, i: usize) -> u8 { if i == F { self.read(self.hl()) } else { self.r[i] } }
    fn put(&mut self, i: usize, v: u8) { if i == F { self.write(self.hl(), v) } else { self.r[i] = v } }
    fn push(&mut self, v: u16) {
        self.sp = self.sp.wrapping_sub(2);
        self.write(self.sp, v as u8);
        self.write(self.sp.wrapping_add(1), (v >> 8) as u8);
    }
    fn pop(&mut self) -> u16 {
        let v = self.read(self.sp) as u16 | (self.read(self.sp.wrapping_add(1)) as u16) << 8;
        self.sp = self.sp.wrapping_add(2);
        v
    }
    fn test(&self, c: Cond) -> bool {
        match c { Cond::Nz => !self.z, Cond::Z => self.z, Cond::Nc => !self.c, Cond::C => self.c }
    }
    fn alu(&mut self, y: usize, v: u8) {
        let a = self.r[7];
        let cy = (self.c && (y == 1 || y == 3)) as u8;
        let (res, n, h, c) = match y {
            0 | 1 => (a.wrapping_add(v).wrapping_add(cy), false, (a & 15) + (v & 15) + cy > 15, a as u16 + v as u16 + cy as u16 > 255),
            2 | 3 | 7 => (a.wrapping_sub(v).wrapping_sub(cy), true, (a & 15) < (v & 15) + cy, (a as u16) < v as u16 + cy as u16),
            4 => (a & v, false, true, false),
            5 => (a ^ v, false, false, false),
            _ => (a | v, false, false, false),
        };
        (self.z, self.n, self.h, self.c) = (res == 0, n, h, c);
        if y != 7 { self.r[7] = res; }
    }
    fn shift(&mut self, y: usize, v: u8) -> u8 {
        let cy = self.c as u8;
        let (res, c) = match y {
            0 => (v.rotate_left(1), v >> 7), 1 => (v.rotate_right(1), v & 1), 2 => (v << 1 | cy, v >> 7),
            3 => (v >> 1 | cy << 7, v & 1), 4 => (v << 1, v >> 7), 5 => (v >> 1 | v & 0x80, v & 1),
            6 => (v.rotate_left(4), 0), _ => (v >> 1, v & 1),
        };
        (self.z, self.n, self.h, self.c) = (res == 0, false, false, c == 1);
        res
    }
    fn exec(&mut self, op: u8, cb: bool, imm: u16) {
        let (y, z, p) = ((op >> 3 & 7) as usize, (op & 7) as usize, (op >> 4 & 3) as usize);
        if cb {
            let v = self.get(z);
            match op >> 6 {
                0 => { let r = self.shift(y, v); self.put(z, r) }
                1 => (self.z, self.n, self.h) = (v >> y & 1 == 0, false, true),
                2 => self.put(z, v & !(1 << y)),
                _ => self.put(z, v | 1 << y),
            }
            return;
        }
        match op {
            0x00 | 0x10 => {}
            0x76 => self.halted = true,
            0x01 | 0x11 | 0x21 | 0x31 => self.set_pair(p, imm),
            0x02 | 0x12 => self.write(self.pair(p), self.r[7]),
            0x0A | 0x1A => self.r[7] = self.read(self.pair(p)),
            0x22 | 0x32 | 0x2A | 0x3A => {
                let hl = self.hl();
                if op & 8 == 0 { self.write(hl, self.r[7]) } else { self.r[7] = self.read(hl) }
                self.set_pair(2, if op < 0x30 { hl.wrapping_add(1) } else { hl.wrapping_sub(1) });
            }
            0x03 | 0x13 | 0x23 | 0x33 => self.set_pair(p, self.pair(p).wrapping_add(1)),
            0x0B | 0x1B | 0x2B | 0x3B => self.set_pair(p, self.pair(p).wrapping_sub(1)),
            0x08 => { self.write(imm, self.sp as u8); self.write(imm + 1, (self.sp >> 8) as u8) }
            0x09 | 0x19 | 0x29 | 0x39 => {
                let (a, b) = (self.hl(), self.pair(p));
                (self.n, self.h, self.c) = (false, (a & 0xFFF) + (b & 0xFFF) > 0xFFF, a as u32 + b as u32 > 0xFFFF);
                self.set_pair(2, a.wrapping_add(b));
            }
            0x07 | 0x0F | 0x17 | 0x1F => { self.r[7] = self.shift(y, self.r[7]); self.z = false }
            0x27 => {
                let mut a = self.r[7];
                if self.n {
                    if self.h { a = a.wrapping_sub(6); }
                    if self.c { a = a.wrapping_sub(0x60); }
                } else {
                    let over = self.c || self.r[7] > 0x99;
                    if self.h || self.r[7] & 15 > 9 { a = a.wrapping_add(6); }
                    if over { a = a.wrapping_add(0x60); self.c = true; }
                }
                self.r[7] = a;
                (self.z, self.h) = (a == 0, false);
            }
            0x2F => { self.r[7] = !self.r[7]; (self.n, self.h) = (true, true) }
            0x37 => (self.n, self.h, self.c) = (false, false, true),
            0x3F => (self.n, self.h, self.c) = (false, false, !self.c),
            0x04..=0x3D if z == 4 || z == 5 => {
                let v = self.get(y);
                let r = if z == 4 { v.wrapping_add(1) } else { v.wrapping_sub(1) };
                (self.z, self.n, self.h) = (r == 0, z == 5, if z == 4 { v & 15 == 15 } else { v & 15 == 0 });
                self.put(y, r);
            }
            0x06..=0x3E if z == 6 => self.put(y, imm as u8),
            0x40..=0x7F => { let v = self.get(z); self.put(y, v) }
            0x80..=0xBF => { let v = self.get(z); self.alu(y, v) }
            0xC1 | 0xD1 | 0xE1 => { let v = self.pop(); self.set_pair(p, v) }
            0xF1 => {
                let v = self.pop();
                self.r[7] = (v >> 8) as u8;
                (self.z, self.n, self.h, self.c) = (v & 128 != 0, v & 64 != 0, v & 32 != 0, v & 16 != 0);
            }
            0xC5 | 0xD5 | 0xE5 => self.push(self.pair(p)),
            0xF5 => {
                let f = (self.z as u16) << 7 | (self.n as u16) << 6 | (self.h as u16) << 5 | (self.c as u16) << 4;
                self.push((self.r[7] as u16) << 8 | f)
            }
            0xE0 => self.write(0xFF00 | imm, self.r[7]),
            0xF0 => self.r[7] = self.read(0xFF00 | imm),
            0xE2 => self.write(0xFF00 | self.r[1] as u16, self.r[7]),
            0xF2 => self.r[7] = self.read(0xFF00 | self.r[1] as u16),
            0xEA => self.write(imm, self.r[7]),
            0xFA => self.r[7] = self.read(imm),
            0xE8 | 0xF8 => {
                let s = self.sp;
                (self.z, self.n) = (false, false);
                self.h = (s & 15) + (imm & 15) > 15;
                self.c = (s & 255) + (imm & 255) > 255;
                let v = s.wrapping_add(imm as u8 as i8 as u16);
                if op == 0xE8 { self.sp = v } else { self.set_pair(2, v) }
            }
            0xF9 => self.sp = self.hl(),
            0xF3 => self.ime = false,
            0xFB => self.ime = true,
            _ => self.alu(y, imm as u8),
        }
    }
}

fn main() {
    let args: Vec<String> = std::env::args().collect();
    let rom = Rom::new(std::fs::read(&args[1]).expect("cannot read ROM")).expect("bad ROM");
    let steps = args.get(2).map_or(40, |s| s.parse::<u64>().unwrap()) * 1_000_000;
    let cgb = rom.cgb_flag & 0x80 != 0;
    let mut c = Cpu {
        rom: &rom, r: [0, 0x13, 0, 0xD8, 1, 0x4D, 0, if cgb { 0x11 } else { 1 }], z: true, n: false, h: true, c: true,
        sp: 0xFFFE, pc: 0x100, ime: false, halted: false, lo: 1, hi: 0, ram_bank: 0,
        ram: vec![0; 0x10000], sram: vec![0xFF; 0x20000], wram: vec![0; 0x8000], vram: vec![0; 0x4000],
        cgb, dot: 0, div: 0xABCC, keys: 0, rng: 0x1234_5678,
    };
    c.ram[0xFF40] = 0x91;
    c.ram[0xFF47] = 0xFC;
    // Executed location -> (how often, the location executed before it).
    let mut hits: BTreeMap<Loc, (u64, Loc)> = BTreeMap::new();
    let mut prev = 0;
    // TRACE=bb:aaaa prints what led to the first execution of a location.
    let mut trace = std::env::var("TRACE").ok().map(|t| {
        let (b, a) = t.split_once(':').expect("TRACE=bb:aaaa");
        (loc(u16::from_str_radix(b, 16).unwrap(), u16::from_str_radix(a, 16).unwrap()), Vec::new())
    });
    let mut died = None;
    for n in 0..steps {
        let pending = c.ram[0xFF0F] & c.ram[0xFFFF] & 0x1F;
        if pending != 0 { c.halted = false; }
        if pending != 0 && c.ime {
            let k = pending.trailing_zeros();
            c.ime = false;
            c.ram[0xFF0F] &= !(1 << k);
            c.push(c.pc);
            c.pc = 0x40 + 8 * k as u16;
            c.tick(5);
        }
        if c.halted { c.tick(1); continue; }
        let at = loc(c.bank(), c.pc);
        let i = decode(at, |k| Some(c.read(c.pc.wrapping_add(k)))).unwrap();
        hits.entry(at).or_insert((0, prev)).0 += 1;
        prev = at;
        if let Some((want, back)) = &mut trace {
            back.push(format!("{} sp={:04X} top={:04X} af={:02X} bc={:04X} de={:04X} hl={:04X}", show_loc(at), c.sp,
                c.read(c.sp) as u16 | (c.read(c.sp.wrapping_add(1)) as u16) << 8, c.r[7], c.pair(0), c.pair(1), c.hl()));
            if at == *want {
                let n = back.len();
                println!("{}", back[n.saturating_sub(60)..].join("\n"));
                return;
            }
            if back.len() > 10_000 { back.drain(..9_000); }
        }
        let next = i.next_addr();
        c.pc = next;
        match i.flow() {
            Flow::Next => c.exec(i.op, i.cb, i.imm),
            Flow::Jump(a) => c.pc = a,
            Flow::JumpIf(k, a) => if c.test(k) { c.pc = a },
            Flow::Call(a) => { c.push(next); c.pc = a }
            Flow::CallIf(k, a) => if c.test(k) { c.push(next); c.pc = a },
            Flow::Ret => c.pc = c.pop(),
            Flow::RetIf(k) => if c.test(k) { c.pc = c.pop() },
            Flow::Reti => { c.pc = c.pop(); c.ime = true }
            Flow::JumpHl => c.pc = c.hl(),
            Flow::Illegal => { died = Some((n, at)); break }
        }
        c.tick(2);
    }
    let limit = args.get(3).map_or(120, |s| s.parse().unwrap());
    let rom2 = Rom::new(std::fs::read(&args[1]).unwrap()).unwrap();
    let mut a = Analyzer::new(rom2, Options { cgb, run_cap: 150_000, max_passes: 60, guess: true, entries: vec![], time_limit: Some(std::time::Duration::from_secs(limit)) });
    a.run_passes(|_| {});
    let mut known: BTreeMap<Loc, bool> = BTreeMap::new();
    for s in a.live_scopes() {
        let sc = &a.sc[s as usize];
        for i in &sc.instrs { *known.entry(i.loc).or_insert(true) &= sc.dead; }
    }
    // Instructions that start inside another one: at most one of them is real.
    let mut overlap = 0;
    let mut end = 0;
    for &l in known.keys().filter(|&&l| addr_of(l) < 0x8000) {
        overlap += (l < end) as u32;
        let i = decode(l, |k| Some(a.rom.byte(beside(l, addr_of(l).wrapping_add(k) & 0x7FFF, None)))).unwrap();
        end = l + i.len as u32;
    }
    let certain: std::collections::BTreeSet<Loc> = a.certain.iter().flat_map(|&s| a.sc[s as usize].instrs.iter().map(|i| i.loc)).collect();
    let rom_hits: Vec<_> = hits.iter().filter(|h| addr_of(*h.0) < 0x8000).collect();
    let missed: Vec<_> = rom_hits.iter().filter(|h| !known.contains_key(h.0)).collect();
    let dead = rom_hits.iter().filter(|h| known.get(h.0) == Some(&true)).count();
    println!("{}: executed {} distinct ROM instructions, {} found ({:.2}%), {} missed, {} thought impossible; analysis found {} ({} without guessing), {overlap} overlap{}{}",
        rom.title, rom_hits.len(), rom_hits.len() - missed.len(),
        100.0 * (rom_hits.len() - missed.len()) as f64 / rom_hits.len().max(1) as f64, missed.len(), dead, known.len(), certain.len(),
        if a.stopped.is_some() { "; INCOMPLETE" } else { "" },
        died.map_or(String::new(), |(n, at)| format!("; EMULATION CRASHED after {n} at {}", show_loc(at))));
    // Where execution first left the known code.
    let mut shown = 0;
    for (l, (n, from)) in &missed {
        if known.contains_key(from) || addr_of(*from) >= 0x8000 {
            println!("  missed {} reached from {} ({n} times)", show_loc(**l), show_loc(*from));
            shown += 1;
            if shown == 15 { break; }
        }
    }
}
