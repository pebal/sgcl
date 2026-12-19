// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): the bodies of sgcl/fixture/fan.hxx, a fan of
// eight calls a level, five levels deep; the test reads the unit's count of walks.
#include "../sgcl/fixture/fan.hxx"
#include <span>

namespace sgcl::fixture {
    namespace {
        size_t elements5(const vector<int>& v) { return v.size(); }
        size_t elements4(const vector<int>& v) { return elements5(v) + elements5(v) + elements5(v) + elements5(v) + elements5(v) + elements5(v) + elements5(v) + elements5(v); }
        size_t elements3(const vector<int>& v) { return elements4(v) + elements4(v) + elements4(v) + elements4(v) + elements4(v) + elements4(v) + elements4(v) + elements4(v); }
        size_t elements2(const vector<int>& v) { return elements3(v) + elements3(v) + elements3(v) + elements3(v) + elements3(v) + elements3(v) + elements3(v) + elements3(v); }
        size_t elements1(const vector<int>& v) { return elements2(v) + elements2(v) + elements2(v) + elements2(v) + elements2(v) + elements2(v) + elements2(v) + elements2(v); }
        size_t bytes5(span<const byte> b) { return b.size(); }
        size_t bytes4(span<const byte> b) { return bytes5(b) + bytes5(b) + bytes5(b) + bytes5(b) + bytes5(b) + bytes5(b) + bytes5(b) + bytes5(b); }
        size_t bytes3(span<const byte> b) { return bytes4(b) + bytes4(b) + bytes4(b) + bytes4(b) + bytes4(b) + bytes4(b) + bytes4(b) + bytes4(b); }
        size_t bytes2(span<const byte> b) { return bytes3(b) + bytes3(b) + bytes3(b) + bytes3(b) + bytes3(b) + bytes3(b) + bytes3(b) + bytes3(b); }
        size_t bytes1(span<const byte> b) { return bytes2(b) + bytes2(b) + bytes2(b) + bytes2(b) + bytes2(b) + bytes2(b) + bytes2(b) + bytes2(b); }
    }
    size_t fan_elements(const vector<int>& values) { return elements1(values) + elements1(values); }
    size_t fan_bytes(string_view text) { return bytes1(std::as_bytes(std::span<const char>(text.data(), text.size()))); }
}
