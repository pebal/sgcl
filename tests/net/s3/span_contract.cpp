//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::s3's readers on the caller's memory (DESIGN 833, 834): MemoryReader,
// SummingReader and the store's ObjectReader read synchronously into a span
// (a stack array, a std::vector). At their boundaries: an empty span; a span
// larger than what there is; the summing reader's check at the end of a
// read into a stack array, and its answer to io's bounce question for the
// stream it hands the span on to (io/reader.h: SourceBounce): no for a
// stream that reads synchronously, yes for one with async_read alone, whose
// read then bounces through a managed block of io's.
#include <tests/net/s3/common.h>
#include <tests/expected_access.h>
#include <src/net/s3/client_state.h>
#include <src/net/s3/detail/store_state.h>
#include <sgcl/io/detail/tables.h>
#include <tests/common/text_bytes.h>

#include <string>
#include <vector>

using namespace s3_test;

namespace {
    namespace d = s3::detail;

    // CRC32 of "hello world", big-endian (zlib.crc32(b"hello world") ==
    // 0x0d4a1185, python3's zlib)
    const std::string HelloCrc32("\x0d\x4a\x11\x85", 4);

    tracked_ptr<d::MemoryReaderState> memory(const std::string& s) {
        tracked_ptr m = make_tracked<d::MemoryReaderState>();
        m->data = vector<byte>(as_bytes(s).begin(), as_bytes(s).end());
        return m;
    }

    // A stream with async_read alone, which notes whether each read was
    // given memory with an owner
    struct AsyncOnly {
        using families = sgcl::families<io::family::reader>;

        std::string data;
        size_t at = 0;
        size_t reads = 0;
        bool owned = true;

        async::task<expected<size_t, io::error>> async_read(slice<byte> out) {
            ++reads;
            owned = owned && (out.empty() || static_cast<bool>(out.owner()));
            size_t n = std::min(out.size(), data.size() - at);
            for (size_t i = 0; i < n; ++i) {
                out[i] = byte(data[at + i]);
            }
            at += n;
            co_return n;
        }
    };

    // The body of a summing reader read into a stack array of 4: the bytes,
    // or "[error]" at the failure
    std::string read_in_fours(io::reader r) {
        byte stack[4];
        std::string got;
        for (;;) {
            auto n = r.read(span<byte>(stack));
            if (!n) {
                return got + "[" + str(n.error().message()) + "]";
            }
            if (*n == 0) {
                return got;
            }
            got.append(reinterpret_cast<const char*>(stack), *n);
        }
    }

    tracked_ptr<d::SummingState> summing(io::reader in, const std::string& want) {
        tracked_ptr s = make_tracked<d::SummingState>();
        s->in = std::move(in);
        s->sum = d::Checksummer(s3::checksum::crc32);
        s->want = want;
        s->verify = true;
        return s;
    }
}

// MemoryReader: an empty span reads 0 and moves nothing; a stack array
// larger than the bytes takes them whole; then the end
TEST(S3SpanContract, TheMemoryReaderReadsIntoTheCallersMemory) {
    d::MemoryReader r(memory("hello world"));
    byte none[1];
    EXPECT_EQ(value_of(r.read(span<byte>(none).first(0))), 0u);
    byte stack[64];
    EXPECT_EQ(value_of(r.read(span<byte>(stack))), 11u);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(stack), 11), "hello world");
    std::vector<byte> heap(4);
    EXPECT_EQ(value_of(r.read(span<byte>(heap))), 0u);
}

// SummingReader over a stream that reads synchronously: the caller's stack
// array handed on, the bytes summed, the check at the end passing for the
// right CRC32 and failing for another; an empty span neither reads nor
// ends the check; io's bounce is not asked for
TEST(S3SpanContract, TheSummingReaderHandsTheCallersMemoryOn) {
    {
        d::SummingReader s(summing(io::reader(d::MemoryReader(memory("hello world"))), HelloCrc32));
        byte none[1];
        EXPECT_EQ(value_of(s.read(span<byte>(none).first(0))), 0u);   // not the end: no check yet
        io::reader r(std::move(s));
        EXPECT_FALSE(io::detail::reads_through_async(r, 4));
        EXPECT_FALSE(io::detail::reads_through_async(r, 1 << 20));
        EXPECT_EQ(read_in_fours(r), "hello world");
    }
    {
        io::reader r(d::SummingReader(summing(io::reader(d::MemoryReader(memory("hello world"))), std::string("\0\0\0\0", 4))));
        const std::string got = read_in_fours(r);
        EXPECT_EQ(got.substr(0, 12), "hello world[");
        EXPECT_NE(got.find("checksum does not match the object's"), std::string::npos) << got;
    }
}

// SummingReader over a stream with async_read alone: it answers yes to the
// bounce question, so its synchronous read through the value bounces
// through io's managed block: the stream is given memory with an owner,
// never the caller's stack array; the bytes and the check are the same
TEST(S3SpanContract, TheSummingReaderOverAnAsyncOnlyStreamAsksForTheBounce) {
    tracked_ptr in = make_tracked<AsyncOnly>();
    in->data = "hello world";
    io::reader r(d::SummingReader(summing(io::reader(in), HelloCrc32)));
    EXPECT_TRUE(io::detail::reads_through_async(r, 4));
    EXPECT_EQ(read_in_fours(r), "hello world");
    EXPECT_GT(in->reads, 0u);
    EXPECT_TRUE(in->owned);
}

// The store's ObjectReader: an object of 70000 bytes (two blocks of the
// store, the second short) read synchronously into a std::vector of 10000
// and a stack array of 7, alternately, then the end; an empty span reads 0
TEST(S3SpanContract, TheStoresObjectReaderReadsIntoTheCallersMemory) {
    tracked_ptr store = make_tracked<d::StoreState>();
    std::string data = bytes_of(70000, 9);
    auto bw = d::blob_begin(store, std::string(), nullopt).wait();
    ASSERT_TRUE(bw);
    ASSERT_TRUE(d::blob_write(*bw, kept_bytes(as_bytes(data))).wait());
    auto seg = d::blob_finish(*bw).wait();
    ASSERT_TRUE(seg);
    tracked_ptr st = make_tracked<d::ObjectReaderState>();
    st->store = store;
    st->segments.push_back(*seg);
    st->pos = 0;
    st->end = data.size();
    d::ObjectReader r(st);
    byte none[1];
    EXPECT_EQ(value_of(r.read(span<byte>(none).first(0))), 0u);
    std::vector<byte> heap(10000);
    byte stack[7];
    std::string back;
    for (bool large = true;; large = !large) {
        span<byte> into = large ? span<byte>(heap) : span<byte>(stack);
        auto n = r.read(into);
        ASSERT_TRUE(n) << str(n.error().message());
        if (*n == 0) {
            break;
        }
        ASSERT_LE(*n, into.size());
        back.append(reinterpret_cast<const char*>(into.data()), *n);
    }
    EXPECT_TRUE(back == data);
    EXPECT_EQ(value_of(r.read(span<byte>(heap))), 0u);
}
