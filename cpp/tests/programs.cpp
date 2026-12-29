// Analyze the small programs in `tests/roms` and compare the results with what
// their sources say must happen. Locations are looked up by label.

#include "check.hpp"

#include "analysis.hpp"
#include "output.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <format>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>

using namespace gblanes;

namespace {

std::ifstream open(const std::string& name) {
    std::ifstream in(std::string(GBLANES_ROMS) + "/" + name, std::ios::binary);
    check(in.is_open(), "cannot open " + name);
    return in;
}

std::vector<std::string> lines(const std::string& text) {
    std::istringstream in(text);
    std::vector<std::string> out;
    for (std::string l; std::getline(in, l);) out.push_back(l);
    return out;
}

/// A listing with addresses where it has names for cells: `[$C0A0]` for `[g_C0A0]`, `[LCDC]` for `[rLCDC]`.
std::string with_addresses(const std::string& text) {
    std::string out;
    const auto starts = [&](size_t at, const char* what) { return text.compare(at, std::strlen(what), what) == 0; };
    for (size_t i = 0; i < text.size(); i++) {
        const bool cell = i > 0 && !std::isalnum(static_cast<unsigned char>(text[i - 1])) && starts(i, "g_");
        if (cell) i++;
        const bool hardware = i > 0 && text[i - 1] == '[' && text[i] == 'r' && std::isupper(static_cast<unsigned char>(text[i + 1]));
        if (!hardware) out += cell ? '$' : text[i];
    }
    return out;
}

struct Result {
    /// `text` is the listing with addresses, so that a test does not depend on which cells have a
    /// name. `named` is what is really written.
    std::string text, json, named;
    std::map<std::string, std::string> labels;

    const std::string& at(const std::string& label) const { return labels.at(label); }

    /// Whether the code at a label was found.
    bool reached(const std::string& label) const {
        const std::string at = "; " + this->at(label);
        for (const std::string& l : lines(text)) {
            const size_t pos = l.find(at);
            if (!l.starts_with("    ") || pos == std::string::npos) continue;
            const size_t end = pos + at.size();
            if (l[pos - 1] == ' ' && (end == l.size() || l.substr(end, 2) == "  ")) return true;
        }
        return false;
    }

    void has(const std::string& wanted) const {
        check(text.find(wanted) != std::string::npos, "'" + wanted + "' not found in:\n" + text);
    }
    void has_named(const std::string& wanted) const {
        check(named.find(wanted) != std::string::npos, "'" + wanted + "' not found in:\n" + named);
    }
    void json_has(const std::string& wanted) const {
        check(json.find(wanted) != std::string::npos, "'" + wanted + "' not found in:\n" + json);
    }

