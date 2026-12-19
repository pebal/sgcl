//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// clone under the program's code that changes a container while clone
// copies it (package 1508; the model of tests/encoding/graph_clone.h). The
// input's first bytes pick the case: the container kind (a vector, a deque,
// a list, a sorted and a hashed set, a sorted and a hashed map, an
// optional, a variant, a sorted map whose keys have a text of their own,
// which core makes again from their texts when it fills the copy), the
// program's code that acts (an entry's getter, a value form, a type's own
// text, a describe object by object), what it does (erases the others, the
// first element's or the last's, erases the open element, grows the
// container, resets or switches the holder), the levels by value (1 to 16,
// through vectors) and, from a fifth byte, how much a growth adds (1, 8, 64
// or 4096; 4096 without it), the case drawn among those that apply to the
// kind. What must hold, for every input: nothing destroyed or stale is ever
// given to the program's code, and clone throws its std::logic_error (a
// change by the program's code, or a container that grew while it was
// copied) or gives a copy of the size the page states (one element, or all
// of them). How many inputs reached each container kind and each outcome is
// printed at the run's end, and a run of 1000 inputs or more that missed a
// kind or an outcome fails. The values a case builds, and the change, follow the case
// and not the input: built with the memory meter paused; clone is metered
// under the row of tests/fuzz/memory_bounds.txt.
// Built with libFuzzer (tests/fuzz/run.sh tests/encoding/fuzz/graph_clone_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <tests/encoding/graph_clone.h>
#include <tests/fuzz/memory.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <utility>
#include <vector>

namespace {
    using namespace graph_clone;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    constexpr size_t Kinds = 10;
    constexpr size_t ReachInputs = 1000;

    // The inputs that reached each kind, and each outcome
    struct Reach {
        size_t inputs = 0;
        size_t kinds[Kinds] = {};
        size_t changed = 0, grew = 0, one = 0, all = 0;
    };
    Reach reach;

    void report() {
        std::fprintf(stderr, "graph_clone_fuzz: %zu cases; kinds", reach.inputs);
        for (size_t k = 0; k < Kinds; ++k) {
            std::fprintf(stderr, " %zu", reach.kinds[k]);
        }
        std::fprintf(stderr, "; threw changed %zu, threw grew %zu, one %zu, all %zu\n", reach.changed, reach.grew, reach.one, reach.all);
        if (reach.inputs >= ReachInputs) {
            bool missed = reach.changed == 0 || reach.grew == 0 || reach.one == 0 || reach.all == 0;
            for (size_t k = 0; k < Kinds; ++k) {
                missed = missed || reach.kinds[k] == 0;
            }
            if (missed) {
                __builtin_trap();
            }
        }
    }

    // The acts that apply to a kind (what, first), as the tests' product has them
    std::vector<std::pair<does, bool>> acts(kind k) {
        if (k == kind::optional || k == kind::variant) {
            return {{does::reset_holder, true}};
        }
        std::vector<std::pair<does, bool>> a = {{does::erase_others, true}, {does::erase_others, false}, {does::grow, true}};
        if (k == kind::vector || k == kind::deque) {
            a.push_back({does::erase_open, true});
        }
        return a;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 4) {
        return 0;
    }
    static const bool reported = std::atexit(report) == 0;
    (void)reported;
    building = [](bool on) { sgcl_fuzz_memory_pause(on); };
    const kind k = kind(data[0] % Kinds);
    code c = code(data[1] % 4);
    if (k == kind::variant && (c == code::getter || c == code::value_form)) {
        c = c == code::getter ? code::describe : code::own_text;   // an entry's mapper does not reach into a variant
    }
    const std::vector<std::pair<does, bool>> a = acts(k);
    const auto [d, first] = a[data[2] % a.size()];
    const size_t levels = 1 + data[3] % 16;
    static constexpr size_t Growths[] = {1, 8, 64, 4096};
    const size_t grow = size > 4 ? Growths[data[4] % 4] : 4096;
    const outcome o = run(k, c, d, levels, first, grow);
    ++reach.inputs;
    ++reach.kinds[size_t(k)];
    check(o.fired);
    check(o.dead == 0);
    switch (expect_of(k, d, first)) {
        case expect::throws:
            check(o.threw && (o.why == Changed || o.why == Grew));
            ++(o.why == Changed ? reach.changed : reach.grew);
            break;
        case expect::one:
        case expect::all:
            check(!o.threw && o.whole);
            check(o.copied == (expect_of(k, d, first) == expect::one ? 1u : size_t(Items)));
            ++(expect_of(k, d, first) == expect::one ? reach.one : reach.all);
            break;
    }
    return 0;
}
