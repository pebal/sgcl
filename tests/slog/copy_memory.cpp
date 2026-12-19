//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What a copy of a record or of attributes costs (fix-slog-arena): a
// record's clone(), the copy the default redaction or a hook makes for a
// handler of the program, an attribute a hook makes, a logger's with(),
// and the task's attributes put before a logger's for a handler of the
// program. Every byte of such a copy is managed memory sized to what it
// holds, or the call's own frame for a copy valid for the call: none is
// plain memory. The
// copies took a 4 KB malloc block each (two for a hook's replacement),
// which the collector never saw: a burst of records copied faster than a
// cycle frees them held gigabytes resident (review fix-g1-handles,
// 2026-10-19: 2-8.7 GB against Go's 5 MB).
//
// Plain memory is read as the process's malloc heap in use
// (memory_meter::process_heap_in_use, every thread's: coarse), managed
// memory as the pages the heap gave out with the collector parked
// (tests/managed_pages.h), both over a burst of records with nothing swept
// meanwhile, so that what each record leaves shows. Each test prints its
// figures on one line, "copy-memory: ...", before its assertions.
#include <tests/slog/common.h>
#include <sgcl/core/detail/page_info.h>
#include <sgcl/core/detail/string_data.h>
#include <tests/common/memory_meter.h>
#include <tests/managed_pages.h>

#include <cstdio>
#include <string>

namespace {
    // A handler of the program that does nothing with a record
    struct Ignore {
        using families = sgcl::families<slog::family::handler>;   // DESIGN 783: a handler of the program's declares the family
        void handle(const slog::record&) const {}
    };

    constexpr size_t Burst = 20000;
    constexpr double PageBytes = double(sgcl::config::page_size);

    // Per call of `f`, over `n` calls with the collector parked: the bytes
    // of the malloc heap and of the managed heap held at the end. `run`
    // makes the n calls (a task's body may make them, for with_context).
    // A first round, not counted, takes what a first record makes once (a
    // thread's lines, the free slots of earlier sweeps).
    struct Held {
        double plain = 0;
        double managed = 0;
    };

    template<class Run>
    Held held_by_burst(size_t n, Run&& run) {
        using sgcl::detail::MemoryCounters;
        collector::clear_stack();
        collector::force_collect(true);
        collector::force_collect(true);
        Held h;
        {
            collector::stepper s(true);
            s.advance_to(collector::stepper::phase::start);
            off_frame([&] { run(n); });
            const size_t heap0 = memory_meter::process_heap_in_use();
            const size_t pages0 = MemoryCounters::alloc_since_cycle();
            off_frame([&] { run(n); });
            const size_t heap1 = memory_meter::process_heap_in_use();
            const size_t pages1 = MemoryCounters::alloc_since_cycle();
            h.plain = (double(heap1) - double(heap0)) / double(n);
            h.managed = double(pages1 - pages0) * PageBytes / double(n);
            s.finish_cycle();
            s.finish_cycle();
        }
        collector::clear_stack();
        collector::force_collect(true);
        return h;
    }

    // Plain bytes a call may leave held: the engine's own tables for the
    // managed pages it hands out (measured at 1/84 of the managed bytes, an
    // object of 560 bytes made 20000 times: 6.6 plain bytes each; allowed
    // 1/32), and 16 bytes for the coarse reading (another thread's malloc
    // meanwhile). What the copies took was 4096 bytes and more.
    constexpr double PlainSlack = 16;
    constexpr double EngineShare = 1.0 / 32;

    double plain_bound(double managed) {
        return PlainSlack + managed * EngineShare;
    }

    // The managed bytes a call takes at most when it makes one object of
    // each of the classes X...: a page holds PageInfo<X>::ObjectCount slots
    // (page_info.h: the object, and under the address sanitizer its
    // redzone), so `n` calls take at most ceil(n / ObjectCount) new pages of
    // each class, the burst's first object beginning a page or going on in
    // one an earlier round began (the room this leaves is at most a page a
    // class); per call
    template<class... X>
    double pages_per_call(size_t n) {
        const size_t pages = (((n + sgcl::detail::PageInfo<X>::ObjectCount - 1) / sgcl::detail::PageInfo<X>::ObjectCount) + ...);
        return double(pages) * PageBytes / double(n);
    }

    template<class... X>
    constexpr size_t slots_of() {
        return (sgcl::detail::PageInfo<X>::SlotSize + ...);
    }
}

