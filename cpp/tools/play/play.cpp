// Play a rebuilt ROM in SameBoy and hold every line of its listing against what
// really happens.
//
//     play <rebuilt.gb> <game.asm> <game.json> <boot rom> [million instructions] [seed] [name for pictures]
//
// The listing says, for every instruction, what registers and cells hold after
// it, which address it uses, when a branch is taken and where a jump leads. The
// expressions are read back from the text, so nothing here is shared with the
// program that wrote them. To know what a symbol such as `A@01:4000` stands for,
// the player remembers registers and memory at every past instruction and when
// each address was last run in the routine at hand.

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

#include "machine.h"

namespace {

using std::optional;
using std::string;

/// Bank and address. Code in RAM has bank 0.
using Loc = uint32_t;
constexpr Loc at(uint32_t bank, uint32_t addr) { return bank << 16 | addr; }
string show(Loc l) {
    char text[16];
    if ((l & 0xFFFF) >= 0x8000) std::snprintf(text, sizeof text, "RAM:%04X", l & 0xFFFF);
    else std::snprintf(text, sizeof text, "%02X:%04X", l >> 16, l & 0xFFFF);
    return text;
}

// ----- Expressions ----------------------------------------------------------

enum class Kind {
    Unknown, Const, Reg, Pair, Cell, Word, WordAt, Add, Sub, Twice, And, Or, Xor, Shl, Shr, Sra, Bit, Is, Isnt, Less,
    NotLess, No, Hi, Lo, Not, Swap, Rlc, Rrc, Rl, Rr, Daa, Flags, Two, Carry, Half, Borrow, HalfBorrow, DaaCarry
};
enum class When { In, At, Now, After, Long, PowerUp };

struct Ex {
    Kind kind = Kind::Unknown;
    std::vector<std::unique_ptr<Ex>> kids;
    uint32_t value = 0;     // Const: value.  Reg, Pair: which.  Bit: number.
    bool wide = false;      // Const: written with four digits
    int bank = -1;          // Cell: -1 the one that is mapped
    When when = When::In;
    optional<Loc> loc;
    bool copy = false;      // named a particular copy of the code
};
using E = std::unique_ptr<Ex>;

const char* const REGS[] = {"A",  "B",  "C",  "D",   "E",       "H",         "L",       "Zf",    "Nf",
                            "Hf", "Cf", "SP", "IME", "ROMbank", "ROMbankHi", "RAMbank", "RAMon", "BankMode"};
enum { A, B, C, D, RE, H, L, ZF, NF, HF, CF, SP, IME, ROMBANK, ROMBANKHI, RAMBANK, RAMON, BANKMODE };
const char* const PAIRS[] = {"BC", "DE", "HL"};

const std::map<string, uint16_t> HARDWARE = {
    {"P1", 0xFF00}, {"SB", 0xFF01}, {"SC", 0xFF02}, {"DIV", 0xFF04}, {"TIMA", 0xFF05}, {"TMA", 0xFF06}, {"TAC", 0xFF07},
    {"IF", 0xFF0F}, {"NR10", 0xFF10}, {"NR11", 0xFF11}, {"NR12", 0xFF12}, {"NR13", 0xFF13}, {"NR14", 0xFF14},
    {"NR21", 0xFF16}, {"NR22", 0xFF17}, {"NR23", 0xFF18}, {"NR24", 0xFF19}, {"NR30", 0xFF1A}, {"NR31", 0xFF1B},
    {"NR32", 0xFF1C}, {"NR33", 0xFF1D}, {"NR34", 0xFF1E}, {"NR41", 0xFF20}, {"NR42", 0xFF21}, {"NR43", 0xFF22},
    {"NR44", 0xFF23}, {"NR50", 0xFF24}, {"NR51", 0xFF25}, {"NR52", 0xFF26}, {"LCDC", 0xFF40}, {"STAT", 0xFF41},
    {"SCY", 0xFF42}, {"SCX", 0xFF43}, {"LY", 0xFF44}, {"LYC", 0xFF45}, {"DMA", 0xFF46}, {"BGP", 0xFF47},
    {"OBP0", 0xFF48}, {"OBP1", 0xFF49}, {"WY", 0xFF4A}, {"WX", 0xFF4B}, {"KEY1", 0xFF4D}, {"VBK", 0xFF4F},
    {"HDMA1", 0xFF51}, {"HDMA2", 0xFF52}, {"HDMA3", 0xFF53}, {"HDMA4", 0xFF54}, {"HDMA5", 0xFF55}, {"RP", 0xFF56},
    {"BCPS", 0xFF68}, {"BCPD", 0xFF69}, {"OCPS", 0xFF6A}, {"OCPD", 0xFF6B}, {"SVBK", 0xFF70}, {"IE", 0xFFFF}};

/// Thrown for a text that was cut short, or that the player cannot read.
struct Unreadable {
    string rest;
};

/// Instructions with several readings that the listing tells apart. The one without a number
/// is the first of them, not the last.
std::set<Loc> several;

/// What the listing has names for: cells and hardware registers, with their addresses. Listings
/// of older versions have none.
std::map<string, uint16_t> names;

class Parser {
public:
    explicit Parser(const string& t) : text(t) {}

    E whole() {
        E e = parse(0);
        if (pos != text.size()) fail();
        return e;
    }

private:
    const string& text;
    size_t pos = 0;

    [[noreturn]] void fail() const { throw Unreadable{text.substr(pos)}; }
    bool take(const char* s) {
        const size_t n = std::strlen(s);
        if (text.compare(pos, n, s) != 0) return false;
        pos += n;
        return true;
    }
    void need(const char* s) {
        if (!take(s)) fail();
    }
    static E make(Kind k, E a = nullptr, E b = nullptr, E c = nullptr) {
        E e = std::make_unique<Ex>();
        e->kind = k;
        for (E* x : {&a, &b, &c}) {
            if (*x) e->kids.push_back(std::move(*x));
        }
        return e;
    }

    E parse(int prec) {
        static const struct { const char* text; int prec; Kind kind; bool alone; } OPS[] = {
            {" * 2", 7, Kind::Twice, true}, {" + ", 6, Kind::Add, false}, {" - ", 6, Kind::Sub, false},
            {" << 1", 5, Kind::Shl, true}, {" >> 1", 5, Kind::Shr, true}, {" >>s 1", 5, Kind::Sra, true},
            {" & ", 4, Kind::And, false}, {" ^ ", 3, Kind::Xor, false}, {" | ", 2, Kind::Or, false},
            {" == ", 1, Kind::Is, false}, {" != ", 1, Kind::Isnt, false}, {" < ", 1, Kind::Less, false},
            {" >= ", 1, Kind::NotLess, false}};
        E left = primary();
        for (bool found = true; found;) {
            found = false;
            for (const auto& op : OPS) {
                if (op.prec < prec || !take(op.text)) continue;
                left = op.alone ? make(op.kind, std::move(left)) : make(op.kind, std::move(left), parse(op.prec + 1));
                found = true;
                break;
            }
        }
        return left;
    }

    uint32_t hex() {
        const size_t start = pos;
        uint32_t v = 0;
        while (pos < text.size() && std::isxdigit(static_cast<unsigned char>(text[pos])) && !std::islower(text[pos])) {
            v = v * 16 + static_cast<uint32_t>(std::stoi(text.substr(pos++, 1), nullptr, 16));
        }
        if (pos == start) fail();
        return v;
    }
    Loc loc() {
        if (take("RAM:")) return at(0, hex());
        const uint32_t bank = hex();
        need(":");
        return at(bank, hex());
    }

    /// `'3`: in a particular inlined copy of the code.
    void copy(Ex& e) {
        if (!take("'")) return;
        while (pos < text.size() && std::isdigit(static_cast<unsigned char>(text[pos]))) pos++;
        e.copy = true;
    }
    /// `#2`: one of several times that an instruction read this or made a call, but not which one.
    void again(Ex& e) {
        if (!take("#") && !(e.loc && several.contains(*e.loc))) return;
        while (pos < text.size() && std::isdigit(static_cast<unsigned char>(text[pos]))) pos++;
        e.kind = Kind::Unknown;
        e.kids.clear();
    }

