//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The check of the offsets removed from a type's pointer map (rule 2 of
// core's README; src/core/detail/collector.cpp: _check_removed_offsets),
// which only the diagnostic build of the library makes (SGCL_DIAGNOSTICS=1,
// DESIGN 670): a program of its own, tests_core_diagnostics, linked with the
// variant sgcl_diagnostics. A build with assertions alone makes neither the
// check nor the record of the removed offsets (tests/core/maps.cpp:
// APaddingWordThatReadsAsAnAddressPrintsNothing).
#include <tests/types.h>
#include <src/core/detail/child_pointers_debug.h>   // ChildPointersDebug::removed, warned

#include <atomic>
#include <cstring>
#include <set>
#include <utility>

namespace {
    struct Payload {
        int v;
        Payload(int x) : v(x) {}
    };

    // A bool and the seven bytes of padding after it, one word: data in one
    // object, the address of a managed object in another (DESIGN 669;
    // tests/core/maps.cpp: APaddingWordThatReadsAsAnAddressPrintsNothing)
    struct PaddedFlag {
        PaddedFlag() {}
        bool flag = false;
        tracked_ptr<Payload> next;
    };

    void plant(PaddedFlag& o, uintptr_t word) {
        std::memcpy((void*)&o, &word, sizeof(word));
    }

    struct Overlapping {
        Overlapping() {}
        size_t word = 0;   // data in one object, an address in another: rule 2 broken
    };
    // An owner and a raw word into what it owns (io::reader's handle,
    // slice): the raw word is data to the collector, and safe, since the
    // tracked word of the same object keeps its target
    struct Covered {
        Covered() {}
        tracked_ptr<Payload> owner;
        size_t raw = 0;
    };

    // The same shape with the owner pointing elsewhere: the raw word
    // keeps nothing, which is the mistake the report is for
    struct Uncovered {
        Uncovered() {}
        tracked_ptr<Payload> owner;
        size_t raw = 0;
    };

    // Covered's shape in a buffer (io::writer in multi_writer's vector):
    // an element destroyed in its slot (pop_back) leaves its raw word as it
    // was, its owner nulled, and the collector traces every slot of the
    // capacity
    struct InBuffer {
        tracked_ptr<Payload> owner;
        size_t raw = 0;
    };

    // A plain object a word may point into: a pointer to a member is a
    // pointer to the object
    struct Blob {
        char bytes[256] = {};
    };

    // An owner and a raw word one past the end of what it owns (a slice's
    // end): the word names the next slot, not the owned object
    struct EndCovered {
        EndCovered() {}
        tracked_ptr<Blob> owner;
        size_t end = 0;
    };

    struct Packed {
        Packed() {}
        size_t word = 0;
    };

    struct PackedInArray {
        PackedInArray() {}
        size_t word = 0;
    };

    // A slot of a pool of its own, for the stepper scenarios below
    struct Slot {
        char bytes[256] = {};
    };

    // An owner and a raw word one past the end of what it owns, the owned
    // object made in the cycle being stepped: registered only by the next
    struct FreshEndCovered {
        FreshEndCovered() {}
        tracked_ptr<Slot> owner;
        size_t end = 0;
    };

    // The same shape with the owner pointing elsewhere: the raw word names
    // the start of an old object the holder keeps nothing of
    struct FreshEndUncovered {
        FreshEndUncovered() {}
        tracked_ptr<Slot> owner;
        size_t end = 0;
    };

    // Old Slots with holes before them: four pages' worth made, three of
    // four dropped, so that the next full cycles empty their pages by more
    // than half and hand them back to the allocator
    void make_old_slots(sgcl::vector<tracked_ptr<Slot>>& old) {
        off_frame([&] {
            old.reserve(1024);
            for (int i = 0; i < 1024; ++i) {
                old.push_back(make_tracked<Slot>());
            }
            for (int i = 0; i < 1024; ++i) {
                if (i % 4 != 0) {
                    old[i] = nullptr;
                }
            }
        });
    }

    // Two full cycles under the stepper: the dropped Slots swept, the
    // holders' maps built, the survivors registered and marked
    // Forced inline: the clearing runs from the test's own frame, so the
    // words of its earlier calls below it are zeroed; a frame of its own
    // would keep those it never writes (DESIGN 1115, rules_lint W3)
    SGCL_ALWAYS_INLINE void settle(collector::stepper& s) {
        for (int i = 0; i < 2; ++i) {
            collector::clear_stack(SIZE_MAX);
            s.finish_cycle();
        }
    }

