// Just enough of a test framework: named tests that throw when a check fails.

#pragma once

#include <cstdio>
#include <exception>
#include <functional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

struct Failure : std::runtime_error {
    using std::runtime_error::runtime_error;
};

inline void check(bool ok, const std::string& message) {
    if (!ok) throw Failure(message);
}

using Test = std::pair<const char*, std::function<void()>>;

/// Run all tests, or the ones named on the command line. Returns the exit code.
inline int run_tests(const std::vector<Test>& tests, int argc, char** argv) {
    const std::vector<std::string> only(argv + 1, argv + argc);
    int ran = 0, failed = 0;
    for (const auto& [name, body] : tests) {
        bool wanted = only.empty();
        for (const std::string& x : only) wanted = wanted || x == name;
        if (!wanted) continue;
        ran++;
        std::string problem;
        try {
            body();
        } catch (const std::exception& e) {
            problem = e.what();
        }
        failed += !problem.empty();
        std::printf("%s %s\n%s", problem.empty() ? "ok    " : "FAILED", name,
                    problem.empty() ? "" : (problem + "\n").c_str());
    }
    std::printf("%d of %d tests passed\n", ran - failed, ran);
    return failed > 0 || ran == 0;
}
