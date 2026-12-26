//! Cartridge image: header, memory bank controller, banked reads.

/// A code or data location: bank in the high half, CPU address in the low half.
/// Addresses outside `$4000-$7FFF` always use bank 0.
pub type Loc = u32;

pub fn loc(bank: u16, addr: u16) -> Loc {
    let bank = if (0x4000..0x8000).contains(&addr) { bank } else { 0 };
    (bank as u32) << 16 | addr as u32
}

pub fn addr_of(l: Loc) -> u16 { l as u16 }

pub fn bank_of(l: Loc) -> u16 { (l >> 16) as u16 }

pub fn is_banked(l: Loc) -> bool { (0x4000..0x8000).contains(&addr_of(l)) }

/// The location of `addr` as seen from code at `from`, when `mapped` is in the
/// switchable area. Code there only ever sees its own bank.
pub fn beside(from: Loc, addr: u16, mapped: Option<u16>) -> Loc {
    loc(if is_banked(from) { bank_of(from) } else { mapped.unwrap_or(1) }, addr)
}

pub fn show_loc(l: Loc) -> String {
    if addr_of(l) >= 0x8000 {
        format!("RAM:{:04X}", addr_of(l))
    } else {
        format!("{:02X}:{:04X}", bank_of(l), addr_of(l))
    }
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Mbc { None, Mbc1, Mbc2, Mbc3, Mbc5 }

pub struct Rom {
    pub data: Vec<u8>,
    pub mbc: Mbc,
    pub banks: u16,
    pub title: String,
    /// Header byte `$0143`: bit 7 set means the game knows about the Color.
    pub cgb_flag: u8,
    pub cart_type: u8,
}

impl Rom {
    pub fn new(mut data: Vec<u8>) -> Result<Rom, String> {
        if data.len() < 0x150 {
            return Err(format!("only {} bytes long, too short for a header", data.len()));
        }
        let banks = data.len().div_ceil(0x4000).max(2).next_power_of_two();
        if banks > 512 {
            return Err(format!("{} bytes is larger than any Game Boy cartridge", data.len()));
        }
        data.resize(banks * 0x4000, 0xFF);
        let cart_type = data[0x147];
        let mbc = match cart_type {
            0x00 | 0x08 | 0x09 => Mbc::None,
            0x01..=0x03 => Mbc::Mbc1,
            0x05 | 0x06 => Mbc::Mbc2,
            0x0F..=0x13 => Mbc::Mbc3,
            0x19..=0x1E => Mbc::Mbc5,
            t => return Err(format!("unsupported cartridge type ${t:02X}")),
        };
        if mbc == Mbc::None && banks > 2 {
            return Err(format!("header says no bank controller, but the ROM has {banks} banks"));
        }
        let title = data[0x134..0x143]
            .iter()
            .take_while(|&&c| c != 0)
            .map(|&c| if (0x20..0x7F).contains(&c) { c as char } else { '?' })
            .collect();
        Ok(Rom { mbc, banks: banks as u16, title, cgb_flag: data[0x143], cart_type, data })
    }

    pub fn byte(&self, l: Loc) -> u8 {
        let addr = addr_of(l) as usize;
        if addr < 0x4000 {
            self.data[addr]
        } else {
            self.data[bank_of(l) as usize * 0x4000 + (addr - 0x4000)]
        }
    }

    /// The bank mapped at `$4000` for the raw values last written to the
    /// controller's low and high bank registers.
    pub fn effective_bank(&self, lo: u8, hi: u8) -> u16 {
        let nonzero = |v: u8| if v == 0 { 1 } else { v as u16 };
        let bank = match self.mbc {
            Mbc::None => 1,
            Mbc::Mbc1 => nonzero(lo & 0x1F) | ((hi & 3) as u16) << 5,
            Mbc::Mbc2 => nonzero(lo & 0x0F),
            Mbc::Mbc3 => nonzero(lo & 0x7F),
            Mbc::Mbc5 => lo as u16 | ((hi & 1) as u16) << 8,
        };
        bank % self.banks
    }

    /// Whether the cartridge is large enough to use the high bank register.
    pub fn has_high_bank(&self) -> bool {
        match self.mbc {
            Mbc::Mbc1 => self.banks > 32,
            Mbc::Mbc5 => self.banks > 256,
            _ => false,
        }
    }

    /// Register values that map `bank`; the inverse of `effective_bank`.
    pub fn bank_regs(&self, bank: u16) -> (u8, u8) {
        match self.mbc {
            Mbc::Mbc1 => ((bank & 0x1F) as u8, (bank >> 5) as u8),
            Mbc::Mbc5 => (bank as u8, (bank >> 8) as u8),
            _ => (bank as u8, 0),
        }
    }
}