    // Slots made now until one lands in the slot right before an old one:
    // {the fresh one, the old one}, or nulls
    std::pair<tracked_ptr<Slot>, tracked_ptr<Slot>> fresh_before_old(sgcl::vector<tracked_ptr<Slot>>& old) {
        std::set<const char*> kept;
        for (size_t i = 0; i < old.size(); ++i) {
            if (old[i]) {
                kept.insert((const char*)old[i].get());
            }
        }
        for (int i = 0; i < 4096; ++i) {
            tracked_ptr<Slot> fresh = make_tracked<Slot>();
            auto after = (const char*)fresh.get() + sizeof(Slot);
            if (kept.count(after)) {
                for (size_t j = 0; j < old.size(); ++j) {
                    if ((const char*)old[j].get() == after) {
                        return {fresh, old[j]};
                    }
                }
            }
        }
        return {};
    }
}

// The library this program links is the diagnostic build: every type's map
// has its record of the removed offsets
TEST(PointerMapDiagnostics_Tests, TheLibraryIsTheDiagnosticBuild) {
    EXPECT_NE(sgcl::detail::TypeInfo<Overlapping>::child_pointers().debug, nullptr);
}

namespace {
    // A type is reported once in a process (ChildPointersDebug::warned), and
    // an offset found to be data leaves the type's map for good, so a type
    // whose only word it was is not traced again at all: a test that
    // expects the report gives the type its map as it was made first (the
    // removed offsets back, the record of them and the report forgotten),
    // so that a --gtest_repeat iteration is reported again (pitfall 19:
    // nothing of an earlier run carried over). Words restored to the map
    // are only looked at again, as on the type's first use
    template<class T>
    void report_again() {
        auto& c = sgcl::detail::TypeInfo<T>::child_pointers();
        ASSERT_NE(c.debug, nullptr) << "the library of this program is not the diagnostic build (SGCL_DIAGNOSTICS=1)";
        for (size_t w = 0; w < c.map.size(); ++w) {
            c.map[w].fetch_or(c.debug->removed[w].exchange(0, std::memory_order_relaxed), std::memory_order_relaxed);
        }
        c.any.store(true, std::memory_order_relaxed);
        c.debug->warned.store(false, std::memory_order_relaxed);
    }
}


// Rule 2 broken on purpose: the same word is data in one object and holds a
// managed address in another. The diagnostic build reports it once per type.
TEST(PointerMapDiagnostics_Tests, SharedStorageIsReported) {
    report_again<Overlapping>();
    tracked_ptr<Payload> target = make_tracked<Payload>(5);
    tracked_ptr<Overlapping> data = make_tracked<Overlapping>();
    tracked_ptr<Overlapping> address = make_tracked<Overlapping>();
    data->word = 12345;
    address->word = (size_t)target.get();
    ::testing::internal::CaptureStderr();
    for (int i = 0; i < 4; ++i) {
        collector::force_collect(true);
    }
    auto output = ::testing::internal::GetCapturedStderr();
    EXPECT_NE(output.find("classified as data but holds a pointer"), std::string::npos) << output;
}

// A raw word whose target a tracked word of the same object holds is not
// reported: the owner keeps what the raw word names
TEST(PointerMapDiagnostics_Tests, ARawWordItsOwnerCoversIsNotReported) {
    tracked_ptr<Payload> target = make_tracked<Payload>(5);
    tracked_ptr<Covered> data = make_tracked<Covered>();
    tracked_ptr<Covered> covered = make_tracked<Covered>();
    data->raw = 12345;
    covered->owner = target;
    covered->raw = (size_t)target.get();
    ::testing::internal::CaptureStderr();
    for (int i = 0; i < 4; ++i) {
        collector::force_collect(true);
    }
    auto output = ::testing::internal::GetCapturedStderr();
    EXPECT_EQ(output.find("Covered"), std::string::npos) << output;
}

