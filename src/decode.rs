//! SM83 instruction decoding and RGBDS-style text.

use crate::rom::Loc;

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub struct Instr {
    pub loc: Loc,
    pub op: u8,
    /// The instruction is `$CB`-prefixed and `op` is the byte after the prefix.
    pub cb: bool,
    pub imm: u16,
    pub len: u8,
}

/// Condition codes in encoding order.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Cond { Nz, Z, Nc, C }

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Flow {
    Next,
    Jump(u16),
    JumpIf(Cond, u16),
    Call(u16),
    CallIf(Cond, u16),
    Ret,
    RetIf(Cond),
    Reti,
    JumpHl,
    Illegal,
}

/// Length in bytes of an unprefixed instruction, or 0 if the opcode is illegal.
pub fn length(op: u8) -> u8 {
    match op {
        0xD3 | 0xDB | 0xDD | 0xE3 | 0xE4 | 0xEB..=0xED | 0xF4 | 0xFC | 0xFD => 0,
        0x01 | 0x11 | 0x21 | 0x31 | 0x08 => 3,
        0xC2 | 0xC3 | 0xC4 | 0xCA | 0xCC | 0xCD | 0xD2 | 0xD4 | 0xDA | 0xDC | 0xEA | 0xFA => 3,
        0x10 | 0x18 | 0x20 | 0x28 | 0x30 | 0x38 | 0xCB => 2,
        0xE0 | 0xF0 | 0xE8 | 0xF8 => 2,
        _ if op & 0xC7 == 0x06 || op & 0xC7 == 0xC6 => 2,
        _ => 1,
    }
}

/// Decode at `loc`; `fetch(n)` returns the byte `n` past it.
pub fn decode(loc: Loc, mut fetch: impl FnMut(u16) -> Option<u8>) -> Option<Instr> {
    let op = fetch(0)?;
    let len = length(op);
    if op == 0xCB {
        return Some(Instr { loc, op: fetch(1)?, cb: true, imm: 0, len: 2 });
    }
    let imm = match len {
        2 => fetch(1)? as u16,
        3 => fetch(1)? as u16 | (fetch(2)? as u16) << 8,
        _ => 0,
    };
    Some(Instr { loc, op, cb: false, imm, len: len.max(1) })
}

impl Instr {
    pub fn addr(&self) -> u16 { self.loc as u16 }

    pub fn next_addr(&self) -> u16 { self.addr().wrapping_add(self.len as u16) }

    fn relative(&self) -> u16 {
        self.next_addr().wrapping_add(self.imm as u8 as i8 as i16 as u16)
    }

    pub fn flow(&self) -> Flow {
        if self.cb {
            return Flow::Next;
        }
        let cond = [Cond::Nz, Cond::Z, Cond::Nc, Cond::C][(self.op >> 3 & 3) as usize];
        match self.op {
            0x18 => Flow::Jump(self.relative()),
            0x20 | 0x28 | 0x30 | 0x38 => Flow::JumpIf(cond, self.relative()),
            0xC3 => Flow::Jump(self.imm),
            0xC2 | 0xCA | 0xD2 | 0xDA => Flow::JumpIf(cond, self.imm),
            0xCD => Flow::Call(self.imm),
            0xC4 | 0xCC | 0xD4 | 0xDC => Flow::CallIf(cond, self.imm),
            0xC9 => Flow::Ret,
            0xD9 => Flow::Reti,
            0xC0 | 0xC8 | 0xD0 | 0xD8 => Flow::RetIf(cond),
            0xE9 => Flow::JumpHl,
            op if op & 0xC7 == 0xC7 => Flow::Call((op & 0x38) as u16),
            op if length(op) == 0 => Flow::Illegal,
            _ => Flow::Next,
        }
    }

