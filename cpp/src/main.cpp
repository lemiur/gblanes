#include "analysis.hpp"
#include "output.hpp"

#include <cctype>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <map>
#include <new>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <fcntl.h>
#include <io.h>
#endif

namespace fs = std::filesystem;
using namespace gblanes;

namespace {

constexpr const char* USAGE = R"(Usage: gblanes <rom> [options]

Walks a Game Boy ROM lane by lane and writes <name>.asm (annotated
disassembly) and <name>.json (scopes, ASTs, symbols, loops, jumps).

  -o, --out <dir>       where to write the results (default: current folder)
      --model <m>       dmg or cgb (default: cgb if the header says so)
      --entry <bb:aaaa> also walk a routine at this bank and address; repeatable
      --no-guess        do not follow jump table entries that are only guesses
      --witnesses <file> also follow computed jumps to where they were seen to go: one
                        `bb:aaaa bb:aaaa` (jump, target) per line, as recall writes it
      --export          also write <name>.sym (labels for debuggers) and
                        <name>.graph.json (the control flow graph, with all
                        expressions as one shared graph)
      --run-cap <n>     instructions to execute in a fixed loop (default 150000)
      --max-passes <n>  stop after this many passes (default 1000)
      --time-limit <s>  stop after this many seconds and report what is known
                        by then (default 0: no limit)
      --scratch <dir>   where to put temporary files, which can take several GB;
                        a fast drive helps (default: the system's folder for them)
      --memory <GB>     use at most about this much memory at a time
  -q, --quiet           do not report each pass
)";

fs::path to_path(const std::string& utf8) { return fs::path(std::u8string(utf8.begin(), utf8.end())); }

std::string to_text(const fs::path& p) {
    const std::u8string s = p.u8string();
    return {s.begin(), s.end()};
}

/// Parse all of `s`; nothing if it is not a number that fits.
template <class T>
std::optional<T> parse(std::string_view s, int base = 10) {
    T v{};
    const auto [end, error] = std::from_chars(s.data(), s.data() + s.size(), v, base);
    if (error != std::errc() || end != s.data() + s.size()) return std::nullopt;
    return v;
}

std::optional<Loc> parse_loc(std::string_view s) {
    const size_t colon = s.find(':');
    if (colon == std::string_view::npos) return std::nullopt;
    const auto bank = parse<uint16_t>(s.substr(0, colon), 16), addr = parse<uint16_t>(s.substr(colon + 1), 16);
    if (!bank || !addr) return std::nullopt;
    return loc(*bank, *addr);
}

struct Arguments {
    bool help = false, quiet = false, export_all = false;
    std::string rom;
    std::optional<fs::path> witnesses;
    fs::path out = ".";
    std::optional<bool> cgb;
    Options options;
};

Arguments parse_arguments(const std::vector<std::string>& args) {
    Arguments r;
    for (size_t i = 0; i < args.size(); i++) {
        const std::string& a = args[i];
        const auto value = [&]() -> const std::string& {
            if (i + 1 == args.size()) throw Error{a + " needs a value"};
            return args[++i];
        };
        const auto count = [&] {
            const std::string name = a, &v = value();
            const auto n = parse<uint32_t>(v);
            if (!n) throw Error{std::format("{}: '{}' is not a number from 0 to {}", name, v, UINT32_MAX)};
            return *n;
        };
        if (a == "-h" || a == "--help") {
            r.help = true;
            return r;
        } else if (a == "-o" || a == "--out") {
            r.out = to_path(value());
        } else if (a == "--model") {
            const std::string& m = value();
            if (m != "dmg" && m != "cgb") throw Error{std::format("unknown model '{}'; use dmg or cgb", m)};
            r.cgb = m == "cgb";
        } else if (a == "--entry") {
            const std::string& v = value();
            const auto l = parse_loc(v);
            if (!l) throw Error{std::format("bad location '{}'; use e.g. 01:4000", v)};
            r.options.entries.push_back(*l);
        } else if (a == "--witnesses") {
            r.witnesses = to_path(value());
        } else if (a == "--export") {
            r.export_all = true;
        } else if (a == "--no-guess") {
            r.options.guess = false;
        } else if (a == "--run-cap") {
            r.options.run_cap = count();
        } else if (a == "--max-passes") {
            r.options.max_passes = count();
        } else if (a == "--time-limit") {
            const uint32_t seconds = count();
            r.options.time_limit = seconds > 0 ? std::optional(std::chrono::seconds(seconds)) : std::nullopt;
        } else if (a == "--scratch") {
            Scratch::use_directory(value());
        } else if (a == "--memory") {
            Scratch::limit_memory(uint64_t{count()} << 30);
        } else if (a == "-q" || a == "--quiet") {
            r.quiet = true;
        } else if (a.starts_with('-')) {
            throw Error{std::format("unknown option {}\n\n{}", a, USAGE)};
        } else if (r.rom.empty()) {
            r.rom = a;
        } else {
            throw Error{std::format("unexpected argument '{}'", a)};
        }
    }
    if (r.rom.empty()) throw Error{USAGE};
    return r;
}

/// Why the last file operation failed.
Error file_error(const fs::path& p) {
#ifdef _WIN32
    const std::error_code e(static_cast<int>(_doserrno), std::system_category());
#else
    const std::error_code e(errno, std::generic_category());
#endif
    return {to_text(p) + ": " + e.message()};
}

std::vector<uint8_t> read_file(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) throw file_error(p);
    std::vector<uint8_t> data{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    if (in.bad()) throw file_error(p);
    return data;
}

/// Have `body` write a file.
template <class F>
void write_file(const fs::path& p, F body) {
    std::ofstream out(p, std::ios::binary);
    if (!out) throw file_error(p);
    body(out);
    out.close();
    if (!out) throw file_error(p);
}

void print(std::FILE* to, const std::string& text) {
    std::fwrite(text.data(), 1, text.size(), to);
    std::fflush(to);
}

/// Lines with a jump and one of its targets, such as `00:0033 01:4000`.
std::map<Loc, std::set<Loc>> read_witnesses(const fs::path& p, const Rom& rom) {
    const std::vector<uint8_t> data = read_file(p);
    std::istringstream in(std::string(data.begin(), data.end()));
    std::map<Loc, std::set<Loc>> out;
    std::string line;
    for (size_t n = 1; std::getline(in, line); n++) {
        std::istringstream words(line.substr(0, line.find(';')));
        std::string from, to, more;
        if (!(words >> from)) continue;
        const auto a = parse_loc(from);
        const auto b = words >> to ? parse_loc(to) : std::nullopt;
        if (!a || !b || words >> more || bank_of(*a) >= rom.banks || bank_of(*b) >= rom.banks) {
            throw Error{std::format("{}, line {}: expected two locations such as 00:0033 01:4000", to_text(p), n)};
        }
        out[*a].insert(*b);
    }
    return out;
}

void run(const std::vector<std::string>& args) {
    Arguments r = parse_arguments(args);
    if (r.help) {
        print(stdout, USAGE);
        return;
    }
    const fs::path path = to_path(r.rom);
    std::vector<uint8_t> data = read_file(path);
    Rom rom = [&] {
        try {
            return Rom(std::move(data));
        } catch (const Error& e) {
            throw Error{r.rom + ": " + e.text};
        }
    }();
    for (const Loc e : r.options.entries) {
        if (bank_of(e) >= rom.banks) {
            throw Error{std::format("--entry: bank {:02X} does not exist in this ROM", bank_of(e))};
        }
        if (is_banked(e) && !rom.can_map(bank_of(e))) {
            throw Error{std::format("--entry: this cartridge cannot have bank {:02X} at $4000", bank_of(e))};
        }
    }
    if (r.witnesses) r.options.witnesses = read_witnesses(*r.witnesses, rom);
    r.options.cgb = r.cgb.value_or((rom.cgb_flag & 0x80) != 0);
    const auto start = std::chrono::steady_clock::now();
    const auto seconds = [&] {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    };
    Analyzer a(std::move(rom), std::move(r.options));
    a.run_passes([&](const Analyzer& x) {
        if (r.quiet) return;
        print(stderr, std::format("pass {:2}: {} routines, {} scopes, {} lanes, {} nodes, {} walks, {:.1f}s\n",
                                  x.passes, x.f.size(), x.live_scopes().size(), x.lanes.size(), x.ar.len(), x.walks,
                                  seconds()));
    });
    std::error_code failed;
    fs::create_directories(r.out, failed);
    if (failed) throw Error{to_text(r.out) + ": " + failed.message()};
    const Report report(a);
    fs::path asm_path = r.out / path.stem(), json_path = asm_path;
    asm_path += ".asm";
    json_path += ".json";
    write_file(asm_path, [&](std::ostream& to) { report.disassembly(to); });
    write_file(json_path, [&](std::ostream& to) { report.json(to); });
    if (r.export_all) {
        fs::path sym_path = r.out / path.stem(), graph_path = sym_path;
        sym_path += ".sym";
        graph_path += ".graph.json";
        write_file(sym_path, [&](std::ostream& to) { report.symbol_file(to); });
        write_file(graph_path, [&](std::ostream& to) { report.graph(to); });
    }
    print(stdout, report.summary() + std::format("Wrote {} and {} in {:.1f}s\n", to_text(asm_path),
                                                 to_text(json_path), seconds()));
}

int guarded(const std::vector<std::string>& args) {
    std::string problem;
    try {
        run(args);
        return 0;
    } catch (const Error& e) {
        problem = e.text;
    } catch (const std::bad_alloc&) {
        problem = "out of memory; use --time-limit or --max-passes to get the results up to some point";
    } catch (const std::exception& e) {
        problem = std::string("internal error: ") + e.what();
    }
    while (!problem.empty() && std::isspace(static_cast<unsigned char>(problem.back()))) problem.pop_back();
    print(stderr, problem + "\n");
    return 1;
}

}  // namespace

#ifdef _WIN32
/// Show UTF-8 on the console while the program runs.
struct Utf8Console {
    UINT before = GetConsoleOutputCP();
    Utf8Console() { SetConsoleOutputCP(CP_UTF8); }
    ~Utf8Console() {
        if (before) SetConsoleOutputCP(before);
    }
};

int wmain(int argc, wchar_t** argv) {
    const Utf8Console console;
    _setmode(_fileno(stdout), _O_BINARY);
    _setmode(_fileno(stderr), _O_BINARY);
    std::vector<std::string> args;
    for (int i = 1; i < argc; i++) args.push_back(to_text(fs::path(argv[i])));
    return guarded(args);
}
#else
int main(int argc, char** argv) { return guarded(std::vector<std::string>(argv + 1, argv + argc)); }
#endif
