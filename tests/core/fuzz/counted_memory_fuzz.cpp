//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The counted allocator of plain memory (src/core/detail/counted_memory.h,
// DESIGN 1399, 1400) driven by a sequence of operations read from the input,
// against a model of the bytes held. The model:
// - eight raw blocks (counted_alloc, counted_realloc, counted_free), each
//   with its size and a fill byte;
// - a CountedArray<uint8_t>;
// - a CountedVector<uint32_t> beside a std::vector<uint32_t> of the same
//   elements;
// - a CountedPtr to an object of 200 bytes;
// - the sum of counted_note.
// The invariant of the count, asked after every operation: the shared count
// (MemoryCounters::plain_held) plus the calling thread's word (unarmed read
// as zero) equals its value at the input's start plus the model's bytes:
// every raw block's size, the array's, the vector's capacity in bytes, the
// object's size and the notes. The word stays under the thread's step either
// way, and after a flush it is zero. A fuzz build of the library keeps the
// size of each block before it and asserts at every free that the size given
// is the size taken (fuzz builds leave NDEBUG unset). No other thread counts
// here: the harness makes no managed object, and the collector's thread
// brings a word of zero.
//
// The contents, compared where an operation changes them and at the end: a
// block's fill before it is given back or grown or shrunk, and across a
// realloc's kept part; the array's across a resize and before a new fill (a
// move must leave its block where it was); the vector's new elements against
// the model after a push, all of them after a growth or a shrink moved them,
// and at the end.
//
// The input: operations of four bytes (what, which block, a size of two
// bytes). A size is the two bytes, times 64 when the operation's high bit is
// set, so that blocks pass the thread's step of 64 KB both ways. The high
// bit of the block's byte brings the thread's word to the shared count after
// the operation (counted_flush); without it the word keeps what the
// operations since the last flush took and gave back, so that operations
// each under the step reach it together, in either direction, which is the
// path the allocator is built around. The input's end flushes.
//
// Two budgets, both from the input's length n:
// - what is held at once, B = 16 n + 512 KiB: an operation that would hold
//   more is skipped;
// - the work, W = 4 B + 14 MiB = 64 n + 16 MiB: every byte an operation
//   takes (twice: its taking and its giving back, wherever that comes; a
//   sanitizer's allocator writes the shadow of the whole block at both),
//   moves (a realloc's kept part, a vector's elements at a growth or a
//   shrink, the model's too), writes (the elements pushed into both
//   vectors) or fills, every byte a check reads, and four for each element
//   compared. Four passes over the most the harness may
//   hold, and 14 MiB so that a short input, as a mutation makes it, keeps its
//   checks whole. An operation whose checks would take the work past W
//   leaves the content checks and fills out for the rest of the input; one
//   whose own bytes would is skipped. The invariant of the count, a load and
//   a compare, is asked after every operation whatever the budgets did.
// So the work of an input is at most W and a constant per operation (the
// invariant; a pop, whose elements their push paid for), linear in n. Round 1 of
// package 1400 compared the whole vector after every operation and read a
// whole block or the whole array at each operation that touched it, with
// the bytes held bounded and the work not: quadratic, its own 64 KiB seed
// past libFuzzer's 5 s (the review of fix round 1, H1).
//
// The run reports at its exit (atexit) in how many inputs a step was reached
// by operations each under it, up and down, and fails when, after
// ReachInputs inputs, either never was; SGCL_FUZZ_EXPLAIN=1 prints each
// input's operations, work and budgets.
//
// Built with libFuzzer (tests/fuzz/run.sh tests/core/fuzz/counted_memory_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/core/detail/memory_counters.h>
#include <src/core/detail/counted_memory.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>
#include <vector>

namespace {
    using namespace sgcl::detail;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    struct Object {
        uint8_t bytes[200];
    };

    void fill(void* p, size_t from, size_t to, uint8_t value) {
        if (to > from) {
            std::memset(static_cast<uint8_t*>(p) + from, value, to - from);
        }
    }

    void same(const void* p, size_t bytes, uint8_t value) {
        const auto* b = static_cast<const uint8_t*>(p);
        for (size_t k = 0; k < bytes; ++k) {
            check(b[k] == value);
        }
    }

