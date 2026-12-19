//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io: what an operation leaves to the collector (the audit of the managed
// heap, 2026-09-26). Scratch a call keeps to itself is unmanaged: copy's
// block on the stack, read_all's growth in plain memory with one vector of
// exactly the size made at the end, read_file without a stat's name or a
// block for the probe past the end, a buffered_writer's block its own while
// it is written from its thread. A block an async read or write is handed
// is managed, since the operation may run on the pool and outlive the
// frame of a task let go of: the slice it is given holds its owner. Each
// case counts the live objects of the type it no longer makes, while the
// operation runs (the reader's callback) or while the object lives, or
// looks at the memory an operation on the pool is given: the span of a
// synchronous primitive, which carries no owner (DESIGN 833), lies in the
// managed heap, in the block the pool's slice holds.
#include <sgcl/core/detail/heap.h>
#include <sgcl/io/detail/gathered.h>
#include <tests/types.h>
#include <tests/common/temp_dir.h>
#include <tests/common/type_name.h>

#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <typeinfo>

using namespace sgcl::async;

namespace {
    namespace io = sgcl::io;

    // The live objects (or buffers) of a type, after a full cycle; the type
    // by its name (tests/common/type_name.h: the library's blocks in the
    // shared build)
    size_t live_of(const std::type_info& type, bool buffers = false) {
        size_t n = 0;
        for (auto& s : collector::get_type_statistics()) {
            if (s.buffers == buffers && is_type(s.type, type)) {
                n += s.live_objects;
            }
        }
        return n;
    }

    // The block io::copy moved data through, as a managed object
    using ManagedCopyBlock = sgcl::array<std::byte, 32768>;

    // A reader of `size` bytes that calls `look` at its `at`-th read
    template<class F>
    struct LookingReader {
    public:
        using families = sgcl::families<io::family::reader>;

        size_t size;
        size_t at;
        F look;
        size_t done = 0;
        size_t calls = 0;

        expected<size_t, io::error> read(span<byte> out) {
            if (++calls == at) {
                look();
            }
            size_t k = std::min(out.size(), size - done);
            std::memset(out.data(), 'x', k);
            done += k;
            return k;
        }

        task<expected<size_t, io::error>> async_read(slice<byte> out) {
            co_return read(out);
        }
    };

    template<class F>
    LookingReader<F> looking(size_t size, size_t at, F look) {
        return LookingReader<F>{size, at, look};
    }

    // Whether the bytes lie in the managed heap: a slice the pool's job
    // holds was converted to the span (white-box: the heap's page table)
    bool in_managed_heap(const void* p) noexcept {
        return sgcl::detail::Heap::page_of_checked_acquire(p) != nullptr;
    }

    // A reader with no async_read of its own: a task's read of it runs on
    // the blocking pool. Whether each span it was given lay in managed
    // memory (the block of a slice with its owner).
    struct PoolReader {
    public:
        using families = sgcl::families<io::family::reader>;

        size_t size;
        size_t done = 0;
        std::atomic<bool> owned = true;

        expected<size_t, io::error> read(span<byte> out) {
            if (!out.empty() && !in_managed_heap(out.data())) {
                owned = false;
            }
            size_t k = std::min(out.size(), size - done);
            std::memset(out.data(), 'x', k);
            done += k;
            return k;
        }
    };

    // A writer likewise, on the pool for a task
    struct PoolWriter {
    public:
        using families = sgcl::families<io::family::writer>;

        std::atomic<bool> owned = true;
        std::atomic<size_t> written = 0;

        expected<size_t, io::error> write(span<const byte> d) {
            if (!d.empty() && !in_managed_heap(d.data())) {
                owned = false;
            }
            written += d.size();
            return d.size();
        }
    };

    struct Drop {
    public:
        using families = sgcl::families<io::family::writer>;

        expected<size_t, io::error> write(span<const byte> d) {
            return d.size();
        }

        task<expected<size_t, io::error>> async_write(slice<const byte> d) {
            co_return d.size();
        }
    };
}

TEST(IoHeap_Tests, CopyMakesNoManagedBlock) {
    size_t blocks = size_t(-1);
    auto r = looking(1 << 20, 2, [&] { blocks = live_of(typeid(ManagedCopyBlock)); });
    auto n = io::copy(io::discard, std::move(r));   // a temporary: copied into a managed object of its own
    ASSERT_TRUE(n);
    EXPECT_EQ(*n, size_t(1) << 20);
    EXPECT_EQ(blocks, 0u);
    // and the count sees a copy block the library makes (AsyncStage::room is
    // the library's: a task's copy block), or the 0 above proves nothing
    static_assert(std::is_same_v<ManagedCopyBlock, io::detail::CopyBlock>);
    size_t before = live_of(typeid(ManagedCopyBlock));
    auto held = io::detail::AsyncStage::room(config::io_copy_buffer_size);
    EXPECT_EQ(held.size(), config::io_copy_buffer_size);
    EXPECT_EQ(live_of(typeid(ManagedCopyBlock)), before + 1) << "the count misses the blocks the library makes";
}