    /// What follows the name of a register or cell.
    void moment(Ex& e) {
        if (take("_in")) {
            e.when = When::In;
            if (take("@")) e.loc = loc();
        } else if (take("_now@")) {
            e.when = When::Now, e.loc = loc();
            copy(e);
            again(e);
        } else if (take("_irq@")) {
            // What an interrupt handler has left in it, if one came.
            loc();
            copy(e);
            again(e);
            e.kind = Kind::Unknown;
            e.kids.clear();
        } else if (take("_after@")) {
            e.when = When::After, e.loc = loc();
            again(e);
        } else if (take("_long@")) {
            e.when = When::Long, e.loc = loc();
        } else if (take("_open@")) {
            // What was read, of which only the upper half counts.
            e.when = When::At, e.loc = loc();
            copy(e);
            again(e);
        } else if (take("_powerup")) {
            e.when = When::PowerUp;
        } else if (take("@")) {
            e.when = When::At, e.loc = loc();
            copy(e);
            again(e);
        } else {
            need("_now");  // at any time: it can be anything
            e.kind = Kind::Unknown;
        }
    }

    E primary() {
        E e = simple();
        while (pos + 1 < text.size() && text[pos] == '.' && std::isdigit(static_cast<unsigned char>(text[pos + 1]))) {
            E bit = make(Kind::Bit, std::move(e));
            bit->value = static_cast<uint32_t>(text[pos + 1] - '0');
            pos += 2;
            e = std::move(bit);
        }
        return e;
    }

    E simple() {
        if (take("(")) {
            E e = parse(0);
            need(")");
            return e;
        }
        if (take("!")) return make(Kind::No, primary());
        if (take("$")) {
            const size_t start = pos;
            E e = make(Kind::Const);
            e->value = hex();
            e->wide = pos - start > 2;
            return e;
        }
        size_t end = pos;
        while (end < text.size() && (std::isalnum(static_cast<unsigned char>(text[end])) || text[end] == '_')) end++;
        if (const auto known = names.find(text.substr(pos, end - pos)); known != names.end()) {
            pos = end;
            E e = make(Kind::Const);
            e->value = known->second;
            e->wide = true;
            return e;
        }
        if (take("word[")) {
            E e = make(Kind::WordAt, parse(0));
            need("]@");
            e->when = When::At, e->loc = loc();
            copy(*e);
            again(*e);
            return e;
        }
        static const std::map<string, Kind> CALLS = {
            {"word(", Kind::Word}, {"hi(", Kind::Hi}, {"lo(", Kind::Lo}, {"~(", Kind::Not}, {"swap(", Kind::Swap},
            {"rlc(", Kind::Rlc}, {"rrc(", Kind::Rrc}, {"rl(", Kind::Rl}, {"rr(", Kind::Rr}, {"daa(", Kind::Daa},
            {"flags(", Kind::Flags}, {"pair(", Kind::Two}, {"carry(", Kind::Carry}, {"half(", Kind::Half},
            {"borrow(", Kind::Borrow}, {"halfborrow(", Kind::HalfBorrow}, {"daacarry(", Kind::DaaCarry}};
        for (const auto& [name, kind] : CALLS) {
            if (!take(name.c_str())) continue;
            E e = make(kind);
            do e->kids.push_back(parse(0));
            while (take(", "));
            need(")");
            return e;
        }
        if (take("[")) {
            E e = make(Kind::Cell);
            for (const auto& [name, addr] : HARDWARE) {
                const string full = name + "]";
                if (!take(full.c_str())) continue;
                e->kids.push_back(make(Kind::Const));
                e->kids[0]->value = addr;
                if (pos < text.size()) moment(*e);
                return e;
            }
            if (take("?:")) {
                e->bank = -1;
            } else if (pos + 2 < text.size() && text[pos + 1] == ':') {
                e->bank = static_cast<int>(hex());
                need(":");
            }
            e->kids.push_back(parse(0));
            need("]");
            if (pos < text.size() && (text[pos] == '_' || text[pos] == '@')) moment(*e);
            return e;
        }
        if (take("return address_in")) return make(Kind::Unknown);
        for (uint32_t n = 0; n < 3; n++) {
            const string name = PAIRS[n];
            if (text.compare(pos, 2, name) != 0 || pos + 2 >= text.size() || (text[pos + 2] != '_' && text[pos + 2] != '@')) continue;
            pos += 2;
            E e = make(Kind::Pair);
            e->value = n;
            moment(*e);
            return e;
        }
        for (uint32_t n = 0; n < std::size(REGS); n++) {
            const size_t size = std::strlen(REGS[n]);
            if (text.compare(pos, size, REGS[n]) != 0 || pos + size >= text.size()) continue;
            if (text[pos + size] != '_' && text[pos + size] != '@') continue;
            pos += size;
            E e = make(Kind::Reg);
            e->value = n;
            moment(*e);
            return e;
        }
        fail();
    }
};

bool is_wide(const Ex& e) {
    switch (e.kind) {
        case Kind::Const: return e.wide;
        case Kind::Reg: return e.value == SP;
        case Kind::Pair: case Kind::Word: case Kind::WordAt: return true;
        case Kind::Add: case Kind::Sub: case Kind::Twice:
            return std::any_of(e.kids.begin(), e.kids.end(), [](const E& k) { return is_wide(*k); });
        default: return false;
    }
}
bool names_copy(const Ex& e) {
    return e.copy || std::any_of(e.kids.begin(), e.kids.end(), [](const E& k) { return names_copy(*k); });
}

// ----- The listing ----------------------------------------------------------

struct Tally {
    uint64_t right = 0, wrong = 0, open = 0;
    /// Wrong because of a store that the listing gives no certain address for.
    uint64_t assumed = 0;
    uint64_t total() const { return right + wrong + open + assumed; }
};

struct Claim {
    enum What { Value, Taken } what = Value;
    string text;
    E target;                 // a cell, or null for a register
    int reg = -1;             // register, or 100 + pair
    E value;
    optional<uint32_t> number;  // the value in "(= $12)"
    bool always = false, never = false;
    Tally tally;
    string example;
    uint32_t first = 0;  // when it was wrong for the first time
};

struct Line {
    Loc loc = 0;
    string code;
    int scope = -1;
    std::vector<Claim> claims;
    bool cut = false;
    bool differs = false;  // the code has several copies, and they do not all say this
    uint64_t runs = 0, elsewhere = 0;
    bool other = false;  // what is in RAM now is not this instruction
    // From the JSON.
    bool pointer = false, any_address = false, estimated = false;
    std::vector<std::pair<uint32_t, uint32_t>> reach;
    Tally addresses;
    string address_example;
    uint32_t address_first = 0, jump_first = 0;
    bool jump = false, unresolved = false;  // in some copy of the code
    bool returns = false;                   // in some other copy it is a return like any other
    std::set<Loc> targets;
    std::map<Loc, uint64_t> went;  // where it really went, and how often
    Tally jumps;
    string jump_example;
    std::vector<uint8_t> bytes;  // code in RAM
    bool computed = false;
    uint64_t changed = 0;
};

struct Scope {
    int routine = -1;
    bool possible = true, guess = false;
    Loc end = 0;
    std::vector<Loc> inlined_at;
};
struct Routine {
    Loc entry = 0;
    string kind;
    bool inlined = false;
    std::set<Loc> called_from;
};

Loc read_loc(const string& s) {
    const size_t colon = s.find(':');
    const uint32_t addr = static_cast<uint32_t>(std::stoul(s.substr(colon + 1), nullptr, 16));
    return s.starts_with("RAM") ? at(0, addr) : at(static_cast<uint32_t>(std::stoul(s.substr(0, colon), nullptr, 16)), addr);
}

/// The JSON has one entry per line. Get the text of a field.
string field(const string& row, const string& name) {
    const string key = "\"" + name + "\":";
    const size_t start = row.find(key);
    if (start == string::npos) return "";
    size_t i = start + key.size();
    const size_t from = i;
    int depth = 0;
    bool quoted = false;
    for (; i < row.size(); i++) {
        const char c = row[i];
        if (quoted) {
            if (c == '\\') i++;
            else if (c == '"') quoted = false;
        } else if (c == '"') {
            quoted = true;
        } else if (c == '[' || c == '{') {
            depth++;
        } else if (c == ']' || c == '}') {
            if (depth-- == 0) break;
        } else if (c == ',' && depth == 0) {
            break;
        }
    }
    return row.substr(from, i - from);
}
std::vector<string> strings(const string& list) {
    std::vector<string> out;
    for (size_t i = 0; (i = list.find('"', i)) != string::npos;) {
        const size_t end = list.find('"', i + 1);
        out.push_back(list.substr(i + 1, end - i - 1));
        i = end + 1;
    }
    return out;
}

/// Split at ", " outside brackets.
std::vector<string> parts(const string& note) {
    std::vector<string> out(1);
    int depth = 0;
    for (size_t i = 0; i < note.size(); i++) {
        const char c = note[i];
        if (c == '(' || c == '[') depth++;
        if (c == ')' || c == ']') depth--;
        out.back() += c;
        if (note.compare(i, 3, "\xE2\x80\xA6") == 0) {
            // Cut short: the brackets do not match any more.
            out.back() += note.substr(i + 1, 2);
            i += 2;
            depth = 0;
        }
        if (depth <= 0 && note.compare(i + 1, 2, ", ") == 0) {
            out.emplace_back();
            i += 2;
        }
    }
    return out;
}

struct Listing {
    std::unordered_map<Loc, Line> lines;
    std::unordered_map<int, Scope> scopes;
    std::unordered_map<int, Routine> routines;
    std::set<Loc> inlining;                // calls to routines that are walked inside their callers
    std::set<std::pair<Loc, Loc>> passes_on;  // jumps that count as calls: from, to
    size_t unread = 0, cut = 0;
    std::map<string, int> unread_examples;

