//! Analyze the small programs in `tests/roms` and compare the results with what
//! their sources say must happen. Locations are looked up by label.

use gblanes::analysis::{Analyzer, Options};
use gblanes::output::Report;
use gblanes::rom::Rom;
use std::collections::HashMap;
use std::time::Duration;

struct Result {
    asm: String,
    json: String,
    labels: HashMap<String, String>,
}

fn options() -> Options {
    Options { cgb: false, run_cap: 150_000, max_passes: 60, guess: true, entries: vec![], time_limit: None }
}

fn analyze_with(name: &str, opt: Options) -> Result {
    let dir = concat!(env!("CARGO_MANIFEST_DIR"), "/tests/roms");
    let rom = Rom::new(std::fs::read(format!("{dir}/{name}.gb")).unwrap()).unwrap();
    let mut a = Analyzer::new(rom, opt);
    a.run_passes(|_| {});
    let report = Report::new(&mut a);
    let labels = std::fs::read_to_string(format!("{dir}/{name}.sym")).unwrap().lines()
        .filter(|l| !l.starts_with(';'))
        .filter_map(|l| l.split_once(' '))
        .map(|(at, label)| (label.to_string(), at.to_uppercase())).collect();
    Result { asm: report.disassembly(), json: report.json(), labels }
}

fn analyze(name: &str) -> Result { analyze_with(name, options()) }

impl Result {
    fn at(&self, label: &str) -> &str { &self.labels[label] }

    /// Whether the code at a label was found.
    fn reached(&self, label: &str) -> bool {
        let at = format!("; {}", self.at(label));
        self.asm.lines().any(|l| l.starts_with("    ") && l.split("  ").any(|part| part.trim() == at))
    }

    #[track_caller]
    fn has(&self, text: &str) {
        assert!(self.asm.contains(text), "{text:?} not found in:\n{}", self.asm);
    }

    #[track_caller]
    fn only_reached(&self, yes: &[&str], no: &[&str]) {
        for l in yes { assert!(self.reached(l), "{l} was not found:\n{}", self.asm); }
        for l in no { assert!(!self.reached(l), "{l} should not be reachable:\n{}", self.asm); }
    }
}

#[test]
fn paths_that_disagree_get_a_symbol() {
    let r = analyze("merge");
    let (join, spin) = (r.at("Start.join"), r.at("Start.spin"));
    r.has(&format!("; B@{join} = $01 | $02"));
    r.has(&format!("[$C000] = B@{join}"));
    // C is 7 on both paths, so it stays a plain value.
    r.has("[$C001] = $07");
    r.has(&format!("; B@{spin} = B@{spin} + $01 | B@{join}"));
    assert!(r.json.contains(&format!("\"at\":\"{spin}\"")), "loop not recorded");
    // The branch lane carries its condition.
    assert!(r.json.contains("\"condition\":\"[LY]@00:0150 == $90\""), "{}", r.json);
    assert!(r.json.contains("\"incomplete\":null"));
}

#[test]
fn each_caller_gets_its_own_result() {
    let r = analyze("calls");
    r.has("[$C000] = $08");
    r.has("[$C001] = $0F");
    r.has("[$C002] = [DIV]@00:0163 + $05");
    r.has("; returns A = A_in + $05");
    r.has("; takes   A = $03 | $0A | [DIV]@00:0163");
}

#[test]
fn copied_code_is_followed() {
    let r = analyze("hram");
    r.has("loop: runs 8192 times");
    r.has("Sub_RAM_FF80:");
    r.has("[DMA] = $C1");
    r.has("[$C200] = $33"); // copied by a helper with known arguments
    r.has("[$C201] = $00"); // cleared by the first loop
}

#[test]
fn later_passes_find_later_states() {
    let r = analyze("states");
    r.only_reached(&["State0", "State1", "State2"], &["Unused"]);
    r.has("1 indirect jumps: 1 proven");
}

#[test]
fn conditions_limit_jump_tables() {
    let r = analyze("tables");
    r.only_reached(
        &["T1a", "T1b", "T1c", "T2a", "T2b", "T3a", "T3b", "T3c"],
        &["T1bad", "T2bad"],
    );
}

#[test]
fn banks_are_tracked() {
    let r = analyze("banks");
    r.only_reached(&["One", "Two", "Three", "FarCall.back"], &[]);
    r.has("[$C000] = $03");
    r.has("[$C001] = $01");
}

#[test]
fn only_enabled_interrupts_are_walked() {
    let r = analyze("ints");
    r.only_reached(&["VBlank"], &["Never"]);
    r.has("Interrupts that can be enabled: VBlank, Timer");
    r.has("if [$FF85]_now@"); // changed by the handler
    r.has("[$C000] = $00"); // read before interrupts are on
    r.has("[$C001] = $09"); // saved and restored by the handler
}

#[test]
fn stack_tricks_are_followed() {
    let r = analyze("stack");
    r.only_reached(&["PushedTo", "SkipsCaller", "PushedTo.stop"], &["SkippedCode"]);
    r.has("restarts the main program at 00:0150");
}

#[test]
fn far_tables_and_patched_jumps_are_followed() {
    let r = analyze("far");
    r.only_reached(
        &["FarOne", "FarTwo", "NearA", "NearB", "PatchA", "PatchB", "Start.stop"],
        &["FarUnused", "NearUnused"],
    );
    r.has("3 indirect jumps: 3 proven");
}

#[test]
fn unlimited_tables_need_guessing_or_every_slot() {
    // Turning guesses off must never add code.
    let count = |r: &Result| r.asm.lines().filter(|l| l.starts_with("    ") && l.contains("; 00:")).count();
    let strict = analyze_with("tables", Options { guess: false, ..options() });
    assert!(count(&strict) <= count(&analyze("tables")));
    strict.only_reached(&["T1a", "T2b"], &["T1bad", "T2bad"]);
}

#[test]
fn results_do_not_change_between_runs() {
    for name in ["merge", "states", "tables", "far"] {
        let (a, b) = (analyze(name), analyze(name));
        assert!(a.asm == b.asm && a.json == b.json, "{name} differs");
    }
}

#[test]
fn a_time_limit_still_gives_a_labelled_result() {
    let r = analyze_with("tables", Options { time_limit: Some(Duration::ZERO), ..options() });
    r.has("INCOMPLETE: the time limit");
    assert!(!r.json.contains("\"incomplete\":null"));
}

#[test]
fn json_is_well_formed() {
    for name in ["merge", "calls", "hram", "states", "tables", "banks", "ints", "stack", "far"] {
        let r = analyze(name);
        let (mut open, mut text, mut escaped) = (vec![], false, false);
        for c in r.json.chars() {
            match c {
                _ if escaped => escaped = false,
                '\\' if text => escaped = true,
                '"' => text = !text,
                _ if text => assert!(c >= ' ', "{name}: control character in a string"),
                '{' | '[' => open.push(c),
                '}' => assert_eq!(open.pop(), Some('{'), "{name}"),
                ']' => assert_eq!(open.pop(), Some('['), "{name}"),
                _ => {}
            }
        }
        assert!(open.is_empty() && !text, "{name}: unbalanced");
    }
}
