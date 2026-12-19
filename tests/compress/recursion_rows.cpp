//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The recursions of compress the rules lint's G2 listed (package 1214,
// DESIGN 545, 546), each bounded by the format or the algorithm whatever the
// data, at its deepest on a thread of exactly 128 KB
// (tests/common/small_stack.h): bzip2's suffix sort of a level-9 block, and
// 7z's coders of a folder built into a tree.
#include <tests/compress/common.h>
#include <tests/common/small_stack.h>

#include <sgcl/compress/bzip2.h>
#include <sgcl/compress/detail/sevenzip_header.h>
#include <sgcl/compress/detail/sevenzip_writer.h>
#include <sgcl/compress/sevenzip.h>
#include <sgcl/hash/crc32.h>

#include <bzlib.h>

#include <string>
#include <vector>

using namespace compress_test;
using sgcl::compress::bzip2;
namespace sevenzip = sgcl::compress::sevenzip;

namespace {
    constexpr size_t Small = 128 * 1024;

    // The Fibonacci word over a and b (a, ab, aba, abaab, ...), cut at n:
    // no run past two, so bzip2's first stage keeps every byte, and no
    // period, so the block is sorted as its suffixes; each level of SA-IS
    // names its LMS substrings into a string of the same kind, so the sort
    // recurses about as deep as a block lets it
    std::string fibonacci(size_t n) {
        std::string a = "a", b = "ab";
        while (b.size() < n) {
            std::string c = b + a;
            a = std::move(b);
            b = std::move(c);
        }
        b.resize(n);
        return b;
    }

    // libbz2's decompression of one stream: the oracle
    std::string bz_decompress(const std::string& in) {
        bz_stream s{};
        BZ2_bzDecompressInit(&s, 0, 0);
        std::string out, buf(1 << 16, 0);
        s.next_in = const_cast<char*>(in.data());
        s.avail_in = unsigned(in.size());
        int r;
        do {
            s.next_out = buf.data();
            s.avail_out = unsigned(buf.size());
            r = BZ2_bzDecompress(&s);
            out.append(buf.data(), buf.size() - s.avail_out);
        } while (r == BZ_OK);
        EXPECT_EQ(r, BZ_STREAM_END);
        BZ2_bzDecompressEnd(&s);
        return out;
    }

    // A 7z archive of one file, `text`, stored in one folder of `coders`
    // Copy coders, a chain: the packed stream into the first, each fed by
    // the one before it, the last the folder's output (a plain header, as
    // 7-Zip writes with -mhc=off)
    std::string copy_chain(size_t coders, const std::string& text) {
        namespace wr = sgcl::compress::detail::sevenzip_writing;
        wr::FolderRecord f;
        for (size_t i = 0; i < coders; ++i) {
            wr::CoderRecord c;
            c.method = sgcl::compress::detail::sevenzip_format::Copy;
            f.coders.push_back(c);
        }
        f.unpacked = text.size();
        f.packed = text.size();
        f.sizes.push_back(text.size());
        f.crcs.push_back(sgcl::hash::crc32::of(bytes(text)));
        wr::FileRecord r;
        r.name = u"text.txt";
        r.stream = true;
        r.size = text.size();
        r.crc = f.crcs[0];
        r.attributes = 0x8020 | (0100644u << 16);
        const std::vector<uint8_t> h = wr::header({f}, {r});
        const std::vector<uint8_t> sig = wr::signature(text.size(), h);
        std::string out(sig.begin(), sig.end());
        out += text;
        out.append(h.begin(), h.end());
        return out;
    }
}

// bzip2's suffix sort (SA-IS) calls itself on the reduced string, at most
// half of the one before; the first is at most twice a level-9 block and
// its end (2 × 899981 + 1 < 2^21 symbols), so 21 levels at most whatever
// the data. A full block of the Fibonacci word at level 9 on 128 KB: the
// stream libbz2 reads back, the bytes the main thread's compress gives
TEST(CompressRecursionRows, Bzip2SuffixSortOnASmallStack) {
    const std::string plain = fibonacci(1000000);   // past one block: a full block and the rest
    const auto on_main = bzip2::compress(bytes(plain), {.level = 9});
    std::string packed;
    small_stack::on_stack([&] {
        packed = text(bzip2::compress(bytes(plain), {.level = 9}));
    }, Small);
    EXPECT_EQ(packed, text(on_main));
    EXPECT_TRUE(bz_decompress(packed) == plain);
}

// A folder of 32 coders (MaxCoders, the most the header's reader takes) in
// a chain is built a coder a level: read on 128 KB, its data back; one of
// 33 is refused by the header's reader (corrupt), on 128 KB too
TEST(CompressRecursionRows, SevenZipCoderChainOnASmallStack) {
    static_assert(sgcl::compress::detail::sevenzip_format::MaxCoders == 32);
    const std::string data = "the data of a folder of Copy coders, each fed by the one before it";
    const std::string deepest = copy_chain(32, data);
    const std::string past = copy_chain(33, data);
    std::string got;
    bool opened = false;
    sgcl::optional<sgcl::compress::errc> refused;
    std::string why;
    small_stack::on_stack([&] {
        auto a = sevenzip::archive::from(bytes(deepest));
        if (a) {
            opened = true;
            auto r = a->read("text.txt");
            got = r ? text(*r) : "error: " + std::string(r.error().message().as_string_view());
        }
        auto b = sevenzip::archive::from(bytes(past));
        if (!b) {
            refused = b.error().code();
            why = std::string(b.error().message().as_string_view());
        }
    }, Small);
    ASSERT_TRUE(opened);
    EXPECT_EQ(got, data);
    ASSERT_TRUE(refused);
    EXPECT_EQ(*refused, sgcl::compress::errc::corrupt);
    EXPECT_NE(why.find("a count past what the header holds"), std::string::npos) << why;
}
