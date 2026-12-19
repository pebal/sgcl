//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The characters of a reader of a stream (encoding/detail/text_buffer.h):
// the block and the buffers a long token grows into (later-perf L12).
#include <tests/encoding/common.h>
#include <sgcl/encoding/detail/text_buffer.h>

#include <string>
#include <vector>

// A TextBuffer takes all the room its buffer holds: the size class's,
// and past the classes what the buffer's whole pages hold. The expected
// capacities come from the maker's rules (core/detail/maker.h): the first
// is the io block (config::io_buffer_size, 8192); a growth asks for twice
// the capacity; a request up to the last class (65520 bytes) takes the
// smallest class that holds it (buffer_classes: 16368 < 16384 <= 21824,
// 32752 < 43648 <= 65520), and past it a range of 64 KiB pages less the
// 16-byte header (ArrayBase): 131040 + 16 -> 2 pages, 131056; 262112 + 16
// -> 4 pages, 262128; 524256 + 16 -> 8 pages, 524272. The capacity of the
// asked size alone (16384, 32768, 65536, 131072, 262144, 524288) wasted
// the class's rest and put each range one page past its characters.
// Under the address sanitizer a buffer is the capacity asked for (maker.h).
TEST(EncodingTextBuffer_Tests, GrowsIntoAllTheRoomItsBufferHolds) {
    sgcl::encoding::detail::TextBuffer b;
    std::vector<size_t> capacities;
    std::string written;
    for (int i = 0; i < 6; ++i) {
        b.reserve(b.capacity() + 1);
        capacities.push_back(b.capacity());
        // every byte of the room written and kept through the next growth
        const size_t from = b.size();
        for (size_t k = from; k < b.capacity(); ++k) {
            written.push_back(char('a' + k % 23));
        }
        b.append(written.data() + from, b.capacity() - from);
        ASSERT_EQ(b.size(), b.capacity());
    }
#if defined(SGCL_ASAN)
    const std::vector<size_t> expected = {8192, 16384, 32768, 65536, 131072, 262144};
#else
    const std::vector<size_t> expected = {8192, 21824, 65520, 131056, 262128, 524272};
#endif
    EXPECT_EQ(capacities, expected);
    ASSERT_EQ(b.size(), written.size());
    EXPECT_TRUE(std::string(b.data(), b.size()) == written);
}