    void only_reached(const std::vector<std::string>& yes, const std::vector<std::string>& no) const {
        for (const auto& l : yes) check(reached(l), l + " was not found:\n" + text);
        for (const auto& l : no) check(!reached(l), l + " should not be reachable:\n" + text);
    }
};

Rom load(const std::string& name) {
    std::ifstream rom = open(name + ".gb");
    return Rom({std::istreambuf_iterator<char>(rom), std::istreambuf_iterator<char>()});
}

Result analyze(const std::string& name, const Options& options = {}) {
    Analyzer a(load(name), options);
    a.run_passes();
    const Report report(a);
    std::ostringstream text, json;
    report.disassembly(text);
    report.json(json);
    Result r{with_addresses(text.str()), json.str(), text.str(), {}};
    std::ifstream symbols = open(name + ".sym");
    std::string at, label;
    for (std::string l; std::getline(symbols, l);) {
        if (l.starts_with(';') || !(std::istringstream(l) >> at >> label)) continue;
        for (char& c : at) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        r.labels[label] = at;
    }
    return r;
}

void paths_that_disagree_get_a_symbol() {
    const Result r = analyze("merge");
    const std::string join = r.at("Start.join"), spin = r.at("Start.spin");
    r.has("; B@" + join + " = $01 | $02");
    r.has("[$C000] = B@" + join);
    // C is 7 on both paths, so it stays a plain value.
    r.has("[$C001] = $07");
    r.has(std::format("; B@{0} = B@{0} + $01 | B@{1}", spin, join));
    r.json_has("\"at\":\"" + spin + "\"");  // the loop
    // The branch lane carries its condition.
    r.json_has("\"condition\":\"[LY]@00:0150 == $90\"");
    r.json_has("\"incomplete\":null");
}

void cells_nobody_reads_get_a_symbol() {
    const Result r = analyze("unread");
    r.has("symbols that are not used directly: [$C010-$C012]");
    r.json_has("\"[$C010-$C012]\":[");
    // Both paths leave the same here.
    check(r.text.find("not used directly: [$C020]") == std::string::npos, "[$C020] is no symbol");
    check(r.json.find("\"[$C020]\":[") == std::string::npos, "[$C020] is no symbol");
}

void pointers_are_evaluated_in_their_scope() {
    const Result r = analyze("pointers");
    // A loop in a loop.
    r.has("= $00, at $C400-$C7FF");
    // An address from two callers, and what it leaves of a cell known before.
    r.has("; " + r.at("StoreAt") + "  [HL_in@" + r.at("Store") + "] = [DIV]@" + r.at("Store") + ", at $C900 $CA00");
    check(r.text.find("[$CB00] = $11") == std::string::npos, "[$C900] was overwritten through a pointer");
    // Returning behind a text, and with a return address that a pointer could hit.
    r.only_reached({"After1", "After2", "Handler0", "Handler1", "Back"}, {"Text1", "Text2"});
    r.has("2 indirect jumps: 2 proven");
    r.has("0 estimated, 0 unknown");
    r.json_has("\"leads_to\":[\"$C900\",\"$CA00\"],\"estimated\":false,\"unknown\":false");
}

void checks_limit_values_from_memory() {
    const Result r = analyze("bounds");
    r.only_reached({"One", "Two", "Three"}, {"Wrong"});
    r.has("1 indirect jumps: 1 proven");
    // Three entries of two bytes.
    const std::string note = "; " + r.at("Entry");
    const size_t line = r.text.find(note);
    check(line != std::string::npos, "Entry was not found");
    const std::string rest = r.text.substr(line, r.text.find('\n', line) - line);
    check(rest.find("at $") != std::string::npos && rest.find("more") == std::string::npos, "the table is not limited: " + rest);
}

void return_addresses_can_be_pushed_by_hand() {
    const Result r = analyze("byhand");
    r.only_reached({"One", "Far.back", "AfterFar", "Zero", "Next", "Run.next", "AfterRun", "Hook"}, {});
    r.has("0 unresolved");
}

void little_memory_changes_nothing() {
    std::vector<Result> before;
    const std::vector<std::string> names = {"merge", "hram", "tables", "pointers"};
    for (const std::string& name : names) before.push_back(analyze(name));
    Scratch::limit_memory(1);
    for (size_t i = 0; i < names.size(); i++) {
        const Result now = analyze(names[i]);
        check(now.text == before[i].text && now.json == before[i].json, names[i] + " is different with little memory");
    }
    Scratch::limit_memory(0);
}

void each_caller_gets_its_own_result() {
    const Result r = analyze("calls");
    r.has("[$C000] = $03 + $05 (= $08)");
    r.has("[$C001] = $0A + $05 (= $0F)");
    r.has("[$C002] = [DIV]@00:0163 + $05");
    r.has("; 00:0170  A = A_in + $05");
    r.has("; takes   A = $03 | $0A | [DIV]@00:0163");
}

void copied_code_is_followed() {
    const Result r = analyze("hram");
    r.has("loop: runs 8192 times");
    r.has("Sub_RAM_FF80:");
    r.has("[DMA] = $C1");
    r.has("[$C200] = [$0195]@00:018A (= $33)");  // copied by a helper with known arguments
    r.has("[$C201] = $00");  // cleared by the first loop
}

void later_passes_find_later_states() {
    const Result r = analyze("states");
    r.only_reached({"State0", "State1", "State2"}, {"Unused"});
    r.has("1 indirect jumps: 1 proven");
}

void conditions_limit_jump_tables() {
    analyze("tables").only_reached({"T1a", "T1b", "T1c", "T2a", "T2b", "T3a", "T3b", "T3c"}, {"T1bad", "T2bad"});
}

void banks_are_tracked() {
    const Result r = analyze("banks");
    r.only_reached({"One", "Two", "Three", "FarCall.back"}, {});
    r.has("[$C000] = $03");
    r.has("[$C001] = $01");
}

/// Code in bank 0 that runs at $4000 stays in bank 0.
void small_cartridges_can_select_bank_0() {
    const Result r = analyze("bankzero");
    r.only_reached({"First", "Second", "Wait"}, {"Wrong", "Mirrored"});
    r.has("[$FF80] = $01");
    r.has("[$FF81] = $02");
    r.has("[$FF82] = $03");
    r.has("call Sub_00_4200");
}

void only_enabled_interrupts_are_walked() {
    const Result r = analyze("ints");
    r.only_reached({"VBlank"}, {"Never"});
    r.has("Interrupts that can be enabled: VBlank, Timer");
    r.has("if [$FF85]_now@");  // changed by the handler
    r.has("[$C000] = $00");    // read before interrupts are on
    r.has("[$C001] = $09");    // saved and restored by the handler
}

void stack_tricks_are_followed() {
    const Result r = analyze("stack");
    r.only_reached({"PushedTo", "SkipsCaller", "PushedTo.stop"}, {"SkippedCode"});
    r.has("leaves its callers behind and starts over at 00:0150");
}

void far_tables_and_patched_jumps_are_followed() {
    const Result r = analyze("far");
    r.only_reached({"FarOne", "FarTwo", "NearA", "NearB", "PatchA", "PatchB", "Start.stop"},
                   {"FarUnused", "NearUnused"});
    r.has("3 indirect jumps: 3 proven");
}

void tables_in_ram_are_not_read_from_rom() {
    analyze("ramtable").only_reached({"RamA", "RamB"}, {"Decoy"});
}

void tables_can_have_the_high_byte_first() {
    analyze("highfirst").only_reached({"One", "Two", "Three", "Four"}, {"Mixed"});
}

void one_jump_can_use_two_tables() {
    analyze("twotables").only_reached({"A1", "A2", "A3", "A4", "A5", "B1", "B2", "B3", "B4", "B5"}, {});
}

void tables_end_where_known_code_starts() {
    analyze("tableend").only_reached({"AfterNear", "AfterFar", "N1", "N2", "N3", "F1", "F2", "F3"},
                                     {"Wrong1", "Wrong2", "Wrong3", "Wrong4"});
}

void copies_of_a_jump_keep_their_own_targets() {
    const Result r = analyze("copies");
    r.only_reached({"C1", "C2", "C3", "C4"}, {"Unused"});
    r.has("1 indirect jumps: 1 proven");
    const auto pair = [&](const char* a, const char* b) {
        return std::format("\"targets\":[{{\"to\":\"{}\",\"proof\":\"Proven\"}},{{\"to\":\"{}\",\"proof\":\"Proven\"}}]", r.at(a), r.at(b));
    };
    r.json_has(pair("C1", "C2"));
    r.json_has(pair("C3", "C4"));
}

/// Loops with several tests, other loops inside or uneven steps are followed to their
/// end. If nobody knows where that is, it says so.
void loops_are_followed_to_their_end() {
    const Result r = analyze("rounds");
    for (const char* reach : {"at $0188 $018B $018E $0191 and 1 more", "at $0189 $018C $018F $0192 and 1 more",
                              "at $C200-$C203 $C210-$C213 $C220-$C223", "at $C301 $C304 $C307 $C30A",
                              "at $C303 $C306 $C309 $C30C", "at about $C400-$DFFF"}) {
        r.has(reach);
    }
    r.has("0 always the same one, 6 one of several, 1 estimated, 0 unknown");
}

/// What code that is only a guess stores is mentioned, but it does not take away what
/// the rest of the program does.
void guesses_do_not_hide_a_patched_jump() {
    const Result r = analyze("halfpatch");
    r.only_reached({"Hook", "Half"}, {});
    r.has("2 indirect jumps: 1 proven, 0 likely, 1 guessed, 0 unresolved");
    r.has("(code that is only a guess stores half an address here)");
}

/// Conditions can rule each other out without being opposites, but two readings of
/// one register can differ.
void contradictions_are_found() {
    const Result r = analyze("contradict");
    r.only_reached({"TooLarge", "AllBits", "IsSix", "Later", "Later.same"}, {});
    std::vector<std::string> impossible;
    const std::vector<std::string> text = lines(r.text);
    for (size_t n = 1; n < text.size(); n++) {
        if (text[n].find("never runs") == std::string::npos) continue;
        std::string label = text[n - 1].substr(0, text[n - 1].find(':'));
        impossible.push_back(label);
    }
    const auto listed = [&](const std::string& label) {
        std::string name = r.at(label);
        std::replace(name.begin(), name.end(), ':', '_');
        return std::any_of(impossible.begin(), impossible.end(), [&](const std::string& x) { return x.ends_with(name); });
    };
    for (const char* label : {"TooLarge", "AllBits", "IsSix"}) check(listed(label), std::string(label) + " can never run");
    check(impossible.size() == 3, "more is called impossible:\n" + r.text);
    r.has("[$C001] = $01");
}

/// Code that only a guess leads to can be real although all ways there contradict themselves.
void guesses_do_not_rule_out_code() {
    const Result r = analyze("guessedway");
    r.only_reached({"Work", "Picture", "Hidden", "Either", "Never"}, {});
    const auto header = [&](const std::string& label) {
        const std::vector<std::string> text = lines(r.text);
        std::string name = "_" + r.at(label) + ":";
        name[3] = '_';
        const auto at = std::find_if(text.begin(), text.end(), [&](const std::string& l) { return l.ends_with(name); });
        check(at != text.end() && at + 1 != text.end(), label + " has no header:\n" + r.text);
        return *(at + 1);
    };
    for (const char* label : {"Hidden", "Either", "Wait"}) {
        const std::string l = header(label);
        check(l.find("never runs") == std::string::npos && l.find("reached only through a guess") != std::string::npos,
              std::string(label) + " runs, but it says: " + l);
    }
    const std::string l = header("Never");
    check(l.find("never runs") != std::string::npos, "Never can not run, but it says: " + l);
}

/// The line of the listing for the instruction at `label`, plus `offset` bytes.
std::string line_at(const Result& r, const std::string& label, int offset = 0) {
    const std::string at = r.at(label);
    const std::string wanted = std::format("; {}{:04X}", at.substr(0, 3), std::stoi(at.substr(3), nullptr, 16) + offset);
    for (const std::string& l : lines(r.text)) {
        if (l.starts_with("    ") && l.find(wanted) != std::string::npos) return l;
    }
    check(false, wanted + " is not in the listing:\n" + r.text);
    return {};
}
/// The branch before each label in `open` can go both ways. The one `offset` bytes after
/// each label in `closed` can not.
void branches(const Result& r, const std::vector<std::string>& open, const std::vector<std::pair<std::string, int>>& closed) {
    for (const auto& label : open) {
        const std::string l = line_at(r, label, -2);
        check(l.find("  if ") != std::string::npos && l.find("always") == std::string::npos && l.find("never") == std::string::npos,
              label + " can be reached or not, but the branch before it is: " + l);
    }
    for (const auto& [label, offset] : closed) {
        const std::string l = line_at(r, label, offset);
        check(l.find("if never") != std::string::npos, "the branch after " + label + " is no longer certain: " + l);
    }
}

/// Each of these was called certain once, although running the program shows otherwise.
/// The branches that really are certain must stay so.
void pointers_can_mean_the_same_cell() {
    branches(analyze("alias"), {"Overwritten", "ByCall"}, {{"Neighbour", 2}, {"OtherPage", 2}});
}
void waiting_can_take_any_number_of_rounds() {
    branches(analyze("polls"), {"Often", "OftenMem", "More", "OneBefore"}, {{"Three", 2}, {"Cleared", 0}});
}
void every_reading_is_its_own() {
    const Result r = analyze("repeats");
    branches(r, {"OtherTurn", "OtherCall", "OtherInLoop"}, {{"SameTurn", 8}});
    r.has("[DIV]@00:0158#2 == [DIV]@00:0158");
}
void wide_stores_count_everywhere() {
    const Result r = analyze("wide");
    check(line_at(r, "Store").find("at $D001 $D005") != std::string::npos, "wrong addresses: " + line_at(r, "Store"));
}
void shared_code_lists_every_address() {
    const Result r = analyze("shared");
    check(line_at(r, "SharedRead").find("at $C100-$C107 $C140") != std::string::npos, "wrong addresses: " + line_at(r, "SharedRead"));
}
void calls_hand_over_what_pointers_changed() {
    const Result r = analyze("handover");
    branches(r, {"Overwritten", "Different"}, {{"Other", 2}, {"Again", 2}});
    r.has("; takes   [$C000] = $02");
}

/// What was read one round or one call ago is not what was read just now.
void rounds_and_calls_are_told_apart() {
    const Result r = analyze("turns");
    r.only_reached({"T0", "T1", "T2", "T3", "C0", "C1", "C2", "C3"}, {});
    r.has("2 indirect jumps: 2 proven");
}
/// A call that is executed outright can store through a pointer that it reads on the way. No other
/// cell is certain to be the same after that.
void executed_calls_store_through_pointers() {
    branches(analyze("runastray"), {"IsSame"}, {{"Untouched", 0}});
}
void copies_read_for_themselves() {
    const Result r = analyze("twocopies");
    branches(r, {"OtherValue"}, {});
    // The first copy is shown. It returns to another place than the second.
    r.has("one of 2 copies");
    r.has("HL = $0156, (other copies differ)");
}
/// Which RAM a cell is in depends on what the program has selected.
void banks_of_ram_are_told_apart() {
    branches(analyze("rambanks"), {"BehindPointer", "MaybeSeven", "ByCall"},
             {{"FirstBank", 0}, {"SameBank", 0}, {"StoredByCall", 0}});
    branches(analyze("workbank", {.cgb = true}), {"CanBeTheSame", "ByHandler"}, {{"Kept", 0}, {"KeptByHandler", 0}});
    branches(analyze("rammode"), {"SwitchedOff"}, {{"SameCell", 0}, {"BankZero", 0}});
}
/// Unused bits of a register are 1, and some registers change by themselves.
void registers_do_not_read_back_what_was_written() {
    branches(analyze("readback", {.cgb = true}), {"NextColor", "SoundIsOff", "DoubleSpeed"},
             {{"WorkBank", 0}, {"WorkBankMasked", 0}, {"VideoBank", 0},
              {"TimerControl", 0}, {"TransferSource", 0}, {"TimerModulo", 0}});
}
/// The same if the address is computed, also if that is only found out later.
void registers_behind_pointers_do_not_read_back() {
    const Result r = analyze("regptr");
    const auto reads = [&](const std::string& label, const std::string& wanted) {
        for (const std::string& l : lines(r.text)) {
            if (l.starts_with("    ") && l.find("; " + r.at(label) + " ") != std::string::npos) {
                check(l.find(wanted) != std::string::npos, label + ": '" + wanted + "' not found in " + l);
                return;
            }
        }
        check(false, label + " was not found:\n" + r.text);
    };
    for (const char* label : {"Sound.back", "Timer.back", "Row.back", "Grows.back"}) reads(label, "A = [HL");
    reads("Stack.back", "DE = word[HL_in");
    // Memory does.
    reads("Ram.back", "A = B_in");
}
/// Without RAM in the cartridge there is nothing at its addresses, whatever was stored there.
void missing_ram_keeps_nothing() {
    const Result r = analyze("noram");
    branches(r, {"IsLost", "NotBehind"}, {});
    check(line_at(r, "Pointer").ends_with(", at $C200-$C2FF"), "wrong addresses: " + line_at(r, "Pointer"));
}
/// What is pushed in ROM is lost. So a routine that saves something there gets data back, and
/// returns to where that leads.
void nothing_can_be_pushed_in_rom() {
    const Result r = analyze("romstack");
    r.only_reached({"Elsewhere", "BehindTheRow"}, {});
    // Reading a table with `pop` is not affected.
    branches(r, {}, {{"TableIsRead", 0}, {"NotCopied", -2}, {"WhatIsThere", 0}, {"WhatIsThereNow", 0}});
    check(r.text.find("a stack that is not in RAM") == std::string::npos, "nothing had to be assumed:\n" + r.text);
}
/// The same for other places that do not give back what was stored, also if only a part of the
/// stack is there. Return addresses are taken to be there, or the program could not go on.
void stacks_can_lose_what_was_saved() {
    branches(analyze("lossystack"), {"InVideoMemory", "InNothing"}, {{"InRegisters", -2}, {"InHighRam", 0}});
    branches(analyze("halfcall"), {"Whole"}, {{"LowerHalf", 0}});
}
/// Code that is only a guess does not change how a routine is walked. The listing says so.
void stacks_of_guessed_code_are_named() {
    const Result r = analyze("guessedstack");
    r.has("1 calls and pushes use a stack that is not in RAM, or not always, and what is said about them takes it to be there: " + r.at("InRom") + "\n");
}
/// A pointer to an object can seem to be zero, too. Then nothing would be stored, but it is
/// assumed that this does not happen, and the listing says so.
void pointers_to_ram_are_not_zero() {
    const Result r = analyze("maybenull");
    check(line_at(r, "Object").find("A = B_in") != std::string::npos, "not read back: " + line_at(r, "Object"));
    check(line_at(r, "Rom").find("A = [HL") != std::string::npos, "nothing is stored there: " + line_at(r, "Rom"));
    r.has("or in ROM as well as in RAM");
}
/// The RAM of an MBC2 has half of each byte, and each cell many times.
void half_bytes_read_back_by_half() {
    branches(analyze("halfbytes"), {"UpperHalf", "WordIsLost", "Hit", "HalfBehind", "OtherName"},
             {{"LowerHalf", 0}, {"Mirrored", 0}, {"LastMirror", 0}, {"Beside", 0}, {"SecondOfWord", 0},
              {"FirstOfWord", 0}, {"Walked", 0}, {"NextToIt", 0}, {"BehindPointer", 0}});
    const Result r = analyze("halfbytes");
    check(line_at(r, "Chosen").ends_with(", at $C100 $C102 $C109"), "wrong addresses: " + line_at(r, "Chosen"));
    check(r.text.find("[$A200] = ") == std::string::npos, "[$A200] is [$A000]");
    const Result jumps = analyze("halfjump");
    check(line_at(jumps, "Number").ends_with(", at $C204-$C205"), "wrong addresses: " + line_at(jumps, "Number"));
    jumps.has("2 indirect jumps: 1 proven, 0 likely, 0 guessed, 1 unresolved");
    jumps.only_reached({"First", "Second", "Address"}, {"Lost"});
}
/// `$E000-$FDFF` is `$C000-$DDFF` once more, also if the address is computed.
void work_ram_can_be_used_at_two_addresses() {
    const Result r = analyze("echo");
    branches(r, {"Hit", "HitThere", "OtherName", "ByCall", "MaybeCopied", "HitLast"},
             {{"Beside", 0}, {"OtherPage", 0}, {"SecondOfWord", 0}, {"FirstOfWord", 0}, {"Copied", 0},
              {"BehindBlock", 0}, {"BeforeLast", 0}, {"BehindLast", 0}});
    const auto leads = [](const Result& from, const std::string& label, const std::string& wanted) {
        check(line_at(from, label).ends_with(", at " + wanted), "wrong addresses: " + line_at(from, label));
    };
    leads(r, "Number", "$C705 $C740 $C742");
    leads(r, "Word", "$C756 $C934");
    leads(r, "Last", "$FDFC-$FDFF");
    check(line_at(r, "Assumed").ends_with(", (if " + r.at("Walk.store") + " did not change it)"), "nothing is assumed: " + line_at(r, "Assumed"));
    // From $F000 on it depends on the bank.
    Options color;
    color.cgb = true;
    const Result banks = analyze("echobank", color);
    branches(banks, {"ThirdIsNot", "OtherBehind", "Hit"},
             {{"Third", 0}, {"Second", 0}, {"Beside", 0}, {"Fixed", 0}, {"NextToIt", 0}});
    leads(banks, "Number", "$C264-$C265");
    leads(banks, "Word", "$C345 $C4C3");
}
/// A program can wait for what a handler stores, even if it is not known where that one returns to.
void handlers_without_a_known_end_store_something() {
    const Result r = analyze("openend");
    r.only_reached({"Wait", "After"}, {});
    check(line_at(r, "Wait").find("= $00") == std::string::npos, "the handler changes this: " + line_at(r, "Wait"));
    check(r.text.find("never runs") == std::string::npos, "the program gets there: " + r.text);
}

/// Interrupts can arrive until they are switched off, and only those that are enabled.
void interrupts_have_been_there_before() {
    branches(analyze("quiet"), {"Changed", "ByCall", "ByMask"}, {{"NotYet", 0}, {"Twice", 0}, {"Stored", 0}, {"Masked", 0}});
}
void handlers_that_do_not_restore_registers_are_noticed() {
    branches(analyze("clobber"), {"ByHalt", "ByLoop"}, {{"Kept", 0}});
}
/// What a handler does in code that is a guess does not make everything unknown.
void guesses_do_not_lose_registers() {
    const Result r = analyze("hook");
    branches(r, {}, {{"Lost", 0}});
    r.has("VBlank is taken to restore B Zf Nf Hf; code that is only a guess says otherwise");
    r.has("(if interrupt handlers restore B)");
}

/// A cell that only the code on the way can change is followed along the paths.
void scratch_cells_are_followed() {
    const Result r = analyze("scratch");
    check(line_at(r, "SlotStore").find("at $C100 $C108 $C110 $C118 and 1 more") != std::string::npos,
          "wrong addresses: " + line_at(r, "SlotStore"));
}
/// A computed jump with one wrong target is no reason to doubt the routine that jumps there.
void wrong_targets_do_not_spoil_their_jump() {
    const Result r = analyze("badcallee");
    r.only_reached({"Plain", "ByTable", "First", "Second", "Third"}, {"Data"});
}
/// A way through a loop for which there is never a value does not hide what the others do.
void idle_ways_do_not_hide_others() {
    const Result r = analyze("idleway");
    r.only_reached({"Two", "Other"}, {});
    check(r.text.find("never runs") == std::string::npos, "code is called impossible:\n" + r.text);
    check(line_at(r, "Reads").find("at about $C200 $C208") != std::string::npos, "wrong addresses: " + line_at(r, "Reads"));
}
void pointers_that_move_together_stay_apart() { branches(analyze("copyloop"), {}, {{"Still", 0}, {"Apart", 0}}); }
/// If every way into a loop is part of a larger loop, the pointer in it still goes on.
void loops_can_be_entered_in_the_middle() {
    const Result r = analyze("midloop");
    const std::string fill = line_at(r, "Fill");
    check(fill.find("at about $C100-") != std::string::npos, "the loop is not followed: " + fill);
}
/// Reads that are only right if a store with an unknown address missed the cell say so.
void assumptions_are_listed() {
    const Result r = analyze("doubts");
    const std::string missed = "(if " + r.at("Anywhere") + " did not change it)";
    check(line_at(r, "Relies").find(missed) != std::string::npos, "not marked: " + line_at(r, "Relies"));
    check(line_at(r, "InRoutine").find(missed) != std::string::npos, "not marked: " + line_at(r, "InRoutine"));
    check(line_at(r, "Fresh").find("did not change") == std::string::npos, "marked: " + line_at(r, "Fresh"));
    check(line_at(r, "Before").find("did not change") == std::string::npos, "marked: " + line_at(r, "Before"));
    r.json_has("\"missed_by\":\"" + r.at("Anywhere") + "\"");
}
/// That stores through pointers do not change return addresses is assumed, and said.
void stores_that_reach_the_stack_are_counted() {
    const Result r = analyze("smashed");
    r.has("2 stores through pointers can reach the stack; it is assumed that they do not change a return address: " + r.at("FirstHalf") +
          " " + r.at("SecondHalf") + "\n");
}
/// "Never returns" is only said if all jumps of the routine are known.
void routines_that_do_not_return_are_told_apart() {
    const Result r = analyze("noreturn");
    r.has("the routine called here never returns");
    r.has("no way back from the routine called here was found; not all targets are known at " + r.at("AnywhereJump"));
}
/// The bytes behind a call that takes them for a table do not speak against the code before.
void tables_behind_calls_are_no_code() {
    const Result r = analyze("nested");
    for (const char* label : {"ReadsAnother", "Second", "Third", "Fourth"}) line_at(r, label, 0);
}
/// A path can have many conditions. The first ones still count at its end.
void early_checks_are_not_forgotten() {
    const Result r = analyze("manychecks");
    r.only_reached({"First", "Second"}, {"Never"});
}
/// `rst $38` is also the byte in unused space. Both can be behind an entry of a table.
void calls_of_the_routine_at_38_are_no_filler() {
    analyze("filler").only_reached({"Calls", "Plain"}, {"Unused"});
}
/// Routines that share a call each know where it has put its return address.
void shared_calls_are_left_by_each_routine() {
    analyze("joined").only_reached({"First", "Second", "Third", "Fourth"}, {});
}
/// A call that returns twice, like `setjmp`, does not leave the same behind both times.
void what_comes_back_twice_can_be_different() {
    const Result r = analyze("comeback");
    branches(r, {"SecondTime", "CellChanged", "RegisterChanged", "ReturnsOther", "ReturnsLast"}, {{"AlwaysSame", 0}});
    r.only_reached({"AfterSecond"}, {});
}
/// The first addresses of new tasks come from a table that was copied to RAM. Something else could
/// have written there since, so they are guesses, but they are all there.
void tasks_start_where_a_copied_table_says() {
    const Result r = analyze("tasktable");
    const std::string jump = line_at(r, "RunTasks.switch");
    check(jump.find("in all 2 copies: ") != std::string::npos && jump.find("unknown in") == std::string::npos, "not all known: " + jump);
    for (const char* label : {"Blink", "Walk", "Count"}) {
        check(jump.find(" " + r.at(label)) != std::string::npos, std::string(label) + " is missing: " + jump);
        line_at(r, label);
    }
    // Nothing proves which bank they start with, so the listing says what it goes by. The second task
    // reads addresses from a table, and there is code at them in the other banks, too.
    check(jump.find("assumes that new tasks start in bank $02") != std::string::npos, "the bank is not named: " + jump);
    const std::string step = line_at(r, "Walk.step");
    for (const char* label : {"North", "East", "South", "West"}) {
        check(step.find(" " + r.at(label)) != std::string::npos, std::string(label) + " is missing: " + step);
    }
    check(step.find(" 01:") == std::string::npos && step.find(" 03:") == std::string::npos, "wrong bank: " + step);
}
/// A task can start right behind a byte that looks like a call. Here nothing at all is known about
/// the bank, but only one has code at the address of the third task.
void not_every_byte_before_an_address_is_a_call() {
    const Result r = analyze("lookalike");
    for (const char* label : {"Blink", "Walk", "Count"}) line_at(r, label);
    const std::string jump = line_at(r, "RunTasks.switch");
    check(jump.find("assumes that new tasks") == std::string::npos, "no bank is known: " + jump);
}

/// After a call, the bank can be impossible to find. If the table that a jump reads is known, its
/// targets are still guessed, in the only bank that was selected before the call.
void a_known_table_is_read_with_the_bank_before_a_call() {
    const Result r = analyze("waitbank");
    const std::string jump = line_at(r, "Main.move");
    for (const char* label : {"MoveUp", "MoveDown", "MoveLeft", "MoveRight"}) {
        check(jump.find(" " + r.at(label) + "?") != std::string::npos, std::string(label) + " is missing: " + jump);
        line_at(r, label);
    }
    check(jump.find(" 01:") == std::string::npos && jump.find(" 03:") == std::string::npos, "wrong bank: " + jump);
    check(jump.find("assumes that bank $02 is selected") != std::string::npos, "the bank is not named: " + jump);
}

/// After a task switch the registers are those of the other task, unless it restores them.
void tasks_do_not_share_registers() {
    branches(analyze("twotasks"), {"OtherRegister", "OtherWay"}, {{"AlwaysSame", 0}});
}
/// Cells can change between the two times. Tables that are read with them have more entries then.
void cells_change_before_a_call_returns_again() {
    analyze("between").only_reached({"FirstTime", "SecondTime"}, {});
}
/// Data can look like a task switch for a while. When it is known to be none, cells are only what
/// this program made of them.
void switches_in_false_code_are_forgotten() {
    const Result r = analyze("notask");
    r.only_reached({"Zero", "One", "State0", "State15"}, {"Two", "NoCode"});
}
/// A routine can read data behind its call and return behind that, for each caller to another
/// place, even if something else runs in between. Or it returns to an address from a table there.
void calls_can_have_data_behind_them() {
    const Result r = analyze("databehind");
    r.only_reached({"AfterSecond", "AfterThird", "Third", "Nested", "Banked", "Odd", "AfterOdd", "Zero", "One"}, {});
    branches(r, {}, {{"IsOne", 0}, {"IsTwo", 0}});
}
/// An address can be pushed long before a `ret` goes there. Which path is walked first must not
/// decide whether that is found.
void pushed_addresses_count_on_every_path() {
    const Result r = analyze("chosen");
    branches(r, {"Some", "Later"}, {});
    r.only_reached({"Some", "None", "Later"}, {});
}
/// A helper can push the address behind its own jump. Nothing else leads there.
void helpers_return_behind_their_jump() { analyze("stub").only_reached({"Behind", "AfterHelper"}, {}); }
/// The jump that shows it can be found after the `ret` was walked, also if that has a condition.
void helpers_return_behind_a_jump_that_is_found_later() {
    analyze("latejump").only_reached({"Back"}, {});
    analyze("latecond").only_reached({"Back"}, {});
}
/// A routine with a jump that leads to an unknown place can return with anything. What was found
/// on its other ways out does not say what its callers find.
void what_open_routines_leave_is_not_certain() {
    const Result r = analyze("lostway");
    r.only_reached({"Carry", "CarryToo"}, {});
    branches(r, {"Carry", "CarryToo"}, {});
    check(r.text.find("never runs") == std::string::npos, "a way that was not found is not counted:\n" + r.text);
    // It says where the way out is that is not known, and what comes back is no result.
    r.has("; can also return in a way that was not found: see " + r.at("Leaves") + "\n");
    check(r.text.find("; returns [$FF80] = $06\nSub_00_" + r.at("Passes").substr(3)) == std::string::npos, "it can be something else:\n" + r.text);
    r.has(", = " + r.at("First") + ", (it depends on a call that can also return in a way that was not found)");
    // It is the same for every reason why a way out is not known.
    const Result ends = analyze("lostends");
    branches(ends, {"AfterSaves", "AfterShares", "AfterGoesOn", "AfterInRam", "AfterPicks", "AfterUnseen"}, {});
    check(ends.text.find("never runs: ") == std::string::npos, "a way that was not found is not counted:\n" + ends.text);
    check(line_at(ends, "Stores").find("at about $C010") != std::string::npos, "another address can come back: " + line_at(ends, "Stores"));
}
/// The halves of an address that is a function of one byte stay together, also if that is long. Else
/// a store reaches code in RAM that it cannot reach, and that code leads to the store.
void halves_of_long_values_stay_together() {
    const Result r = analyze("longhalves");
    check(line_at(r, "StoresIt").find("at about $A160 $A2E0 $A460 $A5E0 and 12 more") != std::string::npos,
          "there are 16 slots: " + line_at(r, "StoresIt"));
    check(r.text.find("not certain that this is what is here") == std::string::npos, "nothing is stored over the code:\n" + r.text);
    // The same without the way out that nobody can follow.
    const Result known = analyze("longknown");
    check(line_at(known, "StoresIt").find("at $A160 $A2E0 $A460 $A5E0 and 12 more") != std::string::npos,
          "there are 16 slots: " + line_at(known, "StoresIt"));
}
/// If nothing but the index of a table has no limit, no way out is missing.
void a_table_is_taken_as_a_whole() {
    const Result r = analyze("openindex");
    check(line_at(r, "AfterWhole", 1).find("[$FF80] = $01") != std::string::npos, "every target leaves the same: " + line_at(r, "AfterWhole", 1));
    check(line_at(r, "AfterMissing", 1).find("[$FF81] = B_after@") != std::string::npos, "a target is missing: " + line_at(r, "AfterMissing", 1));
    r.has("; can also return in a way that was not found: see " + r.at("JumpsMissing") + "\n");
    check(line_at(r, "AfterGap", 1).find("[$FF82] = B_after@") != std::string::npos, "a slot holds no code: " + line_at(r, "AfterGap", 1));
    check(r.text.find("not found: see " + r.at("JumpsWhole")) == std::string::npos, "no way out is missing:\n" + r.text);
}
/// A `ret` that goes anywhere else than behind the call that it ends says so.
void odd_returns_say_where_they_lead() {
    const Result r = analyze("stub");
    const std::string target = r.at("Behind");
    check(line_at(r, "Target", 7).ends_with("  to " + target), "not at the `ret`:\n" + r.text);
    r.json_has("\"targets\":[{\"to\":\"" + target + "\",\"proof\":\"Proven\"}],\"complete\":true");
    // Those at the end of an ordinary call do not.
    const std::string plain = line_at(r, "Behind", 3);
    check(plain.find(" to ") == std::string::npos, "a return like any other: " + plain);
    // Or that only another copy of the code goes somewhere else.
    const Result copy = analyze("insidetext");
    copy.has("  in another copy to " + copy.at("Behind") + "\n");
    // Not all places are known here.
    const Result partly = analyze("partly");
    partly.json_has("\"kind\":\"Ret\",\"destination\":null");
    partly.json_has("\"complete\":false");
}
/// A call that is executed can end in the middle of the routine. It has not returned then.
void executed_calls_can_end_inside() {
    const Result r = analyze("inside");
    r.only_reached({"AfterCall", "AfterUser"}, {});
    check(r.text.find("lane ends") == std::string::npos, "the call returns:\n" + r.text);
}
/// The rest of such a call still finds the place of its return address, to skip data behind it.
void executed_calls_can_skip_data() { analyze("insidetext").only_reached({"Behind"}, {}); }
/// An address pushed by hand is in the bank of the code that pushed it.
void pushed_addresses_keep_their_bank() { analyze("after").only_reached({"After"}, {}); }
/// Whether there is a call before an address is told by the code there, not by one of its bytes.
void operands_are_no_calls() {
    analyze("operand").only_reached({"TaskTwo"}, {});
    // Also if that code is found last.
    analyze("latecall").only_reached({"Last", "TaskTwo"}, {});
}
/// A far call can put the address of a routine in the place of its own return address.
void own_return_addresses_can_be_replaced() {
    const Result r = analyze("farcall");
    r.only_reached({"First", "Second", "Behind", "Done"}, {});
    r.has("; " + r.at("Goes") + "  to word([$C0D5]_in, [$C0D4]_in), = 00:1000 00:1100\n");
    check(r.text.find("not known as a return address") == std::string::npos, "wrong text:\n" + r.text);
}
/// A routine can seem to change its return address because of a target that turns out to be no
/// code. Then it still returns.
void lost_return_addresses_are_found_in_the_caller() { analyze("recovered").only_reached({"Back"}, {}); }
/// A return to something else than a return address is not called impossible.
void odd_returns_are_not_ruled_out() {
    analyze("saved").has("lane ends: returns to HL_in, which looks like a saved register: taken for a path that never runs\n");
    analyze("condret").has("; if it returns: returns to HL_in, which looks like a saved register: taken for a path that never runs\n");
    const Result r = analyze("partly");
    r.only_reached({"Behind"}, {});
    r.has("lane ends: on other paths it returns to something not known as a return address: either they are never taken, or code is missing there\n");
}
/// A guess can put the stack pointer into ROM. What a `ret` finds there leads to more of the same.
void rom_is_no_stack() {
    const Result r = analyze("nostack");
    r.only_reached({"First", "Picture"}, {"Wrong1", "Wrong2"});
    r.has("unresolved at " + r.at("Leaves") + ": nothing limits the table index; the code here was only reached through a guess");
}
/// If neither the address nor the bank is known, most pairs of them are wrong.
void banks_are_not_tried_for_every_address() {
    const Result r = analyze("anybank");
    r.only_reached({"Known"}, {"WrongTwo", "WrongThree"});
    r.has(", = " + r.at("Known") + "?, (several banks are possible, and those that nothing else speaks for were left out; too many combinations");
}
/// If some paths push an address and it is not known how much others leave on the stack, those
/// return to the caller.
void uneven_paths_return_to_the_caller() {
    const Result r = analyze("evenly");
    r.only_reached({"BackOne", "BackTwo", "Third"}, {});
    branches(r, {"Third"}, {});
    r.has("lane ends: on other paths it returns to something not known as a return address");
    r.json_has("\"complete\":false");
}
/// An index that is masked has few values, even if there are too many ways to it. A jump that
/// is not known would hide that its routine comes back, and that the loop around it goes on.
void masked_indexes_have_few_values() {
    const Result r = analyze("masked");
    r.only_reached({"First", "Other", "Third", "Fourth", "Second"}, {});
    r.json_has("\"complete\":true");
    branches(r, {"NotSecond"}, {{"Unchanged", 0}});
    // Only the search along the paths takes long. That is remembered, or it would be done again at
    // full length in every pass.
    Analyzer a(load("masked"), {});
    a.run_passes();
    size_t masked = 0;
    for (const Jump& j : a.jumps) {
        if (!j.solved || !j.solved->result.masked) continue;
        masked++;
        check(j.hard, "the jump at " + show_loc(j.loc) + " is taken for an easy one");
    }
    check(masked > 0, "no jump was solved with the help of its mask");
}
/// Trying every value of an index does not replace what is known better from what is stored.
void trying_values_does_not_hide_what_is_stored() {
    const Result r = analyze("nextstate");
    r.has("1 indirect jumps: 1 proven, 0 likely");
    r.only_reached({"State0", "State7", "State19"}, {});
}
/// What is stored by the code that was found is no reason to leave out a target. The other
/// values can come from code that is missing.
void unknown_stores_do_not_hide_targets() {
    analyze("hiddenstore").only_reached({"First", "Other", "Third", "Fourth"}, {});
}
/// A return to a call in another bank is one, even if it is not known here which bank was
/// selected for it.
void calls_come_back_to_their_bank() {
    const Result r = analyze("farback");
    r.only_reached({"AfterCall", "Second"}, {});
    // One place it leads to is known, and another had to be found. That is still one copy.
    r.has("to BC_in, = " + r.at("FarReturn") + " " + r.at("Far") + "\n");
    branches(r, {"NotSecond"}, {{"Unchanged", 0}});
}
/// What was pushed just now is where a `ret` goes, also if it comes from a table and it is not
/// known how much is on the stack below it. But not if it was taken from the stack before.
void pushed_table_entries_are_jumps() {
    const Result r = analyze("commands");
    r.only_reached({"AfterPlay", "AfterShort", "AfterCommand", "Note", "Rest", "Silence"}, {});
    r.has("1 indirect jumps: 1 proven");
    r.json_has("\"complete\":true");
}
/// A helper can put its return address in another place on the stack, because it takes what the
/// caller has pushed for it.
void return_addresses_can_be_moved() {
    const Result r = analyze("movedback");
    r.only_reached({"AfterCall", "Second"}, {});
    branches(r, {"NotSecond"}, {{"Unchanged", 0}});
}
/// Pieces of code that share their last instructions still return to different places.
void shared_returns_lead_everywhere() {
    const Result r = analyze("sharedret");
    r.only_reached({"BackOne", "BackTwo", "BackThree", "Second"}, {});
    branches(r, {"NotSecond"}, {{"Unchanged", 0}});
    // It does not matter how often the address was pushed.
    analyze("deepret").only_reached({"AfterCall", "Other"}, {});
    // Nor in which order the ways there are found.
    analyze("laterway").only_reached({"BackOne", "BackTwo", "BackThree"}, {});
    // A `ret` can lead back to itself. Then where it leads depends on where it has led before, and
    // the analysis still comes to an end.
    const Result back = analyze("roundabout");
    back.only_reached({"Step", "Behind"}, {});
    check(back.text.find("INCOMPLETE") == std::string::npos, "it does not come to an end:\n" + back.text);
    // A row of calls that all come back through the same `ret` does not need a pass for each.
    Analyzer row(load("manycalls"), {});
    row.run_passes();
    check(row.passes < 6, std::to_string(row.passes) + " passes for 12 calls");
    analyze("manycalls").only_reached({"Work", "Last"}, {});
    // A small number that was saved is no reset, although empty space leads to the start.
    const Result saved = analyze("noreset");
    check(saved.text.find("starts over") == std::string::npos, "a saved number is taken for a reset:\n" + saved.text);
    // Where it simply returns in some copies, the listing does not say that it always leads away.
    const Result some = analyze("somecopies");
    some.has("in 2 of 3 copies: " + some.at("BackOne") + " " + some.at("BackTwo") + "\n");
    // If one of them is not followed, the listing says so.
    const Result uneven = analyze("unevenret");
    uneven.only_reached({"Once"}, {});
    uneven.has("lane ends: not all places that it returns to are known\n");
    // Nor are places forgotten if there are too many of them later.
    const Result many = analyze("toomany");
    many.only_reached({"BackOne", "BackTwo"}, {});
    many.has("lane ends: not all places that it returns to are known\n");
}
/// Code that is a guess does not outweigh other code by a way that cannot be taken.
void ways_that_are_never_taken_do_not_count() {
    const Result r = analyze("neverway");
    for (const char* label : {"First", "Second", "Third"}) line_at(r, label, 0);
}
/// A store through a pointer can change one half of an address and leave the other.
void half_an_address_can_change() {
    const Result r = analyze("onehalf");
    r.has("@00:0170, at $0303 $0340\n");
    r.only_reached({"AfterUse", "Other"}, {});
    // The same for a whole address that is stored one cell before this one.
    analyze("shifted").has(", at $0303 $0317 $0340\n");
    // Both halves are only ever stored one at a time.
    analyze("apart").has("@00:017B, at $0340\n");
}
/// A loop that clears an address leaves half of it for a moment. That is no reason to doubt it.
void clearing_an_address_does_not_hide_it() {
    analyze("cleared").only_reached({"Task"}, {"Middle"});
    // Clearing would explain this as well, but every high byte comes with every low one.
    analyze("mixture").only_reached({}, {"NoTarget1", "NoTarget2", "NoTarget3", "NoTarget4"});
}
/// Scripts are often found through a list of their addresses, and the program looks for the end
/// of a text in them. The list ends where the first script starts.
void lists_of_scripts_end_where_the_first_one_starts() {
    const Result r = analyze("scenes");
    r.only_reached({"First", "Second", "Third"}, {"Never"});
    r.has("(nothing limits the table index)");
    // It only seems to end there, so that is an estimate.
    r.has("at about $018A $01AD $01B5\n");
}
/// The same if a number in two registers is added to the address of the script.
void lists_end_there_with_an_offset_as_well() {
    analyze("offsets").only_reached({"A0", "A1", "A2", "B0", "B1", "B2"}, {});
}
/// All values of an index can be known, and still one of them belongs to another case. What it
/// would read behind the end of the table is no entry, and the list does not count as certain.
void slots_behind_a_table_are_no_entries() {
    const Result r = analyze("behind");
    r.only_reached({"First", "Second", "Third", "Fourth", "Fifth", "Sixth"}, {"Never", "Nor"});
    r.has("= 00:0306~ 00:0309~ 00:030C~, (some computed table entries are not code)");
    // With a carry the slot is in the page after the one that the table starts in.
    r.has("= 00:04BE~ 00:04C1~ 00:04C4~, (some computed table entries are not code)");
}
/// Two routines can share a jump and bring a table each. If the index is not known, each
/// table is read from its own start to its own end.
void each_table_of_a_jump_is_read_to_its_end() {
    const Result r = analyze("twopages");
    r.only_reached({"A0", "A1", "A2", "B0", "B1", "B2", "B3"}, {});
    r.has("(nothing limits the table index)");
}
/// Code that two routines share is shown once. If one of them is certain, that copy is shown, not
/// the one that is only a guess.
void shared_code_is_shown_where_it_is_certain() {
    const Result r = analyze("sharedend");
    r.has("from 00:0189, one of 2 copies\n");
    r.only_reached({"Early", "Late", "Shared"}, {"NoCode"});
}
/// If one half of an address can be anything, where the other half was read is no entry of a
/// table. That a few of the addresses would do says nothing then.
void half_an_address_is_no_table_entry() {
    const Result r = analyze("halves");
    r.only_reached({}, {"Never"});
    r.has("computed targets do not look like code");
}
/// Only some slots of a table were seen, not where it starts. What the entries in front of
/// them point to still ends the table.
void a_table_seen_from_the_middle_ends_where_its_code_starts() {
    analyze("midway").only_reached({"A2", "B2"}, {"Never"});
}
/// If only the values of the targets are known, not where they were read, the table still ends
/// where another jump leads. What is not in front of that is no target.
void tables_end_where_another_jump_leads() {
    const Result r = analyze("secondpage");
    r.only_reached({"First", "Second", "Third", "Command"}, {"Never"});
    r.has("= 00:0177~ 00:017B~ 00:017F~, (some computed table entries are not code)");
}
/// `inc h` after a carry gives the next page only to an index that had the carry. So the words in
/// front of a table, in the same page, are none of its entries, whatever they point to.
void a_carry_belongs_to_its_index() {
    const Result r = analyze("carrytable");
    r.only_reached({"First", "Second", "Third"}, {"Wrong1", "Wrong2"});
    r.has("= 00:0371~ 00:0377~ 00:037D~, (");
}
/// The search along the paths, too, has to go back over the place where both ways join before it
/// replaces the index. Then it still knows which of the ways the index allows.
void ways_that_join_come_before_what_is_older() {
    const Result r = analyze("carrylater");
    r.only_reached({"First", "Second", "Third"}, {"Wrong"});
    r.has("= 00:0371~ 00:0377~ 00:037D~, (");
}
/// Whether the list of the jump at a label is called complete.
bool has_full_list(const Result& r, const std::string& label) {
    const size_t jumps = r.json.find("\"indirect_jumps\":");
    const size_t at = r.json.find("\"at\":\"" + r.at(label) + "\"", jumps);
    const std::string key = "\"complete\":";
    const size_t found = at == std::string::npos ? at : r.json.find(key, at);
    check(jumps != std::string::npos && found != std::string::npos, "no list for " + label);
    return r.json.compare(found + key.size(), 4, "true") == 0;
}
/// For all that is known, a stack could be in RAM that keeps half bytes. What is pushed is whole.
void stacks_keep_whole_addresses() {
    const Result r = analyze("halfstack");
    r.only_reached({"First", "Second"}, {});
    check(has_full_list(r, "JumpByTable"), "the list is not complete: " + line_at(r, "JumpByTable"));
}
/// A counter that the program never sets has no first value. The loop goes on all the same, and so
/// does a pointer in it: what it reads, what it stores to, and where a jump leads that uses it.
void loops_with_an_unknown_counter_go_on() {
    const Result r = analyze("neverset");
    r.only_reached({"Second"}, {});
    check(!has_full_list(r, "JumpByTable"), "nothing says where the table ends: " + line_at(r, "JumpByTable"));
    check(!line_at(r, "Stored").ends_with(", at $C200"), "it stores to one cell only: " + line_at(r, "Stored"));
}
/// A test of something that is never set can go either way. So a loop that depends on it goes on.
void tests_of_what_is_never_set_go_both_ways() {
    const Result r = analyze("nevertested");
    r.only_reached({"Second"}, {});
    check(!has_full_list(r, "JumpByTable"), "nothing says where the table ends: " + line_at(r, "JumpByTable"));
    check(has_full_list(analyze("stackloop"), "JumpByStack"), "what is known for certain got lost");
}
/// What lies at an address that is only known as a symbol can have been stored before it had that name.
void what_was_stored_before_is_there_under_a_symbol() {
    analyze("oldstack").only_reached({"Second"}, {});
}
/// Where several ways meet, the stack pointer has a name. If all of them agree on a place in ROM,
/// nothing can be pushed there. If one of them has the stack in ROM, it is said what that means.
void stacks_are_followed_where_ways_meet() {
    analyze("somestack").only_reached({"Found"}, {});
    const Result r = analyze("maybestack");
    r.has("1 calls and pushes use a stack that is not in RAM, or not always, and what is said about them takes it to be there: " + r.at("Return") + "\n");
    check(line_at(r, "AfterPush").ends_with("(the stack can be outside of RAM), to " + r.at("Pushed") + "~"), "not said: " + line_at(r, "AfterPush"));
    check(r.json.find("\"complete\":false,\"problem\":\"the stack can be outside of RAM\"") != std::string::npos, "the list is called complete");
}
/// What a pointer stores to the next address need not go to the next cell.
void words_end_where_a_copy_of_ram_does() {
    const Result r = analyze("echojump");
    r.only_reached({"First", "Third", "Fourth"}, {});
    // Half of this one can change, and that is only said.
    check(!has_full_list(r, "JumpAtStart"), "the list is called complete");
    check(has_full_list(r, "JumpAtEnd"), "the list is not complete");
}
/// Two numbers can look like an address in the copy of work RAM. What lies there says nothing
/// about the table that the same two cells usually lead to.
void two_numbers_lead_to_no_table() {
    const Result r = analyze("echopair");
    const std::string jump = line_at(r, "JumpInTable");
    for (const std::string label : {"First", "Second"}) {
        check(jump.find(r.at(label) + "~") != std::string::npos, label + " is not likely: " + jump);
    }
    check(!has_full_list(r, "JumpInTable"), "the list is called complete");
}
/// The start and the length of a loop are counted apart. If it only seems to run into the copy of
/// work RAM, cells at the start of work RAM stay known, and the listing says on what that depends.
void loops_seem_to_run_into_the_copy() {
    const Result r = analyze("pastram");
    r.only_reached({"First", "Second"}, {});
    check(has_full_list(r, "JumpInTable"), "the list is not complete: " + line_at(r, "JumpInTable"));
    check(line_at(r, "IsKept").find("did not change it") != std::string::npos, "no note: " + line_at(r, "IsKept"));
    // This one only goes a byte too far, and does hit the first cell.
    check(line_at(r, "IsHit").find("[$C000]_now") != std::string::npos, "not changed: " + line_at(r, "IsHit"));
}
/// Of two addresses that are stored one after the other only the second one counts, if nobody
/// can look in between.
void halves_are_put_together_in_order() {
    const Result r = analyze("inorder");
    r.only_reached({"Before", "Second"}, {"First", "Mixed"});
    check(has_full_list(r, "Jump"), "the list is not complete");
    // The same through a pointer.
    const Result slots = analyze("slots");
    slots.has("@" + slots.at("Use") + ", at $0340 $0517\n");
}
/// If one number selects the entries of a table, its factor says how long each of them is, whether that
/// is 5 bytes or 16, and all of them are one table.
void records_are_as_long_as_the_factor_of_their_index() {
    const Result big = analyze("bigrecords");
    big.only_reached({"Walks", "Swims", "Flies", "Dives"}, {"Wrong"});
    const Result known = analyze("knownrecords");
    known.only_reached({"Walks", "Swims", "Flies"}, {"Dives", "Wrong"});
    check(has_full_list(known, "Goes"), "every index is known: " + line_at(known, "Goes"));
    // It ends where the code starts that it leads to.
    const Result own = analyze("ownrecords");
    const std::string all = "= " + own.at("First") + "~ " + own.at("Second") + "~ " + own.at("Third") + "~, ";
    check(line_at(own, "Goes").find(all) != std::string::npos, "wrong targets: " + line_at(own, "Goes"));
}
/// A table that was only read because the bank is not known makes nothing certain.
void one_table_in_several_banks_is_a_guess() {
    const Result r = analyze("wrongbank");
    for (const std::string label : {"Runs", "Jumps", "False"}) {
        check(line_at(r, "Goes").find(r.at(label) + "?") != std::string::npos, label + " is no guess: " + line_at(r, "Goes"));
    }
    // Where all but one bank only have slots that lead to no code, that one has the table.
    const std::string all = "= " + r.at("Walks") + "~ " + r.at("Swims") + "~,";
    check(line_at(r, "Clear").find(all) != std::string::npos, "only one bank has a table: " + line_at(r, "Clear"));
}
/// Fields of records in several banks are no table that is in one of them only.
void records_in_several_banks_are_no_guesses() {
    const Result r = analyze("records");
    for (const std::string label : {"Digs", "Hums", "Naps"}) {
        check(line_at(r, "Goes").find(r.at(label) + "?") == std::string::npos, label + " is no guess: " + line_at(r, "Goes"));
        check(line_at(r, "Goes").find(r.at(label)) != std::string::npos, label + " was not found: " + line_at(r, "Goes"));
    }
}
/// A table that starts in the first bank is not in one of several, even if too many slots are read.
void table_at_the_end_of_the_first_bank_is_no_guess() {
    const Result r = analyze("edgetable");
    for (const std::string label : {"Digs", "Hums", "Naps"}) {
        check(line_at(r, "Goes").find(r.at(label) + "~") != std::string::npos, label + " is likely: " + line_at(r, "Goes"));
    }
}
/// `push bc; ret` goes where the caller says, like `jp hl`, so each caller only gets its own targets.
void helpers_that_push_their_target_belong_to_their_caller() {
    const Result r = analyze("pushjump");
    check(line_at(r, "First", 1).find("[$FF80] = $01") != std::string::npos, "both leave 1: " + line_at(r, "First", 1));
    check(line_at(r, "Second", 1).find("[$FF81] = $02") != std::string::npos, "it leaves 2: " + line_at(r, "Second", 1));
}
/// If the routine at $38 is walked inside its callers, the walk through unused space stops at once.
void walks_do_not_go_through_unused_space() {
    analyze("fillwalk").only_reached({"Calls", "Plain", "Other"}, {"Data", "Unused"});
}
/// If what is at $38 runs into the interrupt handler at $40, `rst $38` is no call.
void nobody_calls_what_runs_into_a_handler() {
    analyze("nothingat38").only_reached({"Plain", "Other"}, {"Data", "Behind"});
    // Without interrupts, a routine there can be longer than that.
    analyze("longat38").only_reached({"After"}, {});
}
/// A scope that is not walked again leads where its jump went before. What is not in the list any more
/// is not certain.
void what_a_jump_no_longer_lists_is_not_certain() {
    const Result r = analyze("walkedtoooften");
    r.has("scopes did not settle");
    Analyzer a(load("walkedtoooften"), Options{});
    a.run_passes();
    size_t left = 0;
    for (const ScopeId s : a.live_scopes()) {
        for (const auto& [label, at] : r.labels) {
            if (!label.starts_with("Data") || show_loc(a.sc[s].loc) != at) continue;
            left++;
            check(!a.certain.contains(s), label + " is no code");
        }
    }
    check(left > 0, "nothing wrong is left, so this shows nothing");
}
/// If an interrupt can come between the halves of an address, a jump does not claim to know
/// all of them.
void interrupts_come_between_two_halves() {
    const Result r = analyze("interrupted");
    r.only_reached({"First", "Second", "OwnB", "HandlerB", "OwnC", "HandlerC", "OwnD", "HandlerD"}, {});
    const std::string why = "an interrupt can come between the two halves of this address";
    for (const std::string label : {"JumpA", "JumpB", "JumpC"}) {
        check(!has_full_list(r, label), label + " is called complete");
        check(line_at(r, label).find(why) != std::string::npos, "no reason: " + line_at(r, label));
    }
    check(has_full_list(r, "JumpD"), "JumpD is not complete");
    check(line_at(r, "JumpD").find(why) == std::string::npos, "no interrupt comes here: " + line_at(r, "JumpD"));
}
/// If the targets for all values of a byte are known, it does not matter where that byte is from.
void every_byte_is_listed_anyway() {
    const Result r = analyze("anybyte");
    r.only_reached({"R0", "R1", "R2", "R3"}, {});
    check(line_at(r, "Jump").find("an interrupt can come between") == std::string::npos, "it matters: " + line_at(r, "Jump"));
}
/// One half can also change alone, by a byte that is stored through a pointer.
void a_byte_can_change_half_an_address() {
    const Result r = analyze("halfbyte");
    r.only_reached({"Whole", "Changed"}, {});
    check(has_full_list(r, "Jump"), "the list is not complete");
    // If the pointer can hit either half, the jump says that something is missing.
    const Result either = analyze("eitherhalf");
    either.only_reached({"Whole"}, {});
    check(!has_full_list(either, "Jump"), "the list is called complete");
    const std::string line = line_at(either, "Jump");
    check(line.find("can change only one half of this address") != std::string::npos, "no reason: " + line);
}
/// If the program stores one half of an address again, the other one can be from a pointer that
/// stored both.
void half_an_address_joins_what_a_pointer_stored() {
    const Result r = analyze("lonehalf");
    r.only_reached({"First", "Second", "NewLow", "NewHigh"}, {});
    for (const std::string label : {"JumpLow", "JumpHigh"}) check(has_full_list(r, label), "the list is not complete: " + line_at(r, label));
}
/// The addresses of a pointer that goes on by one each round are not guessed at while they are
/// collected: a jump has to know that it stores one of its halves.
void pointers_do_not_grow_by_themselves() {
    Options color;
    color.cgb = true;
    const Result r = analyze("stepbystep", color);
    r.only_reached({"NotChanged", "LowChanged", "HighChanged", "BothChanged"}, {});
    check(has_full_list(r, "Jump"), "the list is not complete: " + line_at(r, "Jump"));
}
/// Two cells can be one word only because of what a pointer stores there. What the code stores into
/// one of them alone still changes it.
void words_behind_pointers_change_by_halves() {
    const Result r = analyze("pointedword");
    r.only_reached({"Whole", "Changed"}, {});
    check(has_full_list(r, "Jump"), "the list is not complete: " + line_at(r, "Jump"));
}
/// A loop that goes on from cell to cell changes both halves of an address, but what it calls on the
/// way can find only one of them changed.
void something_looks_before_a_loop_goes_on() {
    const Result r = analyze("lookbetween");
    check(!has_full_list(r, "Jump"), "the list is called complete: " + line_at(r, "Jump"));
    check(line_at(r, "Jump").find("can change only one half of this address") != std::string::npos, "no reason: " + line_at(r, "Jump"));
    check(has_full_list(r, "JumpAfterLoop"), "the list is not complete: " + line_at(r, "JumpAfterLoop"));
}
/// Pointers do not say in which bank of RAM they store. What they store is one half of the
/// address in the bank that is selected, too.
void pointers_change_words_in_every_bank() {
    Options color;
    color.cgb = true;
    const Result r = analyze("bankword", color);
    r.only_reached({"Whole", "Changed", "NotChanged", "LowChanged", "HighChanged", "BothChanged"}, {});
}
/// A jump is worked out again if a pointer turns out to hit what its caller hands over.
void pointers_can_be_found_out_late() {
    const Result r = analyze("latehit");
    r.only_reached({"Whole", "Both"}, {});
    check(!has_full_list(r, "Jump"), "the list is called complete");
}
/// What a handler leaves can depend on the way through it.
void handlers_can_leave_one_of_two_addresses() {
    const Result r = analyze("otherway");
    r.only_reached({"Before", "One", "Other"}, {"Mixed"});
    check(has_full_list(r, "Jump"), "the list is not complete");
}
/// A handler can store something before interrupts are turned off for a call. That is not
/// followed, but the jump says so.
void handlers_were_there_before_a_call() {
    const Result r = analyze("afterdi");
    r.only_reached({"Mine", "Fresh"}, {"TooLate"});
    check(!has_full_list(r, "Jump"), "the list is called complete");
    const std::string line = line_at(r, "Jump");
    check(line.find("before a call with interrupts off") != std::string::npos, "no reason: " + line);
    check(has_full_list(r, "JumpFresh"), "the list of the fresh one is not complete");
    // The same if the caller only passes on what it got itself.
    const Result passed = analyze("passedon");
    passed.only_reached({"Mine"}, {});
    check(!has_full_list(passed, "Jump"), "the list is called complete");
}
/// After a task switch an address can be the one that another task has stored, or half of it if
/// that task was not done.
void other_tasks_store_addresses() {
    const Result r = analyze("taskword");
    r.only_reached({"First", "Second", "Third", "LowOfFourth", "HighOfFourth", "Fourth"}, {"NewLow", "NewHigh"});
    check(has_full_list(r, "Jump") && has_full_list(r, "HalfJump"), "a list is not complete");
    // A handler that switches can come between any two instructions.
    const Result any = analyze("preempt");
    any.only_reached({"First", "Second"}, {});
    check(!has_full_list(any, "Jump"), "the list is called complete");
    const std::string line = line_at(any, "Jump");
    check(line.find("an interrupt or another task can come between the two halves") != std::string::npos, "no reason: " + line);
}
/// A target from a table without a limit that points into the middle of an instruction is wrong
/// if that instruction is better known. The list says that something was left out.
void targets_do_not_start_inside_better_code() {
    const Result r = analyze("instep");
    r.only_reached({"Known", "Deeper", "Fine"}, {});
    r.has("= 00:017B~, (nothing limits the table index; 1 left out that would start inside instructions of better code)");
}
/// Two ways into the same bytes are right if both are equally certain.
void hidden_entries_stay() {
    const Result r = analyze("instep2");
    r.only_reached({"WithOne", "WithTwo", "WithThree", "WithFour", "Other"}, {});
    r.has("00:017D~ 00:0180~ 00:0186~, (nothing limits the table index)");
}
/// What speaks against a target can itself rest on one that is left out. Then it comes back.
void targets_come_back() {
    const Result r = analyze("instep5");
    r.only_reached({"Store", "DeepA", "DeepB", "Pick", "Fine"}, {});
    r.has("= 00:019E~, (nothing limits the table index; 1 left out that would start inside instructions of better code)");
    r.has("= 00:019E~ 00:01A2~, (nothing limits the table index)");
    // The code that hides it needs more tables than the target itself.
    analyze("instep3").has("= 00:0174~ 00:0191~, (nothing limits the table index)");
}
/// A target can store what makes the code that speaks against it. It must not come and go forever.
void contradictions_come_to_an_end() {
    const Result r = analyze("instep6");
    r.only_reached({"Store", "DeepA", "DeepB", "Pick", "Fine"}, {});
    r.has("; 1 may start inside instructions of better code)");
}
/// A jump can lack a target that was left out, and what an interrupt mixes. It says both.
void jumps_say_all_that_is_missing() {
    const Result r = analyze("twonotes");
    r.only_reached({"Known", "Deeper", "Fine"}, {});
    check(!has_full_list(r, "Jump"), "the list is called complete");
    const std::string line = line_at(r, "Jump");
    check(line.find("an interrupt can come between the two halves of this address") != std::string::npos, "no interrupt: " + line);
    check(line.find("1 left out that would start inside instructions of better code") != std::string::npos, "nothing left out: " + line);
}
/// Code after a call that only comes back because of a target says nothing against that target.
void targets_can_lead_back_to_better_code() {
    const Result r = analyze("instep4");
    r.only_reached({"Caller", "After"}, {});
    r.has("= 00:015C~, (nothing limits the table index)");
}
/// A routine stores something, and before it returns a handler or another task can change it.
void calls_tell_what_changed_since() {
    const Result r = analyze("aftercall");
    r.only_reached({"Two", "ByHandler"}, {"One"});
    check(has_full_list(r, "Jump"), "the list is not complete");
    // The saved stack pointer looked like that of the same task. So the call that switches was
    // executed, as if no other task had run.
    analyze("taskturns").only_reached({"Own", "First", "Second", "Mixed"}, {});
}
/// The mark of `Jump::UNCONFIRMED`.
constexpr char UNCONFIRMED = '~';
/// What an early search said about a target counts only as long as the last ones say it, too.
void outdated_targets_are_not_proven() {
    const Result r = analyze("outdated");
    r.only_reached({"Behind", "First", "Second", "Third", "Hook"}, {});
    r.has("= " + r.at("First") + "~ " + r.at("Second") + "~ " + r.at("Third") + "~ " + r.at("Never") + UNCONFIRMED +
          ", (nothing limits the table index; 1 only found by an earlier search)");
    r.json_has("{\"to\":\"" + r.at("Never") + "\",\"proof\":\"Likely\"}");
}
/// But they can be right: the last search can also be the one that is mistaken, or that gives up.
void outdated_targets_are_not_forgotten() {
    const Result r = analyze("lookups");
    r.only_reached({"First", "Second"}, {});
    r.has(" " + r.at("Second") + UNCONFIRMED + ", (some computed table entries are not code; 1 only found by an earlier search)");
}
/// A target can lead to the code that speaks against it. If it comes and goes, nothing is proven.
void targets_that_come_and_go_are_not_proven() {
    const Result r = analyze("swing");
    r.only_reached({"Behind", "First", "Second", "Third"}, {});
    r.has(" " + r.at("Never") + UNCONFIRMED + ", (1 found by some searches and not by others)");
    r.json_has("\"complete\":false,\"problem\":\"1 found by some searches and not by others\"");
}
/// What one copy of a jump proves is proven, in whatever order the copies are looked at.
void the_surest_copy_of_a_jump_counts() {
    const Result r = analyze("anyorder");
    for (const char* label : {"SureFirst", "SureLast"}) {
        const std::string line = line_at(r, label);
        check(line.find("copies: " + r.at("First") + " " + r.at("Second") + " " + r.at("Third") + "~") != std::string::npos,
              "wrong marks: " + line);
    }
}
/// With an index that starts at 1, the program computes with an address in front of the table. If
/// a routine is there, it is not the end of the table.
void tables_can_start_behind_a_routine() {
    const Result r = analyze("fromone");
    r.only_reached({"One", "Two", "Three"}, {});
    r.has("= 00:016D~ 00:0173~ 00:0179~, (some computed table entries are not code)");
}
/// A pointer to an address can be 0. Nothing can be in front of a table that starts there.
void a_table_at_the_start_of_the_rom_has_nothing_in_front() {
    const Result r = analyze("nullslot");
    r.only_reached({"Jump"}, {});
    r.has("(some computed table entries are not code)");
}
/// If an address can be read from anywhere and most of what is there is no address, the rest is
/// luck.
void slots_anywhere_are_no_table() {
    const Result r = analyze("luck");
    r.only_reached({"Jump"}, {"Never"});
    r.has("; 256 addresses it could be read from do not look like a table)");
}
/// A handler that pushes the address of a soft reset and returns there never comes back.
void handlers_can_start_the_program_over() {
    const Result r = analyze("softreset");
    r.has("starts over at 00:0151");
    r.only_reached({"Fine", "Soft"}, {});
    r.has("; 00:016A  if never");
}
/// The start of the program has no caller, also if a routine jumps there and the stack pointer
/// is only loaded after a call. So no `ret` in it leads to an address left by one.
void the_start_has_no_caller() {
    const Result r = analyze("newstart");
    r.has("starts over at 00:0150");
    r.only_reached({"AfterAct", "Fine"}, {});
    r.has("; 00:0171  if never\n");
}
/// Which table a jump uses can depend on the same byte as the index.
void checks_can_choose_a_table() {
    const Result r = analyze("whichtable");
    r.only_reached({"A0", "A1", "A2", "B0", "B1", "B2", "B3"}, {});
}
/// A jump into a row of jump instructions goes to one of them, not between them.
void a_row_of_jumps_is_a_table() {
    analyze("jumprow").only_reached({"First", "Second", "Third", "Fourth"}, {"Never"});
}
/// The entries between those that were found count, too, if each of them holds a bank.
void gaps_in_wide_tables_are_filled() {
    analyze("gaps").only_reached({"A0", "A2", "A4", "A6", "B1", "B3", "B5"}, {});
}
/// One instruction can call several routines in a row. None of them replaces another.
void one_return_can_make_several_calls() {
    const Result r = analyze("chain");
    r.only_reached({"One", "Two", "Middle", "Last", "AfterChain"}, {});
    r.has("; 00:015F  if never");
}
/// A routine that returns to its own start goes around in a loop. That is one instruction
/// calling the same routine again and again, and it used to be followed like that without an end.
void routines_can_return_to_themselves() {
    for (const bool guess : {true, false}) {
        Options options;
        options.guess = guess;
        const Result own = analyze("ownreturn", options);
        // It counts, so every round finds something else.
        branches(own, {"NotYet"}, {});
        own.only_reached({"Counted"}, {});
        // The copy that is shown can be the one after the call, which returns like any other.
        const std::string back = line_at(own, "Back");
        check(back.find("= " + own.at("Again")) != std::string::npos || back.ends_with("in another copy to " + own.at("Again")), "no loop: " + back);
        const Result run = analyze("runreturn", options);
        check(line_at(run, "Back").find("to $" + run.at("Again").substr(3)) != std::string::npos, "no loop: " + line_at(run, "Back"));
    }
    analyze("guessedreturn").only_reached({"Later", "Again", "Wait"}, {});
}
/// The same with two routines that take turns.
void routines_can_return_to_each_other() {
    const Result r = analyze("swapreturn");
    r.only_reached({"First", "Second", "Counted"}, {});
    branches(r, {"NotYet"}, {});
}
/// A row of calls that does come to an end is followed to the last one, however long it is.
void thousands_of_routines_can_run_in_a_row() {
    const Result r = analyze("longchain");
    r.only_reached({"Done"}, {});
    branches(r, {}, {{"Checked", 0}});
}
/// A check of an index still counts if paths meet between it and the jump.
void checks_count_after_paths_meet() {
    const Result r = analyze("checked");
    for (const char* label : {"First", "Second", "Third", "Fourth", "Fifth"}) line_at(r, label, 0);
    r.has(", = 00:0204 00:0208 00:020E 00:0214 00:021A\n");
}
/// If any bank could be selected, the one from before the last call is the best guess.
void banks_are_mostly_restored() {
    const Result r = analyze("oldbank");
    r.has("jp L_03_4100");
    r.only_reached({"Target"}, {"Other1", "Other2", "Other4", "Other5"});
}
/// What a far call has just stored as its bank is a better guess, also if a handler can store another.
void far_calls_know_their_bank() {
    analyze("ownbank").only_reached({"Target"}, {"Other1", "Other2", "Other4", "Other5"});
    // Not even if the other place is known, because it is called elsewhere.
    const Result r = analyze("mainbank");
    r.only_reached({"Target", "Other1"}, {"Other2", "Other4", "Other5", "Other6", "Other7"});
    r.json_has("\"targets\":[{\"to\":\"" + r.at("Target") + "\",\"proof\":\"Guess\"}],\"complete\":false");
    // What only some of the paths select is not all.
    analyze("eitherbank").only_reached({"Other3", "Other4", "Other5"}, {"Other1", "Other2"});
}
/// But the list is not complete without the bank of the handler.
void banks_that_are_left_out_are_missing() {
    const Result r = analyze("fixedbank");
    r.only_reached({"Target"}, {"Other1", "Other2", "Other4"});
    r.json_has("\"targets\":[{\"to\":\"" + r.at("Target") + "\",\"proof\":\"Guess\"}],\"complete\":false");
}
/// If only the caller of the routine has selected one, it is that one.
void banks_of_callers_are_mostly_restored() {
    const Result r = analyze("callersbank");
    r.has("(assumes that bank $03 is selected; 3 computed targets do not look like code)");
    r.only_reached({"Target"}, {"Other1", "Other2", "Other4", "Other5"});
}
/// A helper that is called from several places works with what this call gives it.
void helpers_go_back_to_their_call() {
    const Result r = analyze("helper");
    for (const char* label : {"First", "Second", "Third", "Fourth"}) line_at(r, label, 0);
    r.has("to HL_after@00:0001, = 00:017B 00:017C 00:017F 00:0182\n");
}
/// Unused entries do not end a table, but numbers that cannot be addresses do.
void wide_tables_end_at_nonsense() {
    // In one of them the table is in another bank than the code it leads to.
    for (const char* name : {"overread", "otherbank"}) {
        const Result r = analyze(name);
        for (const char* label : {"First", "Second", "Third"}) line_at(r, label, 0);
        check(r.text.find("; " + r.at("LooksLikeCode") + " ") == std::string::npos,
              std::string("what is behind the table was taken for a target in ") + name);
    }
}
/// A routine that is found late is still called by jumps that pushed where to go on.
void pushed_addresses_are_returned_to() {
    branches(analyze("pushedback"), {}, {{"AfterHelper", 0}});
}

/// The operands of instructions in RAM are not what was copied there if the program fills them in.
void patched_operands_are_not_taken_for_certain() {
    const Result r = analyze("operands");
    r.only_reached({"C1", "C2", "Z1", "Z2", "N1", "N2", "J1", "J2"}, {"Never", "Mixed", "MixedToo"});
    for (const char* wrong : {"A = $77", "HL = $7777", "call Sub_00_01F5"}) {
        check(r.text.find(wrong) == std::string::npos, std::string("takes ") + wrong + " for certain:\n" + r.text);
    }
    for (const char* text : {"ld a, <computed> ", "ld hl, <computed> ", "jr <computed> ", "call <computed> ", "call z, <computed> ",
                             "jp nz, <computed> ", "jp <computed> "}) {
        r.has(text);
    }
}

/// Where different code was copied to the same place, each caller gets the one it has just put
/// there. If it can be one of several, all of them are followed.
void different_code_can_be_at_one_place() {
    const Result r = analyze("versions");
    r.only_reached({"AfterFive", "AfterFar", "One", "Two", "Three", "Four"}, {});
    check(line_at(r, "AfterFive").find("[$C100] = $05") != std::string::npos, "wrong: " + line_at(r, "AfterFive"));
    check(line_at(r, "AfterFar").find("[$C101] = $01") != std::string::npos, "wrong: " + line_at(r, "AfterFar"));
    r.has("one of 2 instructions that can be here: [$C020]_in = $06");
    r.has("one of 2 instructions that can be here: [$C020]_in = $21");
    r.has("= " + r.at("Three") + " " + r.at("Four"));
    check(r.text.find("may be others than are known") == std::string::npos, "all of it is known:\n" + r.text);
}

/// The two halves of an address that are stored one after the other belong together, also if
/// that happens several times in a row, and if they were saved somewhere else for a while.
void handlers_in_ram_can_be_replaced() {
    const Result r = analyze("rehook");
    r.only_reached({"First", "Second", "Third"}, {"Mixed"});
    r.has("= " + r.at("First") + " " + r.at("Third") + " " + r.at("Second"));
    r.has("one of 2 instructions that can be here: [$C000]_in = $C3");
    r.has("one of 2 instructions that can be here: [$C000]_in = $D9");
    check(r.text.find("may be others than are known") == std::string::npos, "all of it is known:\n" + r.text);
}

/// A short copy over the start of a longer one leaves the rest of it. Bytes that no order of the
/// copies puts next to each other are no version of the code, also where nothing on the way says
/// which copy was the last one.
void copies_over_copies_are_told_apart() {
    const Result r = analyze("overlaid");
    r.only_reached({"AfterBoth", "AfterOne", "After"}, {});
    r.has("[$C100] = $04");
    const auto all = lines(r.text);
    const auto in_ram = std::count_if(all.begin(), all.end(), [](const std::string& l) {
        return l.starts_with("    ") && !l.starts_with("    ;") && l.find("; RAM:") != std::string::npos;
    });
    check(in_ram == 17, std::format("{} instructions in RAM, but only 17 can be there:\n{}", in_ram, r.text));
    check(r.text.find("may be others than are known") == std::string::npos, "all of it is known:\n" + r.text);
}

/// What is still zero from clearing memory when code is put together there can be an operand that
/// is filled in later.
void cleared_operands_are_not_certain() {
    const Result r = analyze("builtup");
    r.has("ld de, <computed>          ; RAM:C000  DE = word([$C002]_in, [$C001]_in)");
    check(line_at(r, "AfterCode").find("A = $00") == std::string::npos, "wrong: " + line_at(r, "AfterCode"));
}

/// A zero that is copied into cleared memory is a part of the code like any other byte.
void copied_zeros_are_certain() {
    const Result r = analyze("lowzero");
    r.only_reached({"InTwo", "InThree"}, {"InOne"});
    r.has("ld [$2000], a              ; RAM:C204  ROMbank = $02, (other copies differ)\n");
    r.has("call Sub_02_4100           ; RAM:C207\n");
}

/// A jump in RAM goes to the address that it was copied with, even $0000, unless something that
/// runs without it can have put another one there.
void the_first_target_is_the_one_that_was_copied() {
    const Result r = analyze("firsttime");
    r.only_reached({"Zero", "AfterOne", "AfterTwo", "AfterAll", "Known", "KnownToo", "Later"}, {});
    r.has("in all 2 copies: " + r.at("Zero") + " " + r.at("Later") + "\n");
    r.has("; RAM:C227  to word([$C229]_in, [$C228]_in), = " + r.at("Known") + "? " + r.at("KnownToo") + "?, (");
}

/// A buffer whose data changes all the time is not taken for many versions of code.
void changing_data_is_no_code() {
    const Result r = analyze("buffer");
    r.only_reached({"After"}, {});
    r.has("; lane ends at RAM:C000: code in RAM that is not known: more than 24 different instructions could be around here");
    check(r.text.find("; Code in RAM") == std::string::npos, "takes texts for code:\n" + r.text);
}

/// The byte after the prefix `$CB` can be computed as well.
void bit_numbers_can_be_computed() {
    const Result r = analyze("bitops");
    r.only_reached({"AfterBit"}, {});
    for (int bit = 0; bit < 8; bit++) r.has(std::format("set {}, a ", bit));
    r.has("version 1: when $C7 is at $C001");
    check(line_at(r, "AfterBit").find("A = $01") == std::string::npos, "wrong: " + line_at(r, "AfterBit"));
    check(r.text.find("reached only through a guess") == std::string::npos, "not certain:\n" + r.text);
}

/// A table that is read past its end gives addresses that are not real. A store there does not
/// make code in RAM uncertain, but the listing names it.
void false_addresses_do_not_count_as_changes() {
    const Result r = analyze("pastend");
    r.has("ld a, $03                  ; RAM:FF80  A = $03, (if " + r.at("Store") + " did not change it)");
    check(line_at(r, "AfterStub").find("= $03") != std::string::npos, "not known: " + line_at(r, "AfterStub"));
}

/// Memory can hold a variable at one time and a routine at another. What was copied there is
/// followed, but only as a guess.
void code_and_variables_can_share_memory() {
    const Result r = analyze("reused");
    r.only_reached({"AfterCode"}, {});
    r.has("inc a                      ; RAM:C000  A = A_in + $01, (not certain that this is what is here: ");
}

/// What a routine stores can be what its callers hand over. Here that is a number.
void handed_over_numbers_are_known() {
    const Result r = analyze("handed");
    r.only_reached({"AfterHook", "Hook"}, {});
    check(r.text.find("not certain that this is what is here") == std::string::npos, "not certain:\n" + r.text);
}

/// Memory can be cleared without a loop as well.
void unrolled_fills_are_no_code() {
    const Result r = analyze("unrolled");
    r.only_reached({"AfterHook", "Hook"}, {});
    r.has(" ; RAM:C000\n");
    check(r.text.find("reached only through a guess") == std::string::npos, "not certain:\n" + r.text);
}

/// A number that is stored in code through a pointer is one of those that can be there.
void pointers_can_change_code() {
    const Result r = analyze("aimed");
    r.only_reached({"Hook", "Other"}, {});
    r.has("one of 2 instructions that can be here: [$C000]_in = $21");
    r.has("one of 2 instructions that can be here: [$C000]_in = $C3");
    check(r.text.find("not certain that this is what is here") == std::string::npos, "not certain:\n" + r.text);
}

/// A store that is taken to miss code in RAM does not change half of an address there either. The
/// listing names it.
void arrays_do_not_change_half_an_address_in_code() {
    const Result r = analyze("array");
    r.only_reached({"First", "Second"}, {"Mixed"});
    r.has("jp <computed>              ; RAM:C000  (if " + r.at("Store") + " did not change it), to word([$C002]_in, [$C001]_in), = " +
          r.at("First") + " " + r.at("Second") + "\n");
}

/// Code in RAM that is different in every pass is given up on, and the listing says so.
void code_that_keeps_changing_is_not_certain() {
    const Result r = analyze("restless");
    r.has("1 bytes of code in RAM kept changing from pass to pass, so they count as not certain; more can be there than is shown: $C005\n");
    r.has("ld a, b                    ; RAM:C005  A = B_in, (not certain that this is what is here: what is stored here kept changing");
}

/// What an uncertain instruction in RAM leads to is a guess, and says nothing against better code.
void uncertain_code_does_not_speak_against_tables() {
    const Result r = analyze("unsure");
    r.only_reached({"One", "Two", "Three"}, {});
    check(r.text.find("left out that would start inside") == std::string::npos, "takes it for better code:\n" + r.text);
}

/// The code around each of these labels is only reached through a guess, or none of it is.
void only_guessed(const Result& r, const std::vector<std::string>& labels, bool wanted) {
    for (const std::string& label : labels) {
        const size_t at = r.text.find("  ; " + r.at(label));
        const size_t scope = r.text.rfind("; scope ", at);
        check(at != std::string::npos && scope != std::string::npos, label + " is missing in:\n" + r.text);
        const std::string line = r.text.substr(scope, r.text.find('\n', scope) - scope);
        check((line.find("reached only through a guess") != std::string::npos) == wanted, label + ": " + line + "\n" + r.text);
    }
}

/// What a picture that is taken for code would store does not make code in RAM less certain,
/// however it does that. The listing names each of these stores.
void pictures_do_not_change_code_in_ram() {
    const Result r = analyze("picture");
    const std::vector<std::string> after{"AfterDirect", "AfterNumber", "AfterLooped", "AfterPointed", "AfterMoved", "AfterHanded", "AfterShared", "AfterWaiting"};
    r.only_reached(after, {});
    only_guessed(r, after, false);
    only_guessed(r, {"Picture"}, true);
    const auto named = [&](const std::string& byte, const std::string& label) {
        r.has("; RAM:" + byte + "  (code that is only a guess stores something else here: " + r.at(label) + ")\n");
    };
    named("FF97", "StoreDirect");
    named("C007", "StoreNumber");
    named("C107", "CallCopy");
    named("C207", "StorePointed");
    named("C307", "StoreMoved");
    named("C407", "CallHanded");
    // Certain code comes to this place as well. So the call that leads there is named, too.
    r.has("; RAM:C607  (code that is only a guess stores something else here: " + r.at("CallFill") + " " + r.at("CallMiddle") + ")\n");
    // The end of a loop is no place where another routine is hooked in.
    r.has("jr nz, L_RAM_C702          ; RAM:C703  (code that is only a guess stores something else here: " + r.at("StoreWaiting") + "), if ");
    // A number is followed all the same.
    r.has("reti                       ; RAM:C007\n");
    check(r.text.find("may be others than are known") == std::string::npos, "not certain:\n" + r.text);
    r.json_has("{\"at\":\"RAM:FF97\",\"by\":[\"" + r.at("StoreDirect") + "\"]}");
}

/// The same for the address of a jump. One that only a picture stores is a guess, and if that is
/// nonsense, it says nothing about the one that is really there.
void pictures_do_not_change_jumps_in_ram() {
    const Result r = analyze("picturehook");
    r.only_reached({"First", "Second", "Third", "Fourth", "Never", "AfterOne", "AfterTwo", "AfterThree"}, {"Mixed"});
    only_guessed(r, {"First", "Second", "Third", "Fourth", "AfterOne", "AfterTwo", "AfterThree"}, false);
    only_guessed(r, {"Never"}, true);
    r.has("= " + r.at("First") + " " + r.at("Second") + ", (depends on ");
    r.has("= " + r.at("Third") + " " + r.at("Never") + "?\n");
}

/// A store behind a call of code in RAM is real if that code returns. So it counts, although it
/// is a guess itself as long as it does. The same for one that is found later.
void stores_behind_uncertain_code_count() {
    const Result r = analyze("behindcall");
    r.only_reached({"AfterFirst", "AfterSecond", "StoreFirst", "StoreSecond"}, {});
    only_guessed(r, {"AfterFirst", "AfterSecond"}, true);
    r.has("; 2 instructions in RAM may be others than are known: RAM:C007 RAM:C107\n");
}

/// Whether adding an index carries follows from the index, also if an interrupt can change the
/// cell that it was read from. So no slot is a page too far.
void carries_go_with_the_index() {
    const Result r = analyze("carries");
    r.only_reached({"First", "Second"}, {"Red", "Blue"});
    r.has("= " + r.at("First") + " " + r.at("Second") + "\n");
}

/// If it is not known what an instruction in RAM was overwritten with, the listing says so, and
/// what follows is only a guess: the rest of the routine, and what its callers do after it.
void overwritten_code_is_not_certain() {
    const Result r = analyze("overwritten");
    r.only_reached({"AfterStub", "AfterWait", "Later"}, {});
    r.has("(not certain that this is what is here: ");
    r.has("1 instructions in RAM may be others than are known: RAM:C001");
    // What it would return is not certain either.
    r.has("; " + r.at("AfterStub") + "  [$C100] = A_after@");
    const auto guessed = [&](const std::string& label) {
        const size_t at = r.text.find("; " + r.at(label) + " ");
        const size_t scope = r.text.rfind("; scope ", at);
        return r.text.substr(scope, r.text.find('\n', scope) - scope).find("reached only through a guess") != std::string::npos;
    };
    check(guessed("Later") && guessed("AfterStub"), "what follows is called certain:\n" + r.text);
    // A store that could go anywhere in this page is taken to miss the code, and that is said.
    const std::string missed = "(if " + r.at("Vague") + " did not change it)";
    r.has("ld a, $03                  ; RAM:FF80  A = $03, " + missed);
}

/// Targets that were seen in play are followed, and marked as such.
void witnessed_targets_are_followed() {
    Options options;
    const Result before = analyze("byhand");
    options.witnesses[loc(0, 0x0150)] = {loc(0, 0x0150)};  // no such jump
    check(analyze("byhand", options).text == before.text, "a target without a jump changes something");
    // A jump whose target nothing in the program tells.
    const Result blind = analyze("doubts");
    blind.has("1 unresolved");
    options.witnesses.clear();
    const auto place = [&](const std::string& label) {
        return loc(0, static_cast<uint16_t>(std::stoul(blind.at(label).substr(3), nullptr, 16)));
    };
    options.witnesses[place("Blind")] = {place("Seen")};
    const Result now = analyze("doubts", options);
    now.only_reached({"Seen"}, {});
    now.has("= " + now.at("Seen") + "!");
    now.has("1 more only seen in play");
}

void what_emulated_play_turned_up() {
    const Result r = analyze("played");
    // The screen can block a store to video memory.
    r.only_reached({"Blocked", "Bigger", "First", "Second"}, {"MixedOne", "MixedTwo"});
    r.has("if [$9800]@00:0158 != $55");
    r.has("stop $01 ");
    r.has("if !(borrow([$C001]_in, $12, [$C000]_in < $34))");
    r.has("to word([$C011]_in, [$C010]_in), = 00:0320 00:0440");
}

void unlimited_tables_need_guessing_or_every_slot() {
    // Turning guesses off must never add code.
    const auto count = [](const Result& r) {
        const auto all = lines(r.text);
        return std::count_if(all.begin(), all.end(), [](const std::string& l) {
            return l.starts_with("    ") && l.find("; 00:") != std::string::npos;
        });
    };
    Options options;
    options.guess = false;
    const Result strict = analyze("tables", options);
    check(count(strict) <= count(analyze("tables")), "more code without guessing");
    strict.only_reached({"T1a", "T2b"}, {"T1bad", "T2bad"});
}

void results_do_not_change_between_runs() {
    for (const char* name : {"merge", "states", "tables", "far"}) {
        const Result a = analyze(name), b = analyze(name);
        check(a.text == b.text && a.json == b.json, std::string(name) + " differs");
    }
}

void the_listing_is_plain_text() {
    for (const char* name : {"merge", "states", "tables", "played"}) {
        const std::string text = analyze(name).text;
        const auto odd = std::find_if(text.begin(), text.end(), [](char c) { return static_cast<unsigned char>(c) < ' ' && c != '\n'; });
        check(odd == text.end(), std::format("{} has the character {} at {}", name, odd == text.end() ? 0 : int{*odd}, odd - text.begin()));
    }
}

/// What the last search only guesses counts for no less than what it does not find at all.
void a_guess_is_no_worse_than_nothing() {
    const Result r = analyze("planted");
    r.only_reached({"One", "Two", "Three"}, {});
    r.has("= " + r.at("One") + UNCONFIRMED + " " + r.at("Two") + UNCONFIRMED + " " + r.at("Three") + UNCONFIRMED + ", (");
    r.has("; 1 only found by an earlier search; 2 only a guess in the last search)");
    r.json_has("{\"to\":\"" + r.at("One") + "\",\"proof\":\"Likely\"}");
}
/// A call only never returns if it is known where all ways through the routine end.
void calls_can_return_in_a_way_that_was_not_found() {
    const Result r = analyze("openreturn");
    r.has("; lane ends: no way back from the routine called here was found, but one may be missing: see " + r.at("Leave") + "\n");
    r.has("; lane ends: the routine called here never returns\n");
}
/// The searches still find what is left out for a while. So nothing else is said about it if the
/// analysis is stopped right after it has come back.
void what_is_left_out_was_found() {
    bool back = false;
    for (size_t passes = 1; passes < 100; passes++) {
        Options options;
        options.max_passes = passes;
        const Result r = analyze("instep5", options);
        check(r.text.find("; 1 only found by an earlier search)") == std::string::npos, std::format("wrong after {} passes", passes));
        if (r.text.find("INCOMPLETE") == std::string::npos) break;
        back = r.text.find("= 00:019E~ 00:01A2~, (") != std::string::npos;
    }
    check(back, "it never came back in the last pass");
}
/// Each number of rounds gives another end of the text, and only one of them is right. So none of them
/// makes the bytes of the text certain code.
void loops_leave_what_their_last_round_gives() {
    const auto only_guesses = [](const std::string& name, const std::vector<std::pair<std::string, std::string>>& texts) {
        const Result r = analyze(name);
        const auto number = [&](const std::string& label) { return std::stoi(r.at(label).substr(3), nullptr, 16); };
        const std::string l = line_at(r, "Leave");
        for (const auto& [first, behind] : texts) {
            for (int at = number(first); at < number(behind); at++) {
                const size_t n = l.find(std::format("00:{:04X}", at), l.find(" to "));
                if (n == std::string::npos) continue;
                check(l.substr(n + 7, 1) == "?", std::format("00:{:04X} is in the text, and it says: {}", at, l));
            }
        }
        return r;
    };
    only_guesses("lastround", {{"Text", "Behind"}})
        .has("too many combinations to try them all; a loop counts it up, and how often that goes around is not known");
    // The sets find these. They know the counter and the pointer, but not which values go together.
    only_guesses("counted", {{"Text", "Behind"}, {"Second", "BehindSecond"}});
}
/// A jump inside the loop goes to what every round gives.
void jumps_inside_a_loop_see_every_round() {
    const Result r = analyze("everyround");
    r.has("(too many combinations to try them all; ");
    r.json_has("{\"to\":\"" + r.at("Routines") + "\",\"proof\":\"Proven\"}");
    check(r.json.find("\"proof\":\"Guess\"") == std::string::npos, "a guess: " + line_at(r, "Go"));
}
void addresses_stored_whole_count_by_themselves() {
    const Result r = analyze("wholeword");
    r.only_reached({"First", "Second"}, {});
    r.has("= " + r.at("First") + "~ " + r.at("Second") + "~, (");
}
void addresses_stored_whole_need_their_bank() {
    const Result r = analyze("withbank");
    r.has("= " + r.at("Known") + "~, (");
}
/// The bank that a far call has selected belongs to its own address, not to one that a handler has stored.
void addresses_go_with_the_bank_beside_them() {
    analyze("bankpairs").only_reached({"First", "Second", "Third", "Fourth"}, {"WrongFirst", "WrongSecond", "WrongThird", "WrongFourth"});
    // If the handler stores the address alone, the bank stays.
    analyze("bankstays").only_reached({"First", "Second", "Third", "Instead"}, {"WrongFirst", "WrongSecond"});
}
/// Code that a handler only seems to run says nothing for certain about what it stores.
void guesses_put_no_addresses_into_handlers() {
    const Result r = analyze("behindguess");
    r.only_reached({"Part", "Sound", "First", "Second"}, {});
    for (const char* name : {"First", "Second"}) r.json_has("\"targets\":[{\"to\":\"" + r.at(name) + "\",\"proof\":\"Proven\"}],\"complete\":false");
    r.has("a handler that runs code which is only a guess can store something else there, and that was left out");
}
void a_target_does_not_vouch_for_itself() {
    const Result r = analyze("selfmade");
    r.has("= " + r.at("First") + "~ " + r.at("Own") + "? " + r.at("Other") + "?, (");
}
void targets_are_not_blamed_for_code_that_runs_anyway() {
    const Result r = analyze("blamed");
    r.only_reached({"T0", "T1", "T2", "T3"}, {});
    r.has("= " + r.at("T0") + " " + r.at("T1") + " " + r.at("T2") + " " + r.at("T3") + "\n");
}
void a_time_limit_still_gives_a_labelled_result() {
    Options options;
    options.time_limit = std::chrono::seconds(0);
    const Result r = analyze("tables", options);
    r.has("INCOMPLETE: the time limit");
    check(r.json.find("\"incomplete\":null") == std::string::npos, "not marked as incomplete");
}

/// The line for the instruction at `label`, plus `offset` bytes, with the names in it.
std::string named_line(const Result& r, const std::string& label, int offset = 0) {
    return line_at({r.named, r.json, r.named, r.labels}, label, offset);
}

/// A cell has a name if some instruction always stores to it, whether it has the address in it or in
/// a register. Other cells keep their address, even if they are read by it.
void cells_with_a_fixed_address_have_a_name() {
    const Result r = analyze("globals");
    const auto defined = [&](const std::string& address, const std::string& label, int offset = 0) {
        const std::string at = r.at(label);
        r.has_named(std::format("\nDEF g_{0} EQU ${0}     ; stored at {1}{2:04X}\n", address, at.substr(0, 3), std::stoi(at.substr(3), nullptr, 16) + offset));
    };
    defined("C0A0", "Direct");
    defined("FFE0", "Direct", 3);
    defined("C0B0", "Both");
    defined("C0B1", "Both");
    defined("C0A5", "Increase", 3);
    defined("C0A6", "Increase", 7);
    defined("FFE5", "InHighRam");
    r.has_named("    ld [g_C0A0], a             ; " + r.at("Direct") + "  [g_C0A0] = $00\n");
    r.has_named("    ldh [g_FFE0], a            ; ");
    r.has_named("    ld [g_C0B0], sp            ; " + r.at("Both") + "  [g_C0B0] = $FF, [g_C0B1] = $DF\n");
    r.has_named("  [g_C0A5] = [g_C0A5]_powerup + $01\n");
    r.has_named("; takes   [g_C0A5] = [g_C0A5]_powerup + $01\n");
    r.has_named("  A = [g_C0A5]_in, at g_C0A5\n");
    // Only read, one of several, or only read by its address.
    r.has_named("    ld a, [$C0AA]              ; " + r.at("OnlyRead") + "  A = [$C0AA]_powerup\n");
    r.has_named(", at $C300-$C3FF\n");
    r.has_named("    ld a, [$C310]              ; ");
    r.has_named(", at $C0C0 $C0D0\n");
    r.has_named("    ld a, [$C0C0]              ; ");
    r.has_named("    ld a, [$C400]              ; ");
    for (const char* none : {"g_C0AA", "g_C310", "g_C0C0", "g_C0D0", "g_C400"})
        check(r.named.find(none) == std::string::npos, std::string(none) + " has no store of its own:\n" + r.named);
    // The bank stays in front.
    const Result banks = analyze("rambanks");
    banks.has_named("\nDEF g_A000 EQU $A000 ");
    banks.has_named("[2:g_A000] = $06");
    check(banks.named.find(":$A000]") == std::string::npos, "one cell has two names:\n" + banks.named);
}

/// Hardware registers have one name everywhere, also those that are only read.
void hardware_registers_have_a_name() {
    const Result r = analyze("globals");
    r.has_named(std::format("\nDEF rLCDC EQU $FF40      ; stored at {} {}{:04X}\n", r.at("Screen"), r.at("Pointer").substr(0, 3),
                            std::stoi(r.at("Pointer").substr(3), nullptr, 16) + 3));
    r.has_named("\nDEF rLY EQU $FF44\n");
    r.has_named("    ldh [rLCDC], a             ; " + r.at("Screen") + "  [rLCDC] = $91\n");
    r.has_named("    ldh a, [rLY]               ; " + r.at("Line") + "  A = [rLY]@" + r.at("Line") + "\n");
    r.has_named("    ld hl, rLCDC               ; " + r.at("Pointer") + "  HL = $FF40\n");
    check(r.named.find("[LCDC]") == std::string::npos && r.named.find("[$FF40]") == std::string::npos, "one register has two names:\n" + r.named);
}

/// A number that is loaded into a pair of registers is only an address if it is used as one, as it is.
void numbers_are_not_taken_for_addresses() {
    const Result r = analyze("globals");
    const auto loads = [&](const std::string& label, const std::string& what) {
        const std::string l = named_line(r, label);
        check(l.starts_with("    ld " + what + " "), label + " should load " + what + ": " + l);
    };
    loads("AsAddress", "de, g_FFE0");
    loads("AsDistance", "de, $FFE0");
    loads("Moved", "bc, g_C0A0");
    loads("Saved", "hl, g_C0A0");
    loads("Given", "hl, g_C0A5");
    loads("Kept", "hl, g_C0A5");
    loads("Replaced", "hl, $C0A5");
    loads("Joined", "hl, $C0A5");
    loads("Changed", "hl, $C0A5");
    loads("Behind", "hl, $C0A5");
}

/// The JSON keeps its texts and says which cells have a name.
void names_are_listed_for_programs() {
    const Result r = analyze("globals");
    r.json_has("{\"name\":\"g_C0A0\",\"address\":\"$C0A0\",\"cell\":\"[$C0A0]\",\"possible\":true,\"guess\":false,\"stored_at\":[\"" +
               r.at("Direct") + "\"]}");
    r.json_has("{\"name\":\"rLCDC\",\"address\":\"$FF40\",\"cell\":\"[LCDC]\",");
    r.json_has("{\"name\":\"[$C0A5]_powerup\",\"kind\":\"Init\",\"values\":[],\"global\":\"g_C0A5\"}");
    r.json_has("{\"name\":\"[$C0AA]_powerup\",\"kind\":\"Init\",\"values\":[]}");
    r.json_has("\"leads_to\":[\"$C0A5\"],\"estimated\":false,\"unknown\":false,\"global\":\"g_C0A5\"}");
    check(r.json.find("[g_") == std::string::npos, "a text in the JSON has a name in it");
    // What only a guess stores is no less a global, but the listing says so.
    analyze("guessedway").has_named(", only by code that is a guess\n");
    analyze("contradict").has_named(", only by code that cannot run\n");
}

/// The registers and cells that the header of a routine lists as returned, in that order.
std::string returned_by(const Result& r, const std::string& label) {
    const std::string name = "Sub_00_" + r.at(label).substr(3) + ":", start = "; returns ";
    std::string all;
    for (const std::string& l : lines(r.text)) {
        if (l == name) return all;
        if (l.starts_with("; ====")) all.clear();
        if (l.starts_with(start)) all += (all.empty() ? "" : " ") + l.substr(start.size(), l.find(" = ") - start.size());
    }
    check(false, label + " is no routine:\n" + r.text);
    return all;
}
void returns(const Result& r, const std::string& label, const std::string& wanted) {
    const std::string all = returned_by(r, label);
    check(all == wanted, label + " returns '" + all + "', not '" + wanted + "':\n" + r.text);
}

void results_without_an_effect_are_left_out() {
    const Result r = analyze("leftout");
    // Each caller loads A right after the call. The other cell is never read.
    returns(r, "Unused", "[$C000]");
    // One of two callers uses it.
    returns(r, "Shared", "A");
    // It is read, but ends where nobody looks. So does a counter that only counts itself.
    returns(r, "Faint", "");
    // B and C are saved and restored by the next call, and only B is used after that.
    returns(r, "Pair", "B");
    returns(r, "Saves", "");
    // A routine that ends with a jump to another one returns what that leaves.
    returns(r, "Tail", "E");
    returns(r, "Last", "E");
    // The same if the other one was found later, and is walked in both.
    returns(r, "Early", "L");
    returns(r, "Late", "L");
    r.has("21 results of routines are left out because they have no effect after a return: 13 of 19 registers, 6 of 6 flags, 2 of 3 cells in work RAM and high RAM\n");
    r.json_has("\"results\":{\"B\":\"[DIV]@" + r.at("Pair") + "\",\"ROMbank\"");
}

void what_handlers_read_has_an_effect() {
    const Result r = analyze("handleruse");
    returns(r, "Hidden", "");
    returns(r, "Seen", "[$C000]");
}

void what_can_be_read_has_an_effect() {
    // A page that a pointer leads to, and one that is copied to the sprites.
    returns(analyze("readspage"), "Stores", "[$C180] [$C280]");
    // Any cell, but not what the caller has pushed.
    const Result r = analyze("readsall");
    returns(r, "Stores", "[$C000]");
    returns(r, "Pushed", "");
    // Code that is not known, behind a jump or behind a `ret` that may lead elsewhere.
    returns(analyze("jumpsaway"), "Gives", "B [$C000]");
    returns(analyze("partly"), "Shares", "D E");
    // A call that ends a piece of code, but not the routine.
    check(returned_by(analyze("behindcall"), "Copy").starts_with("D E H L "), "the next call uses them");
}

void coarse_readers_leave_cells_alone() {
    // A loop that only counts the lower half of an address which two callers hand over.
    const Result r = analyze("lowhanded");
    // Which half comes with which one is not known.
    r.has("at $C010-$C012 $C090-$C092 $FF10-$FF12 $FF90-$FF92");
    returns(r, "Stores", "[$FF90]");
    // The hardware cannot copy high RAM to the sprites.
    returns(analyze("anypage"), "Stores", "[$C080]");
}

void saved_registers_are_left_alone() {
    const Result r = analyze("savedabove");
    returns(r, "ForReads", "");
    returns(r, "ForSaves", "B");
    returns(r, "ForJump", "");
    returns(r, "ForPop", "B");
    // Without a limit, the stack ends above the cells.
    const Result s = analyze("nohandlerlimit");
    returns(s, "Saved", "");
    returns(s, "Cells", "[$C100] [SCY]");
}

void stores_in_another_bank_end_nothing() {
    Options color;
    color.cgb = true;
    returns(analyze("bankuse", color), "Stores", "[?:$D000-$D001]");
    // Any other Game Boy has only one bank, so there the store after the call ends it.
    returns(analyze("bankuse"), "Stores", "[$D001]");
}

void loops_can_count_only_the_low_byte() {
    const Result r = analyze("lowloop");
    r.has("at $FF80-$FF83");
    r.has("at $FF90-$FF92");
    r.has("Interrupts that can be enabled: VBlank\n");
    r.only_reached({"Copies", "Counts"}, {"NoLcd"});
    branches(r, {}, {{"TooFar", 0}});
}
void what_is_put_back_enables_nothing_new() {
    const Result r = analyze("saveints");
    r.has("Interrupts that can be enabled: VBlank, Timer\n");
    r.only_reached({"Restores"}, {"NoLcd", "NoSerial", "NoJoypad"});
    // Something unknown is stored in the cell here, before it is put back.
    analyze("otherints").only_reached({"Lcd", "Joypad"}, {});
}
void what_was_never_saved_enables_anything() {
    // What the cell held when the power came on, or what an earlier run left in RAM of the cartridge.
    for (const char* name : {"startvalue", "startsaved"}) {
        const Result r = analyze(name);
        r.has("Interrupts that can be enabled: VBlank, LCD, Timer, Serial, Joypad\n");
        r.only_reached({"Timer", "ByTimer"}, {});
        branches(r, {"NotYet"}, {});
    }
}
void estimates_enable_nothing() {
    const Result r = analyze("aboutenable");
    r.has("at about $FF90-$FFFF\n");
    r.has("Interrupts that can be enabled: VBlank\n");
    r.only_reached({"Stored"}, {"Timer"});
}
void an_index_without_a_limit_is_one_in_steps_too() {
    const Result r = analyze("stepindex");
    check(r.text.find("not certain that this is what is here") == std::string::npos, "the store counts for the code");
    branches(r, {}, {{"Same", -2}});
}
void anything_can_stand_behind_a_call() {
    analyze("textcall").only_reached({"Message", "Place", "Done", "AfterMessage", "Again"}, {});
}
void code_goes_on_behind_what_a_routine_skips() {
    const Result r = analyze("skipargs");
    r.only_reached({"Behind", "Good", "GoodToo"}, {"Bad"});
    r.has("(some computed table entries are not code)");
}
/// The list with these two targets in the JSON, up to whether it is complete.
std::string two_targets(const Result& r, const std::string& first, const std::string& second) {
    return "\"targets\":[{\"to\":\"" + r.at(first) + "\",\"proof\":\"Proven\"},{\"to\":\"" + r.at(second) +
           "\",\"proof\":\"Proven\"}],\"complete\":";
}
void lists_without_all_callers_are_not_complete() {
    const Result r = analyze("cutcall");
    r.only_reached({"First", "Second", "Third", "Fourth"}, {"Fifth"});
    r.json_has(two_targets(r, "First", "Second") + "false,\"problem\":\"no way back from the call at " + r.at("Cut") +
               " was followed, so values can be missing\"");
    // Every value of this index is there, whoever comes from there.
    r.json_has(two_targets(r, "Third", "Fourth") + "true,\"problem\":null");
}
void a_table_behind_a_call_is_no_missing_code() {
    const Result r = analyze("tablecall");
    r.has("(some computed table entries are not code)");
    r.json_has(two_targets(r, "First", "Second") + "true,\"problem\":null");
}
void stores_on_every_register_enable_nothing() {
    const Result r = analyze("untilequal");
    r.has("at $FF00-$FFFF\n");
    r.has("Interrupts that can be enabled: VBlank\n");
    r.only_reached({"Stored"}, {"Timer"});
}
void handlers_that_nothing_enables_are_taken_out() {
    // Only code that is not reached after all would enable the timer.
    const Result r = analyze("gonehandler");
    r.has("Interrupts that can be enabled: VBlank\n");
    r.only_reached({"First", "Second", "Third"}, {"Never", "Timer"});
}
void interrupts_can_be_enabled_through_a_pointer() {
    const Result r = analyze("latemask");
    r.has("Interrupts that can be enabled: VBlank, LCD, Timer\n");
    r.only_reached({"Timer", "ByTimer"}, {});
    branches(r, {"NotYet"}, {});
}

void json_is_well_formed() {
    for (const std::string name : {"merge", "calls", "hram", "states", "tables", "banks", "ints", "openend", "lostway", "lostends", "openindex", "longhalves", "longknown", "bigrecords", "knownrecords", "ownrecords", "wrongbank", "records", "edgetable", "walkedtoooften", "fillwalk", "nothingat38", "longat38", "pushjump", "stack", "openreturn", "lastround", "counted", "everyround", "far", "ramtable", "unread", "pointers", "bounds", "byhand", "tableend", "copies", "contradict", "rounds", "halfpatch", "alias", "polls", "repeats", "wide", "handover", "shared", "turns", "twocopies", "rambanks", "rammode", "quiet", "clobber", "scratch", "copyloop", "doubts", "noreturn", "hook", "workbank", "readback", "pushedback", "overread", "otherbank", "nested", "helper", "checked", "oldbank", "chain", "onehalf", "whichtable", "jumprow", "gaps", "shifted", "filler", "manychecks", "joined", "comeback", "twotasks", "between", "notask", "apart", "cleared", "mixture", "softreset", "regptr", "halfbytes", "halfjump", "halfstack", "echo", "echobank", "echojump", "echopair", "pastram", "planted", "maybenull", "inorder", "slots", "interrupted", "halfbyte", "eitherhalf", "otherway", "latehit", "afterdi", "passedon", "taskword", "preempt", "aftercall", "taskturns", "anybyte", "newstart", "guessedway", "bankzero", "scenes", "offsets", "behind", "twopages", "secondpage", "carrytable", "carrylater", "databehind", "chosen", "inside", "operand", "after", "saved", "stub", "farcall", "recovered", "masked", "farback", "sharedret", "deepret", "smashed", "partly", "laterway", "commands", "unevenret", "nextstate", "hiddenstore", "movedback", "roundabout", "latejump", "latecond", "insidetext", "latecall", "condret", "toomany", "evenly", "nostack", "anybank", "ownbank", "fixedbank", "mainbank", "eitherbank", "idleway", "badcallee", "manycalls", "somecopies", "noreset", "fromone", "luck", "nullslot", "operands", "versions", "rehook", "overlaid", "overwritten", "builtup", "buffer", "bitops", "pastend", "reused", "handed", "unrolled", "aimed", "array", "restless", "unsure", "picture", "picturehook", "behindcall", "carries", "outdated", "lookups", "swing", "anyorder", "instep", "instep2", "instep3", "instep4", "instep5", "instep6", "twonotes", "midway", "halves", "sharedend", "bankword", "lonehalf", "runastray", "midloop", "noram", "waitbank", "callersbank", "neverway", "stepbystep", "pointedword", "lookbetween", "wholeword", "withbank", "bankpairs", "bankstays", "behindguess", "lowzero", "firsttime", "selfmade", "blamed", "guessedstack", "neverset", "nevertested", "stackloop", "oldstack", "somestack", "maybestack", "globals", "leftout", "handleruse", "readspage", "readsall", "jumpsaway", "bankuse", "lowloop", "saveints", "otherints", "startvalue", "startsaved", "latemask", "savedabove", "nohandlerlimit", "lowhanded", "anypage", "gonehandler", "aboutenable", "untilequal", "textcall", "skipargs", "cutcall", "tablecall", "stepindex"}) {
        std::string open;
        bool text = false, escaped = false;
        for (const char c : analyze(name).json) {
            if (escaped) {
                escaped = false;
            } else if (text && c == '\\') {
                escaped = true;
            } else if (c == '"') {
                text = !text;
            } else if (text) {
                check(static_cast<unsigned char>(c) >= ' ', name + ": control character in a string");
            } else if (c == '{' || c == '[') {
                open += c;
            } else if (c == '}' || c == ']') {
                check(!open.empty() && open.back() == (c == '}' ? '{' : '['), name + ": wrong bracket");
                open.pop_back();
            }
        }
        check(open.empty() && !text, name + ": unbalanced");
    }
}

}  // namespace