    // Inputs of the run, and those in which a step was reached by
    // operations each under it: the shared count moved during an operation
    // none of whose blocks, differences or notes reaches the step
    struct Reach {
        size_t inputs = 0;
        size_t up = 0;
        size_t down = 0;
        size_t left_out = 0;   // inputs whose content checks the work budget ended
    };
    Reach reach;
    constexpr size_t ReachInputs = 1000;

    void report_reach() {
        std::fprintf(stderr, "counted_memory_fuzz: a step reached by operations each under it, up in %zu of %zu inputs, "
                             "down in %zu; the checks left out by the work budget in %zu\n",
                     reach.up, reach.inputs, reach.down, reach.left_out);
        const bool lost = reach.inputs >= ReachInputs && (reach.up == 0 || reach.down == 0);
        if (lost) {
            std::fprintf(stderr, "counted_memory_fuzz: a step by accumulation was never reached both ways: the run fails\n");
        }
        check(!lost);
    }

    ptrdiff_t word() {
        ptrdiff_t w = counted_line.word;
        return w == CountedUnarmed ? 0 : w;
    }

    struct Run {
        static constexpr int Blocks = 8;
        void* block[Blocks] = {};
        size_t size[Blocks] = {};
        uint8_t value[Blocks] = {};
        CountedArray<uint8_t> array;
        uint8_t array_value = 0;
        CountedVector<uint32_t> vec;
        std::vector<uint32_t> model;
        CountedPtr<Object> object;
        ptrdiff_t notes = 0;
        ptrdiff_t start = 0;
        size_t budget = 0;        // B: the bytes held at once
        size_t work_budget = 0;   // W
        size_t work = 0;
        bool checking = true;
        size_t ops = 0;
        size_t skipped_held = 0;
        size_t skipped_work = 0;
        size_t left_out_at = 0;   // the operation at which the checks were left out
        size_t up = 0;            // steps reached by operations each under the step
        size_t down = 0;

        size_t held() const {
            size_t sum = array.size() + vec.capacity() * sizeof(uint32_t) + (object ? sizeof(Object) : 0);
            for (int i = 0; i < Blocks; ++i) {
                sum += size[i];
            }
            return sum + size_t(notes);
        }

        void counted(bool flush) {
            if (flush) {
                counted_flush();
                check(word() == 0);
            }
            const ptrdiff_t w = word();
            check(w < CountedStep && w > -CountedStep);
            check(MemoryCounters::plain_held() + w == start + ptrdiff_t(held()));
        }

        bool fits(size_t more, size_t less) {
            if (held() - less + more <= budget) {
                return true;
            }
            ++skipped_held;
            return false;
        }

        // Whether an operation whose own bytes are `cost` and whose checks
        // and fills are `checks` bytes more fits the work budget: with its
        // checks while they fit; without them, for the rest of the input,
        // when only its own bytes do; skipped when those do not
        bool affords(size_t cost, size_t checks) {
            if (checking && work + cost + checks <= work_budget) {
                work += cost + checks;
                return true;
            }
            if (work + cost > work_budget) {
                ++skipped_work;
                return false;
            }
            if (checking && checks) {
                checking = false;
                left_out_at = ops;
            }
            work += cost;
            return true;
        }

        // The bytes a growth of a vector of `size` elements by `n` more
        // takes, moves and gives back, for a capacity `cap` that does not
        // hold them: the capacities a growth makes at least double, so
        // every one taken adds to at most twice the last, `last` (the
        // harness's bound 2 (size + n) elements), each counted twice, and
        // the elements moved at most `last`
        static size_t growth_cost(size_t cap, size_t size, size_t n) {
            if (cap >= size + n) {
                return 0;
            }
            const size_t last = 2 * (size + n) * sizeof(uint32_t);
            return 2 * (2 * last) + last;
        }

        void compare(size_t from) {
            for (size_t k = from; k < model.size(); ++k) {
                check(vec[k] == model[k]);
            }
        }

