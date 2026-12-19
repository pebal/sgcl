//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The memory survey, part 2 (DESIGN 558): B12, the S3 client's multipart
// upload (every body of unknown length goes there) making each part's
// buffer whole and zeroed (vector<byte> buf(part): 16 MiB by default)
// before its bytes are read, and one more such buffer only to find the end
// after a body of an exact number of parts. The client runs against the
// module's server on the loopback (common.h's Fixture); the body is a
// stream of the test's own whose read is handed the room left in the
// part's buffer: the buffer the client set aside, seen from the reader
// (the upload runs on the scheduler's threads, where no meter of the test
// thread sees it). Disabled until the fix; the coordinator runs them by
// name.
#include <tests/net/s3/common.h>
#include <tests/common/memory_meter.h>
#include <sgcl/core/detail/checked.h>

#include <algorithm>
#include <atomic>
#include <cstdio>

using namespace s3_test;

namespace {
    // A stream of n bytes ('z') that notes the room each read is given: the
    // largest, and the room of the read that found the end
    struct S3SurveyStream {
    public:
        using families = sgcl::families<io::family::reader>;

        explicit S3SurveyStream(size_t n) noexcept
        : size(n) {
        }

        const size_t size;
        std::atomic<size_t> given{0};
        std::atomic<size_t> reads{0};
        std::atomic<size_t> largest_room{0};
        std::atomic<size_t> room_at_end{0};

        expected<size_t, io::error> read(span<byte> buffer) {
            reads.fetch_add(1);
            const size_t room = buffer.size();
            if (room > largest_room.load()) {
                largest_room.store(room);
            }
            const size_t at = given.load();
            const size_t n = std::min(room, size - at);
            if (n == 0) {
                room_at_end.store(room);
                return size_t(0);
            }
            std::fill(buffer.data(), buffer.data() + n, byte('z'));
            given.store(at + n);
            return n;
        }
    };
}

// memory survey B12: measured 16 MiB part buffer for a 100-byte stream on 675b0e0e2; enable with the fix
// put() of a stream of 100 bytes of unknown length, default options
// (part_size 16 MiB): it goes multipart, and the first part's buffer is
// vector<byte>(16 MiB), zeroed, before the 100 bytes are read: the read is
// handed 16 MiB of room. The fix (part 1) grows each part's buffer from
// 64 KiB as bytes come (IngressReserve{.declared = part, .arrived = got}:
// initial() is min(part, 0 + 64 KiB)), so no read is handed more than 64
// KiB here (the 100 bytes and the end both fit in the first 64 KiB).
// Counted: the room the client's reads are handed (its buffer's free
// part; the buffer is managed, on a scheduler thread).
TEST(S3MemorySurvey, B12_ASmallStreamTakesAWholePart) {
    Fixture f;
    f.start();
    auto s3 = f.client();
    ASSERT_TRUE(s3.create_bucket("bkt"));
    tracked_ptr src = make_tracked<S3SurveyStream>(100);
    io::reader stream{tracked_ptr<S3SurveyStream>(src)};   // a stream of its state, as a handle binds
    auto up = s3.put("bkt", "small.bin", stream, nullopt);
    ASSERT_TRUE(up) << str(up.error().message());
    EXPECT_EQ(up->size, 100u);
    const size_t largest = src->largest_room.load();
    std::printf("memory-survey B12: input=100 part=%zu reads=%zu largest_room=%zu room_at_end=%zu bound=%zu\n", s3::put_options().part_size, src->reads.load(), largest,
                src->room_at_end.load(), size_t(sgcl::detail::IngressSlack));
    EXPECT_LE(largest, size_t(sgcl::detail::IngressSlack));
}

// memory survey B12: measured a whole 5 MiB part offered to find the end of a 5 MiB stream on 675b0e0e2; enable with the fix
// put() of a stream of exactly one part (part_size 5 MiB, the least S3
// allows) of unknown length: after the part, got == part, so the loop
// makes the next part's buffer, vector<byte>(5 MiB) zeroed, only for its
// read to find the end (room 5 MiB). The fix starts each part's buffer at
// 64 KiB (as above), so the read that finds the end is handed at most 64
// KiB. Counted: the room of the read that returned the end.
TEST(S3MemorySurvey, B12_TheEndIsFoundWithAWholePart) {
    Fixture f;
    f.start();
    auto s3 = f.client();
    ASSERT_TRUE(s3.create_bucket("bkt"));
    s3::put_options o;
    o.part_size = size_t(5) << 20;
    tracked_ptr src = make_tracked<S3SurveyStream>(o.part_size);
    io::reader stream{tracked_ptr<S3SurveyStream>(src)};   // a stream of its state, as a handle binds
    auto up = s3.put("bkt", "exact.bin", stream, nullopt, o);
    ASSERT_TRUE(up) << str(up.error().message());
    EXPECT_EQ(up->size, o.part_size);
    const size_t at_end = src->room_at_end.load();
    std::printf("memory-survey B12: input=%zu part=%zu reads=%zu largest_room=%zu room_at_end=%zu bound=%zu\n", o.part_size, o.part_size, src->reads.load(),
                src->largest_room.load(), at_end, size_t(sgcl::detail::IngressSlack));
    EXPECT_LE(at_end, size_t(sgcl::detail::IngressSlack));
}

// The fix of B12 on bodies that do come (fix-mem-pa): a part's buffer
// grows from 64 KiB by doubling to the part, a later part whole once its
// first bytes come. Streams of unknown length of 300 000 bytes (one part,
// grown) and of two parts and a byte (part_size 5 MiB: the second part
// whole after its first 64 KiB, the third a byte) are stored as they were
// given, in the parts they make
TEST(S3MemorySurvey, B12_PartsGrowWithTheBody) {
    Fixture f;
    f.start();
    auto s3 = f.client();
    ASSERT_TRUE(s3.create_bucket("bkt"));
    s3::put_options o;
    o.part_size = size_t(5) << 20;
    for (size_t n : {size_t(300000), 2 * o.part_size + 1}) {
        tracked_ptr src = make_tracked<S3SurveyStream>(n);
        io::reader stream{tracked_ptr<S3SurveyStream>(src)};
        auto up = s3.put("bkt", "grown.bin", stream, nullopt, o);
        ASSERT_TRUE(up) << n << ": " << str(up.error().message());
        EXPECT_EQ(up->size, n);
        EXPECT_NE(str(up->etag).find(n > o.part_size ? "-3" : "-1"), std::string::npos) << str(up->etag);
        auto back = s3.get("bkt", "grown.bin");
        ASSERT_TRUE(back);
        EXPECT_TRUE(str(*back->bytes()) == std::string(n, 'z')) << n;
    }
}
