//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A connection's read_line buffer is a managed block of io (an IoBlock),
// as every buffered reader's: a line read is a slice, and a slice always
// holds its owner (DESIGN 682, 825, 830), so the block the line lies in is
// that owner; the block lives while the connection does (RULES 3.2: a
// long-lived array held by an object the collector destroys is managed)
// and goes with it. Until the fix round of slice-own-core it was unmanaged
// memory the connection owned (the audit of the managed heap, 2026-09-26)
// and the line a slice without an owner, which the slice's constructor now
// refuses. And the raw reader under that buffer holds the buffer its async
// read is given until the read ends (DESIGN 833).
#include <tests/types.h>
#include <tests/common/type_name.h>
#include <sgcl/net/net.h>
#include <src/net/connection_state.h>

#include <typeinfo>

using namespace sgcl;

namespace {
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
}

TEST(NetHeap_Tests, ReadLineHoldsOneManagedBlock) {
    collector::force_collect(true);
    const size_t before = live_of(typeid(sgcl::io::detail::IoBlock));
    off_frame([&] {   // the connection's words in a frame of its own, gone before the count below
        auto [a, b] = net::connection::in_memory();
        auto send = [](net::connection c) -> async::task<> {
            (void)co_await c.async_write(string("first\nsecond\n"));
        };
        async::go(send(a));
        auto line = b.read_line();
        ASSERT_TRUE(line && *line);
        EXPECT_EQ(**line, "first");
        EXPECT_EQ(live_of(typeid(sgcl::io::detail::IoBlock)), before + 1);   // the line buffer's block, one for the connection
        line = b.read_line();
        ASSERT_TRUE(line && *line);
        EXPECT_EQ(**line, "second");
        EXPECT_EQ(live_of(typeid(sgcl::io::detail::IoBlock)), before + 1);   // the same block for every line
        (void)a.close();
        line = b.read_line();
        ASSERT_TRUE(line);
        EXPECT_FALSE(*line);
        (void)b.close();
    });
    collector::force_collect(true);
    collector::force_collect(true);
    EXPECT_EQ(live_of(typeid(sgcl::io::detail::IoBlock)), before);   // the block went with the connection
}

// The raw reader under the line buffer (the reader of the buffered reader
// read_line puts in front of a connection) holds the buffer its async_read
// is given until the read ends, as every async form of io's families does
// (DESIGN 833): a read begun into a buffer whose vector went before the
// bytes came still has the buffer, held by the task. The collection is
// waited for (RULES pitfall 33): the form without wait only wakes the
// collector, and the check ran before any cycle. On the old code the task
// kept only a span into the block's tail, a word inside an array, which
// the collector never follows (only a word to the first element counts):
// the buffer was collected under the read (DESIGN 848)
TEST(NetHeap_Tests, TheRawReadersAsyncReadHoldsItsBuffer) {
    auto [a, b] = net::connection::in_memory();
    weak_ptr<const void> buffer;
    async::task<expected<size_t, io::error>> reading;
    off_frame([&] {
        net::detail::ConnRawReader raw(tracked_ptr<net::detail::ConnImpl>(&net::detail::ConnectionAccess::impl(b)));
        vector<byte> v(size_t(1) << 20);
        buffer = v.as_slice().owner();
        // into the block's tail, as the buffered reader reads behind what it holds
        reading = async::spawn(raw.async_read(v.as_slice().subslice(size_t(1) << 17)));   // suspended: nothing written yet
    });   // the vector gone: the task is the buffer's only holder
    collector::force_collect(true);
    EXPECT_TRUE(buffer.lock()) << "the buffer of a read in progress was collected";
    ASSERT_TRUE(a.write(string("hello")));
    auto n = reading.wait();
    ASSERT_TRUE(n) << n.error().message();
    EXPECT_EQ(*n, 5u);
    (void)a.close();
    (void)b.close();
}
