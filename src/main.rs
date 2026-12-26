use gblanes::analysis::{Analyzer, Options};
use gblanes::output;
use gblanes::rom::{loc, Loc, Rom};
use std::path::PathBuf;
use std::time::{Duration, Instant};

const USAGE: &str = "\
Usage: gblanes <rom> [options]

Walks a Game Boy ROM lane by lane and writes <name>.asm (annotated
disassembly) and <name>.json (scopes, ASTs, symbols, loops, jumps).

  -o, --out <dir>       where to write the results (default: current folder)
      --model <m>       dmg or cgb (default: cgb if the header says so)
      --entry <bb:aaaa> also walk a routine at this bank and address; repeatable
      --no-guess        do not follow jump table entries that are only guesses
      --run-cap <n>     instructions to execute in a fixed loop (default 150000)
      --max-passes <n>  stop after this many passes (default 60)
      --time-limit <s>  stop after this many seconds and report what is known
                        by then (default 120; 0 for no limit)
  -q, --quiet           do not report each pass
";

fn parse_loc(s: &str) -> Option<Loc> {
    let (b, a) = s.split_once(':')?;
    Some(loc(u16::from_str_radix(b, 16).ok()?, u16::from_str_radix(a, 16).ok()?))
}

fn run() -> Result<(), String> {
    let mut args = std::env::args().skip(1);
    let (mut rom_path, mut out, mut model) = (None, PathBuf::from("."), None);
    let (mut entries, mut guess, mut run_cap, mut max_passes) = (vec![], true, 150_000, 60);
    let (mut quiet, mut time_limit) = (false, 120);
    while let Some(a) = args.next() {
        let mut value = || args.next().ok_or(format!("{a} needs a value"));
        match a.as_str() {
            "-h" | "--help" => {
                print!("{USAGE}");
                return Ok(());
            }
            "-o" | "--out" => out = value()?.into(),
            "--model" => {
                model = Some(match value()?.as_str() {
                    "dmg" => false,
                    "cgb" => true,
                    m => return Err(format!("unknown model '{m}'; use dmg or cgb")),
                })
            }
            "--entry" => {
                let v = value()?;
                entries.push(parse_loc(&v).ok_or(format!("bad location '{v}'; use e.g. 01:4000"))?);
            }
            "--no-guess" => guess = false,
            "--run-cap" => run_cap = value()?.parse().map_err(|e| format!("--run-cap: {e}"))?,
            "--max-passes" => max_passes = value()?.parse().map_err(|e| format!("--max-passes: {e}"))?,
            "--time-limit" => time_limit = value()?.parse().map_err(|e| format!("--time-limit: {e}"))?,
            "-q" | "--quiet" => quiet = true,
            _ if a.starts_with('-') => return Err(format!("unknown option {a}\n\n{USAGE}")),
            _ if rom_path.is_none() => rom_path = Some(PathBuf::from(a)),
            _ => return Err(format!("unexpected argument '{a}'")),
        }
    }
    let path = rom_path.ok_or(USAGE)?;
    let fail = |p: &PathBuf, e: std::io::Error| format!("{}: {e}", p.display());
    let data = std::fs::read(&path).map_err(|e| fail(&path, e))?;
    let rom = Rom::new(data).map_err(|e| format!("{}: {e}", path.display()))?;
    if let Some(e) = entries.iter().find(|&&e| e >> 16 >= rom.banks as u32) {
        return Err(format!("--entry: bank {:02X} does not exist in this ROM", e >> 16));
    }
    let cgb = model.unwrap_or(rom.cgb_flag & 0x80 != 0);
    let t = Instant::now();
    let mut a = Analyzer::new(rom, Options { cgb, run_cap, max_passes, guess, entries, time_limit: (time_limit > 0).then(|| Duration::from_secs(time_limit)) });
    a.run_passes(|a| {
        if !quiet {
            eprintln!(
                "pass {:2}: {} routines, {} scopes, {} lanes, {} nodes, {} walks, {:.1}s",
                a.passes, a.f.len(), a.live_scopes().len(), a.lanes.len(), a.ar.len(),
                a.walks, t.elapsed().as_secs_f64()
            );
        }
    });
    std::fs::create_dir_all(&out).map_err(|e| fail(&out, e))?;
    let stem = path.file_stem().unwrap_or_default().to_string_lossy().into_owned();
    let report = output::Report::new(&mut a);
    let (asm, json) = (out.join(format!("{stem}.asm")), out.join(format!("{stem}.json")));
    std::fs::write(&asm, report.disassembly()).map_err(|e| fail(&asm, e))?;
    std::fs::write(&json, report.json()).map_err(|e| fail(&json, e))?;
    print!("{}", report.summary());
    println!("Wrote {} and {} in {:.1}s", asm.display(), json.display(), t.elapsed().as_secs_f64());
    Ok(())
}

fn main() {
    if let Err(e) = run() {
        eprintln!("{}", e.trim_end());
        std::process::exit(1);
    }
}