        // One operation; `largest` is set to the most bytes any one count of
        // it moves (a block, a realloc's or a resize's difference, a note),
        // so that a step it brings is told to be by accumulation when that
        // is under the step
        void step(uint8_t what, int i, size_t bytes, size_t& largest) {
            switch (what % 12) {
            case 0:
            case 1:   // a block taken, the one in its place given back
                if (fits(bytes, size[i]) && affords(2 * bytes, size[i] + bytes)) {
                    largest = std::max(size[i], bytes);
                    give_back(i);
                    block[i] = counted_alloc(bytes);
                    size[i] = bytes;
                    value[i] = uint8_t(what * 7 + i);
                    if (checking) {
                        fill(block[i], 0, bytes, value[i]);
                    }
                }
                break;
            case 2: {   // grown or shrunk: the first min(old, new) bytes kept
                const size_t kept = bytes < size[i] ? bytes : size[i];
                if (fits(bytes, size[i]) && affords(2 * bytes + kept, size[i] + kept + (bytes - kept))) {
                    largest = block[i] ? (bytes > size[i] ? bytes - size[i] : size[i] - bytes) : bytes;
                    if (block[i] && checking) {
                        same(block[i], size[i], value[i]);
                    }
                    block[i] = counted_realloc(block[i], size[i], bytes);
                    if (checking) {
                        same(block[i], kept, value[i]);
                        fill(block[i], kept, bytes, value[i]);
                    }
                    size[i] = bytes;
                }
                break;
            }
            case 3:   // its bytes were counted when it was taken
                if (affords(0, size[i])) {
                    largest = size[i];
                    give_back(i);
                }
                break;
            case 4: {   // the array resized: what it kept, the rest written
                const size_t kept = bytes < array.size() ? bytes : array.size();
                if (fits(bytes, array.size()) && affords(2 * bytes + kept, kept + (bytes - kept))) {
                    largest = array.empty() || !bytes ? (bytes ? bytes : array.size())
                                                      : (bytes > array.size() ? bytes - array.size() : array.size() - bytes);
                    array.resize(bytes);
                    check(array.size() == bytes);
                    if (checking) {
                        same(array.data(), kept, array_value);
                        fill(array.data(), kept, bytes, array_value);
                    }
                }
                break;
            }
            case 5: {   // the array moved out and back: its block stays where it was
                const uint8_t* data = array.data();
                const size_t n = array.size();
                CountedArray<uint8_t> moved(std::move(array));
                check(array.empty() && array.data() == nullptr);
                array = std::move(moved);
                check(array.data() == data && array.size() == n && moved.data() == nullptr);
                break;
            }
            case 6: {   // elements pushed
                const size_t n = bytes % 512;
                const size_t size0 = vec.size();
                const size_t cap0 = vec.capacity();
                const size_t grown = cap0 < size0 + n ? 2 * (size0 + n) * sizeof(uint32_t) : 0;
                // the elements written into both vectors, charged whether the
                // capacity holds them or not and whether the checks still run:
                // a push_back costs some 60 ns in a fuzz build, so 511 of them
                // into each of two vectors, charged nothing, took an input of
                // 1 MiB past libFuzzer's 5 s (the review of fix round 2, H3;
                // its input is the seed large-pushes)
                const size_t cost = 2 * n * sizeof(uint32_t) + growth_cost(cap0, size0, n)
                                  + growth_cost(model.capacity(), model.size(), n);
                const size_t compared = 4 * (grown ? size0 + n : n);
                if (fits(grown, 0) && affords(cost, compared)) {
                    for (size_t k = 0; k < n; ++k) {
                        vec.push_back(uint32_t(bytes * 31 + k));
                        model.push_back(uint32_t(bytes * 31 + k));
                    }
                    largest = vec.capacity() != cap0 ? vec.capacity() * sizeof(uint32_t) : 0;
                    check(vec.size() == model.size());
                    if (checking) {
                        compare(vec.capacity() != cap0 ? 0 : size0);
                    }
                }
                break;
            }
            case 7: {   // elements popped, the room given back
                const size_t n = model.empty() ? 0 : bytes % (model.size() + 1);
                const bool shrink = (what & 0x40) && vec.capacity() > vec.size() - n;
                const size_t left = vec.size() - n;
                if (affords(shrink ? 3 * left * sizeof(uint32_t) : 0, shrink ? 4 * left : 0)) {
                    const size_t cap0 = vec.capacity();
                    vec.resize(left);
                    model.resize(left);
                    if (shrink) {
                        vec.shrink_to_fit();
                        largest = cap0 * sizeof(uint32_t);
                        if (checking) {
                            compare(0);
                        }
                    }
                    check(vec.size() == model.size());
                }
                break;
            }
            case 8:
                largest = vec.capacity() * sizeof(uint32_t);
                CountedVector<uint32_t>().swap(vec);
                model.clear();
                break;
            case 9:   // the object made or let go of
                if (object) {
                    object.reset();
                    check(!object);
                    largest = sizeof(Object);
                } else if (fits(sizeof(Object), 0) && affords(2 * sizeof(Object), sizeof(Object))) {
                    object = make_counted<Object>();
                    if (checking) {
                        fill(object->bytes, 0, sizeof(Object), uint8_t(what));
                    }
                    largest = sizeof(Object);
                }
                break;
            case 10:   // memory a foreign interface took or gave back
                if (what & 0x40) {
                    if (fits(bytes, 0)) {
                        counted_note(ptrdiff_t(bytes));
                        notes += ptrdiff_t(bytes);
                        largest = bytes;
                    }
                } else {
                    ptrdiff_t back = notes < ptrdiff_t(bytes) ? notes : ptrdiff_t(bytes);
                    counted_note(-back);
                    notes -= back;
                    largest = size_t(back);
                }
                break;
            case 11:   // a new fill for the array
                if (affords(0, 2 * array.size())) {
                    if (checking) {
                        same(array.data(), array.size(), array_value);
                        array_value = uint8_t(bytes);
                        fill(array.data(), 0, array.size(), array_value);
                    }
                }
                break;
            }
        }