    void add_claims(Line& line, const string& note) {
        for (const string& part : parts(note)) {
            if (part.starts_with("(other copies differ)")) line.differs = true;
            if (part.empty() || part.starts_with("at ") || part.starts_with("to ") || part.starts_with("= ") ||
                part.starts_with("in all ") || part.starts_with("(")) {
                continue;
            }
            Claim claim;
            claim.text = part;
            if (part.find("\xE2\x80\xA6") != string::npos) {
                line.cut = true;
                cut++;
                continue;
            }
            try {
                string value;
                if (part.starts_with("if ")) {
                    claim.what = Claim::Taken;
                    value = part.substr(3);
                    claim.always = value == "always";
                    claim.never = value == "never";
                } else {
                    const size_t eq = part.find(" = ");
                    if (eq == string::npos) throw Unreadable{part};
                    const string key = part.substr(0, eq);
                    value = part.substr(eq + 3);
                    for (int n = 0; n < 3; n++) {
                        if (key == PAIRS[n]) claim.reg = 100 + n;
                    }
                    for (size_t n = 0; n < std::size(REGS); n++) {
                        if (key == REGS[n]) claim.reg = static_cast<int>(n);
                    }
                    if (claim.reg < 0) claim.target = Parser(key).whole();
                }
                if (const size_t eq = value.rfind(" (= $"); eq != string::npos) {
                    claim.number = static_cast<uint32_t>(std::stoul(value.substr(eq + 5), nullptr, 16));
                    value.resize(eq);
                }
                if (!claim.always && !claim.never) claim.value = Parser(value).whole();
            } catch (const Unreadable& u) {
                unread++;
                if (unread_examples.size() < 12) unread_examples[part]++;
                continue;
            }
            line.claims.push_back(std::move(claim));
        }
    }

    void read_text(const string& path) {
        std::ifstream in(path);
        if (!in) throw std::runtime_error("cannot read " + path);
        for (string row; std::getline(in, row);) {
            // `DEF g_C0A0 EQU $C0A0`
            if (const size_t equ = row.find(" EQU $"); row.starts_with("DEF ") && equ != string::npos)
                names[row.substr(4, equ - 4)] = static_cast<uint16_t>(std::stoul(row.substr(equ + 6), nullptr, 16));
            // `@00:0158#2`, possibly with the number of a copy in between.
            for (size_t n = row.find('#'); n != string::npos; n = row.find('#', n + 1)) {
                const size_t from = row.rfind('@', n);
                if (from != string::npos && row.find_first_not_of("0123456789ABCDEFRM:'", from + 1) == n)
                    several.insert(read_loc(row.substr(from + 1)));
            }
        }
        in.clear();
        in.seekg(0);
        int scope = -1;
        for (string row; std::getline(in, row);) {
            if (row.starts_with("    ; scope ")) scope = std::atoi(row.c_str() + 12);
            if (!row.starts_with("    ") || row.starts_with("    ;")) continue;
            // The first "; " that is followed by an address ends the instruction.
            size_t semi = row.find(" ; ");
            while (semi != string::npos && row.find(':', semi) - semi > 6) semi = row.find(" ; ", semi + 1);
            if (semi == string::npos) continue;
            const size_t end = row.find(' ', semi + 3);
            Line line;
            line.loc = read_loc(row.substr(semi + 3, end == string::npos ? end : end - semi - 3));
            line.code = row.substr(4, row.find_last_not_of(' ', semi) - 3);
            line.scope = scope;
            if (end != string::npos) add_claims(line, row.substr(end + 2));
            lines.emplace(line.loc, std::move(line));
        }
    }

    void read_json(const string& path) {
        std::ifstream in(path);
        if (!in) throw std::runtime_error("cannot read " + path);
        std::set<int> listed;  // scopes that end in a jump with a list
        for (string row; std::getline(in, row);) {
            if (row.starts_with("{\"id\":") && row.find("\"inlined_at\":") != string::npos) {
                Scope& s = scopes[std::atoi(row.c_str() + 6)];
                s.routine = std::atoi(field(row, "routine").c_str());
                s.possible = field(row, "possible") == "true";
                s.guess = field(row, "guess") == "true";
                // Without an instruction there is no end.
                for (const string& x : strings(field(row, "end"))) s.end = read_loc(x);
                for (const string& x : strings(field(row, "inlined_at"))) s.inlined_at.push_back(read_loc(x));
                inlining.insert(s.inlined_at.begin(), s.inlined_at.end());
            } else if (row.starts_with("{\"id\":") && row.find("\"called_from\":") != string::npos) {
                Routine& r = routines[std::atoi(row.c_str() + 6)];
                r.entry = read_loc(strings(field(row, "entry"))[0]);
                r.kind = strings(field(row, "kind"))[0];
                r.inlined = field(row, "inlined") == "true";
                for (const string& x : strings(field(row, "called_from"))) r.called_from.insert(read_loc(x));
                for (const Loc x : r.called_from) passes_on.insert({x, r.entry});
            } else if (row.find("\"targets\":") != string::npos) {
                const auto line = lines.find(read_loc(strings(field(row, "at"))[0]));
                if (line == lines.end()) continue;
                line->second.jump = true;
                listed.insert(std::atoi(field(row, "scope").c_str()));
                // Not all of the targets are known.
                line->second.unresolved = line->second.unresolved || field(row, "complete") != "true";
                for (const string& x : strings(field(row, "targets"))) {
                    if (x.find(':') != string::npos) line->second.targets.insert(read_loc(x));
                }
            } else if (row.find("\"leads_to\":") != string::npos) {
                const auto line = lines.find(read_loc(strings(field(row, "at"))[0]));
                if (line == lines.end()) continue;
                Line& l = line->second;
                l.pointer = true;
                l.any_address = field(row, "unknown") == "true";
                l.estimated = field(row, "estimated") == "true";
                for (const string& x : strings(field(row, "leads_to"))) {
                    const uint32_t first = static_cast<uint32_t>(std::stoul(x.substr(1, 4), nullptr, 16));
                    l.reach.emplace_back(first, x.size() > 5 ? static_cast<uint32_t>(std::stoul(x.substr(7, 4), nullptr, 16)) : first);
                }
            }
        }
        for (const auto& [id, s] : scopes) {
            const auto line = lines.find(s.end);
            if (line == lines.end() || !line->second.jump || !s.possible || listed.contains(id)) continue;
            line->second.returns = line->second.returns || line->second.code.starts_with("ret");
        }
    }