    /// RGBDS syntax. `label` names a jump or call target.
    pub fn text(&self, label: &dyn Fn(u16) -> String) -> String {
        const R8: [&str; 8] = ["b", "c", "d", "e", "h", "l", "[hl]", "a"];
        const R16: [&str; 4] = ["bc", "de", "hl", "sp"];
        const ALU: [&str; 8] = ["add a,", "adc a,", "sub", "sbc a,", "and", "xor", "or", "cp"];
        const CC: [&str; 4] = ["nz", "z", "nc", "c"];
        let (op, imm) = (self.op, self.imm);
        let (y, z) = ((op >> 3 & 7) as usize, (op & 7) as usize);
        if self.cb {
            const ROT: [&str; 8] = ["rlc", "rrc", "rl", "rr", "sla", "sra", "swap", "srl"];
            return match op >> 6 {
                0 => format!("{} {}", ROT[y], R8[z]),
                n => format!("{} {}, {}", ["bit", "res", "set"][n as usize - 1], y, R8[z]),
            };
        }
        let pair = R16[(op >> 4 & 3) as usize];
        let signed = |v: u16| {
            let v = v as u8 as i8 as i16;
            if v < 0 { format!("-${:02X}", -v) } else { format!("${v:02X}") }
        };
        match op {
            0x00 => "nop".into(),
            0x08 => format!("ld [${imm:04X}], sp"),
            0x10 => "stop".into(),
            0x18 => format!("jr {}", label(self.relative())),
            0x20 | 0x28 | 0x30 | 0x38 => format!("jr {}, {}", CC[y - 4], label(self.relative())),
            0x01 | 0x11 | 0x21 | 0x31 => format!("ld {pair}, ${imm:04X}"),
            0x09 | 0x19 | 0x29 | 0x39 => format!("add hl, {pair}"),
            0x02 => "ld [bc], a".into(),
            0x12 => "ld [de], a".into(),
            0x22 => "ld [hl+], a".into(),
            0x32 => "ld [hl-], a".into(),
            0x0A => "ld a, [bc]".into(),
            0x1A => "ld a, [de]".into(),
            0x2A => "ld a, [hl+]".into(),
            0x3A => "ld a, [hl-]".into(),
            0x03 | 0x13 | 0x23 | 0x33 => format!("inc {pair}"),
            0x0B | 0x1B | 0x2B | 0x3B => format!("dec {pair}"),
            0x07 => "rlca".into(),
            0x0F => "rrca".into(),
            0x17 => "rla".into(),
            0x1F => "rra".into(),
            0x27 => "daa".into(),
            0x2F => "cpl".into(),
            0x37 => "scf".into(),
            0x3F => "ccf".into(),
            0x76 => "halt".into(),
            _ if op < 0x40 => match z {
                4 => format!("inc {}", R8[y]),
                5 => format!("dec {}", R8[y]),
                _ => format!("ld {}, ${:02X}", R8[y], imm),
            },
            0x40..=0x7F => format!("ld {}, {}", R8[y], R8[z]),
            0x80..=0xBF => format!("{} {}", ALU[y], R8[z]),
            0xC0 | 0xC8 | 0xD0 | 0xD8 => format!("ret {}", CC[y]),
            0xC9 => "ret".into(),
            0xD9 => "reti".into(),
            0xC3 => format!("jp {}", label(imm)),
            0xC2 | 0xCA | 0xD2 | 0xDA => format!("jp {}, {}", CC[y], label(imm)),
            0xCD => format!("call {}", label(imm)),
            0xC4 | 0xCC | 0xD4 | 0xDC => format!("call {}, {}", CC[y], label(imm)),
            0xE9 => "jp hl".into(),
            0xC1 | 0xD1 | 0xE1 => format!("pop {pair}"),
            0xF1 => "pop af".into(),
            0xC5 | 0xD5 | 0xE5 => format!("push {pair}"),
            0xF5 => "push af".into(),
            0xE0 => format!("ldh [$FF{imm:02X}], a"),
            0xF0 => format!("ldh a, [$FF{imm:02X}]"),
            0xE2 => "ldh [c], a".into(),
            0xF2 => "ldh a, [c]".into(),
            0xEA => format!("ld [${imm:04X}], a"),
            0xFA => format!("ld a, [${imm:04X}]"),
            0xE8 => format!("add sp, {}", signed(imm)),
            0xF8 => format!("ld hl, sp + {}", signed(imm)),
            0xF9 => "ld sp, hl".into(),
            0xF3 => "di".into(),
            0xFB => "ei".into(),
            _ if z == 6 => format!("{} ${:02X}", ALU[y], imm),
            _ if z == 7 => format!("rst ${:02X}", op & 0x38),
            _ => format!("db ${op:02X} ; illegal"),
        }
    }
}
