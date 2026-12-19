//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The helper of the tests that hold a call to no managed memory,
// heap_count::pages_of (tests/managed_pages.h), counts the pages the calling
// thread takes in its counted round and no other thread's: a page another
// thread takes meanwhile (a task an earlier test left on the workers, a
// blocking job) is none of the call's. Crypto_KeyPem.EcKeys read 1 page for 0
// once in a whole run under load, from the process's count (DESIGN 1112,
// 1146).
#include <tests/types.h>
#include <tests/managed_pages.h>
#include <tests/common/eventually.h>

#include <atomic>
#include <cstddef>
#include <thread>

namespace {
    // Two pages of bytes alone: a buffer past a page, a range of at least
    // two pages from the heap
    constexpr size_t BigBytes = 2 * 65536;

    std::atomic<int> other_go = {0};
    std::atomic<int> other_made = {0};

    // Registered with the library first (a small object), then, at the
    // signal, four objects of two pages and more each: eight pages at least
    // taken by this thread, inside the window the signal comes from
    void other_thread() {
        {
            tracked_ptr<int> first = make_tracked<int>(1);
            (void)first;
        }
        while (other_go.load() == 0) {
            std::this_thread::yield();
        }
        for (int i = 0; i < 4; ++i) {
            sgcl::vector<unsigned char> b(BigBytes);
            b[0] = 1;
        }
        other_made = 1;
    }
}

TEST(HeapCount_Tests, PagesOfCountsTheCallingThreadsPagesAlone) {
    other_go = 0;
    other_made = 0;
    std::thread other(other_thread);
    constexpr size_t N = 8;
    size_t calls = 0;
    bool made = false;
    // f allocates nothing; at the first call of the counted round (the
    // N + 1st, after the uncounted round of N) the other thread takes its
    // pages, and the call returns once it has
    size_t pages = heap_count::pages_of(N, [&] {
        if (++calls == N + 1) {
            other_go = 1;
            made = test_wait::eventually([] { return other_made.load() == 1; });
        }
    });
    other.join();
    ASSERT_TRUE(made) << "the other thread did not allocate within the hang net";
    EXPECT_EQ(calls, 2 * N);
    EXPECT_EQ(pages, 0u) << "a page another thread took in the counted round was counted as the call's";
}

// The control: what the calling thread takes is counted, the range of a
// buffer past a page by its pages (two at least a buffer)
TEST(HeapCount_Tests, PagesOfCountsTheCallingThreadsOwnPages) {
    constexpr size_t N = 4;
    size_t pages = heap_count::pages_of(N, [] {
        sgcl::vector<unsigned char> b(BigBytes);
        b[0] = 1;
    });
    EXPECT_GE(pages, 2 * N);
}
