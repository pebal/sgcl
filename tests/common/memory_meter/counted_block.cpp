//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The tests' model of a counted block (tests/common/plain_bytes.h:
// counted_block, CountedHeadBytes; DESIGN 1438) held to what the counted
// allocator takes of the malloc heap in the build this program links. The
// let-go tests (tests/common/let_go_plain.h) and net's held tests bound the
// heap a holder keeps by that model: a model short of the allocator by its
// head made them fail in a library built with assertions (an 8 192-byte
// block takes 10 240 B there, the model said 8 192), and one with a head
// the allocator does not take would loosen every such bound in the other.
//
// The pair of requests each side of a class's edge pins the head: with
// the class C the system allocator gives (macOS's 8 192 B), a block of
// C - h bytes fits C exactly where the head is h, and one of C - h + 1
// takes the next class. A head larger than the model's moves the first
// over the edge, a smaller one keeps the second under it; either moves
// the heap by the classes' difference a block, which a few hundred blocks
// make larger than the heap's noise by two orders. The heap is the
// process's (memory_meter::process_heap_in_use); the test's thread alone
// allocates meanwhile.
#include <tests/common/memory_meter.h>
#include <tests/common/plain_bytes.h>
#include <tests/types.h>

#include <sgcl/core/detail/os.h>   // SGCL_ASAN, SGCL_TSAN
#include <src/core/detail/counted_memory.h>

#include <cstddef>
#include <cstdio>
#include <vector>

namespace {
    // The heap a counted block of `bytes` took, the mean over `count` blocks
    // held at once
    double heap_of_counted(size_t bytes, size_t count) {
        std::vector<void*> blocks;
        blocks.reserve(count);   // the vector's own block before the first reading
        const size_t h0 = memory_meter::process_heap_in_use();
        for (size_t i = 0; i < count; ++i) {
            blocks.push_back(sgcl::detail::counted_alloc(bytes));
        }
        const size_t h1 = memory_meter::process_heap_in_use();
        for (void* p : blocks) {
            sgcl::detail::counted_free(p, bytes);
        }
        return h1 > h0 ? double(h1 - h0) / double(count) : 0.0;
    }
}

// The head is the library's: present exactly where it keeps the sizes
TEST(CountedBlockModel, TheHeadIsTheLibrarysBuild) {
    EXPECT_EQ(counted_head_bytes() != 0, sgcl::detail::counted_sized);
    EXPECT_EQ(counted_block(0), 0.0);
}

// counted_block(b) is what a counted block of b bytes takes of the heap,
// at both sides of a class's edge, in the build this program links
TEST(CountedBlockModel, ABlockTakesWhatTheModelSays) {
#if defined(SGCL_ASAN) || defined(SGCL_TSAN)
    GTEST_SKIP() << "a sanitizer's heap counts the bytes asked for, not the system allocator's classes";
#endif
    constexpr size_t Count = 512;
    constexpr size_t Edge = 8192;   // a class of the system allocator: 8 192 takes 8 192, 8 193 more
    ASSERT_EQ(allocator_block(Edge), double(Edge));
    ASSERT_GT(allocator_block(Edge + 1), double(Edge));
    const double step = allocator_block(Edge + 1) - double(Edge);   // what a block over the edge takes more
    const size_t head = counted_head_bytes();
    for (size_t bytes : {Edge - head, Edge - head + 1, size_t(38912)}) {
        (void)heap_of_counted(bytes, Count);   // the heap's own first growth to these blocks, not read
        const double took = heap_of_counted(bytes, Count);
        std::printf("counted-block: bytes=%zu head=%zu model=%.0f heap=%.1f\n", bytes, head, counted_block(bytes), took);
        // a quarter of the step a block: the heap's noise over 512 blocks (4 KiB of
        // other threads' mallocs) is 8 B a block, a wrong head 2 048 B
        EXPECT_NEAR(took, counted_block(bytes), step / 4) << "bytes=" << bytes << " head=" << head;
    }
}