#define TEST(name) {#name, name}

int main(int argc, char** argv) {
    return run_tests({TEST(paths_that_disagree_get_a_symbol), TEST(cells_nobody_reads_get_a_symbol),
                      TEST(pointers_are_evaluated_in_their_scope), TEST(checks_limit_values_from_memory), TEST(return_addresses_can_be_pushed_by_hand),
                      TEST(little_memory_changes_nothing),
                      TEST(each_caller_gets_its_own_result),
                      TEST(copied_code_is_followed), TEST(later_passes_find_later_states),
                      TEST(conditions_limit_jump_tables), TEST(banks_are_tracked), TEST(small_cartridges_can_select_bank_0),
                      TEST(only_enabled_interrupts_are_walked), TEST(stack_tricks_are_followed),
                      TEST(far_tables_and_patched_jumps_are_followed),
                      TEST(patched_operands_are_not_taken_for_certain),
                      TEST(different_code_can_be_at_one_place),
                      TEST(handlers_in_ram_can_be_replaced),
                      TEST(copies_over_copies_are_told_apart),
                      TEST(overwritten_code_is_not_certain),
                      TEST(cleared_operands_are_not_certain), TEST(copied_zeros_are_certain), TEST(the_first_target_is_the_one_that_was_copied),
                      TEST(changing_data_is_no_code),
                      TEST(bit_numbers_can_be_computed),
                      TEST(false_addresses_do_not_count_as_changes),
                      TEST(code_and_variables_can_share_memory),
                      TEST(handed_over_numbers_are_known),
                      TEST(unrolled_fills_are_no_code), TEST(pointers_can_change_code), TEST(arrays_do_not_change_half_an_address_in_code), TEST(code_that_keeps_changing_is_not_certain), TEST(uncertain_code_does_not_speak_against_tables), TEST(pictures_do_not_change_code_in_ram), TEST(pictures_do_not_change_jumps_in_ram), TEST(stores_behind_uncertain_code_count), TEST(carries_go_with_the_index),
                      TEST(tables_in_ram_are_not_read_from_rom), TEST(what_emulated_play_turned_up),
                      TEST(contradictions_are_found), TEST(guesses_do_not_rule_out_code), TEST(pointers_can_mean_the_same_cell),
                      TEST(waiting_can_take_any_number_of_rounds), TEST(every_reading_is_its_own),
                      TEST(wide_stores_count_everywhere), TEST(shared_code_lists_every_address), TEST(calls_hand_over_what_pointers_changed),
                      TEST(rounds_and_calls_are_told_apart), TEST(executed_calls_store_through_pointers), TEST(copies_read_for_themselves), TEST(banks_of_ram_are_told_apart),
                      TEST(registers_do_not_read_back_what_was_written), TEST(registers_behind_pointers_do_not_read_back), TEST(missing_ram_keeps_nothing), TEST(nothing_can_be_pushed_in_rom), TEST(stacks_can_lose_what_was_saved), TEST(stacks_of_guessed_code_are_named), TEST(half_bytes_read_back_by_half), TEST(stacks_keep_whole_addresses), TEST(loops_with_an_unknown_counter_go_on), TEST(tests_of_what_is_never_set_go_both_ways), TEST(what_was_stored_before_is_there_under_a_symbol), TEST(stacks_are_followed_where_ways_meet), TEST(work_ram_can_be_used_at_two_addresses), TEST(words_end_where_a_copy_of_ram_does), TEST(two_numbers_lead_to_no_table), TEST(loops_seem_to_run_into_the_copy), TEST(a_guess_is_no_worse_than_nothing), TEST(calls_can_return_in_a_way_that_was_not_found), TEST(loops_leave_what_their_last_round_gives), TEST(jumps_inside_a_loop_see_every_round), TEST(what_is_left_out_was_found), TEST(pointers_to_ram_are_not_zero), TEST(pushed_addresses_are_returned_to), TEST(wide_tables_end_at_nonsense), TEST(tables_behind_calls_are_no_code), TEST(calls_of_the_routine_at_38_are_no_filler), TEST(early_checks_are_not_forgotten), TEST(shared_calls_are_left_by_each_routine), TEST(what_comes_back_twice_can_be_different), TEST(tasks_do_not_share_registers), TEST(tasks_start_where_a_copied_table_says), TEST(not_every_byte_before_an_address_is_a_call), TEST(a_known_table_is_read_with_the_bank_before_a_call), TEST(cells_change_before_a_call_returns_again), TEST(switches_in_false_code_are_forgotten), TEST(ways_that_are_never_taken_do_not_count), TEST(helpers_go_back_to_their_call), TEST(a_row_of_jumps_is_a_table), TEST(gaps_in_wide_tables_are_filled), TEST(half_an_address_can_change), TEST(halves_are_put_together_in_order), TEST(interrupts_come_between_two_halves), TEST(every_byte_is_listed_anyway), TEST(a_byte_can_change_half_an_address), TEST(half_an_address_joins_what_a_pointer_stored), TEST(pointers_do_not_grow_by_themselves), TEST(words_behind_pointers_change_by_halves), TEST(something_looks_before_a_loop_goes_on), TEST(pointers_change_words_in_every_bank), TEST(pointers_can_be_found_out_late), TEST(handlers_can_leave_one_of_two_addresses), TEST(handlers_were_there_before_a_call), TEST(other_tasks_store_addresses), TEST(calls_tell_what_changed_since), TEST(clearing_an_address_does_not_hide_it), TEST(lists_of_scripts_end_where_the_first_one_starts), TEST(lists_end_there_with_an_offset_as_well), TEST(slots_behind_a_table_are_no_entries), TEST(each_table_of_a_jump_is_read_to_its_end), TEST(shared_code_is_shown_where_it_is_certain), TEST(half_an_address_is_no_table_entry), TEST(a_table_seen_from_the_middle_ends_where_its_code_starts), TEST(tables_end_where_another_jump_leads), TEST(a_carry_belongs_to_its_index), TEST(ways_that_join_come_before_what_is_older), TEST(tables_can_start_behind_a_routine), TEST(slots_anywhere_are_no_table), TEST(a_table_at_the_start_of_the_rom_has_nothing_in_front), TEST(outdated_targets_are_not_proven), TEST(outdated_targets_are_not_forgotten), TEST(targets_that_come_and_go_are_not_proven), TEST(the_surest_copy_of_a_jump_counts), TEST(targets_do_not_start_inside_better_code), TEST(hidden_entries_stay), TEST(targets_come_back), TEST(contradictions_come_to_an_end), TEST(targets_can_lead_back_to_better_code), TEST(jumps_say_all_that_is_missing), TEST(handlers_can_start_the_program_over), TEST(the_start_has_no_caller), TEST(checks_can_choose_a_table), TEST(one_return_can_make_several_calls), TEST(routines_can_return_to_themselves), TEST(routines_can_return_to_each_other), TEST(thousands_of_routines_can_run_in_a_row), TEST(checks_count_after_paths_meet), TEST(banks_are_mostly_restored), TEST(banks_of_callers_are_mostly_restored), TEST(far_calls_know_their_bank), TEST(banks_that_are_left_out_are_missing), TEST(calls_can_have_data_behind_them), TEST(pushed_addresses_count_on_every_path), TEST(helpers_return_behind_their_jump), TEST(helpers_return_behind_a_jump_that_is_found_later), TEST(odd_returns_say_where_they_lead), TEST(what_open_routines_leave_is_not_certain), TEST(a_table_is_taken_as_a_whole), TEST(records_are_as_long_as_the_factor_of_their_index), TEST(one_table_in_several_banks_is_a_guess), TEST(records_in_several_banks_are_no_guesses), TEST(table_at_the_end_of_the_first_bank_is_no_guess), TEST(walks_do_not_go_through_unused_space), TEST(nobody_calls_what_runs_into_a_handler), TEST(what_a_jump_no_longer_lists_is_not_certain), TEST(helpers_that_push_their_target_belong_to_their_caller), TEST(halves_of_long_values_stay_together), TEST(executed_calls_can_end_inside), TEST(executed_calls_can_skip_data), TEST(pushed_addresses_keep_their_bank), TEST(operands_are_no_calls), TEST(own_return_addresses_can_be_replaced), TEST(lost_return_addresses_are_found_in_the_caller), TEST(odd_returns_are_not_ruled_out), TEST(uneven_paths_return_to_the_caller), TEST(rom_is_no_stack), TEST(banks_are_not_tried_for_every_address), TEST(masked_indexes_have_few_values), TEST(trying_values_does_not_hide_what_is_stored), TEST(unknown_stores_do_not_hide_targets), TEST(calls_come_back_to_their_bank), TEST(pushed_table_entries_are_jumps), TEST(return_addresses_can_be_moved), TEST(shared_returns_lead_everywhere),
                      TEST(interrupts_have_been_there_before), TEST(handlers_without_a_known_end_store_something), TEST(handlers_that_do_not_restore_registers_are_noticed),
                      TEST(scratch_cells_are_followed), TEST(witnessed_targets_are_followed),
                      TEST(pointers_that_move_together_stay_apart), TEST(assumptions_are_listed), TEST(stores_that_reach_the_stack_are_counted), TEST(guesses_do_not_lose_registers), TEST(routines_that_do_not_return_are_told_apart), TEST(loops_are_followed_to_their_end), TEST(wrong_targets_do_not_spoil_their_jump), TEST(addresses_stored_whole_count_by_themselves), TEST(addresses_stored_whole_need_their_bank), TEST(addresses_go_with_the_bank_beside_them), TEST(guesses_put_no_addresses_into_handlers), TEST(a_target_does_not_vouch_for_itself), TEST(targets_are_not_blamed_for_code_that_runs_anyway), TEST(idle_ways_do_not_hide_others), TEST(loops_can_be_entered_in_the_middle),
                      TEST(guesses_do_not_hide_a_patched_jump),
                      TEST(tables_can_have_the_high_byte_first), TEST(one_jump_can_use_two_tables),
                      TEST(tables_end_where_known_code_starts), TEST(copies_of_a_jump_keep_their_own_targets),
                      TEST(unlimited_tables_need_guessing_or_every_slot), TEST(results_do_not_change_between_runs),
                      TEST(the_listing_is_plain_text), TEST(a_time_limit_still_gives_a_labelled_result),
                      TEST(cells_with_a_fixed_address_have_a_name), TEST(hardware_registers_have_a_name), TEST(numbers_are_not_taken_for_addresses),
                      TEST(names_are_listed_for_programs),
                      TEST(results_without_an_effect_are_left_out), TEST(what_handlers_read_has_an_effect), TEST(what_can_be_read_has_an_effect), TEST(stores_in_another_bank_end_nothing), TEST(saved_registers_are_left_alone), TEST(coarse_readers_leave_cells_alone),
                      TEST(loops_can_count_only_the_low_byte), TEST(what_is_put_back_enables_nothing_new), TEST(what_was_never_saved_enables_anything), TEST(handlers_that_nothing_enables_are_taken_out), TEST(estimates_enable_nothing), TEST(stores_on_every_register_enable_nothing), TEST(anything_can_stand_behind_a_call), TEST(code_goes_on_behind_what_a_routine_skips), TEST(lists_without_all_callers_are_not_complete), TEST(a_table_behind_a_call_is_no_missing_code), TEST(an_index_without_a_limit_is_one_in_steps_too), TEST(interrupts_can_be_enabled_through_a_pointer),
                      TEST(json_is_well_formed)},
                     argc, argv);
}