    void read_ram(const string& path) {
        std::ifstream in(path);
        for (string addr, bytes, kind; in >> addr >> bytes >> kind;) {
            const auto line = lines.find(at(0, static_cast<uint32_t>(std::stoul(addr, nullptr, 16))));
            // Of several versions of the code, only the first one is compared.
            if (line == lines.end() || !line->second.bytes.empty()) continue;
            for (size_t i = 0; i < bytes.size(); i += 2) {
                line->second.bytes.push_back(static_cast<uint8_t>(std::stoul(bytes.substr(i, 2), nullptr, 16)));
            }
            line->second.computed = kind == "computed";
        }
    }
};

// ----- The player -----------------------------------------------------------

int length(uint8_t op) {
    switch (op) {
        case 0x01: case 0x11: case 0x21: case 0x31: case 0x08: case 0xC2: case 0xC3: case 0xC4: case 0xCA: case 0xCC:
        case 0xCD: case 0xD2: case 0xD4: case 0xDA: case 0xDC: case 0xEA: case 0xFA:
            return 3;
        case 0x10: case 0x18: case 0x20: case 0x28: case 0x30: case 0x38: case 0xCB: case 0xE0: case 0xF0: case 0xE8:
        case 0xF8:
            return 2;
        default: return (op & 0xC7) == 0x06 || (op & 0xC7) == 0xC6 ? 2 : 1;
    }
}

/// Registers, and what the instruction read.
struct Moment {
    Registers r;
    uint16_t read_at;
    uint8_t read;
    bool has_read;
};

class Player {
public:
    Player(Listing& l, const char* rom, const char* boot, bool color, uint64_t steps) : list(l), limit(steps) {
        Hooks hooks;
        hooks.step = [](void* p, uint16_t pc, uint8_t op) { static_cast<Player*>(p)->step(pc, op); };
        hooks.interrupt = [](void* p, uint16_t from, uint16_t to) { static_cast<Player*>(p)->interrupt(from, to); };
        hooks.read = [](void* p, uint16_t a, uint8_t v) { static_cast<Player*>(p)->reads.push_back({a, v}); };
        hooks.write = [](void* p, uint16_t a, uint8_t v) { static_cast<Player*>(p)->writes.push_back({a, v}); };
        m = machine_new(rom, boot, color, &hooks, this);
        if (!m) throw std::runtime_error("SameBoy cannot load the ROM");
        size_t size = 0;
        machine_rom(m, &size);
        banks = static_cast<uint32_t>(size / 0x4000);
        last.resize(size + 0x8000);
        returned.resize(size + 0x8000);
        past.resize(PAST);
        frames.push_back({at(0, 0x100), 1, 0x10000, 0, false, 0x10000, {}});
    }
    ~Player() { machine_free(m); }

    /// Buttons change every now and then, always the same way for the same seed.
    void play(uint32_t seed, const string& pictures) {
        uint32_t random = seed * 2654435761u + 1;
        const auto next = [&] {
            random ^= random << 13;
            random ^= random >> 17;
            random ^= random << 5;
            return random;
        };
        uint64_t frame = 0, change = 60, picture = 0, moved = 0;
        uint32_t then = 0;
        while (t < limit) {
            if (!machine_step(m)) continue;
            frame++;
            if (t != then) then = t, moved = frame;
            if (frame - moved > 3600) {
                std::printf("%s halted for good at step %u: nothing for a minute\n", show(previous).c_str(), t);
                break;
            }
            // Buttons held during the logo can switch a Game Boy Color to its old mode.
            if (!machine_booted(m)) change = frame + 60;
            if (frame >= change) {
                const uint32_t pick = next() % 16;
                // Directions, often with A or B; now and then Start, rarely Select.
                uint8_t keys = 0;
                if (pick < 9) keys = static_cast<uint8_t>(1u << next() % 4);
                if (pick >= 5 && pick < 12) keys |= next() % 3 ? 0x10 : 0x20;
                if (pick == 12 || pick == 13) keys = 0x80;
                if (pick == 14 && next() % 4 == 0) keys = 0x40;
                machine_press(m, keys);
                change = frame + 3 + next() % (pick < 9 ? 40 : 10);
            }
            if (!pictures.empty() && t * 6 / limit >= picture) {
                const uint32_t* screen = machine_screen(m);
                std::ofstream out(pictures + "." + std::to_string(picture++) + ".ppm", std::ios::binary);
                out << "P6 160 144 255\n";
                for (int i = 0; i < SCREEN_WIDTH * SCREEN_HEIGHT; i++) {
                    const char c[3] = {static_cast<char>(screen[i] >> 16), static_cast<char>(screen[i] >> 8), static_cast<char>(screen[i])};
                    out.write(c, 3);
                }
            }
        }
        seconds = frame / 59.7;
    }

    void report(const string& name) const;

private:
    struct Access {
        uint16_t at;
        uint8_t value;
    };
    struct Frame {
        Loc entry;
        uint32_t since;    // time of its first instruction
        uint32_t sp;       // where its return address is
        Loc site;
        bool inlined;
        uint32_t slot;     // the same, also while the stack is elsewhere
        std::vector<std::pair<uint32_t, uint32_t>> undo;  // older entries of `last` and `returned`
        /// It has read a cell that a store at an unknown address had changed.
        mutable bool misled = false;
        /// Since when its return address is off the stack. What runs then is the caller again.
        uint32_t dropped = 0;
    };
    struct Change {
        uint32_t time;
        uint8_t value;
        Loc by;
    };
    static constexpr size_t PAST = 1 << 24;
    static constexpr uint32_t RETURNED = 0x8000'0000;

    Listing& list;
    uint64_t limit;
    Machine* m;
    uint32_t banks = 0;
    double seconds = 0;
    /// Number of the instruction that is running. The first is 1.
    uint32_t t = 0;
    uint16_t pc = 0;
    uint8_t op = 0;
    bool finished = true;
    std::vector<Access> reads, writes;
    std::vector<Moment> past;
    /// When code was last run, and when a call last came back, in this routine.
    std::vector<uint32_t> last, returned;
    std::vector<Frame> frames;
    std::unordered_map<uint32_t, std::vector<Change>> cells;
    std::vector<uint8_t> wram0, sram0;
    std::array<uint8_t, 0x7F> hram0{};
    struct Stray {
        uint64_t times = 0;
        Loc from = 0;
        uint32_t first = 0;
    };
    std::map<Loc, Stray> unlisted;
    uint64_t strange_returns = 0;
    std::map<Loc, string> strange, not_here;
    std::set<Loc> seen, impossible, guessed;
    Loc previous = 0;

    const Moment& moment(uint32_t time) const { return past[time % PAST]; }
    bool remembered(uint32_t time) const { return time != 0 && time <= t + 1 && time + PAST > t + 1; }
    Loc loc_of(uint16_t a, uint16_t bank) const { return a >= 0x8000 || a < 0x4000 ? at(0, a) : at(bank, a); }
    size_t index(Loc l) const {
        const uint32_t a = l & 0xFFFF;
        if (a >= 0x8000) return banks * 0x4000u + a - 0x8000;
        return (l >> 16) % banks * 0x4000u + (a & 0x3FFF);
    }

    /// Whether there is a call right before `to`. It must have run, because any byte can look
    /// like one.
    bool comes_back(Loc to) const {
        const auto is_call = [&](Loc l, bool rst) {
            if (!seen.contains(l) && !unlisted.contains(l)) return false;
            const uint8_t x = opcode_at(l);
            return rst ? (x & 0xC7) == 0xC7 : x == 0xCD || (x & 0xE7) == 0xC4;
        };
        const uint32_t a = to & 0xFFFF;
        return (a >= 3 && is_call(to - 3, false)) || (a >= 1 && is_call(to - 1, true));
    }
    uint8_t opcode_at(Loc l) const {
        size_t size = 0;
        const uint32_t a = l & 0xFFFF;
        return a >= 0x8000 ? machine_peek(m, static_cast<uint16_t>(a)) : machine_rom(m, &size)[index(l)];
    }

