//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// protobuf::decode of a small message costs what its bytes need, not what its
// type could hold (package 1242, round 1). On 729116540 every call without a
// view walked the whole graph of the type's tables before the first byte
// (quadratic in the tables), and every call built its type's index on the
// heap with a table of up to 1024 numbers: a 2-byte message into a type
// reaching 64 message types cost 4.9 times the instructions of one reaching
// 1 (44 569 against 9 166), and two fields numbered 1 and 1000 2.4 times two
// numbered 1 and 2 (16 782 against 6 858). Counted, not timed:
// the process's instructions (macOS, proc_pid_rusage) or the thread's CPU
// time (Linux) over the same number of decodes, the two types in the same
// run, the least of three rounds each. The library's count of the calls
// that walked their type is ProtobufPointerHolds.ATypeIsWalkedAtItsFirstPointer.
#include <tests/types.h>

#include <sgcl/core/field_list.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/encoding/encoding.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <string_view>

#if defined(__APPLE__)
#include <libproc.h>
#include <sys/resource.h>
#include <unistd.h>
#elif defined(__linux__)
#include <time.h>
#endif

#include <gtest/gtest.h>

using namespace sgcl;
using namespace sgcl::encoding;

namespace pb_small {
    namespace d = sgcl::encoding::detail;

    // A message type of 8 fields whose second leads by a pointer to the
    // next of N types (the reviewer's Graph)
    template<int N>
    struct graph {
        int32_t v = 0;
        tracked_ptr<graph<N - 1>> next;
        string s;
        int32_t a = 0;
        int32_t b = 0;
        int32_t c = 0;
        int32_t d = 0;
        int32_t e = 0;

        void describe(field_list& f) {
            f.add("v", v).number(1);
            f.add("next", next).number(2);
            f.add("s", s).number(3);
            f.add("a", a).number(4);
            f.add("b", b).number(5);
            f.add("c", c).number(6);
            f.add("d", d).number(7);
            f.add("e", e).number(8);
        }
    };

    template<>
    struct graph<0> {
        int32_t v = 0;

        void describe(field_list& f) {
            f.add("v", v).number(1);
        }
    };

    struct two_near {
        int32_t a = 0;
        int32_t z = 0;

        void describe(field_list& f) {
            f.add("a", a).number(1);
            f.add("z", z).number(2);
        }
    };

    struct two_far {
        int32_t a = 0;
        int32_t z = 0;

        void describe(field_list& f) {
            f.add("a", a).number(1);
            f.add("z", z).number(1000);
        }
    };

    // The work counted: instructions where the system gives them, else the
    // thread's CPU time in ns
    uint64_t work_now() {
#if defined(__APPLE__)
        rusage_info_v4 ri{};
        proc_pid_rusage(getpid(), RUSAGE_INFO_V4, reinterpret_cast<rusage_info_t*>(&ri));
        return ri.ri_instructions;
#elif defined(__linux__)
        timespec t{};
        clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
        return uint64_t(t.tv_sec) * 1000000000u + uint64_t(t.tv_nsec);
#else
        return 0;
#endif
    }

    // The least work of three rounds of n decodes of wire into M
    template<class M>
    uint64_t work_of(std::string_view wire, int n) {
        const sgcl::vector<byte> in(sgcl::from_range, sgcl::span<const byte>(reinterpret_cast<const byte*>(wire.data()), wire.size()));
        uint64_t least = UINT64_MAX;
        for (int round = 0; round < 3; ++round) {
            const uint64_t before = work_now();
            for (int i = 0; i < n; ++i) {
                auto r = protobuf::decode<M>(in);
                if (!r) {
                    return 0;
                }
            }
            least = std::min(least, work_now() - before);
        }
        return least;
    }

    bool counts_work() {
#if defined(__APPLE__) || defined(__linux__)
        return work_now() != 0;
#else
        return false;
#endif
    }
}

using namespace pb_small;

TEST(ProtobufSmallMessages, ATypeOfManyTablesCostsWhatItsBytesNeed) {
    if (!counts_work()) {
        GTEST_SKIP() << "this system gives no count of instructions or the thread's CPU time to the test";
    }
    // v: 7 (08 07), no pointer met: the type's other tables never looked at
    const std::string_view wire("\x08\x07", 2);
    const uint64_t one = work_of<graph<1>>(wire, 20000);
    const uint64_t many = work_of<graph<64>>(wire, 20000);
    ASSERT_GT(one, 0u);
    ASSERT_GT(many, 0u);
    std::printf("a 2-byte message: 1 table %.1f, 64 tables %.1f a decode (%s)\n", double(one) / 20000, double(many) / 20000,
#if defined(__APPLE__)
                "instructions"
#else
                "ns of CPU"
#endif
    );
    // the same work but for the type's size in the library's tables (on
    // 729116540: 4.9 times)
    EXPECT_LT(double(many), 1.5 * double(one));
}

TEST(ProtobufSmallMessages, AFieldNumberedNearTheTablesEndCostsNoTable) {
    if (!counts_work()) {
        GTEST_SKIP() << "this system gives no count of instructions or the thread's CPU time to the test";
    }
    // a: 7 (08 07) into two fields numbered 1 and 2, and 1 and 1000 (on
    // 729116540 the second cleared and filled a table of 1001 numbers a call)
    const std::string_view wire("\x08\x07", 2);
    const uint64_t near_ = work_of<two_near>(wire, 20000);
    const uint64_t far_ = work_of<two_far>(wire, 20000);
    ASSERT_GT(near_, 0u);
    ASSERT_GT(far_, 0u);
    std::printf("a 2-byte message: numbers 1 and 2 %.1f, 1 and 1000 %.1f a decode\n", double(near_) / 20000, double(far_) / 20000);
    EXPECT_LT(double(far_), 1.3 * double(near_));
}

TEST(ProtobufSmallMessages, APointerMetCostsABoundedWalk) {
    if (!counts_work()) {
        GTEST_SKIP() << "this system gives no count of instructions or the thread's CPU time to the test";
    }
    // next: an empty message (12 00), given twice (merged): the type looked
    // at once, at the first pointer, at most 16 tables
    const std::string_view wire("\x08\x07\x12\x00\x12\x00", 6);
    const uint64_t one = work_of<graph<1>>(wire, 20000);
    const uint64_t many = work_of<graph<64>>(wire, 20000);
    std::printf("a 6-byte message with a pointer: 1 table %.1f, 64 tables %.1f a decode\n", double(one) / 20000, double(many) / 20000);
    // the walk stops at 16 tables (counted as code: the holds taken), a
    // table's entries of a plain kind judged where they are met: 1.63 times
    // here (15 568 against 9 530 instructions; 1.83 before the walk's one
    // pass, package 1242 round 2); on 729116540 it walked all 64, 3.6 times
    // (52 641 against 14 619)
    EXPECT_LT(double(many), 2.0 * double(one));
}
