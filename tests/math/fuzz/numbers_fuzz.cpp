//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// big_integer and rational from any text, without an oracle. The first byte
// picks the path and the base; a second number follows a NUL. What must
// hold:
//   - a big_integer read in a base writes back in that base as the
//     canonical text of the input (no '+', no leading zeros, small
//     letters, "0" for any zero), which reads to the same number, and so
//     does its decimal text;
//   - with a second number, the ring holds: (a + b) - b == a,
//     (a * b) / b == a, a == (a / b) * b + a % b with |a % b| < |b|, the
//     order of a and b is the order of a - b against zero;
//   - a rational read writes as a fraction in lowest terms with a
//     positive denominator that reads to the same number, and the field
//     holds with a second one: (x + y) - y == x, (x * y) / y == x;
//   - a few bytes never ask for more than the parse's limits allow: an
//     input runs in bounded time (libFuzzer's -timeout says how long).
// The parsers read a malloc'd block of exactly each number's bytes
// (tests/fuzz/input.h): a read past the end is ASan's to see. They are
// parse's own bodies, detail::BigIntTextAccess::parse and
// detail::RationalAccess::parse over a string_view (src/math/number_access.h,
// DESIGN 952), since the public forms take a string, a managed copy; the
// round trips go through the public forms. Built with libFuzzer (tests/fuzz/run.sh tests/math/fuzz/numbers_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/math/math.h>
#include <src/math/number_access.h>   // the parse entries over a string_view (DESIGN 952)
#include <tests/fuzz/input.h>
#include <tests/fuzz/memory.h>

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

    std::string canonical(std::string_view text) {
        bool negative = false;
        if (!text.empty() && (text[0] == '+' || text[0] == '-')) {
            negative = text[0] == '-';
            text.remove_prefix(1);
        }
        while (text.size() > 1 && text[0] == '0') {
            text.remove_prefix(1);
        }
        std::string out(text);
        for (auto& c : out) {
            if (c >= 'A' && c <= 'Z') {
                c = char(c + 32);
            }
        }
        if (out == "0") {
            return out;
        }
        return negative ? "-" + out : out;
    }

    // What an integer's path made, which its memory follows (the memory
    // mode's unit, as report() below for the rationals): the numbers read
    // and their texts written (a number of n digits in base 16 is 1.2 n
    // in decimal, and the radix conversion's powers and quotients follow
    // the text it writes)
    void report(const big_integer& x, size_t texts) {
        sgcl_fuzz::output(x.bit_length() / 8 + texts);
    }

    void integers(int base, std::string_view a_text, std::string_view b_text) {
        const sgcl_fuzz::exact a_in(a_text);
        auto a = sgcl::math::detail::BigIntTextAccess::parse(a_in.view(), base);
        if (!a) {
            return;
        }
        const string in_base = a->to_string(base);
        check(in_base.as_string_view() == canonical(a_text));
        const string decimal = a->to_string();
        auto again = big_integer::parse(decimal);
        check(again.has_value() && *again == *a);
        report(*a, in_base.size() + decimal.size());
        const sgcl_fuzz::exact b_in(b_text);
        auto b = sgcl::math::detail::BigIntTextAccess::parse(b_in.view(), base);
        if (!b) {
            return;
        }
        report(*b, 0);
        check((*a + *b) - *b == *a);
        check((*a - *b) + *b == *a);
        auto order = *a <=> *b;
        auto diff = *a - *b;
        check((order < 0) == (diff < big_integer(0)) && (order == 0) == (diff == big_integer(0)));
        if (*b != big_integer(0)) {
            check((*a * *b) / *b == *a);
            auto q = *a / *b;
            auto r = *a % *b;
            check(q * *b + r == *a);
            check(r.abs() < b->abs());
        }
    }

    // The exponent of a decimal text, when it has one and it is all
    // digits: its magnitude, saturated
    uint64_t exponent_of(std::string_view t) {
        auto e = t.find_first_of("eE");
        if (e == std::string_view::npos) {
            return 0;
        }
        auto d = t.substr(e + 1);
        if (!d.empty() && (d[0] == '+' || d[0] == '-')) {
            d.remove_prefix(1);
        }
        uint64_t v = 0;
        for (char c : d) {
            if (c < '0' || c > '9') {
                return 0;
            }
            v = v > 100000000 ? v : v * 10 + uint64_t(c - '0');
        }
        return v;
    }

    // What a parse made, which its memory follows (the memory mode's unit,
    // tests/fuzz/memory_bounds.txt): the rational's two numbers. A decimal's
    // exponent makes a power of ten exactly (its exact value is the
    // contract, DESIGN 564 point 6's rule): "1e999999" is 11 bytes and a
    // number of 415 KB
    void report(const rational& x) {
        sgcl_fuzz::output((x.numerator().bit_length() + x.denominator().bit_length()) / 8);
    }

    void rationals(std::string_view x_text, std::string_view y_text) {
        // the limit: an exponent past a million either way is refused
        // (a few bytes would ask for megabytes); one below it is taken, and
        // the round trip is asked only of the ones that stay small — a
        // million digits written is 47 ms in Release and past libFuzzer's
        // five seconds under ASan
        using sgcl::math::detail::RationalAccess;
        if (exponent_of(x_text) > 1000000 || exponent_of(y_text) > 1000000) {
            const sgcl_fuzz::exact past(exponent_of(x_text) > 1000000 ? x_text : y_text);
            check(!RationalAccess::parse(past.view()));
            return;
        }
        const sgcl_fuzz::exact x_in(x_text);
        if (exponent_of(x_text) > 20000 || exponent_of(y_text) > 20000) {
            if (auto big = RationalAccess::parse(x_in.view())) {
                report(*big);
            }
            return;
        }
        auto x = RationalAccess::parse(x_in.view());
        if (!x) {
            check(x.error().offset() <= x_text.size());
            return;
        }
        check(x->denominator() > big_integer(0));
        check(x->numerator().gcd(x->denominator()) == big_integer(1) || x->numerator() == big_integer(0));
        report(*x);
        string text = x->to_string();
        auto again = rational::parse(text);
        check(again.has_value() && *again == *x);
        check(again->to_string() == text);
        const sgcl_fuzz::exact y_in(y_text);
        auto y = RationalAccess::parse(y_in.view());
        if (!y) {
            return;
        }
        report(*y);
        check((*x + *y) - *y == *x);
        if (y->numerator() != big_integer(0)) {
            check((*x * *y) / *y == *x);
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1 || size > (size_t(1) << 20)) {   // inputs up to 1 MiB (DESIGN 566 point 3: SGCL_FUZZ_MAX_LEN reaches them)
        return 0;
    }
    uint8_t mode = data[0];
    std::string_view rest(reinterpret_cast<const char*>(data + 1), size - 1);
    size_t nul = rest.find('\0');
    std::string_view first = rest.substr(0, nul);
    std::string_view second = nul == std::string_view::npos ? std::string_view() : rest.substr(nul + 1);
    if (mode & 1) {
        rationals(first, second);
    } else {
        int base = 2 + (mode >> 1) % 35;
        if ((mode >> 1) >= 105) {
            base = 10;
        }
        integers(base, first, second);
    }
    return 0;
}
