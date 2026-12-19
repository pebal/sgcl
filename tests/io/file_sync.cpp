//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io::file's sync (F_FULLFSYNC on macOS), sync_data (fdatasync; macOS's
// F_FULLFSYNC), barrier (macOS's F_BARRIERFSYNC; fdatasync) and allocate (posix_fallocate; macOS's F_PREALLOCATE and
// ftruncate), at their boundaries: a closed file and one moved from, a file
// not opened for writing, a pipe, sizes 0, smaller than the file and past
// any volume, after writes, and their task forms (DESIGN 530).
#if !defined(_WIN32)

#include <tests/types.h>
#include <tests/common/temp_dir.h>

#include <cstdint>
#include <string>
#include <sys/stat.h>

namespace {
    namespace io = sgcl::io;
    namespace async = sgcl::async;
    using sgcl::string;

    struct IoFileSync_Tests : testing::Test {
        std::string _dir;

        void SetUp() override {
            _dir = io::make_temp_dir(sgcl_test::temp_root_str(), "sgcl-sync-*").value().str();
        }

        void TearDown() override {
            io::remove_all(string(_dir));
        }

        string at(const char* name) const {
            return io::path::join(string(_dir), name);
        }

        io::file writable(const char* name) const {
            return io::open(at(name), io::open_flags::read | io::open_flags::write | io::open_flags::create).value();
        }
    };

    uint64_t size_of(const io::file& f) {
        return f.stat().value().size;
    }

    // the blocks the file system gave the file, in bytes
    uint64_t blocks_of(const io::file& f) {
        struct ::stat st;
        EXPECT_EQ(::fstat(f.fd(), &st), 0);
        return uint64_t(st.st_blocks) * 512;
    }
}

TEST_F(IoFileSync_Tests, SyncAfterWrites) {
    io::file f = writable("a");
    EXPECT_TRUE(f.sync());   // nothing written yet
    ASSERT_TRUE(f.write(std::string(1 << 20, 'x').c_str()));
    ASSERT_TRUE(f.sync());
    ASSERT_TRUE(f.write("tail"));
    ASSERT_TRUE(f.sync_data());
    EXPECT_EQ(io::read_file(at("a")).value().size(), (1u << 20) + 4);
    // a file opened for reading syncs too: what the kernel has of it
    io::file r = io::open(at("a")).value();
    EXPECT_TRUE(r.sync());
    EXPECT_TRUE(r.sync_data());
}

TEST_F(IoFileSync_Tests, ClosedAndMovedFrom) {
    // one moved from is still the file (a move of a tracked word is a copy)
    io::file f = writable("a");
    io::file moved = std::move(f);
    ASSERT_TRUE(moved.close());
    for (const io::file* g : {&moved, &f}) {
        auto s = g->sync();
        ASSERT_FALSE(s);
        EXPECT_EQ(s.error().code(), io::errc::closed);
        EXPECT_EQ(s.error().op(), "sync");
        auto d = g->sync_data();
        ASSERT_FALSE(d);
        EXPECT_EQ(d.error().code(), io::errc::closed);
        EXPECT_EQ(d.error().op(), "sync_data");
        auto b = g->barrier();
        ASSERT_FALSE(b);
        EXPECT_EQ(b.error().code(), io::errc::closed);
        EXPECT_EQ(b.error().op(), "barrier");
        auto a = g->allocate(100);
        ASSERT_FALSE(a);
        EXPECT_EQ(a.error().code(), io::errc::closed);
        EXPECT_EQ(a.error().op(), "allocate");
        EXPECT_EQ(g->allocate(0).error().code(), io::errc::closed);   // closed before the size is looked at
    }
    // (an empty handle holds no file: its operations are a precondition broken, as for every operation)
}

TEST_F(IoFileSync_Tests, APipe) {
    auto ends = io::pipe().value();
    auto s = ends.write.sync();
    ASSERT_FALSE(s);
    EXPECT_EQ(s.error().op(), "sync");
    EXPECT_FALSE(ends.read.sync_data());
    auto b = ends.write.barrier();
    ASSERT_FALSE(b);
    EXPECT_EQ(b.error().op(), "barrier");
    auto a = ends.write.allocate(4096);
    ASSERT_FALSE(a);
    EXPECT_EQ(a.error().op(), "allocate");
}

