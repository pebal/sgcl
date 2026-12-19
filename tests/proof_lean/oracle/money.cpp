//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The C++ side of money's oracle (DESIGN 1546): it reads the lines of
// tests/proof_lean/oracle/money_inputs.py from its standard input, one call
// of a member each, and prints what the member gives, in the form
// tests/proof_lean/Oracle.lean prints what the model of that member gives for
// the same line; tools/proof_lean.py compares the two outputs whole (the
// ctest money_proof_lean_oracle). The lines and their fields are the
// generator's head; a text travels as hex, and parse reads it from a heap
// block of exactly its size.
#include <sgcl/core/aliases.h>
#include <sgcl/core/vector.h>
#include <sgcl/math/big_integer.h>
#include <sgcl/math/decimal.h>
#include <sgcl/math/money.h>
#include <sgcl/txt/currency.h>
#include <sgcl/txt/format.h>

#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
    namespace math = sgcl::math;
    namespace txt = sgcl::txt;

    std::vector<std::string> split_on(const std::string& text, char sep, bool empty_is_none) {
        std::vector<std::string> out;
        if (empty_is_none && text.empty()) {
            return out;
        }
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

    int nibble(char c) {
        return c >= '0' && c <= '9' ? c - '0' : c - 'a' + 10;
    }

    std::string unhex(const std::string& h) {
        std::string out;
        for (size_t i = 0; i + 1 < h.size(); i += 2) {
            out.push_back(char(nibble(h[i]) * 16 + nibble(h[i + 1])));
        }
        return out;
    }

    std::string hex_of(std::string_view s) {
        static const char digits[] = "0123456789abcdef";
        std::string out;
        for (unsigned char c : s) {
            out.push_back(digits[c >> 4]);
            out.push_back(digits[c & 15]);
        }
        return out;
    }

    math::decimal dec(const std::string& u, const std::string& s) {
        return math::decimal(math::big_integer::parse(u).value(), int32_t(std::stol(s)));
    }

    math::money mon(const std::string& u, const std::string& s, const std::string& code) {
        if (code == "-") {
            return math::money();
        }
        return math::money(dec(u, s), txt::currency(code));
    }

    std::string code_of(const math::money& m) {
        return m.currency() ? std::string(m.currency().code().as_string_view()) : std::string("-");
    }

    std::string show(const math::money& m) {
        return std::string(m.amount().unscaled().to_string().as_string_view()) + " " + std::to_string(m.amount().scale()) + " " +
               code_of(m);
    }

    std::string parts_of(const sgcl::vector<math::money>& parts) {
        std::string out;
        for (const auto& p : parts) {
            out += show(p);
            out += ';';
        }
        return out;
    }

    template<class F>
    std::string or_throw(F f) {
        try {
            return f();
        } catch (const std::invalid_argument&) {
            return "throw invalid_argument";
        }
    }

    std::string run(const std::vector<std::string>& f) {
        const std::string& k = f[0];
        if (k == "P") {
            const std::string raw = unhex(f[1]);
            char* block = static_cast<char*>(std::malloc(raw.empty() ? 1 : raw.size()));
            for (size_t i = 0; i < raw.size(); ++i) {
                block[i] = raw[i];
            }
            auto m = math::money::parse(std::string_view(block, raw.size()));
            std::string out = m ? "ok " + show(*m)
                                : "err " + std::to_string(m.error().offset()) + " " + hex_of(m.error().message().as_string_view());
            std::free(block);
            return out;
        }
        if (k == "S") {
            return hex_of(mon(f[1], f[2], f[3]).to_string().as_string_view());
        }
        if (k == "F") {
            const math::money m = mon(f[1], f[2], f[3]);
            txt::format_spec spec;
            spec.width = unsigned(std::stoul(f[4]));
            spec.align = char(std::stoi(f[5]));
            spec.fill = char32_t(std::stoul(f[6]));
            static char room[8192];
            txt::format_sink out(room, sizeof room);
            format_value(out, m, spec);
            const size_t n = out.size() < sizeof room ? out.size() : sizeof room;
            return std::to_string(out.size()) + " " + hex_of(std::string_view(room, n));
        }
        if (k == "U") {
            return std::to_string(mon(f[1], f[2], f[3]).minor_units());
        }
        if (k == "A") {
            const math::money m = mon(f[1], f[2], f[3]);
            sgcl::vector<math::decimal> ratios;
            for (const auto& r : split_on(f[4], ',', true)) {
                const size_t colon = r.find(':');
                ratios.push_back(dec(r.substr(0, colon), r.substr(colon + 1)));
            }
            return parts_of(m.allocate(sgcl::span<const math::decimal>(ratios.data(), ratios.size())));
        }
        if (k == "T") {
            return parts_of(mon(f[1], f[2], f[3]).split(size_t(std::stoull(f[4]))));
        }
        if (k == "M") {
            const math::money a = mon("1", "0", f[1]);
            const math::money b = mon("2", "0", f[2]);
            return or_throw([&] { return code_of(a + b); }) + " " + or_throw([&] { return code_of(a - b); });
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
        const auto f = split_on(line, '\t', false);
        std::string out;
        try {
            out = run(f);
        } catch (const std::domain_error&) {
            out = "throw domain_error";
        } catch (const std::invalid_argument&) {
            out = "throw invalid_argument";
        } catch (const std::exception&) {
            out = "throw other";
        }
        std::cout << f[0] << ' ' << out << '\n';
    }
    return 0;
}