// A program handler with the default redaction and a record with a key on
// its list ("token"): every record is copied for the handler. The copy of
// a five-attribute record is about 300 bytes (the message, five attributes
// of 48 bytes, their keys and texts, "[REDACTED]") and fits the block on
// the frame of the call (RecordCopy::First, 448 bytes; the copy is valid
// for the call, as the record it is made from): nothing allocated, under
// a page of managed memory over the burst. On the old code: a RecordCopy
// and 4 KB of malloc a record (the arena's floor), held until a sweep.
TEST(SlogCopyMemory_Tests, ARedactedRecordsCopyTakesNoMemory) {
    slog::logger log(slog::options{.handler = slog::handler(Ignore{})});
    const string user = "ala";
    const string token = "eyJhbGciOiJIUzI1NiJ9";
    Held h = held_by_burst(Burst, [&](size_t n) {
        for (size_t i = 0; i < n; ++i) {
            log.info("request", "method", "GET", "status", 200, "took", 1500 * microsecond, "user", user, "token", token);
        }
    });
    std::printf("copy-memory: case=redact_token records=%zu plain_per_record=%.1f managed_per_record=%.1f\n", Burst, h.plain, h.managed);
    EXPECT_LT(h.plain, plain_bound(h.managed));
    EXPECT_LE(h.managed * double(Burst), PageBytes);
}

// The same record and a hook that replaces "status" with an attribute it
// makes (slog::attr(key, value): a copy of its own, attr::_own): the
// record's copy on the call's frame, as above; the attribute's in one
// managed object, its 6-byte key in the attribute's own block; the hook's
// answer kept on the call's frame (redact.cpp: Outcomes). A record makes
// two objects: the attribute's (an Arena, an Attr and its 32-byte block:
// 112 bytes) and the hook's string for the key (a string header and
// "status" with its terminator: the 16-byte class, StringSlot<16>), each in
// the slot the engine gives its size (page_info.h, SlotSize: the object, and
// under the address sanitizer a redzone of 16 bytes after it, 32 a record
// more). Bound: the pages of the two classes the burst takes at most
// (pages_per_call): 40 pages, 131.1 bytes a record, 50 and 163.8 under the
// sanitizer (measured 39 and 49 pages, 127.8 and 160.6, 2026-11-01). The
// room left is the pages' phase, at most a page a class: one more object a
// record of 9 bytes or less (its own class, at most two new pages over the
// burst at the lowest phase) can still hide in it when both classes stand
// at their lowest phase; one of 10 bytes or more (three new pages; a
// string of the 12-byte class among them) cannot, nor any under the
// sanitizer (its smallest slot is 24 bytes: 7.3 pages). On the old code: a
// RecordCopy and two 4 KB malloc blocks a record.
TEST(SlogCopyMemory_Tests, AHooksReplacementIsManaged) {
    slog::options o{.handler = slog::handler(Ignore{})};
    o.replace_attr = [](const slog::attr_path&, const slog::attr& a) {
        if (std::string_view(a.key().data(), a.key().size()) == "status") {
            return decision<slog::attr>::replace(slog::attr(string("status"), 201));
        }
        return decision<slog::attr>::allow();
    };
    slog::logger log(o);
    const string user = "ala";
    const string path = "/api/v1/items";
    Held h = held_by_burst(Burst, [&](size_t n) {
        for (size_t i = 0; i < n; ++i) {
            log.info("request", "method", "GET", "status", 200, "took", 1500 * microsecond, "user", user, "path", path);
        }
    });
    struct alignas(16) AttrObject {   // the size and alignment of the attribute's object (redact.cpp: Owned, in its unit)
        char bytes[112];
    };
    // the class string("status") takes: its header, the six characters and the terminator (string_data.h: make)
    using KeyString = sgcl::detail::StringSlot<sgcl::detail::string_class_bytes((sizeof(sgcl::detail::StringHeader) + sizeof("status") - 1) / 4)>;
    const double slots = double(slots_of<AttrObject, KeyString>());
    const double bound = pages_per_call<AttrObject, KeyString>(Burst);
    std::printf("copy-memory: case=replace records=%zu plain_per_record=%.1f managed_per_record=%.1f slots=%.0f bound=%.1f\n", Burst,
                h.plain, h.managed, slots, bound);
    EXPECT_LT(h.plain, plain_bound(h.managed));
    EXPECT_LE(h.managed, bound);
}

// A record larger than the copy's first block (a 3000-byte text): the
// rest goes to managed blocks sized to need (a value larger than half the
// next block gets a block of its own, sized to it; the others share blocks
// each as large as all before it), so the copy takes about what it holds.
// Bound: the text twice over (its size class) and 256 bytes. On the old
// code: a RecordCopy and a 4 KB-or-larger malloc block a record.
TEST(SlogCopyMemory_Tests, ALargeRecordsCopyIsSizedToIt) {
    slog::logger log(slog::options{.handler = slog::handler(Ignore{})});
    const string text(3000, 'x');
    Held h = held_by_burst(Burst / 4, [&](size_t n) {
        for (size_t i = 0; i < n; ++i) {
            log.info("request", "body", text, "token", "t");
        }
    });
    const double bound = 2 * 3000 + 256;
    std::printf("copy-memory: case=large records=%zu plain_per_record=%.1f managed_per_record=%.1f bound=%.0f\n", Burst / 4, h.plain,
                h.managed, bound);
    EXPECT_LT(h.plain, plain_bound(h.managed));
    EXPECT_LE(h.managed, bound);
}