// async_copy's reads may run on the pool: the block they are given is
// managed and held by the slice
TEST(IoHeap_Tests, AsyncCopyHandsThePoolAnOwnedBlock) {
    sgcl::tracked_ptr<PoolReader> r = make_tracked<PoolReader>(1 << 20);
    auto run = [&]() -> task<size_t> {
        sgcl::tracked_ptr<Drop> d = make_tracked<Drop>();
        auto n = co_await io::async_copy(d, io::reader(r));
        co_return n ? *n : 0;
    };
    EXPECT_EQ(spawn(run()).wait(), size_t(1) << 20);
    EXPECT_TRUE(r->owned);
}

// read_all grows its scratch in plain memory and makes one vector of the
// size: the result's capacity what the pages of its size hold, and no managed buffer growing while the reads go on
// The capacity of a vector of n bytes made at once: past a page, what its
// pages hold beside the buffer's header (maker.h: whole pages), no more
inline size_t one_vector_of(size_t n) {
#if defined(SGCL_ASAN)
    return n;   // under the address sanitizer a buffer is the capacity asked for (maker.h)
#endif
    size_t head = sizeof(sgcl::detail::ArrayBase);
    size_t pages = (n + head + config::page_size - 1) / config::page_size;
    return pages * config::page_size - head;
}

TEST(IoHeap_Tests, ReadAllGrowsNoManagedBuffer) {
    size_t before = live_of(typeid(std::byte[]), true);
    size_t during = size_t(-1);
    auto r = looking(100 * 1024, 4, [&] { during = live_of(typeid(std::byte[]), true); });
    auto v = io::read_all(std::move(r));
    ASSERT_TRUE(v);
    EXPECT_EQ(v->size(), 100u * 1024);
    EXPECT_EQ(v->capacity(), one_vector_of(v->size()));
    EXPECT_LE(during, before);   // LE: a buffer of an earlier test may die meanwhile
}

// The growth of the gathered bytes cannot throw: a failed realloc ends the
// program, as running out of managed memory does (DESIGN 391), so read_all
// of a stream whose read cannot throw cannot throw either. It threw
// bad_alloc.
TEST(IoHeap_Tests, GatheringCannotThrow) {
    struct Quiet {
    public:
        using families = sgcl::families<io::family::reader>;

        size_t size;
        size_t done = 0;

        expected<size_t, io::error> read(span<byte> out) noexcept {
            size_t k = std::min(out.size(), size - done);
            std::memset(out.data(), 'x', k);
            done += k;
            return k;
        }
    };
    io::detail::Gathered all;
    static_assert(noexcept(all.room()));
    sgcl::tracked_ptr<Quiet> r = make_tracked<Quiet>(Quiet{100 * 1024});
    // io::read_all over a value is not noexcept (DESIGN 763: the class
    // behind the table may throw); Gathered's room still cannot
    auto v = io::read_all(r);
    ASSERT_TRUE(v);
    EXPECT_EQ(v->size(), 100u * 1024);
    // the boundaries: nothing to read, and exactly the first block
    sgcl::tracked_ptr<Quiet> none = make_tracked<Quiet>(Quiet{0});
    auto empty = io::read_all(none);
    ASSERT_TRUE(empty);
    EXPECT_TRUE(empty->empty());
    sgcl::tracked_ptr<Quiet> block = make_tracked<Quiet>(Quiet{config::io_buffer_size});
    auto one = io::read_all(block);
    ASSERT_TRUE(one);
    EXPECT_EQ(one->size(), config::io_buffer_size);
}

TEST(IoHeap_Tests, AsyncReadAllHandsThePoolAnOwnedBlock) {
    sgcl::tracked_ptr<PoolReader> r = make_tracked<PoolReader>(100 * 1024);
    auto run = [&]() -> task<size_t> {
        auto v = co_await io::async_read_all(io::reader(r));
        co_return v && v->capacity() == one_vector_of(v->size()) ? v->size() : 0;
    };
    EXPECT_EQ(spawn(run()).wait(), 100u * 1024);
    EXPECT_TRUE(r->owned);
}

