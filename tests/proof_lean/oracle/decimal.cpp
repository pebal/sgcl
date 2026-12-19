//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The C++ side of decimal's oracle (DESIGN 1574): it reads the lines of
// tests/proof_lean/oracle/decimal_inputs.py from its standard input, one call
// each of detail::round_div, detail::round_div_pow10 or decimal::rescale, and
// prints what the call gives, in the form tests/proof_lean/Oracle.lean prints
// what the model of that function gives for the same line;
// tools/proof_lean.py compares the two outputs whole (the ctest
// decimal_proof_lean_oracle, `--side oracle/decimal.cpp`).
#include <sgcl/core/aliases.h>
#include <sgcl/core/rounding.h>
#include <sgcl/math/big_integer.h>
#include <sgcl/math/decimal.h>

#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
    namespace math = sgcl::math;

    std::vector<std::string> split_on(const std::string& text, char sep) {
        std::vector<std::string> out;
        size_t at = 0;
        for (;;) {
            const size_t next = text.find(sep, at);
            if (next == std::string::npos) {
                out.push_back(text.substr(at));
                return out;
            }
            out.push_back(text.substr(at, next - at));
            at = next + 1;
        }
    }

    math::big_integer big(const std::string& text) {
        return math::big_integer::parse(text).value();
    }

    std::string text_of(const math::big_integer& v) {
        return std::string(v.to_string().as_string_view());
    }

    sgcl::rounding mode_of(const std::string& name) {
        static const char* const names[] = {"half_even", "half_up", "half_down", "up",
                                            "down",      "ceiling", "floor",     "unnecessary"};
        for (int i = 0; i < 8; ++i) {
            if (name == names[i]) {
                return sgcl::rounding(i);
            }
        }
        throw std::logic_error("no such mode: " + name);
    }

    std::string run(const std::vector<std::string>& f) {
        if (f[0] == "R" && f.size() == 5) {
            return text_of(math::detail::round_div(big(f[1]), big(f[2]), mode_of(f[3]), f[4] == "1"));
        }
        if (f[0] == "Q" && f.size() == 5) {
            return text_of(math::detail::round_div_pow10(big(f[1]), big(f[2]), std::stoll(f[3]), mode_of(f[4])));
        }
        if (f[0] == "E" && f.size() == 5) {
            const math::decimal r =
                math::decimal(big(f[1]), int32_t(std::stol(f[2]))).rescale(int32_t(std::stol(f[3])), mode_of(f[4]));
            return text_of(r.unscaled()) + " " + std::to_string(r.scale());
        }
        return "unknown line";
    }
}

int main() {
    std::ios::sync_with_stdio(false);
    std::string line;
    while (std::getline(std::cin, line)) {
        if (line.empty()) {
            continue;
        }
        const auto f = split_on(line, '\t');
        std::string out;
        try {
            out = run(f);
        } catch (const std::domain_error&) {
            out = "throw domain_error";
        } catch (const std::exception&) {
            out = "throw other";
        }
        std::cout << f[0] << ' ' << out << '\n';
    }
    return 0;
}