// Records a handler keeps (slog::memory: a clone() each): what stays held
// after the collector ran is managed, about sizeof(RecordCopy) a record
// and the memory's managed list of records (a record handle, its doubling
// counted three times); plain memory only the engine's share of those
// pages. On the old code: 4 KB of malloc a kept record for as long as it
// is kept.
TEST(SlogCopyMemory_Tests, AKeptRecordHoldsNoPlainMemory) {
    slog::memory mem;
    slog::logger log(mem);
    const string user = "ala";
    // the same burst once first, not counted: the engine's own tables for
    // the list's large buffers are made at their first use (72 plain bytes
    // a record of a list of records grown once, 7 the second time)
    off_frame([&] {
        for (size_t i = 0; i < Burst; ++i) {
            log.info("request", "method", "GET", "status", 200, "user", user);
        }
    });
    mem.clear();
    collector::clear_stack();
    collector::force_collect(true);
    const size_t heap0 = memory_meter::process_heap_in_use();
    off_frame([&] {
        for (size_t i = 0; i < Burst; ++i) {
            log.info("request", "method", "GET", "status", 200, "user", user);
        }
    });
    collector::clear_stack();
    collector::force_collect(true);
    const size_t heap1 = memory_meter::process_heap_in_use();
    const double plain = (double(heap1) - double(heap0)) / double(Burst);
    const double bound = plain_bound(double(sizeof(slog::detail::RecordCopy) + 3 * sizeof(slog::record)));
    std::printf("copy-memory: case=kept records=%zu kept=%zu plain_per_record=%.1f bound=%.1f\n", Burst, mem.size(), plain, bound);
    EXPECT_EQ(mem.size(), Burst);
    EXPECT_LT(plain, bound);
}

// The managed bytes of kept records grow with the records, and each
// costs what its copy holds: one object of sizeof(RecordCopy) for a small
// record, and the list's slots (a record handle of sizeof(record); the
// doubling's buffers sum to at most four of them a record: the last up to
// twice the records, those before it as much again; measured 822 bytes in
// all, 560 + 3.3 handles). Debug only (managed memory is counted there).
TEST(SlogCopyMemory_Tests, KeptRecordsCostTheirCopies) {
    const string user = "ala";
    const size_t per = sizeof(slog::detail::RecordCopy) + 4 * sizeof(slog::record);
    EXPECT_MEMORY_LINEAR(
        [](size_t n) { return n; },
        [&](size_t n) {
            slog::memory mem;
            slog::logger log(mem);
            for (size_t i = 0; i < n; ++i) {
                log.info("request", "method", "GET", "status", 200, "user", user);
            }
            memory_linearity::keep(&mem);
        },
        memory_linearity::Options{.peak_per_unit = per, .allocated_per_unit = per});
}

// A logger's with() for each request: the context's copy is managed (its
// block holds a short with() whole); plain memory is only its list of
// levels and the renderings past a string's inline room. Bound: 256 bytes
// a with() (one level, 32 bytes, in malloc's 32-byte class; the
// renderings of `request_id=<n>` fit inline). Managed, a with() makes two
// objects: the logger's state (copy_state: a LoggerState) and the context
// (context_with: a Context, its first block inline), each in its slot
// (page_info.h; under the address sanitizer with a redzone of 16 bytes).
// Bound: the pages of the two classes the burst takes at most
// (pages_per_call): 195 pages, 639.0 bytes a with(), 204 and 668.5 under
// the sanitizer (measured 193 and 203 pages, 632.4 and 665.2, 2026-11-01);
// the room left is the pages' phase, at most a page a class (6.6 bytes a
// with()): one more object a with() of 9 bytes or less can hide in it, one
// of 10 bytes or more cannot, nor any under the sanitizer. On the old
// code: 4 KB of malloc a with() more.
TEST(SlogCopyMemory_Tests, AWithForEachRequestTakesNoArenaBlock) {
    slog::logger log(io::discard);
    int64_t id = 0;
    Held h = held_by_burst(Burst, [&](size_t n) {
        for (size_t i = 0; i < n; ++i) {
            log.with("request_id", ++id).info("request", "status", 200);
        }
    });
    const double slots = double(slots_of<slog::detail::LoggerState, slog::detail::Context>());
    const double bound = pages_per_call<slog::detail::LoggerState, slog::detail::Context>(Burst);
    std::printf("copy-memory: case=with records=%zu plain_per_with=%.1f managed_per_with=%.1f slots=%.0f bound=%.1f\n", Burst, h.plain,
                h.managed, slots, bound);
    EXPECT_LT(h.plain, 256);
    EXPECT_LE(h.managed, bound);
}