// A destroyed element of a buffer keeps its raw word, its tracked words
// nulled by their destructors: what the word names is nothing the element
// holds any more, and nothing reads it. Reported until 2026-10-14 (the
// io/multi_writer page's program, 1 run in 300 under load: the cycle traced
// the vector's buffer while ~vector destroyed its writers)
TEST(PointerMapDiagnostics_Tests, AStaleRawWordOfADestroyedBufferElementIsNotReported) {
    tracked_ptr<Payload> target = make_tracked<Payload>(5);
    sgcl::vector<InBuffer> v;
    v.reserve(4);
    v.push_back(InBuffer{nullptr, 12345});   // the raw word's offset data from the first cycle
    v.push_back(InBuffer{target, (size_t)target.get()});
    v.pop_back();   // destroyed in its slot: the owner nulled, the raw word left
    ::testing::internal::CaptureStderr();
    for (int i = 0; i < 4; ++i) {
        collector::force_collect(true);
    }
    auto output = ::testing::internal::GetCapturedStderr();
    EXPECT_EQ(output.find("InBuffer"), std::string::npos) << output;
    EXPECT_EQ(v.size(), 1u);
}

// The same with the owner elsewhere: reported, the raw word keeping nothing
TEST(PointerMapDiagnostics_Tests, ARawWordNoOwnerCoversIsReported) {
    report_again<Uncovered>();
    tracked_ptr<Payload> target = make_tracked<Payload>(5);
    tracked_ptr<Uncovered> data = make_tracked<Uncovered>();
    tracked_ptr<Uncovered> uncovered = make_tracked<Uncovered>();
    data->raw = 12345;
    uncovered->owner = make_tracked<Payload>(6);
    uncovered->raw = (size_t)target.get();
    ::testing::internal::CaptureStderr();
    for (int i = 0; i < 4; ++i) {
        collector::force_collect(true);
    }
    auto output = ::testing::internal::GetCapturedStderr();
    EXPECT_NE(output.find("Uncovered"), std::string::npos) << output;
}

// A raw word one past the end of an object a tracked word of the same
// object holds is not reported, though the address is the start of the
// next slot: a slice's end, which nothing reads through
TEST(PointerMapDiagnostics_Tests, AnEndWordItsOwnerCoversIsNotReported) {
#if defined(SGCL_ASAN)
    GTEST_SKIP() << "under the address sanitizer no object ends where the next slot starts: a redzone lies between (page_info.h: SlotSize)";
#endif
    tracked_ptr<Blob> first = make_tracked<Blob>();
    tracked_ptr<Blob> next;
    for (int i = 0; i < 64 && !next; ++i) {   // a Blob in the slot right after first's
        tracked_ptr<Blob> b = make_tracked<Blob>();
        if ((char*)b.get() == (char*)first.get() + sizeof(Blob)) {
            next = b;
        }
    }
    ASSERT_TRUE(next);
    tracked_ptr<EndCovered> data = make_tracked<EndCovered>();
    tracked_ptr<EndCovered> covered = make_tracked<EndCovered>();
    data->end = 12345;
    covered->owner = first;
    covered->end = (size_t)((char*)first.get() + sizeof(Blob));
    ::testing::internal::CaptureStderr();
    for (int i = 0; i < 4; ++i) {
        collector::force_collect(true);
    }
    auto output = ::testing::internal::GetCapturedStderr();
    EXPECT_EQ(output.find("EndCovered"), std::string::npos) << output;
}

// The same with the owned object made after the registration of the cycle
// that traces the holder (registered by the next one only): the word that
// holds it is the evidence, not the registration (the HTTP/2 owned slices,
// DESIGN 440)
TEST(PointerMapDiagnostics_Tests, AnEndWordOfAFreshOwnedObjectIsNotReported) {
#if defined(SGCL_ASAN)
    GTEST_SKIP() << "under the address sanitizer no object ends where the next slot starts: a redzone lies between (page_info.h: SlotSize)";
#endif
    collector::stepper s;
    sgcl::vector<tracked_ptr<Slot>> old;
    tracked_ptr<FreshEndCovered> data = make_tracked<FreshEndCovered>();
    tracked_ptr<FreshEndCovered> covered = make_tracked<FreshEndCovered>();
    data->end = 12345;
    make_old_slots(old);
    settle(s);
    s.advance_to(collector::stepper::phase::registered);
    auto [first, next] = fresh_before_old(old);   // first: unregistered this cycle; next: old, registered
    ASSERT_TRUE(first);
    covered->owner = first;
    covered->end = (size_t)((char*)first.get() + sizeof(Slot));
    ::testing::internal::CaptureStderr();
    s.finish_cycle();
    auto output = ::testing::internal::GetCapturedStderr();
    EXPECT_EQ(output.find("FreshEndCovered"), std::string::npos) << output;
}