TEST(IoHeap_Tests, AsyncReadAllGrowsNoManagedBuffer) {
    size_t before = live_of(typeid(std::byte[]), true);
    size_t during = size_t(-1);
    auto r = looking(100 * 1024, 4, [&] { during = live_of(typeid(std::byte[]), true); });
    auto run = [&]() -> task<size_t> {
        auto v = co_await io::async_read_all(std::move(r));   // a temporary: copied into a managed object of its own
        co_return v && v->capacity() == one_vector_of(v->size()) ? v->size() : 0;
    };
    EXPECT_EQ(spawn(run()).wait(), 100u * 1024);
    EXPECT_LE(during, before);   // LE: a buffer of an earlier test may die meanwhile
}

// read_file of a small file: the file and the bytes, nothing more (no
// stat's name, no 8 KB for the read past the end). Measured with the
// collector paused: the managed bytes a hundred calls take from the pages
TEST(IoHeap_Tests, ReadFileMakesTheFileAndTheBytesOnly) {
    auto path = io::temp_file(sgcl_test::temp_root_str());
    ASSERT_TRUE(path);
    string name = path->path();
    (void)path->write(std::string("ten bytes!"));
    (void)path->close();
    size_t grown;
    {
        auto [pause, live] = collector::get_live_objects();
        auto before = collector::get_statistics().live_bytes;
        for (int i = 0; i < 100; ++i) {
            auto r = io::read_file(name);
            ASSERT_TRUE(r);
            ASSERT_EQ(r->size(), 10u);
        }
        grown = collector::get_statistics().live_bytes - before;
    }
    (void)io::remove(name);
    EXPECT_LT(grown, 256u * 1024) << "a hundred read_file of ten bytes took " << grown << " bytes of pages";   // 8 KB a call was 800 KB
}

TEST(IoHeap_Tests, BufferedWriterBlockIsNotManaged) {
    size_t before = live_of(typeid(sgcl::io::detail::IoBlock));
    sgcl::vector<io::buffered_writer> writers;
    for (int i = 0; i < 16; ++i) {
        writers.push_back(io::buffered_writer(io::discard));
        ASSERT_TRUE(writers.back().write(std::string("some bytes")));
    }
    EXPECT_EQ(live_of(typeid(sgcl::io::detail::IoBlock)), before);
    {
        // and the count sees a block the library makes (AsyncStage::room is
        // the library's): one held, one more counted, or the check above proves nothing
        auto held = io::detail::AsyncStage::room(1);
        EXPECT_EQ(held.size(), config::io_buffer_size);
        EXPECT_EQ(live_of(typeid(sgcl::io::detail::IoBlock)), before + 1) << "the count misses the blocks the library makes";
    }
    for (auto& w : writers) {
        EXPECT_EQ(w.buffered(), 10u);
        EXPECT_TRUE(w.flush());
        EXPECT_EQ(w.buffered(), 0u);
    }
}

// The first async operation moves the block into managed memory: a flush
// on the pool is given a slice that holds it
TEST(IoHeap_Tests, BufferedWriterHandsThePoolAnOwnedBlock) {
    sgcl::tracked_ptr<PoolWriter> out = make_tracked<PoolWriter>();
    auto run = [&]() -> task<bool> {
        io::buffered_writer w(out);
        bool ok = (bool)w.write(std::string("sync first, "));
        ok = ok && (bool)co_await w.async_write(std::string("then a task"));
        ok = ok && (bool)co_await w.async_flush();
        co_return ok;
    };
    EXPECT_TRUE(spawn(run()).wait());
    EXPECT_EQ(out->written.load(), 23u);
    EXPECT_TRUE(out->owned);
}

// The pool is never given memory outside the managed heap: an async read or
// write takes a slice, which always holds its owner (DESIGN 682, 825), and
// reaches the pool as it is; a byte in a frame goes through a managed block.
// The pool's job may outlive the frame of a task let go of
TEST(IoHeap_Tests, AnAsyncBufferReachesThePoolOwned) {
    sgcl::tracked_ptr<PoolReader> in = make_tracked<PoolReader>(10000);
    sgcl::tracked_ptr<PoolWriter> out = make_tracked<PoolWriter>();
    auto run = [&]() -> task<bool> {
        io::reader r(in);
        io::writer w(out);
        sgcl::vector<std::byte> held(4096);   // a managed buffer: the slice holds it
        auto got = co_await r.async_read(held.as_slice());
        bool ok = got && *got == held.size() && held[0] == std::byte('x') && held[4095] == std::byte('x');
        auto put = co_await w.async_write(slice<const byte>(held));
        ok = ok && put && *put == held.size();
        ok = ok && (bool)co_await io::async_write(w, byte('!'));   // the byte in the frame
        co_return ok;
    };
    EXPECT_TRUE(spawn(run()).wait());
    EXPECT_TRUE(in->owned) << "a read on the pool was given memory outside the managed heap";
    EXPECT_TRUE(out->owned) << "a write on the pool was given memory outside the managed heap";
    EXPECT_EQ(out->written.load(), 4097u);
}