// A handler of the program inside with_context: the task's attributes and
// the logger's in one tree for each record. The tree points at the two
// contexts' copies, which outlive the call, so a record copies nothing
// and allocates nothing: no plain memory and under a page of managed
// memory over the burst. On the old code: a Context a record, with its
// 4 KB arena block, its levels and its two renderings.
TEST(SlogCopyMemory_Tests, TheTasksAttributesForAHandlerCopyNothing) {
    slog::logger log = slog::logger(slog::options{.handler = slog::handler(Ignore{})}).with("own", 1).group("g").with("x", 2);
    Held h;
    auto task = [&]() -> async::task<> {
        co_await slog::with_context("request_id", 7, "trace_id", "4bf92f3577b34da6");
        h = held_by_burst(Burst, [&](size_t n) {
            for (size_t i = 0; i < n; ++i) {
                log.info("request", "method", "GET", "status", 200);
            }
        });
    };
    async::spawn(task()).wait();
    std::printf("copy-memory: case=context records=%zu plain_per_record=%.1f managed_per_record=%.1f\n", Burst, h.plain, h.managed);
    EXPECT_LT(h.plain, plain_bound(h.managed));
    EXPECT_LE(h.managed * double(Burst), PageBytes);
}

// The tree the handler gets inside with_context is the old one: the task's
// attributes, then the logger's, its groups, the call's last
TEST(SlogCopyMemory_Tests, TheTasksAttributesComeBeforeTheLoggersGroups) {
    slog::memory mem;
    slog::logger log = slog::logger(mem).with("own", 1).group("g").with("x", 2).group("h");
    auto task = [&]() -> async::task<> {
        co_await slog::with_context("ctx", 2, "id", "a");
        log.info("m", "call", 3);
    };
    async::spawn(task()).wait();
    auto records = mem.records();
    ASSERT_EQ(records.size(), 1u);
    std::string seen;
    for (const slog::attr& a : records[0]) {
        seen += std::string(a.key().data(), a.key().size());
        if (a.value().type() == slog::value::kind::group) {
            seen += "{";
            for (const slog::attr& b : a.value().as_group()) {
                seen += std::string(b.key().data(), b.key().size());
                if (b.value().type() == slog::value::kind::group) {
                    seen += "{";
                    for (const slog::attr& c : b.value().as_group()) {
                        seen += std::string(c.key().data(), c.key().size()) + ";";
                    }
                    seen += "}";
                }
                seen += ";";
            }
            seen += "}";
        }
        seen += ";";
    }
    EXPECT_EQ(seen, "ctx;id;own;g{x;h{call;};};");
}


// The renderings a with() keeps in plain memory (the context's levels,
// pre_text, prefix_text, pre_json: logger.h, Context) against the managed
// memory the same with() takes (its LoggerState, its Context, the arena's
// blocks of the attributes' copies), over a burst of loggers let go of with
// the collector parked: the managed pages bring the cycle that takes the
// plain bytes with them, so the plain memory stays on the ordinary
// allocator while it is less than about 1.3 times the managed (DESIGN
// 1419). Two shapes: the per-request with() of one short attribute, and
// eight attributes of 192 bytes of text each, whose renderings are the
// largest share a with() can have (the text rendered twice, copied once).
TEST(SlogCopyMemory_Tests, ALoggersRenderedContextIsLessThanItsCopy) {
    slog::logger log(io::discard);
    int64_t id = 0;
    Held small = held_by_burst(Burst, [&](size_t n) {
        for (size_t i = 0; i < n; ++i) {
            log.with("request_id", ++id).info("request");
        }
    });
    const std::string text(192, 'v');
    const char* t = text.c_str();
    Held large = held_by_burst(Burst / 10, [&](size_t n) {
        for (size_t i = 0; i < n; ++i) {
            log.with("k0", t, "k1", t, "k2", t, "k3", t, "k4", t, "k5", t, "k6", t, "k7", t).info("request");
        }
    });
    std::printf("copy-memory: case=with_ratio small_plain=%.1f small_managed=%.1f small_ratio=%.3f large_plain=%.1f large_managed=%.1f "
                "large_ratio=%.3f\n",
                small.plain, small.managed, small.plain / small.managed, large.plain, large.managed, large.plain / large.managed);
    EXPECT_LT(small.plain, 1.3 * small.managed);
    EXPECT_LT(large.plain, 1.3 * large.managed);
}
