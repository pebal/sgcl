// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): a span kept (RULES 4 "Bytes and elements in", DESIGN
// 712), code V2 — a field whose type is a std::span or holds one, and a span captured by a lambda handed to a call
// that keeps the lambda. A span is a parameter and a local; a field or a deferred capture outlives the call whose
// caller holds the bytes, and a piece kept is a slice, which holds its owner. Each line with an "expect:" comment says
// what the lint must find on it; a line without one must give nothing.
#include <sgcl/core/core.h>
#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <thread>
#include <utility>
#include <vector>

using namespace sgcl;

struct Chunk {
    std::span<const std::byte> bytes;  // expect: V2
    int at = 0;
};

struct Reader {
    Chunk current;                               // expect: V2: a struct that holds one
    span<byte> aliased;                          // expect: V2: the sgcl alias is the same type
    std::span<int, 4> fixed;                     // expect: V2: a span of a fixed extent
    std::span<const int> pair_of[2];             // expect: V2: an array of them
    std::optional<std::span<const int>> maybe;   // expect: V2
    std::vector<std::span<int>> many;            // expect: V2: a container of spans
    std::pair<int, std::span<int>> named;        // expect: V2
    slice<const byte> kept;                      // expect: none: a piece with its owner
    std::array<std::byte, 8> inline_bytes;       // expect: none: bytes of its own
    vector<byte> owned;                          // expect: none
};

template<class T>
struct Window {
    std::span<T> seen;  // expect: V2: written so in the template
    T value;            // expect: none: a template parameter, its user's field
};

void keep(function<void()> f);

size_t deferred(std::span<const int> data) {
    Window<std::span<int>> local{};                   // expect: none: a local
    std::thread t([data] { (void)data.size(); });     // expect: V2
    t.join();
    keep([data] { (void)data; });                     // expect: V2
    keep([part = data.first(1)] { (void)part; });     // expect: V2: an init capture
    keep([copy = vector<int>(data.size())] { (void)copy; });  // expect: none: an owner of its own
    auto now = [data] { return data.size(); };        // expect: none: called here
    std::span<const int> view = data;                 // expect: none: a local
    return now() + view.size() + local.seen.size();
}