    // ----- Memory over time -----

    /// A number for each byte of RAM. None for what is not plain memory.
    optional<uint32_t> cell(uint16_t a, int ram_bank, int wram_bank) const {
        if (a >= 0xE000 && a < 0xFE00) a = static_cast<uint16_t>(a - 0x2000);
        if (a >= 0xC000 && a < 0xE000) return a < 0xD000 ? a - 0xC000 : (a & 0xFFF) + 0x1000u * static_cast<uint32_t>(std::max(wram_bank, 1));
        if (a >= 0xFF80 && a < 0xFFFF) return 0x10000u + a - 0xFF80;
        size_t size = 0;
        if (a >= 0xA000 && a < 0xC000 && machine_sram(m, &size) && size && ram_bank < 8) {
            return 0x20000u + (0x2000u * static_cast<uint32_t>(ram_bank) + (a & 0x1FFF)) % static_cast<uint32_t>(size);
        }
        return std::nullopt;
    }
    uint8_t content(uint32_t c) const {
        size_t size = 0;
        if (c >= 0x20000) return machine_sram(m, &size)[c - 0x20000];
        return c >= 0x10000 ? machine_hram(m)[c - 0x10000] : machine_wram(m, &size)[c];
    }
    uint8_t before(uint32_t c) const {
        return c >= 0x20000 ? sram0[c - 0x20000] : c >= 0x10000 ? hram0[c - 0x10000] : wram0[c];
    }
    /// What a cell held just before instruction `time`.
    uint8_t held(uint32_t c, uint32_t time) const {
        const auto it = cells.find(c);
        if (it == cells.end()) return before(c);
        const auto& all = it->second;
        const auto x = std::upper_bound(all.begin(), all.end(), time, [](uint32_t v, const Change& ch) { return v < ch.time; });
        return x == all.begin() ? before(c) : std::prev(x)->value;
    }

    /// Who wrote the byte of RAM that this instruction has read.
    const Change* writer() const {
        const Moment& x = moment(t);
        const auto c = x.has_read ? cell(x.read_at, x.r.ram_bank, x.r.wram_bank) : std::nullopt;
        const auto it = c ? cells.find(*c) : cells.end();
        return it == cells.end() || it->second.empty() ? nullptr : &it->second.back();
    }
    /// The listing says that it assumes a store at an unknown or estimated address
    /// does not hit a known cell. This is where that was not so.
    bool against_assumption(const Change* w) const {
        if (!w || w->time <= here->since) return false;
        const auto line = list.lines.find(w->by);
        return line != list.lines.end() && line->second.pointer && (line->second.any_address || line->second.estimated);
    }

    // ----- Values of expressions -----

    using Value = optional<uint32_t>;

    /// The frame of the routine that a line belongs to.
    const Frame* here = nullptr;

    Value when(const Ex& e) const {
        switch (e.when) {
            case When::PowerUp: return 1;
            case When::In: {
                if (!e.loc) return here->since;
                for (size_t i = frames.size(); i-- > 0;) {
                    if (frames[i].entry == *e.loc) return frames[i].since;
                }
                return std::nullopt;
            }
            default: break;
        }
        const uint32_t time = (e.when == When::After ? returned : last)[index(*e.loc)];
        if (time < here->since) return std::nullopt;
        return e.when == When::Long ? time + 1 : time;
    }

    Value reg(uint32_t r, uint32_t time) const {
        if (!remembered(time)) return std::nullopt;
        const Moment& x = moment(time);
        switch (r) {
            case A: return x.r.a; case B: return x.r.b; case C: return x.r.c; case D: return x.r.d;
            case RE: return x.r.e; case H: return x.r.h; case L: return x.r.l;
            case ZF: return x.r.f >> 7 & 1; case NF: return x.r.f >> 6 & 1;
            case HF: return x.r.f >> 5 & 1; case CF: return x.r.f >> 4 & 1;
            case SP: return x.r.sp;
            case ROMBANK: return x.r.rom_bank & 0xFF;
            default: return std::nullopt;
        }
    }

    /// The byte at an address just before (or while) instruction `time` ran.
    Value byte(uint16_t a, int bank, uint32_t time) const {
        if (!remembered(time)) return std::nullopt;
        const Moment& x = moment(time);
        if ((x.has_read) && x.read_at == a) return x.read;
        size_t size = 0;
        const uint8_t* rom = machine_rom(m, &size);
        if (a < 0x4000) return rom[a];
        if (a < 0x8000) return rom[(x.r.rom_bank * 0x4000u + (a & 0x3FFF)) % size];
        const auto c = cell(a, bank >= 0 && a < 0xC000 ? bank : x.r.ram_bank, bank >= 0 && a >= 0xC000 ? bank : x.r.wram_bank);
        if (!c) return std::nullopt;
        return held(*c, time);
    }

    Value eval(const Ex& e, bool wide) const {
        const auto kid = [&](size_t n, bool w) { return eval(*e.kids[n], w); };
        switch (e.kind) {
            case Kind::Unknown: return std::nullopt;
            case Kind::Const: return e.value;
            case Kind::Reg: {
                // An interrupt can come right before the first instruction. Its
                // return address is not part of what the routine sees.
                if (e.value == SP && e.when == When::In) {
                    const Frame* f = e.loc ? nullptr : here;
                    for (size_t i = frames.size(); e.loc && !f && i-- > 0;) {
                        if (frames[i].entry == *e.loc) f = &frames[i];
                    }
                    if (f && f->slot < 0x10000) return f->slot;
                }
                const Value time = when(e);
                return time ? reg(e.value, *time) : std::nullopt;
            }
            case Kind::Pair: {
                const Value time = when(e);
                if (!time || !remembered(*time)) return std::nullopt;
                const Registers& r = moment(*time).r;
                return e.value == 0 ? r.b << 8 | r.c : e.value == 1 ? r.d << 8 | r.e : r.h << 8 | r.l;
            }
            case Kind::Cell: {
                const Value a = kid(0, true), time = when(e);
                return a && time ? byte(static_cast<uint16_t>(*a), e.bank, *time) : std::nullopt;
            }
            case Kind::WordAt: {
                const Value a = kid(0, true), time = when(e);
                if (!a || !time) return std::nullopt;
                const Value lo = byte(static_cast<uint16_t>(*a), -1, *time), hi = byte(static_cast<uint16_t>(*a + 1), -1, *time);
                return lo && hi ? Value(*hi << 8 | *lo) : std::nullopt;
            }
            default: break;
        }
        if (e.kind == Kind::Add || e.kind == Kind::Sub || e.kind == Kind::Twice) {
            wide = wide || is_wide(e);
            const Value a = kid(0, wide), b = e.kind == Kind::Twice ? a : kid(1, wide);
            if (!a || !b) return std::nullopt;
            return (e.kind == Kind::Sub ? *a - *b : *a + *b) & (wide ? 0xFFFF : 0xFF);
        }
        const bool pairs = std::any_of(e.kids.begin(), e.kids.end(), [](const E& k) { return is_wide(*k); });
        const bool operands_wide = e.kind == Kind::Hi || e.kind == Kind::Lo || pairs;
        std::array<uint32_t, 4> v{};
        for (size_t n = 0; n < e.kids.size() && n < v.size(); n++) {
            const Value x = kid(n, operands_wide && e.kind != Kind::Word);
            if (!x) return std::nullopt;
            v[n] = *x;
        }
        const uint32_t a = v[0], b = v[1], c = v[2];
        switch (e.kind) {
            case Kind::Word: return (a << 8 | b) & 0xFFFF;
            case Kind::And: return a & b;
            case Kind::Or: return a | b;
            case Kind::Xor: return a ^ b;
            case Kind::Shl: return a << 1 & 0xFF;
            case Kind::Shr: return a >> 1;
            case Kind::Sra: return a >> 1 | (a & 0x80);
            case Kind::Bit: return a >> e.value & 1;
            case Kind::Is: return a == b;
            case Kind::Isnt: return a != b;
            case Kind::Less: return a < b;
            case Kind::NotLess: return a >= b;
            case Kind::No: return a ^ 1;
            case Kind::Hi: return a >> 8;
            case Kind::Lo: return a & 0xFF;
            case Kind::Not: return ~a & 0xFF;
            case Kind::Swap: return (a << 4 | a >> 4) & 0xFF;
            case Kind::Rlc: return (a << 1 | a >> 7) & 0xFF;
            case Kind::Rrc: return (a >> 1 | a << 7) & 0xFF;
            case Kind::Rl: return (a << 1 | b) & 0xFF;
            case Kind::Rr: return a >> 1 | b << 7;
            case Kind::Flags: return a << 6 | b << 4;
            case Kind::Two: return a << 1 | b;
            case Kind::Carry: return a + b + c > (pairs ? 0xFFFFu : 0xFFu);
            case Kind::Half: return pairs ? (a & 0xFFF) + (b & 0xFFF) > 0xFFF : (a & 15) + (b & 15) + c > 15;
            case Kind::Borrow: return a < b + c;
            case Kind::HalfBorrow: return (a & 15) < (b & 15) + c;
            case Kind::Daa: case Kind::DaaCarry: {
                const bool n = b >> 6 & 1, h = b >> 5 & 1, carry = b >> 4 & 1;
                const bool out = carry || (!n && a > 0x99);
                uint32_t fix = out ? 0x60 : 0;
                if (h || (!n && (a & 15) > 9)) fix += 6;
                return e.kind == Kind::DaaCarry ? out : (n ? a - fix : a + fix) & 0xFF;
            }
            default: return std::nullopt;
        }
    }

