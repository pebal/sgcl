//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// math::big_float from any text: the first byte picks a precision (1 to
// 256 bits) and a mode, the rest is one or two texts split at a NUL. What
// must hold:
//   - a text read writes back in hexadecimal (to_hex) to the same value at the
//     same precision, and the shortest decimal (to_string) reads back to the
//     same value — the interval it is chosen from is right, a quarter below a
//     power of two included; an error's offset is within the text;
//   - every operation is the exact result rounded once: a + b, a - b, a·b and
//     a/b against rational's exact arithmetic rounded by the constructor from
//     a fraction (a different road: a division with a remainder), the zeros
//     compared as values; the root rounded down squares to at most the value
//     and rounded up to at least;
//   - to_scientific reads back; txt::format's e, f, g and a with a few digits
//     never fail;
//   - with rounding::unnecessary a text reads to the same value when it is
//     exact and is an error at its end when not (rounding down and up then
//     differ): never an exception (audit 2026-10, math-hash 2).
// Values whose exponents pass a few thousand are read and left: their
// decimals are of that many digits. The parser reads a malloc'd block of
// exactly each text's bytes (tests/fuzz/input.h): a read past the end is
// ASan's to see. It is big_float::parse's own body,
// detail::BigFloatAccess::parse over a string_view (src/math/number_access.h,
// DESIGN 952), since the public form takes a string, a managed copy; the
// round trips go through the public form.
// Built with libFuzzer (tests/fuzz/run.sh tests/math/fuzz/big_float_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/math/math.h>
#include <src/math/number_access.h>   // detail::BigFloatAccess::parse (DESIGN 952)
#include <tests/fuzz/input.h>
#include <tests/fuzz/memory.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>

namespace {
    using namespace sgcl;
    using namespace sgcl::math;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    bool small(const big_float& x) {
        int64_t e = x.exponent();
        return x.is_infinite() || x.sign() == 0 || (e > -3000 && e < 3000);
    }

    // The decimal digits of the exact value a text reads to: its exponent, as
    // far as a parse reads it (a million at most: past it the text is
    // refused), and the digits of its mantissa (a long one is a long number
    // too, fuzz-caps: 131 573 digits read four times, 2.6 MB)
    uint64_t decimal_exponent(std::string_view t) {
        if (t.size() > 1 && t[0] == '0' && (t[1] == 'x' || t[1] == 'X')) {
            return 0;
        }
        auto e = t.find_first_of("eE");
        uint64_t v = 0;
        if (e != std::string_view::npos) {
            auto d = t.substr(e + 1);
            if (!d.empty() && (d[0] == '+' || d[0] == '-')) {
                d.remove_prefix(1);
            }
            for (char c : d) {
                if (c < '0' || c > '9') {
                    return 0;
                }
                v = v > 1000000 ? v : v * 10 + uint64_t(c - '0');
            }
        }
        const size_t mantissa = std::min(e, t.size());
        uint64_t digits = 0;
        for (size_t i = 0; i < mantissa; ++i) {
            digits += t[i] >= '0' && t[i] <= '9';
        }
        return v + digits;
    }

    // What a decimal's parse works on, which its memory follows (the memory
    // mode's unit, tests/fuzz/memory_bounds.txt): the exact value of the
    // text, its mantissa times the power of ten of its exponent (the value
    // read exactly, then rounded once: DESIGN 564 point 6's rule), d digits
    // in d·log2(10)/8 bytes, a parse of "9e111000" a number of 46 KB, of a
    // million 415 KB
    void report_parse(std::string_view t) {
        sgcl_fuzz::output(size_t(double(decimal_exponent(t)) * 0.41524));
    }

    void run(std::string_view at, std::string_view bt, bool two, uint32_t precision, rounding mode) {
        using sgcl::math::detail::BigFloatAccess;
        const sgcl_fuzz::exact a_in(at);
        report_parse(at);
        auto a = BigFloatAccess::parse(a_in.view(), precision, mode);
        if (!a) {
            check(a.error().offset() <= at.size());
            return;
        }
        check(a->precision() == precision);
        report_parse(at);
        auto exact_only = BigFloatAccess::parse(a_in.view(), precision, rounding::unnecessary);
        if (exact_only) {
            check(*exact_only == *a && exact_only->signbit() == a->signbit());
        } else {
            check(exact_only.error().offset() == at.size());
            report_parse(at);
            report_parse(at);
            auto down = BigFloatAccess::parse(a_in.view(), precision, rounding::down);
            auto up = BigFloatAccess::parse(a_in.view(), precision, rounding::up);
            check(down && up && (*down != *up || down->is_infinite() || down->sign() == 0));
        }
        if (!small(*a)) {
            return;
        }
        auto exact = big_float::parse(a->to_hex(), precision, mode);
        check(exact && exact->to_hex() == a->to_hex() && exact->signbit() == a->signbit());
        auto shortest = big_float::parse(a->to_string(), precision);
        check(shortest && *shortest == *a);
        auto scientific = big_float::parse(a->to_scientific(), precision);
        check(scientific && *scientific == *a);
        for (const char* pattern : {"{:.0e}", "{:.3e}", "{:.17e}", "{:.3f}", "{:.3g}", "{:.5a}", "{:a}"}) {
            if (pattern[3] == 'f' && a->exponent() < -500) {
                continue;
            }
            (void)txt::format(txt::runtime(pattern), *a);
        }
        if (!two || a->is_infinite()) {
            return;
        }
        report_parse(bt);
        const sgcl_fuzz::exact b_in(bt);
        auto b = BigFloatAccess::parse(b_in.view(), precision);
        if (!b || !small(*b) || b->is_infinite()) {
            return;
        }
        rational ra = a->to_rational();
        rational rb = b->to_rational();
        auto same = [&](const big_float& got, const rational& r) {
            if (r == 0) {
                return got.sign() == 0;
            }
            big_float want(r, precision, mode);
            return got.to_hex() == want.to_hex() && got.signbit() == want.signbit();
        };
        check(same(*a + *b, ra + rb));
        check(same(*a - *b, ra - rb));
        check(same(*a * *b, ra * rb));
        if (b->sign() != 0) {
            check(same(*a / *b, ra / rb));
        }
        if (a->sign() > 0) {
            big_float down = big_float(*a, precision, rounding::down).sqrt();
            big_float up = big_float(*a, precision, rounding::up).sqrt();
            check(down.to_rational() * down.to_rational() <= ra);
            check(up.to_rational() * up.to_rational() >= ra);
        }
        check(((*a <=> *b) == 0) == (ra == rb));
        check((*a < *b) == (ra < rb));
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 2 || size > (size_t(1) << 20)) {   // inputs up to 1 MiB (DESIGN 566 point 3: SGCL_FUZZ_MAX_LEN reaches them)
        return 0;
    }
    constexpr rounding Modes[] = {rounding::half_even, rounding::half_up, rounding::half_down, rounding::up,
                                  rounding::down,      rounding::ceiling, rounding::floor};
    uint32_t precision = 1 + data[0];
    rounding mode = Modes[data[1] % 7];
    std::string_view rest(reinterpret_cast<const char*>(data + 2), size - 2);
    auto nul = rest.find('\0');
    bool two = nul != std::string_view::npos;
    run(two ? rest.substr(0, nul) : rest, two ? rest.substr(nul + 1) : std::string_view(), two, precision, mode);
    return 0;
}
