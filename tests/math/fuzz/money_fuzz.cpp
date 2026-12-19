//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// math::money from any text: the input split at its first NUL into the text
// parse reads and bytes that make ratios. What must hold:
//   - a text read writes (to_string) to a text that reads to an equal value
//     and writes the same text again, so no longer than 1024 bytes (parse
//     refuses a value whose written text passes them, DESIGN 952); an
//     error's offset is within the text or its 1024 bytes;
//   - {} of txt::format (format_value) writes to_string's text, of the
//     value read and of its square (a longer amount, at twice the scale),
//     and in a field of 1030 bytes the text stands in its middle;
//   - + and - agree with decimal's on the amounts, and a - a is zero;
//   - an amount at the currency's digits (round() of the one read)
//     allocated by the ratios (each byte one ratio, 1 to 64 of them, a
//     zero ratio allowed while one is not zero) gives parts that sum to it
//     exactly, each of the currency, as many as the ratios; split(k) too.
//
// The parser reads a malloc'd block of exactly the text's bytes
// (tests/fuzz/input.h): a read past the end is ASan's to see. It is
// money::parse's own body, detail::MoneyAccess::parse over a string_view
// (src/math/number_access.h, DESIGN 952), since the public form takes a
// string, a managed copy; the round trip goes through the public form.
//
//   tests/fuzz/run.sh tests/math/fuzz/money_fuzz.cpp 60
#include <sgcl/math/money.h>
#include <sgcl/txt/format.h>
#include <src/math/number_access.h>   // detail::MoneyAccess::parse (DESIGN 952)
#include <tests/fuzz/input.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace {
    using namespace sgcl;
    using namespace sgcl::math;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    const auto* nul = static_cast<const uint8_t*>(std::memchr(data, 0, size));
    const size_t tn = nul ? size_t(nul - data) : size;
    const sgcl_fuzz::exact text(data, tn);
    auto m = sgcl::math::detail::MoneyAccess::parse(text.view());
    if (!m) {
        check(m.error().offset() <= (tn < 1024 ? tn : 1024));
        return 0;
    }
    const string written = m->to_string();
    check(written.size() <= 1024);
    auto again = money::parse(written);
    check(again.has_value());
    check(*again == *m);
    check(again->to_string() == written);
    check(money::from_text(written).has_value());
    // {} as to_string, in its field
    check(txt::format("{}", *m) == written);
    const string field = txt::format("{:*^1030}", *m);
    check(field.size() == 1030 && field.as_string_view().substr((1030 - written.size()) / 2, written.size()) == written.as_string_view());
    const money square = *m * m->amount();
    check(txt::format("{}", square) == square.to_string());
    // + and - as decimal's
    check((*m + *m).amount() == m->amount() + m->amount());
    check((*m - *m).zero());
    check((-*m + *m).zero());
    check(((*m + money()) == *m));
    // allocate and split at the currency's digits
    const money r = m->round();
    const uint8_t* bytes = nul ? nul + 1 : data + size;
    const size_t bn = size_t(data + size - bytes);
    const size_t k = bn == 0 ? 1 : (bn > 64 ? 64 : bn);
    vector<decimal> ratios;
    bool any = false;
    for (size_t i = 0; i < k; ++i) {
        const int v = bn ? bytes[i] : 1;
        ratios.push_back(decimal(v));
        any = any || v != 0;
    }
    if (!any) {
        ratios[0] = decimal(1);
    }
    auto parts = r.allocate(ratios);
    check(parts.size() == k);
    money sum;
    for (const auto& p : parts) {
        check(p.currency() == r.currency());
        sum += p;
    }
    check(sum == r);
    auto even = r.split(k);
    money sum2;
    for (const auto& p : even) {
        sum2 += p;
    }
    check(sum2 == r);
    check(even.front().amount().abs() >= even.back().amount().abs());   // the first parts the larger ones
    return 0;
}
