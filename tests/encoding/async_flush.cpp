//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The streaming writers of JSON and XML in a task: async_flush hands the
// text it gathered to the stream's async_write as a slice that holds its
// owner (a managed copy, io::detail::AsyncStage), never one into the
// writer's plain memory. The async form keeps that slice to its end; a
// stream with no async_write of its own (a file, a writer of the program's)
// is written on the blocking pool, whose job holds the slice and passes
// the synchronous write a span of it (DESIGN 833: the synchronous write
// keeps nothing, and a span carries no owner). The first cases look at the
// slice an async_write of the stream is given and read it after the writer
// is collected; the last lets a task go while its flush waits on the pool,
// the writer then collected, and the pool's write reads its bytes after
// that (under ASan a read of freed memory, before the change). That the
// pool's job holds a slice with its owner is io's (tests/io/heap.cpp).
#include <tests/encoding/common.h>
#include <sgcl/core/vector.h>
#include <tests/common/eventually.h>

#include <atomic>
#include <chrono>
#include <string>
#include <thread>

using namespace sgcl::encoding;
using namespace std::chrono_literals;

namespace {
    namespace io = sgcl::io;

    // A writer with no async_write: a task's write of it runs on the pool.
    // With `hold`, its first write waits until released and then reads
    // every byte it was given
    struct PoolWriter {
    public:
        using families = sgcl::families<io::family::writer>;

        bool hold = false;
        std::atomic<bool> entered = false;
        std::atomic<bool> released = false;
        std::atomic<bool> done = false;
        std::atomic<size_t> written = 0;
        std::atomic<uint64_t> sum = 0;

        expected<size_t, io::error> write(span<const byte> d) {
            entered = true;
            while (hold && !released) {
                std::this_thread::sleep_for(1ms);
            }
            uint64_t s = 0;
            for (auto b : d) {
                s += uint8_t(b);
            }
            sum += s;
            written += d.size();
            done = true;
            return d.size();
        }
    };

    // A writer with an async_write of its own and no synchronous write: the
    // flush's slice comes to it as given. Whether each slice held its owner;
    // every slice kept, read after the writer is collected
    struct AsyncWriter {
    public:
        using families = sgcl::families<io::family::writer>;

        bool owned = true;
        size_t written = 0;
        sgcl::vector<slice<const byte>> kept;

        sgcl::async::task<expected<size_t, io::error>> async_write(slice<const byte> d) {
            if (!d.empty() && !d.owner()) {
                owned = false;
            }
            written += d.size();
            kept.push_back(d);
            co_return d.size();
        }

        uint64_t kept_sum() const {
            uint64_t s = 0;
            for (const auto& d : kept) {
                for (auto b : d) {
                    s += uint8_t(b);
                }
            }
            return s;
        }
    };

    std::string long_text(char c) {
        return std::string(200000, c);
    }

    template<class W>
    sgcl::async::task<bool> json_in_a_task(sgcl::tracked_ptr<W> out) {
        json::writer w(out);
        w.begin_object().key("text").value(sgcl::string(long_text('j'))).end_object();
        co_return (bool)co_await w.async_flush();
    }

    template<class W>
    sgcl::async::task<bool> xml_in_a_task(sgcl::tracked_ptr<W> out) {
        xml::writer w(out);
        w.start("doc").text(sgcl::string(long_text('x'))).end();
        co_return (bool)co_await w.async_flush();
    }
}

// The slices the flush handed to async_write hold their owner: kept by the
// stream past the task's end, they read whole after the writer (in the
// task's frame, gone with it) is collected
TEST(EncodingAsyncFlush_Tests, JsonHandsTheStreamAnOwnedSlice) {
    sgcl::tracked_ptr<AsyncWriter> out = make_tracked<AsyncWriter>();
    EXPECT_TRUE(sgcl::async::spawn(json_in_a_task(out)).wait());
    EXPECT_GT(out->written, 200000u);
    EXPECT_TRUE(out->owned) << "json::writer::async_flush gave async_write a slice with no owner";
    collector::force_collect(true);
    EXPECT_GE(out->kept_sum(), uint64_t('j') * 200000u);   // the text read whole
}

TEST(EncodingAsyncFlush_Tests, XmlHandsTheStreamAnOwnedSlice) {
    sgcl::tracked_ptr<AsyncWriter> out = make_tracked<AsyncWriter>();
    EXPECT_TRUE(sgcl::async::spawn(xml_in_a_task(out)).wait());
    EXPECT_GT(out->written, 200000u);
    EXPECT_TRUE(out->owned) << "xml::writer::async_flush gave async_write a slice with no owner";
    collector::force_collect(true);
    EXPECT_GE(out->kept_sum(), uint64_t('x') * 200000u);   // the text read whole
}

// The task let go of while its flush waits on the pool: the task, its
// frame and the writer in it become garbage and are collected; then the
// write goes on and reads every byte it was given. Before the change that
// was the writer's plain memory, freed with it (ASan: heap-use-after-free).
// A dropped task was then destroyed where it waited, and the job's end
// resumed the destroyed coroutine (DESIGN 300); a started task let go of
// runs on to its end now (DESIGN 302), and its flush with it
TEST(EncodingAsyncFlush_Tests, APoolWriteOutlivesTheTaskLetGoOf) {
    for (int kind = 0; kind < 2; ++kind) {
        SCOPED_TRACE(kind ? "xml" : "json");
        sgcl::tracked_ptr<PoolWriter> out = make_tracked<PoolWriter>();   // the task's writer holds it too, whatever becomes of the task
        out->hold = true;
        {
            auto t = sgcl::async::spawn(kind ? xml_in_a_task(out) : json_in_a_task(out));
            (void)test_wait::eventually([&]() -> bool { return out->entered; });
            ASSERT_TRUE(out->entered);
        }   // the task let go of, its flush on the pool
        for (int i = 0; i < 3; ++i) {
            collector::force_collect(true);
        }
        out->released = true;
        (void)test_wait::eventually([&]() -> bool { return out->done; });
        ASSERT_TRUE(out->done);
        EXPECT_GT(out->written.load(), 200000u);
        const uint64_t letters = kind ? uint64_t('x') * 200000u : uint64_t('j') * 200000u;
        EXPECT_GE(out->sum.load(), letters);   // the text read whole
    }
}
