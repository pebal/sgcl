//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// copy_from reads through io's copy block on its stack (the audit of the
// managed heap, 2026-09-26): no managed block of 32 KB lives while the
// stream is read. async_copy_from's reads may run on the pool, so its block
// is managed: a read on the pool is given a span of it, in the managed heap.
#include <tests/hash/common.h>
#include <sgcl/core/detail/heap.h>
#include <tests/common/type_name.h>

using namespace sgcl::async;

#include <array>
#include <atomic>
#include <cstring>
#include <typeinfo>

namespace {
    namespace io = sgcl::io;

    // The live objects of a type, after a full cycle; the type by its name
    // (tests/common/type_name.h: the library's blocks in the shared build)
    size_t live_of(const std::type_info& type) {
        size_t n = 0;
        for (auto& s : collector::get_type_statistics()) {
            if (!s.buffers && is_type(s.type, type)) {
                n += s.live_objects;
            }
        }
        return n;
    }

    using ManagedCopyBlock = sgcl::array<std::byte, 32768>;

    // A stream of `size` bytes that counts the managed copy blocks at its second read
    struct Looking {
        using families = sgcl::families<sgcl::io::family::reader>;

        size_t size;
        size_t done = 0;
        size_t calls = 0;
        size_t blocks = size_t(-1);

        expected<size_t, io::error> read(sgcl::span<byte> out) {
            if (++calls == 2) {
                blocks = live_of(typeid(ManagedCopyBlock));
            }
            size_t k = std::min(out.size(), size - done);
            std::memset(out.data(), 'x', k);
            done += k;
            return k;
        }

        task<expected<size_t, io::error>> async_read(sgcl::slice<byte> out) {
            co_return read(out);
        }
    };

    // Whether the bytes lie in the managed heap: the span the pool's read
    // was given is of a block a slice holds with its owner (white-box: the
    // heap's page table, as tests/io/heap.cpp)
    bool in_managed_heap(const void* p) noexcept {
        return sgcl::detail::Heap::page_of_checked_acquire(p) != nullptr;
    }

    // A stream with no async_read of its own: a task's read of it runs on
    // the pool, into a span of the block io's stage gives (DESIGN 833: the
    // synchronous read takes a span). Whether each span it was given lay in
    // the managed heap, in the stage's block that the task keeps for the
    // whole read (a block on a stack or in malloc memory fails it).
    struct PoolReader {
        using families = sgcl::families<sgcl::io::family::reader>;

        size_t size;
        size_t done = 0;
        std::atomic<bool> owned = true;

        expected<size_t, io::error> read(sgcl::span<byte> out) {
            if (out.empty() || !in_managed_heap(out.data())) {
                owned = false;
            }
            size_t k = std::min(out.size(), size - done);
            std::memset(out.data(), 'x', k);
            done += k;
            return k;
        }
    };
}

TEST(HashHeap_Tests, CopyFromMakesNoManagedBlock) {
    // blocks an earlier test's tasks left may still be alive (a word of a
    // pool thread's stack), and may be swept meanwhile: none is added
    size_t before = live_of(typeid(ManagedCopyBlock));
    sgcl::tracked_ptr<Looking> r = sgcl::make_tracked<Looking>(1 << 20);
    sgcl::hash::crc32 h;
    auto n = h.copy_from(io::reader(r));
    ASSERT_TRUE(n);
    EXPECT_EQ(*n, size_t(1) << 20);
    EXPECT_LE(r->blocks, before);
    // and the count sees the copy blocks the library makes (AsyncStage::room
    // is the library's: a task's copy block), or the check above proves
    // nothing: 8 held, 8 counted at least, and more than before (an earlier
    // block may die meanwhile, as above; fewer than 8 of them are left)
    static_assert(std::is_same_v<ManagedCopyBlock, io::detail::CopyBlock>);
    size_t now = live_of(typeid(ManagedCopyBlock));
    std::array<decltype(io::detail::AsyncStage::room(0)), 8> held;
    for (auto& h : held) {
        h = io::detail::AsyncStage::room(config::io_copy_buffer_size);
        EXPECT_EQ(h.size(), config::io_copy_buffer_size);
    }
    size_t counted = live_of(typeid(ManagedCopyBlock));
    EXPECT_GE(counted, held.size()) << "the count misses the blocks the library makes";
    EXPECT_GT(counted, now);
}

TEST(HashHeap_Tests, AsyncCopyFromHandsThePoolAnOwnedBlock) {
    sgcl::tracked_ptr<PoolReader> r = sgcl::make_tracked<PoolReader>(1 << 20);
    auto run = [&]() -> task<size_t> {
        sgcl::hash::crc32 h;
        auto n = co_await h.async_copy_from(io::reader(r));
        co_return n ? *n : 0;
    };
    EXPECT_EQ(spawn(run()).wait(), size_t(1) << 20);
    EXPECT_TRUE(r->owned);
}