    // ----- What happens -----

    void step(uint16_t at_pc, uint8_t opcode);
    void interrupt(uint16_t from, uint16_t handler);
    /// WATCH=bb:aaaa: who wrote what this instruction reads, for looking into a fault.
    optional<Loc> watched = std::getenv("WATCH") ? optional(read_loc(std::getenv("WATCH"))) : std::nullopt;
    std::map<std::tuple<string, uint16_t, uint8_t>, uint64_t> sources;
    /// The instruction is done and the CPU is at `next`.
    void finish(uint16_t next, bool by_interrupt);
    void check(Line& line, const Registers& after, bool taken, Loc next, uint32_t sp_after);
    const Frame* owner(const Line& line) const;
    void leave() {
        Frame gone = std::move(frames.back());
        frames.pop_back();
        Frame& up = frames.back();
        // What a routine walked inside its caller did belongs to the caller, unless
        // the same routine is still running further up.
        const bool nested = std::any_of(frames.begin(), frames.end(), [&](const Frame& f) { return f.entry == gone.entry; });
        for (size_t i = gone.undo.size(); i-- > 0;) {
            const auto [n, old] = gone.undo[i];
            uint32_t& now = n & RETURNED ? returned[n & ~RETURNED] : last[n];
            if ((gone.inlined && !nested) || (gone.dropped != 0 && now >= gone.dropped)) {
                if (old < up.since) up.undo.push_back(gone.undo[i]);
            } else {
                now = old;
            }
        }
    }
    /// A program that switches between stacks leaves routines behind that never
    /// return. They are gone when something else is where their return address was.
    void forget_overwritten(uint32_t slot) {
        if (frames.size() < 64) return;
        for (size_t i = frames.size() - 1; i-- > 1;) {
            if (frames[i].slot != slot) continue;
            auto& up = frames[i + 1].undo;
            up.insert(up.begin(), frames[i].undo.begin(), frames[i].undo.end());
            frames.erase(frames.begin() + static_cast<ptrdiff_t>(i));
        }
    }
    void note(std::vector<uint32_t>& list_of, size_t n, uint32_t time, uint32_t mark) {
        Frame& f = frames.back();
        if (list_of[n] < f.since) f.undo.emplace_back(static_cast<uint32_t>(n) | mark, list_of[n]);
        list_of[n] = time;
    }
};

const Player::Frame* Player::owner(const Line& line) const {
    const auto scope = list.scopes.find(line.scope);
    if (scope == list.scopes.end()) return nullptr;
    const Routine& routine = list.routines.at(scope->second.routine);
    size_t i = frames.size() - 1;
    for (const Loc site : scope->second.inlined_at) {
        if (i == 0 || !frames[i].inlined || frames[i].site != site) return nullptr;
        i--;
    }
    const Frame& f = frames[i];
    if (f.entry != routine.entry || f.inlined) return nullptr;
    if (i != 0 && routine.kind == "Routine" && !routine.called_from.empty() && !routine.called_from.contains(f.site)) return nullptr;
    return &f;
}

void Player::step(uint16_t at_pc, uint8_t opcode) {
    if (t == 0) {
        size_t size = 0;
        const uint8_t* p = machine_wram(m, &size);
        wram0.assign(p, p + size);
        p = machine_sram(m, &size);
        if (p) sram0.assign(p, p + size);
        std::copy_n(machine_hram(m), hram0.size(), hram0.begin());
        reads.clear();
        writes.clear();
    } else {
        // The CPU has read the new instruction already.
        if (!reads.empty() && reads.back().at == at_pc) reads.pop_back();
        if (!finished) finish(at_pc, false);
    }
    t++;
    finished = false;
    pc = at_pc;
    op = opcode;
    Moment& now = past[t % PAST];
    machine_registers(m, &now.r);
    now.has_read = false;
    reads.clear();
    writes.clear();
    const Loc l = loc_of(pc, now.r.rom_bank);
    note(last, index(l), t, 0);
    const auto line = list.lines.find(l);
    if (line == list.lines.end()) {
        Stray& x = unlisted[l];
        if (x.times++ == 0) x.from = previous, x.first = t;
    } else {
        Line& x = line->second;
        if (x.runs++ == 0) {
            seen.insert(l);
            const auto scope = list.scopes.find(x.scope);
            if (scope != list.scopes.end() && !scope->second.possible) impossible.insert(l);
            if (scope != list.scopes.end() && scope->second.guess) guessed.insert(l);
        }
        if (pc >= 0x8000) {
            x.other = false;
            for (size_t i = 0; i < (x.computed ? 1 : x.bytes.size()); i++) {
                if (machine_peek(m, static_cast<uint16_t>(pc + i)) != x.bytes[i]) {
                    x.changed++;
                    x.other = true;
                    break;
                }
            }
        }
    }
    previous = l;
}

void Player::interrupt(uint16_t from, uint16_t handler) {
    if (t == 0) return;
    if (!reads.empty() && reads.back().at == from) reads.pop_back();
    if (!finished) finish(from, true);
    Registers r;
    machine_registers(m, &r);
    forget_overwritten(r.sp);
    // A second interrupt can come before the first instruction of a handler.
    frames.push_back({at(0, handler), t + 1, r.sp, 0, false, r.sp, {}});
}

void Player::finish(uint16_t next, bool by_interrupt) {
    finished = true;
    Moment& was = past[t % PAST];
    // What it read as data comes after its own bytes.
    if (reads.size() >= static_cast<size_t>(length(op))) {
        was.has_read = true;
        was.read_at = reads.back().at;
        was.read = reads.back().value;
    }
    Registers after;
    machine_registers(m, &after);
    if (by_interrupt) after.sp = static_cast<uint16_t>(after.sp + 2);
    // The next moment, for expressions that mean "after this instruction".
    past[(t + 1) % PAST] = {after, 0, 0, false};
    const auto condition = [&] {
        const bool z = was.r.f & 0x80, c = was.r.f & 0x10;
        const int k = op >> 3 & 3;
        return k == 0 ? !z : k == 1 ? z : k == 2 ? !c : c;
    };
    const bool jr = (op & 0xE7) == 0x20;
    const bool maybe = jr || (op & 0xE7) == 0xC2 || (op & 0xE7) == 0xC4 || (op & 0xE7) == 0xC0;
    const bool taken = !maybe || condition();
    const Loc l = loc_of(pc, was.r.rom_bank);
    const Loc to = loc_of(next, after.rom_bank);
    if (watched && l == *watched && was.has_read) {
        const Change* w = writer();
        sources[{w ? show(w->by) : "nobody", was.read_at, was.read}]++;
    }
    const auto line = list.lines.find(l);
    if (line != list.lines.end() && !line->second.other) check(line->second, after, taken, to, after.sp);
    for (const Access& w : writes) {
        if (const auto c = cell(w.at, after.ram_bank, after.wram_bank)) {
            auto& all = cells[*c];
            const uint8_t v = content(*c);
            if (!all.empty() && all.back().time == t + 1) all.back().value = v;
            else all.push_back({t + 1, v, l});
        }
    }
    const bool call = op == 0xCD || (op & 0xC7) == 0xC7 || ((op & 0xE7) == 0xC4 && taken);
    const bool ret = op == 0xC9 || op == 0xD9 || ((op & 0xE7) == 0xC0 && taken);
    if (op == 0x31 || op == 0xF9) frames.back().sp = after.sp <= frames.back().slot ? frames.back().slot : 0x10000;
    if (call) {
        while (frames.size() > 1 && frames.back().sp <= after.sp) leave();
        forget_overwritten(after.sp);
        frames.push_back({to, t + 1, after.sp, l, list.inlining.contains(l), after.sp, {}});
    } else if (ret) {
        const uint32_t stack = was.r.sp;
        bool normal = false;
        while (frames.size() > 1 && frames.back().sp <= stack) {
            const Frame& f = frames.back();
            const bool own = f.sp == stack;
            const Loc site = f.site;
            const uint32_t behind = (site & 0xFFFF) + (own && site ? length(opcode_at(site)) : 0);
            leave();
            if (own && site && behind == next) {
                note(returned, index(site), t + 1, RETURNED);
                normal = true;
            } else if (own && !site) {
                normal = true;
            }
        }
        if (!normal && line != list.lines.end() && !line->second.jump) {
            strange_returns++;
            strange.emplace(l, show(to));
        }
    }
    if (!call && !ret) {
        Frame& f = frames.back();
        if (after.sp <= f.sp) f.dropped = 0;
        else if (f.dropped == 0) f.dropped = t + 1;
    }
    // A jump table leads to a routine that returns to the caller of this one.
    if (!call && taken && list.passes_on.contains({l, to})) {
        frames.push_back({to, t + 1, after.sp, l, list.inlining.contains(l), after.sp, {}});
    }
}

void Player::check(Line& line, const Registers& after, bool taken, Loc next, uint32_t sp_after) {
    const Registers& was = moment(t).r;
    // Addresses and targets hold for every copy of the code.
    if (line.pointer) {
        const int z = op & 7, y = op >> 3 & 7;
        optional<uint16_t> used;
        const auto word = [](uint8_t h, uint8_t l) { return static_cast<uint16_t>(h << 8 | l); };
        if (op == 0x02 || op == 0x0A) used = word(was.b, was.c);
        else if (op == 0x12 || op == 0x1A) used = word(was.d, was.e);
        else if (op == 0x22 || op == 0x2A || op == 0x32 || op == 0x3A || (op >= 0x34 && op <= 0x36)) used = word(was.h, was.l);
        else if (op != 0x76 && op >= 0x40 && op < 0xC0 && (z == 6 || (op < 0x80 && y == 6))) used = word(was.h, was.l);
        else if (op == 0xCB) used = word(was.h, was.l);
        else if (op == 0xE2 || op == 0xF2) used = static_cast<uint16_t>(0xFF00 | was.c);
        if (used) {
            const bool in = std::any_of(line.reach.begin(), line.reach.end(), [&](const auto& r) { return r.first <= *used && *used <= r.second; });
            if (in) line.addresses.right++;
            else if (line.any_address) line.addresses.open++;
            else if (line.addresses.wrong++ == 0) {
                char text[80];
                std::snprintf(text, sizeof text, "used $%04X at step %u", *used, t);
                line.address_example = text;
                line.address_first = t;
            }
        }
    }
    // The same `ret` can also simply return, in another copy or from a task switch.
    const bool is_ret = (op & 0xE7) == 0xC0 || op == 0xC9 || op == 0xD9;
    const bool from_interrupt = std::any_of(frames.begin(), frames.end(), [&](const Frame& f) { return f.sp == was.sp && f.site == 0; });
    // The listing also works out where a `jp` or `call` leads if the bank is unknown, or if
    // the operand is in RAM and computed.
    const bool direct = op == 0xC3 || op == 0xCD || (op & 0xE7) == 0xC2 || (op & 0xE7) == 0xC4;
    if (line.jump && taken && (op == 0xE9 || direct || (is_ret && !comes_back(next) && !from_interrupt))) {
        line.went[next]++;
        if (line.targets.contains(next)) line.jumps.right++;
        else if (line.unresolved || line.returns) line.jumps.open++;
        else if (line.jumps.wrong++ == 0) {
            line.jump_example = "went to " + show(next) + " at step " + std::to_string(t);
            line.jump_first = t;
        }
    }
    if (line.claims.empty()) return;
    here = owner(line);
    if (!here) {
        if (line.elsewhere++ == 0) {
            string& text = not_here[line.loc];
            for (const Frame& f : frames) text += show(f.entry) + (f.inlined ? "(inlined)" : "") + " from " + show(f.site) + ", ";
        }
        return;
    }
    for (Claim& c : line.claims) {
        // A loop that ran thousands of times is looked at now and then.
        if (c.tally.total() > 4096 && (line.runs & 15)) continue;
        Value said = c.number, is;
        const bool wide = c.reg >= 100 || c.reg == SP;
        if (c.always || c.never) said = c.always;
        const Value computed = c.value ? eval(*c.value, wide) : said;
        bool ok = true;
        if (c.what == Claim::Taken) {
            is = taken;
        } else if (c.target) {
            const Value a = eval(*c.target->kids[0], true);
            if (a) {
                // Some RAM can be used at more than one address.
                const auto its = [&](uint32_t at) { return cell(static_cast<uint16_t>(at), was.ram_bank, was.wram_bank); };
                for (const Access& w : writes) {
                    if (w.at == *a || (its(*a) && its(w.at) == its(*a))) is = w.value;
                }
                if (!is) ok = false;  // something else was written to
            }
        } else if (c.reg >= 100) {
            is = c.reg == 100 ? after.b << 8 | after.c : c.reg == 101 ? after.d << 8 | after.e : after.h << 8 | after.l;
        } else {
            switch (c.reg) {
                case A: is = after.a; break;
                case B: is = after.b; break;
                case C: is = after.c; break;
                case D: is = after.d; break;
                case RE: is = after.e; break;
                case H: is = after.h; break;
                case L: is = after.l; break;
                case SP: is = sp_after; break;
                case ROMBANK: {
                    // The register can hold more than the cartridge has banks.
                    is = after.rom_bank;
                    if (computed && *computed % banks == *is) is = computed;
                    if (computed && *computed == 0 && *is == 1) is = computed;
                    break;
                }
                default: break;
            }
        }
        if (ok && (!is || (!computed && !said))) {
            c.tally.open++;
            continue;
        }
        ok = ok && (!computed || *computed == *is) && (!said || *said == *is);
        if (ok) {
            c.tally.right++;
        } else if (line.differs || (c.value && names_copy(*c.value))) {
            c.tally.open++;
        } else if (here->misled || against_assumption(writer())) {
            // What this routine computes from it is wrong as well.
            here->misled = true;
            c.tally.assumed++;
        } else if (c.tally.wrong++ == 0) {
            char text[120];
            std::snprintf(text, sizeof text, "was %s%X, the listing gives %s%X, at step %u", is ? "$" : "nothing written ", is.value_or(0),
                          computed ? "$" : "nothing ", computed.value_or(said.value_or(0)), t);
            c.example = text;
            if (const Change* w = writer()) c.example += ", written by " + show(w->by) + " at step " + std::to_string(w->time - 1);
            c.first = t;
        }
    }
}

void Player::report(const string& name) const {
    uint64_t rom = 0, ram = 0, rom_missed = 0;
    for (const Loc l : seen) ((l & 0xFFFF) < 0x8000 ? rom : ram)++;
    for (const auto& [l, x] : unlisted) rom_missed += (l & 0xFFFF) < 0x8000;
    std::printf("%s: %u instructions, %.0f s of play, %zu places\n", name.c_str(), t, seconds, seen.size() + unlisted.size());
    std::printf("  in the listing: %llu of %llu in ROM, %llu of %llu in RAM; %zu only by a guess, %zu called impossible\n",
                (unsigned long long)rom, (unsigned long long)(rom + rom_missed), (unsigned long long)ram,
                (unsigned long long)(ram + unlisted.size() - rom_missed), guessed.size(), impossible.size());
    struct Sum {
        uint64_t right = 0, wrong = 0, open = 0, assumed = 0, times = 0, wrong_times = 0;
        void add(const Tally& x) {
            if (x.total() == 0) return;
            (x.wrong ? wrong : x.assumed ? assumed : x.right ? right : open)++;
            times += x.right + x.wrong;
            wrong_times += x.wrong;
        }
        void print(const char* what) const {
            std::printf("  %-10s %6llu right, %4llu wrong, %5llu open; %llu checks, %llu failed\n", what, (unsigned long long)right,
                        (unsigned long long)wrong, (unsigned long long)open, (unsigned long long)times, (unsigned long long)wrong_times);
        }
    } values, branches, addresses, jumps;
    uint64_t elsewhere = 0, changed = 0, estimated = 0, assumed_times = 0;
    // Where jumps really went. A list that is called complete must have all of it.
    struct Lists {
        size_t jumps = 0, targets = 0, missing = 0;
    } complete, others;
    std::vector<string> escaped, all_targets;
    std::vector<std::tuple<uint32_t, Loc, string>> faults;
    for (const auto& [l, line] : list.lines) {
        if (line.runs == 0) continue;
        for (const Claim& c : line.claims) {
            (c.what == Claim::Taken ? branches : values).add(c.tally);
            assumed_times += c.tally.assumed;
            if (c.tally.wrong) {
                faults.emplace_back(c.first, l, line.code + "  |  " + c.text + "  |  " + c.example + ", " + std::to_string(c.tally.wrong) + " of " +
                                           std::to_string(c.tally.right + c.tally.wrong) + " times");
            }
        }
        addresses.add(line.addresses);
        estimated += line.addresses.right && line.estimated;
        if (line.addresses.wrong) faults.emplace_back(line.address_first, l, line.code + "  |  address  |  " + line.address_example + ", " + std::to_string(line.addresses.wrong) + " times");
        jumps.add(line.jumps);
        if (!line.went.empty()) {
            const bool open = line.unresolved || line.returns;
            Lists& x = open ? others : complete;
            x.jumps++;
            for (const auto& [to, times] : line.went) {
                const bool listed = line.targets.contains(to);
                x.targets++;
                x.missing += !listed;
                const string text = show(l) + " went to " + show(to) + ", " + std::to_string(times) + " times";
                if (!listed && !open) escaped.push_back(text);
                all_targets.push_back(text + (listed ? ", listed" : ", not listed") + (open ? "" : ", in a complete list"));
            }
        }
        if (line.jumps.wrong) faults.emplace_back(line.jump_first, l, line.code + "  |  target  |  " + line.jump_example + ", " + std::to_string(line.jumps.wrong) + " times");
        elsewhere += line.elsewhere == line.runs;
        changed += line.changed != 0;
    }
    values.print("values");
    branches.print("branches");
    addresses.print("addresses");
    jumps.print("jumps");
    std::printf("  lists called complete: %zu jumps ran, %zu targets, %zu of them missing; other jumps: %zu ran, %zu targets, %zu not listed\n",
                complete.jumps, complete.targets, complete.missing, others.jumps, others.targets, others.missing);
    if (assumed_times) {
        std::printf("  misled by a store whose address the listing does not know: %llu values, %llu branches; %llu times\n",
                    (unsigned long long)values.assumed, (unsigned long long)branches.assumed, (unsigned long long)assumed_times);
    }
    std::printf("  not compared: %llu lines that only ran in another copy; notes that were cut short %zu, not readable %zu (whole listing)\n",
                (unsigned long long)elsewhere, list.cut, list.unread);
    std::printf("  addresses that are an estimate: %llu; RAM code that was something else: %llu; returns to an unexpected place: %zu\n",
                (unsigned long long)estimated, (unsigned long long)changed, strange.size());
    for (const auto& [x, times] : sources) {
        std::printf("  WATCH %s wrote $%02X to $%04X, read %llu times\n", std::get<0>(x).c_str(), std::get<2>(x), std::get<1>(x), (unsigned long long)times);
    }
    std::sort(faults.begin(), faults.end());
    const size_t max = std::getenv("ALL") ? SIZE_MAX : 25;
    for (size_t i = 0; i < std::min(faults.size(), max); i++) std::printf("  WRONG %s %s\n", show(std::get<1>(faults[i])).c_str(), std::get<2>(faults[i]).c_str());
    if (faults.size() > max) std::printf("  and %zu more\n", faults.size() - max);
    // Where execution left the listing, the first time first.
    std::vector<std::pair<Loc, Stray>> strays;
    for (const auto& x : unlisted) {
        if (list.lines.contains(x.second.from)) strays.push_back(x);
    }
    std::sort(strays.begin(), strays.end(), [](const auto& x, const auto& y) { return x.second.first < y.second.first; });
    for (size_t i = 0; i < std::min(strays.size(), max); i++) {
        const auto& [l, x] = strays[i];
        std::printf("  MISSING %s, reached from %s at step %u, %llu times\n", show(l).c_str(), show(x.from).c_str(), x.first, (unsigned long long)x.times);
    }
    if (strays.size() > max) std::printf("  and %zu more\n", strays.size() - max);
    for (const string& x : escaped) std::printf("  INCOMPLETE %s\n", x.c_str());
    if (std::getenv("JUMPS")) {
        for (const string& x : all_targets) std::printf("  JUMP %s\n", x.c_str());
    }
    size_t shown = 0;
    for (const Loc l : impossible) {
        if (shown++ < 8) std::printf("  IMPOSSIBLE %s was run\n", show(l).c_str());
    }
    if (std::getenv("ELSEWHERE")) {
        for (const auto& [l, x] : not_here) std::printf("  ELSEWHERE %s %s\n", show(l).c_str(), x.c_str());
    }
    shown = 0;
    for (const auto& [l, x] : strange) {
        if (shown++ < 8) std::printf("  RETURN %s went to %s\n", show(l).c_str(), x.c_str());
    }
    for (const auto& [text, n] : list.unread_examples) std::printf("  UNREAD %s\n", text.c_str());
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 5) {
        std::fprintf(stderr, "Usage: play <rebuilt.gb> <game.asm> <game.json> <boot rom> [million instructions] [seed] [pictures]\n");
        return 2;
    }
    try {
        Listing list;
        list.read_text(argv[2]);
        list.read_json(argv[3]);
        list.read_ram(string(argv[1]) + ".ram");
        std::ifstream boot(argv[4], std::ios::binary | std::ios::ate);
        const bool color = boot.tellg() > 256;
        Player player(list, argv[1], argv[4], color, (argc > 5 ? std::strtoull(argv[5], nullptr, 10) : 20) * 1'000'000);
        player.play(argc > 6 ? static_cast<uint32_t>(std::atoi(argv[6])) : 1, argc > 7 ? argv[7] : "");
        string name = argv[2];
        name = name.substr(name.find_last_of("/\\") + 1);
        player.report(name.substr(0, name.find('.')));
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
}