        void give_back(int i) {
            if (block[i] && checking) {
                same(block[i], size[i], value[i]);
            }
            counted_free(block[i], size[i]);
            block[i] = nullptr;
            size[i] = 0;
        }

        void end() {
            size_t checks = array.size() + 4 * model.size();
            for (int i = 0; i < Blocks; ++i) {
                checks += size[i];
            }
            affords(0, checks);   // no bytes of its own: the checks while they fit, the frees always
            if (checking) {
                compare(0);
                same(array.data(), array.size(), array_value);
            }
            for (int i = 0; i < Blocks; ++i) {
                give_back(i);
            }
            array.reset();
            CountedVector<uint32_t>().swap(vec);
            model.clear();
            object.reset();
            counted_note(-notes);
            notes = 0;
            counted(true);
            check(MemoryCounters::plain_held() == start);
        }
    };
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    static const bool reported = std::atexit(report_reach) == 0;
    (void)reported;
    static const bool explain = std::getenv("SGCL_FUZZ_EXPLAIN") != nullptr;
    Run run;
    counted_flush();
    run.start = MemoryCounters::plain_held();
    run.budget = 16 * size + (size_t(512) << 10);
    run.work_budget = 4 * run.budget + (size_t(14) << 20);
    for (size_t k = 0; k + 4 <= size; k += 4) {
        uint8_t what = data[k];
        size_t bytes = size_t(data[k + 2]) | size_t(data[k + 3]) << 8;
        if (what & 0x80) {
            bytes *= 64;
        }
        const ptrdiff_t shared = MemoryCounters::plain_held();
        size_t largest = 0;
        run.step(what, data[k + 1] % Run::Blocks, bytes, largest);
        ++run.ops;
        const ptrdiff_t moved = MemoryCounters::plain_held() - shared;
        if (moved && largest < size_t(CountedStep)) {
            ++(moved > 0 ? run.up : run.down);
        }
        run.counted((data[k + 1] & 0x80) != 0);
    }
    run.end();
    ++reach.inputs;
    reach.up += run.up ? 1 : 0;
    reach.down += run.down ? 1 : 0;
    reach.left_out += run.checking ? 0 : 1;
    if (explain) {
        std::fprintf(stderr, "counted_memory_fuzz: %zu bytes, %zu operations, work %zu of %zu, checks %s, skipped %zu by "
                             "the bytes held and %zu by the work, steps by accumulation %zu up and %zu down\n",
                     size, run.ops, run.work, run.work_budget, run.checking ? "whole" : "left out", run.skipped_held,
                     run.skipped_work, run.up, run.down);
        if (!run.checking) {
            std::fprintf(stderr, "counted_memory_fuzz: the checks left out from operation %zu\n", run.left_out_at);
        }
    }
    return 0;
}