TEST_F(IoFileSync_Tests, BarrierAndSyncDataRepeated) {
    // between batches of writes, again and again, with nothing written
    // between two calls, and on a file opened for reading
    io::file f = writable("wal");
    for (int batch = 0; batch < 5; ++batch) {
        ASSERT_TRUE(f.write(std::string(4096, char('a' + batch)).c_str()));
        ASSERT_TRUE(f.barrier()) << batch;
        ASSERT_TRUE(f.barrier()) << batch;
    }
    ASSERT_TRUE(f.sync_data());
    ASSERT_TRUE(f.sync_data());
    ASSERT_TRUE(f.barrier());
    const auto text = io::read_text(at("wal")).value();
    ASSERT_EQ(text.size(), 5u * 4096);
    EXPECT_EQ(text.as_string_view()[4 * 4096], 'e');
    io::file r = io::open(at("wal")).value();
    EXPECT_TRUE(r.barrier());
    EXPECT_TRUE(r.sync_data());
    // an empty file
    io::file e = writable("empty");
    EXPECT_TRUE(e.barrier());
    EXPECT_TRUE(e.sync_data());
}

TEST_F(IoFileSync_Tests, AllocateGrowsAndReserves) {
    io::file f = writable("a");
    ASSERT_TRUE(f.allocate(0));
    EXPECT_EQ(size_of(f), 0u);
    ASSERT_TRUE(f.allocate(3 << 20));
    EXPECT_EQ(size_of(f), uint64_t(3 << 20));
    EXPECT_GE(blocks_of(f), uint64_t(3 << 20));
    EXPECT_EQ(f.tell().value(), 0u);   // the position stays
    // the new bytes are zeros, and a write within them changes the size not
    ASSERT_TRUE(f.write("head"));
    EXPECT_EQ(size_of(f), uint64_t(3 << 20));
    sgcl::vector<sgcl::byte> back(8);
    ASSERT_EQ(f.read_at(back, (3 << 20) - 8).value(), 8u);
    for (sgcl::byte b : back) {
        EXPECT_EQ(b, sgcl::byte(0));
    }
    // smaller than the file and equal: nothing changes, nothing is cut
    ASSERT_TRUE(f.allocate(10));
    ASSERT_TRUE(f.allocate(3 << 20));
    EXPECT_EQ(size_of(f), uint64_t(3 << 20));
    EXPECT_EQ(io::read_file(at("a")).value().size(), size_t(3 << 20));
    // past the end of a file written: grown from where it is
    io::file g = writable("b");
    ASSERT_TRUE(g.write(std::string(5000, 'y').c_str()));
    ASSERT_TRUE(g.allocate(12000));
    EXPECT_EQ(size_of(g), 12000u);
    auto text = io::read_text(at("b")).value();
    EXPECT_EQ(std::string(text.as_string_view().substr(0, 5000)), std::string(5000, 'y'));
    EXPECT_EQ(text.as_string_view()[5000], '\0');
}

TEST_F(IoFileSync_Tests, AllocateRefused) {
    io::file f = writable("a");
    ASSERT_TRUE(f.write("abc"));
    // a file opened for reading: refused, the file as it was
    io::file r = io::open(at("a")).value();
    auto ro = r.allocate(1 << 20);
    ASSERT_FALSE(ro);
    EXPECT_EQ(ro.error().code(), std::errc::bad_file_descriptor) << ro.error().message();
    EXPECT_EQ(ro.error().path(), at("a"));
    EXPECT_EQ(size_of(f), 3u);
    // past the largest offset, and past any volume
    auto huge = f.allocate(UINT64_MAX);
    ASSERT_FALSE(huge);
    EXPECT_EQ(huge.error().code(), std::errc::file_too_large);
    auto past = f.allocate(uint64_t(1) << 62);
    ASSERT_FALSE(past);
    EXPECT_EQ(past.error().op(), "allocate");
    EXPECT_EQ(size_of(f), 3u);   // all or nothing: the size untouched
    EXPECT_TRUE(f.sync());
}

TEST_F(IoFileSync_Tests, TheTaskForms) {
    io::file f = writable("a");
    auto t = [](io::file f) -> async::task<bool> {
        bool ok = bool(co_await f.async_write(string("data")));
        ok &= bool(co_await f.async_sync());
        ok &= bool(co_await f.async_sync_data());
        ok &= bool(co_await f.async_barrier());
        ok &= bool(co_await f.async_allocate(1 << 16));
        auto refused = co_await f.async_allocate(UINT64_MAX);
        ok &= !refused && refused.error().code() == std::errc::file_too_large;
        co_return ok;
    };
    EXPECT_TRUE(async::spawn(t(f)).wait());
    EXPECT_EQ(size_of(f), uint64_t(1 << 16));
    ASSERT_TRUE(f.close());
    auto closed = [](io::file f) -> async::task<bool> {
        auto s = co_await f.async_sync();
        auto d = co_await f.async_sync_data();
        auto b = co_await f.async_barrier();
        auto a = co_await f.async_allocate(1);
        co_return !s && !d && !b && !a && b.error().code() == io::errc::closed && a.error().code() == io::errc::closed;
    };
    EXPECT_TRUE(async::spawn(closed(f)).wait());
}

#endif