// A raw word at the start of an old object whose predecessor, fresh, the
// holder does not name: reported, the raw word keeping nothing
TEST(PointerMapDiagnostics_Tests, AStartWordWhosePredecessorIsNotHeldIsReported) {
#if defined(SGCL_ASAN)
    GTEST_SKIP() << "under the address sanitizer no object ends where the next slot starts: a redzone lies between (page_info.h: SlotSize)";
#endif
    collector::stepper s;
    sgcl::vector<tracked_ptr<Slot>> old;
    report_again<FreshEndUncovered>();
    tracked_ptr<FreshEndUncovered> data = make_tracked<FreshEndUncovered>();
    tracked_ptr<FreshEndUncovered> uncovered = make_tracked<FreshEndUncovered>();
    data->end = 12345;
    make_old_slots(old);
    settle(s);
    s.advance_to(collector::stepper::phase::registered);
    auto [first, next] = fresh_before_old(old);
    ASSERT_TRUE(first);
    uncovered->owner = make_tracked<Slot>();   // a Slot elsewhere
    uncovered->end = (size_t)next.get();
    ::testing::internal::CaptureStderr();
    s.finish_cycle();
    auto output = ::testing::internal::GetCapturedStderr();
    EXPECT_NE(output.find("FreshEndUncovered"), std::string::npos) << output;
}

// A raw word inside a plain object, not at its start, is reported: a
// pointer to a member keeps the object as one to its start would, and the
// raw word keeps nothing
TEST(PointerMapDiagnostics_Tests, AWordInsideAPlainObjectIsReported) {
    report_again<Packed>();
    tracked_ptr<Blob> target = make_tracked<Blob>();
    tracked_ptr<Packed> data = make_tracked<Packed>();
    tracked_ptr<Packed> inside = make_tracked<Packed>();
    data->word = 12345;
    inside->word = (size_t)target.get() + 64;
    ::testing::internal::CaptureStderr();
    for (int i = 0; i < 4; ++i) {
        collector::force_collect(true);
    }
    auto output = ::testing::internal::GetCapturedStderr();
    EXPECT_NE(output.find("Packed"), std::string::npos) << output;
}

// A raw word inside an array (a buffer), not at its start, is not: a
// pointer to an array names its start, an element is reached through it
TEST(PointerMapDiagnostics_Tests, AWordInsideAnArrayIsNotReported) {
    sgcl::vector<char> target(256);
    tracked_ptr<PackedInArray> data = make_tracked<PackedInArray>();
    tracked_ptr<PackedInArray> inside = make_tracked<PackedInArray>();
    data->word = 12345;
    inside->word = (size_t)target.data() + 64;
    ::testing::internal::CaptureStderr();
    for (int i = 0; i < 4; ++i) {
        collector::force_collect(true);
    }
    auto output = ::testing::internal::GetCapturedStderr();
    EXPECT_EQ(output.find("PackedInArray"), std::string::npos) << output;
}

// The padding word that a build without the diagnostics passes over in
// silence (tests/core/maps.cpp) is reported here: nothing tells it from a
// pointer kept as data (DESIGN 669, 670)
TEST(PointerMapDiagnostics_Tests, APaddingWordThatReadsAsAnAddressIsReported) {
    report_again<PaddedFlag>();
    tracked_ptr<Payload> target = make_tracked<Payload>(5);
    tracked_ptr<PaddedFlag> data = make_tracked<PaddedFlag>();
    tracked_ptr<PaddedFlag> address = make_tracked<PaddedFlag>();
    plant(*data, 12345);
    plant(*address, (uintptr_t)target.get());
    ::testing::internal::CaptureStderr();
    for (int i = 0; i < 4; ++i) {
        collector::force_collect(true);
    }
    auto output = ::testing::internal::GetCapturedStderr();
    EXPECT_NE(output.find("PaddedFlag"), std::string::npos) << output;
    EXPECT_NE(output.find("classified as data but holds a pointer"), std::string::npos) << output;
}
