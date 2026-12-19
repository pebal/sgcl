// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): the bodies of sgcl/fixture/order.hxx, the chains of
// helpers its functions reach, in the order the review of fix round 1 gave (a cut helper first, then reused).
#include "../sgcl/fixture/order.hxx"
#include <span>

namespace sgcl::fixture {
    namespace {
        size_t y2(const vector<int>& v) { return v.size(); }
        size_t y1(const vector<int>& v) { return y2(v); }
        size_t yy(const vector<int>& v) { return y1(v); }
        size_t x(const vector<int>& v) { return yy(v); }
        size_t a3(const vector<int>& v) { return yy(v); }
        size_t a2(const vector<int>& v) { return a3(v); }
        size_t a1(const vector<int>& v) { return a2(v); }
        size_t b2(const vector<int>& v) { return x(v); }
        size_t b1(const vector<int>& v) { return b2(v); }
        size_t z2(const vector<int>& v) { return v.size(); }
        size_t z1(const vector<int>& v) { return z2(v); }
        size_t zz(const vector<int>& v) { return z1(v); }
        size_t x2(const vector<int>& v) { return zz(v); }
        size_t c3(const vector<int>& v) { return zz(v); }
        size_t c2(const vector<int>& v) { return c3(v); }
        size_t c1(const vector<int>& v) { return c2(v); }
        size_t s2(span<const byte> b) { return b.size(); }
        size_t s1(span<const byte> b) { return s2(b); }
        size_t ss(span<const byte> b) { return s1(b); }
        size_t sx(span<const byte> b) { return ss(b); }
        size_t sa3(span<const byte> b) { return ss(b); }
        size_t sa2(span<const byte> b) { return sa3(b); }
        size_t sa1(span<const byte> b) { return sa2(b); }
        size_t sb2(span<const byte> b) { return sx(b); }
        size_t sb1(span<const byte> b) { return sb2(b); }
        span<const byte> bytes_of_text(string_view t) {
            return std::as_bytes(std::span<const char>(t.data(), t.size()));
        }
    }
    size_t p0(const vector<int>& values) { return a1(values); }
    size_t p1(const vector<int>& values) { return b1(values); }
    size_t p2(const vector<int>& values) { return x(values); }
    size_t r2(const vector<int>& values) { return x2(values); }
    size_t r0(const vector<int>& values) { return c1(values); }
    size_t q0(string_view text) { return sa1(bytes_of_text(text)); }
    size_t q1(string_view text) { return sb1(bytes_of_text(text)); }
    size_t q2(string_view text) { return sx(bytes_of_text(text)); }
}
