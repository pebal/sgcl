//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The encoders and the archive writers at their bounds (DESIGN 540, P21; the
// audit's compress-enc 2, 3, 4, 5, 7, 8, 9, 10): an in-memory zstd or brotli
// compress past the shift of its indexes (the shift's threshold lowered, as
// past 2 GiB), keeping its window; LZ4 and Snappy blocks past what their
// format holds; a zstd writer's window_log; a trained dictionary of the
// smallest size; zip's directories and empty entries without a data
// descriptor; huffman_only for lzma and xz in zip and tar; tar's kinds; the
// names the writers refuse because extract refuses them; zstd's window from
// each position, at its edge (DESIGN 1345).
#include <tests/compress/common.h>
#include <tests/common/linearity.h>
#include <sgcl/compress/detail/zstd_block_encode.h>
#include <sgcl/compress/detail/zstd_match.h>
#include <sgcl/compress/detail/zstd_params.h>

#include <sys/mman.h>

#include <algorithm>
#include <memory>
#include <random>
#include <string>
#include <utility>
#include <vector>

using namespace compress_test;
namespace tar = compress::tar;
namespace zip = compress::zip;
namespace sevenzip = compress::sevenzip;
using lz4 = compress::lz4;
using snappy = compress::snappy;
using brotli = compress::brotli;
using zstd = compress::zstd;
using compress::errc;

namespace {
    std::string message(const compress::error& e) {
        return std::string(e.message().as_string_view());
    }

    std::string of(const sgcl::io::buffer& b) {
        auto held = b.data();
        return std::string(reinterpret_cast<const char*>(held.data()), held.size());
    }

    // `period` random bytes again and again, n bytes in all: every byte's
    // last copy `period` bytes back, none nearer (but by chance)
    std::string periodic(size_t period, size_t n, unsigned seed) {
        std::mt19937 rng(seed);
        std::string block(period, '\0');
        for (auto& c : block) {
            c = char(rng());
        }
        std::string s;
        s.reserve(n);
        while (s.size() < n) {
            s.append(block, 0, std::min(period, n - s.size()));
        }
        return s;
    }

    // The engines shift their indexes down before they reach this; a test
    // lowers it to reach the shift with a few hundred KB, as past 2 GiB
    struct LowerRebase {
        uint32_t was = compress::detail::ZstdMatcher::rebase_at;

        explicit LowerRebase(uint32_t at) {
            compress::detail::ZstdMatcher::rebase_at = at;
        }

        ~LowerRebase() {
            compress::detail::ZstdMatcher::rebase_at = was;
        }
    };

    // n bytes of address space that reads as zeros and is never touched:
    // a size past what a block holds, refused before a byte is read
    struct Untouched {
        void* p = MAP_FAILED;
        size_t n;

        explicit Untouched(size_t size)
        : n(size) {
            p = ::mmap(nullptr, n, PROT_READ, MAP_PRIVATE | MAP_ANON, -1, 0);
        }

        ~Untouched() {
            if (p != MAP_FAILED) {
                ::munmap(p, n);
            }
        }

        sgcl::span<const std::byte> bytes() const {
            return sgcl::span<const std::byte>(static_cast<const std::byte*>(p), n);
        }
    };

    // The local headers of a zip from its start: each one's name, flags,
    // CRC-32 and sizes, and where the next record begins when the header
    // holds the sizes (bit 3 clear), else nothing more is read
    struct LocalHeader {
        std::string name;
        uint16_t flags;
        uint32_t crc, csize, size;
        size_t at, next;
    };

    uint16_t le16(const std::string& s, size_t at) {
        return uint16_t(uint8_t(s[at]) | uint8_t(s[at + 1]) << 8);
    }

    uint32_t le32(const std::string& s, size_t at) {
        return uint32_t(le16(s, at)) | uint32_t(le16(s, at + 2)) << 16;
    }

    std::vector<LocalHeader> local_headers(const std::string& z) {
        std::vector<LocalHeader> out;
        size_t at = 0;
        while (at + 30 <= z.size() && le32(z, at) == 0x04034b50) {
            LocalHeader h;
            h.at = at;
            h.flags = le16(z, at + 6);
            h.crc = le32(z, at + 14);
            h.csize = le32(z, at + 18);
            h.size = le32(z, at + 22);
            const size_t nlen = le16(z, at + 26), xlen = le16(z, at + 28);
            h.name = z.substr(at + 30, nlen);
            h.next = at + 30 + nlen + xlen + h.csize;
            out.push_back(h);
            if (h.flags & 0x08) {
                break;   // the sizes are in a descriptor after the data
            }
            at = h.next;
        }
        return out;
    }
}

// compress-enc 2: an in-memory compress shifts its indexes before 2^31
// (ZstdMatcher::rebase_at, lowered here); the history then begins at index
// 0, not at the input's start, which lies before it. Every byte's last copy
// is 1536 bytes back, past the 1 KiB window: no match may reach it. Before
// the fix the matchers reached back to the shift's base, past the window:
// zstd's offsets past the frame's window (refused by the decoder, P20) and
// brotli's distances past its window (read as words of its dictionary).
// The tree levels (13 and up) are held by their ring (2^chain_log, at most
// the window) and round-trip either way.
TEST(CompressEncoderBounds_Tests, ZstdInMemoryKeepsItsWindowPastTheShift) {
    LowerRebase lowered(uint32_t(1) << 18);
    const std::string plain = periodic(1536, 300000, 1);
    for (int level : {-5, 1, 3, 12, 19}) {
        SCOPED_TRACE(level);
        auto c = zstd::compress(bytes(plain), {.level = level, .window_log = 10});
        auto d = zstd::decompress(c);
        ASSERT_TRUE(d) << message(d.error());
        EXPECT_TRUE(text(*d) == plain);
        // nothing within the window to match: the blocks come out raw, or nearly
        EXPECT_GT(c.size(), plain.size() * 9 / 10);
    }
    // a window of 256 KiB, the data's copies 320 KiB back: past the window
    // for the first 64 KiB of every block
    const std::string wide = periodic(320 << 10, 3 << 20, 2);
    LowerRebase higher(uint32_t(1) << 20);
    for (int level : {1, 12}) {
        SCOPED_TRACE(level);
        auto c = zstd::compress(bytes(wide), {.level = level, .window_log = 18});
        auto d = zstd::decompress(c);
        ASSERT_TRUE(d) << message(d.error());
        EXPECT_TRUE(text(*d) == wide);
        EXPECT_GT(c.size(), wide.size() * 9 / 10);
    }
}

TEST(CompressEncoderBounds_Tests, BrotliInMemoryKeepsItsWindowPastTheShift) {
    LowerRebase lowered(uint32_t(1) << 18);
    // two meta-blocks at the qualities of 1 MiB ones: the second after the shift
    const std::string plain = periodic(1536, 1100000, 3);
    for (int quality : {1, 5, 11}) {
        SCOPED_TRACE(quality);
        auto c = brotli::compress(bytes(plain), {.level = quality, .window_log = 10});
        // a distance past the window is a word of the static dictionary to
        // any decoder (RFC 7932, 4; brotli_decode.h): before the fix the
        // bytes came back other than they went in, or not at all. No bound on
        // the size: from quality 5 on, the literals' context modelling finds
        // the period's statistics (each context's next bytes few) and
        // compresses the data to 70-80 % without a match
        auto d = brotli::decompress(c);
        ASSERT_TRUE(d) << message(d.error());
        EXPECT_TRUE(text(*d) == plain);
    }
}

// The shift lowered, data that does repeat within the window (a block of
// 128 KiB, the window as large): compressed as without it, and back the
// same (the stream forms untouched by it)
TEST(CompressEncoderBounds_Tests, ShiftLoweredStillCompresses) {
    LowerRebase lowered(uint32_t(1) << 18);
    const std::string plain = periodic(700, 400000, 4);
    for (int level : {1, 3, 7, 12, 16}) {
        SCOPED_TRACE(level);
        auto c = zstd::compress(bytes(plain), {.level = level, .window_log = 17});
        EXPECT_LT(c.size(), plain.size() / 50);
        auto d = zstd::decompress(c);
        ASSERT_TRUE(d) << message(d.error());
        EXPECT_TRUE(text(*d) == plain);
        sgcl::io::buffer sink;
        zstd::writer w(sink, {.level = level, .window_log = 17});
        ASSERT_TRUE(w.write(bytes(plain)));
        ASSERT_TRUE(w.close());
        auto s = zstd::decompress(bytes(of(sink)));
        ASSERT_TRUE(s) << message(s.error());
        EXPECT_TRUE(text(*s) == plain);
    }
    for (int quality : {2, 9}) {
        auto c = brotli::compress(bytes(plain), {.level = quality, .window_log = 17});
        EXPECT_LT(c.size(), plain.size() / 50);
        auto d = brotli::decompress(c);
        ASSERT_TRUE(d) << message(d.error());
        EXPECT_TRUE(text(*d) == plain);
    }
}

// compress-enc 3: a block of the LZ4 block format holds at most
// 0x7E000000 bytes (LZ4_MAX_INPUT_SIZE), Snappy's fewer than 2^32 (its
// length's varint): more is invalid_argument, before a byte is read
TEST(CompressEncoderBounds_Tests, BlocksPastTheirFormatRefused) {
    {
        Untouched big(size_t(0x7E000000) + 1);
        ASSERT_NE(big.p, MAP_FAILED);
        EXPECT_THROW(lz4::compress_block(big.bytes()), std::invalid_argument);
        EXPECT_THROW(lz4::compress_block(big.bytes(), {.level = 9}), std::invalid_argument);
    }
    {
        Untouched big(size_t(1) << 32);
        ASSERT_NE(big.p, MAP_FAILED);
        EXPECT_THROW(snappy::compress_block(big.bytes()), std::invalid_argument);
    }
    // below them, as before
    const std::string plain = periodic(100, 100000, 5);
    auto l = lz4::compress_block(bytes(plain));
    auto ld = lz4::decompress_block(l, plain.size());
    ASSERT_TRUE(ld);
    EXPECT_TRUE(text(*ld) == plain);
    auto s = snappy::compress_block(bytes(plain));
    auto sd = snappy::decompress_block(s);
    ASSERT_TRUE(sd);
    EXPECT_TRUE(text(*sd) == plain);
    EXPECT_TRUE(text(*snappy::decompress_block(snappy::compress_block(bytes(std::string())))).empty());
}

// compress-enc 4: a stream's encoder (the writer, compress with a
// dictionary) takes a window_log of 10..30; compress without a dictionary
// still takes 31
TEST(CompressEncoderBounds_Tests, ZstdStreamWindowLogAtMost30) {
    {
        sgcl::io::buffer out;
        zstd::writer w(out, {.window_log = 31});
        auto r = w.write(bytes(std::string("x")));
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), make_error_code(errc::invalid_argument));
        EXPECT_EQ(out.size(), 0u);
    }
    {
        // 30: the frame's header names a window of 2^30 once the writer
        // flushes before its data reaches the window (the buffer grows with
        // what is written); a stream that ends first gets its data's window
        sgcl::io::buffer out;
        zstd::writer w(out, {.window_log = 30});
        ASSERT_TRUE(w.write(bytes(std::string("thirty"))));
        ASSERT_TRUE(w.flush());
        ASSERT_TRUE(w.close());
        const std::string f = of(out);
        ASSERT_GT(f.size(), 5u);
        EXPECT_EQ(uint8_t(f[5]), uint8_t((30 - 10) << 3));   // the window descriptor: 2^30
        auto d = zstd::decompress(bytes(f), compress::limits{.max_memory = uint64_t(3) << 30});
        ASSERT_TRUE(d) << message(d.error());
        EXPECT_EQ(text(*d), "thirty");
    }
    const std::string plain = periodic(64, 5000, 6);
    auto dict = zstd::dictionary(bytes(periodic(64, 2000, 6)));
    EXPECT_THROW(zstd::compress(bytes(plain), {.window_log = 31, .dictionary = dict}), std::invalid_argument);
    auto c = zstd::compress(bytes(plain), {.window_log = 30, .dictionary = dict});
    auto d = zstd::decompress(c, {.dictionary = dict});
    ASSERT_TRUE(d) << message(d.error());
    EXPECT_TRUE(text(*d) == plain);
    auto alone = zstd::compress(bytes(plain), {.window_log = 31});
    EXPECT_TRUE(text(*zstd::decompress(alone)) == plain);
}

// compress-enc 5: a dictionary trained at a small size is at most that
// size and parses (its repeat offsets 1, 4 and 8 within its content), or
// the call says the size is too small for the tables. Samples whose bytes
// are spread over every value, some far more often than others, make
// large tables (a Huffman description of many weights, about 240 to 270
// bytes in all): past the tables, the sizes up to them plus 24 left fewer
// than 8 bytes of content, or none, before the fix (a dictionary that does
// not parse, or longer than the size)
TEST(CompressEncoderBounds_Tests, ZstdTrainedDictionaryOfASmallSize) {
    std::mt19937 rng(9);
    // a byte of 256 values, value v about 1/(v+1) as often as 0
    std::vector<double> weights(256);
    for (size_t v = 0; v < 256; ++v) {
        weights[v] = 1.0 / double(v + 1);
    }
    std::discrete_distribution<int> zipf(weights.begin(), weights.end());
    std::vector<std::string> spread_samples, text_samples;
    for (int i = 0; i < 100; ++i) {
        std::string s(64 + rng() % 200, '\0');
        for (auto& c : s) {
            c = char(zipf(rng));
        }
        spread_samples.push_back(s);
        text_samples.push_back("{\"id\": " + std::to_string(i) + ", \"name\": \"user" + std::to_string(i % 7) + "\", \"active\": " +
                               (i % 3 ? "true" : "false") + ", \"tags\": [\"a\", \"b\"]}");
    }
    auto slices = [](const std::vector<std::string>& v) {
        sgcl::vector<sgcl::slice<const std::byte>> out;
        for (const auto& s : v) {
            out.push_back(bytes(s));
        }
        return out;
    };
    auto check = [&](const std::vector<std::string>& samples, size_t size, unsigned k) {
        SCOPED_TRACE(std::to_string(size) + " k " + std::to_string(k));
        auto d = zstd::dictionary::train(slices(samples), size, {.id = 40000, .k = k});
        if (!d) {
            EXPECT_EQ(d.error().code(), errc::invalid_argument) << message(d.error());
            EXPECT_NE(message(d.error()).find("too small"), std::string::npos) << message(d.error());
            return false;
        }
        auto b = d->bytes();
        EXPECT_LE(b.size(), size);
        auto parsed = zstd::dictionary::parse(b);
        EXPECT_TRUE(parsed) << message(parsed.error());
        if (!parsed) {
            return false;
        }
        EXPECT_EQ(parsed->id(), 40000u);
        EXPECT_GE(parsed->size(), 8u);   // the content its offsets reach into
        const std::string& sample = samples[3];
        auto c = zstd::compress(bytes(sample), {.dictionary = *d});
        auto back = zstd::decompress(c, {.dictionary = *d});
        EXPECT_TRUE(back) << message(back.error());
        EXPECT_TRUE(back && text(*back) == sample);
        return true;
    };
    // every size from the least to past the tables: made or refused, never
    // a dictionary that does not parse; the larger ones made
    size_t made = 0;
    for (size_t size = 256; size <= 420; size += 2) {
        made += check(spread_samples, size, 50);
    }
    EXPECT_GT(made, 0u);
    EXPECT_TRUE(check(spread_samples, 1024, 50));
    for (size_t size : {size_t(256), size_t(300), size_t(1024)}) {
        (void)check(spread_samples, size, 0);   // k searched: the candidates that do not fit passed over
    }
    EXPECT_TRUE(check(spread_samples, 1024, 0));
    // text: room for content at small sizes
    (void)check(text_samples, 256, 0);
    EXPECT_TRUE(check(text_samples, 512, 0));
}

// compress-enc 7: a directory and add()'s empty entry have their CRC and
// sizes (0) in the local header, bit 3 clear and no descriptor after it;
// an entry with data, or encrypted, keeps its descriptor
TEST(CompressEncoderBounds_Tests, ZipEmptyEntriesWithoutADescriptor) {
    auto check = [](const std::string& z, bool encrypted) {
        // read up to the first header with a descriptor: f's; under a
        // password e's (an empty entry encrypted has a salt and a MAC; a
        // directory is never encrypted)
        auto h = local_headers(z);
        ASSERT_EQ(h.size(), encrypted ? 2u : 4u);
        const size_t plain = encrypted ? 1 : 3;   // the headers without a descriptor
        const char* names[] = {"d/", "e", "g", "f"};
        for (size_t i = 0; i < h.size(); ++i) {
            SCOPED_TRACE(h[i].name);
            EXPECT_EQ(h[i].name, names[i]);
            if (i < plain) {
                EXPECT_EQ(h[i].flags & 0x08, 0);
                EXPECT_EQ(h[i].crc, 0u);
                EXPECT_EQ(h[i].csize, 0u);
                EXPECT_EQ(h[i].size, 0u);
                EXPECT_EQ(h[i + 1].at, h[i].next) << "no descriptor between";
            } else {
                EXPECT_NE(h[i].flags & 0x08, 0);
            }
        }
        zip::options o;
        if (encrypted) {
            o.password = "pw";
        }
        auto a = zip::archive::from(bytes(z), o);
        ASSERT_TRUE(a) << message(a.error());
        ASSERT_EQ(a->entries().size(), 4u);
        EXPECT_TRUE(a->entries()[0].is_directory());
        for (size_t i = 1; i < 4; ++i) {
            auto r = a->read(a->entries()[i]);
            ASSERT_TRUE(r) << i << ": " << message(r.error());
            EXPECT_EQ(text(*r), i == 3 ? "data" : "") << i;
        }
    };
    for (bool encrypted : {false, true}) {
        SCOPED_TRACE(encrypted);
        zip::options o;
        if (encrypted) {
            o.password = "pw";
        }
        sgcl::io::buffer sink;
        {
            zip::writer w(sink, o);
            ASSERT_TRUE(w.create("d/"));
            ASSERT_TRUE(w.add("e", bytes(std::string())));
            ASSERT_TRUE(w.add("g", bytes(std::string())));
            ASSERT_TRUE(w.add("f", bytes(std::string("data"))));
            ASSERT_TRUE(w.close());
        }
        check(of(sink), encrypted);
        // the task's forms: the local header waits for the entry's first
        // bytes, and with none, goes out at the entry's end
        auto t = sgcl::async::spawn([](zip::options o) -> sgcl::async::task<std::string> {
            sgcl::io::buffer sink;
            zip::writer w(sink, o);
            zip::entry d;
            d.name = "d/";
            if (!co_await w.async_create(d)) {
                co_return "create";
            }
            if (!co_await w.async_add("e", bytes(std::string()))) {
                co_return "add e";
            }
            if (!co_await w.async_add("g", bytes(std::string()))) {
                co_return "add g";
            }
            if (!co_await w.async_add("f", bytes(std::string("data")))) {
                co_return "add f";
            }
            if (!co_await w.async_close()) {
                co_return "close";
            }
            co_return of(sink);
        }(o));
        check(t.wait(), encrypted);
    }
    sgcl::async::scheduler::stop();
}

// compress-enc 8: lzma and xz have no huffman_only; zip and tar take it as
// their 0, as the comment of the level's mapping says
TEST(CompressEncoderBounds_Tests, HuffmanOnlyForLzmaAndXz) {
    const std::string plain = periodic(300, 20000, 7);
    for (auto m : {zip::method::lzma, zip::method::xz}) {
        SCOPED_TRACE(int(m));
        sgcl::io::buffer sink;
        {
            zip::writer w(sink, {.method = m, .level = compress::level::huffman_only});
            auto r = w.add("a.bin", bytes(plain));
            ASSERT_TRUE(r) << message(r.error());
            ASSERT_TRUE(w.close());
        }
        const std::string z = of(sink);   // the archive reads from these bytes: they outlive it
        auto a = zip::archive::from(bytes(z));
        ASSERT_TRUE(a) << message(a.error());
        auto d = a->read(a->entries()[0]);
        ASSERT_TRUE(d) << message(d.error());
        EXPECT_TRUE(text(*d) == plain);
    }
    scratch_dir s("sgcl-p21-huffman");
    std::filesystem::create_directories(s.path() / "src");
    std::ofstream(s.path() / "src" / "a.bin", std::ios::binary) << plain;
    const auto archive = (s.path() / "t.tar.xz").string();
    auto c = tar::create(sgcl::string((s.path() / "src").string()), sgcl::string(archive), {.level = compress::level::huffman_only});
    ASSERT_TRUE(c) << message(c.error());
    auto x = tar::extract(sgcl::string(archive), sgcl::string((s.path() / "out").string()));
    ASSERT_TRUE(x) << message(x.error());
    EXPECT_TRUE(slurp(s.path() / "out" / "a.bin") == plain);
}

// compress-enc 9: a kind past fifo is invalid_argument, never an index
// past the type flags
TEST(CompressEncoderBounds_Tests, TarUnknownKindRefused) {
    for (uint8_t k : {uint8_t(7), uint8_t(9), uint8_t(255)}) {
        sgcl::io::buffer sink;
        tar::writer w(sink);
        tar::entry e;
        e.name = "x";
        e.type = tar::kind(k);
        auto r = w.write_header(e);
        ASSERT_FALSE(r) << int(k);
        EXPECT_EQ(r.error().code(), errc::invalid_argument) << int(k);
        EXPECT_NE(message(r.error()).find("an unknown type"), std::string::npos) << message(r.error());
    }
    sgcl::io::buffer sink;
    tar::writer w(sink);
    tar::entry fifo;
    fifo.name = "fifo";
    fifo.type = tar::kind::fifo;
    EXPECT_TRUE(w.write_header(fifo));
    EXPECT_TRUE(w.close());
}

// compress-enc 10: what extract refuses, the writers do not write: an
// absolute name, a ".." above the start, a '\', a NUL; tar's link targets
// alike (a symbolic link's from its directory, a hard link's from the
// root); zip's names and comments that are not UTF-8. Names that stay
// inside are written as before.
TEST(CompressEncoderBounds_Tests, WritersRefuseNamesExtractRefuses) {
    const std::vector<std::string> bad = {"../x", "/x", "/", "a/../../x", "a\\b", "..\\x", "..", std::string("a\0b", 3)};
    const std::vector<std::string> good = {"a/../b", "./a", "..a/b", "a..", "d/", "a/b/c.txt"};
    for (const auto& n : bad) {
        SCOPED_TRACE(n);
        {
            sgcl::io::buffer sink;
            zip::writer w(sink);
            auto r = w.create(sgcl::string(n));
            ASSERT_FALSE(r);
            EXPECT_EQ(r.error().code(), errc::invalid_argument);
            EXPECT_FALSE(w.close()) << "the error kept";
        }
        {
            sgcl::io::buffer sink;
            zip::writer w(sink);
            auto r = w.add(sgcl::string(n), bytes(std::string("data")));
            ASSERT_FALSE(r);
            EXPECT_EQ(r.error().code(), errc::invalid_argument);
        }
        {
            sgcl::io::buffer sink;
            tar::writer w(sink);
            tar::entry e;
            e.name = sgcl::string(n);
            auto r = w.write_header(e);
            ASSERT_FALSE(r);
            EXPECT_EQ(r.error().code(), errc::invalid_argument);
        }
        {
            sgcl::io::buffer sink;
            sevenzip::writer w(sink);
            w.add(sgcl::string(n), bytes(std::string("data")));
            auto r = w.close();
            ASSERT_FALSE(r);
            EXPECT_EQ(r.error().code(), errc::invalid_argument);
        }
    }
    // zip: a name or a comment that is not UTF-8
    for (bool in_comment : {false, true}) {
        sgcl::io::buffer sink;
        zip::writer w(sink);
        zip::entry e;
        e.name = in_comment ? sgcl::string("a.txt") : sgcl::string(std::string("a\xFF.txt"));
        e.comment = in_comment ? sgcl::string(std::string("\xC0\x80")) : sgcl::string();
        auto r = w.create(e);
        ASSERT_FALSE(r) << in_comment;
        EXPECT_EQ(r.error().code(), errc::invalid_argument);
    }
    // tar: links whose target leaves the directory (-1: written)
    auto link = [](std::string name, tar::kind k, std::string target) {
        sgcl::io::buffer sink;
        tar::writer w(sink);
        tar::entry e;
        e.name = sgcl::string(name);
        e.type = k;
        e.link_name = sgcl::string(target);
        auto r = w.write_header(e);
        return r ? -1 : int(r.error().code());
    };
    const int refused = int(errc::invalid_argument);
    EXPECT_EQ(link("d/l", tar::kind::symlink, "/etc/passwd"), refused);
    EXPECT_EQ(link("l", tar::kind::symlink, "../t"), refused);
    EXPECT_EQ(link("d/l", tar::kind::symlink, "../../t"), refused);
    EXPECT_EQ(link("d/l", tar::kind::symlink, ""), refused);
    EXPECT_EQ(link("d/h", tar::kind::hardlink, "../f"), refused);
    EXPECT_EQ(link("d/l", tar::kind::symlink, "../t"), -1);   // d/../t: inside
    EXPECT_EQ(link("d/h", tar::kind::hardlink, "d/f"), -1);
    // names that stay inside: written, and read back as written
    sgcl::io::buffer z, t, s;
    {
        zip::writer zw(z);
        tar::writer tw(t);
        sevenzip::writer sw(s);
        for (const auto& n : good) {
            SCOPED_TRACE(n);
            ASSERT_TRUE(zw.add(sgcl::string(n), bytes(std::string())));
            tar::entry e;
            e.name = sgcl::string(n);
            e.type = n.back() == '/' ? tar::kind::directory : tar::kind::file;
            ASSERT_TRUE(tw.write_header(e));
            if (n.back() == '/') {
                sw.add_directory(sgcl::string(n));
            } else {
                sw.add(sgcl::string(n), bytes(std::string("x")));
            }
        }
        ASSERT_TRUE(zw.close());
        ASSERT_TRUE(tw.close());
        auto r = sw.close();
        ASSERT_TRUE(r) << message(r.error());
    }
    const std::string zb = of(z), sb = of(s);   // the archives read from these bytes: they outlive them
    auto za = zip::archive::from(bytes(zb));
    ASSERT_TRUE(za);
    ASSERT_EQ(za->entries().size(), good.size());
    for (size_t i = 0; i < good.size(); ++i) {
        EXPECT_EQ(std::string(za->entries()[i].name.as_string_view()), good[i]);
    }
    auto sa = sevenzip::archive::from(bytes(sb));
    ASSERT_TRUE(sa) << message(sa.error());
    EXPECT_EQ(sa->entries().size(), good.size());
}

// compress-enc 10, the links of the archive (DESIGN 543): a name, or a
// link's target, that goes through a symbolic link of the same archive is
// refused, whether the link was written before it or after it, as extract
// refuses it ("a" -> ".", "t" -> "a/..": t is the directory's parent on
// disk). What goes through no link is written.
TEST(CompressEncoderBounds_Tests, WritersRefuseAPathThroughTheArchivesLinks) {
    struct Item {
        std::string name;
        tar::kind type;
        std::string target;
    };
    // the code of the last entry's header (-1: every entry written)
    auto tar_of = [](const std::vector<Item>& items) {
        sgcl::io::buffer sink;
        tar::writer w(sink);
        for (size_t i = 0; i < items.size(); ++i) {
            tar::entry e;
            e.name = sgcl::string(items[i].name);
            e.type = items[i].type;
            e.link_name = sgcl::string(items[i].target);
            auto r = w.write_header(e);
            if (!r) {
                EXPECT_EQ(i + 1, items.size()) << "refused before the last: " << items[i].name;
                EXPECT_NE(message(r.error()).find("symbolic link"), std::string::npos) << message(r.error());
                return int(r.error().code());
            }
        }
        EXPECT_TRUE(w.close());
        return -1;
    };
    using K = tar::kind;
    const int refused = int(errc::invalid_argument);
    EXPECT_EQ(tar_of({{"a", K::symlink, "."}, {"t", K::symlink, "a/.."}}), refused);   // a target through a
    EXPECT_EQ(tar_of({{"t", K::symlink, "x"}, {"t/evil.sh", K::file, ""}}), refused);   // a name through t
    EXPECT_EQ(tar_of({{"t/evil.sh", K::file, ""}, {"t", K::symlink, "x"}}), refused);   // t after a name through it
    EXPECT_EQ(tar_of({{"t", K::symlink, "x/y"}, {"x", K::symlink, "z"}}), refused);     // x after a target through it
    EXPECT_EQ(tar_of({{"l", K::symlink, "f"}, {"h", K::hardlink, "l"}}), refused);      // a hard link to a link
    EXPECT_EQ(tar_of({{"t", K::symlink, "t/x"}}), refused);                             // a target through itself
    EXPECT_EQ(tar_of({{"d/", K::directory, ""}, {"d/f", K::file, ""}, {"d/l", K::symlink, "f"}, {"m", K::symlink, "d/l"},
                      {"h", K::hardlink, "d/f"}, {"u", K::symlink, "d/../d/f"}}),
              -1);
    // zip and 7z: the target is the data, the names checked
    auto zip_refuses = [](std::vector<std::pair<std::string, bool>> items) {
        sgcl::io::buffer sink;
        zip::writer w(sink);
        for (size_t i = 0; i < items.size(); ++i) {
            zip::entry e;
            e.name = sgcl::string(items[i].first);
            e.symlink = items[i].second;
            auto r = w.create(e);
            if (!r) {
                EXPECT_EQ(i + 1, items.size()) << items[i].first;
                return r.error().code() == errc::invalid_argument;
            }
            if (!e.is_directory()) {
                (void)r->write(bytes(std::string(e.symlink ? "x" : "data")));
            }
        }
        EXPECT_TRUE(w.close());
        return false;
    };
    EXPECT_TRUE(zip_refuses({{"t", true}, {"t/evil.sh", false}}));
    EXPECT_TRUE(zip_refuses({{"t/evil.sh", false}, {"t", true}}));
    EXPECT_FALSE(zip_refuses({{"d/", false}, {"d/f", false}, {"d/l", true}, {"m", true}}));
    auto sevenzip_refuses = [](std::vector<std::pair<std::string, bool>> items) {
        sgcl::io::buffer sink;
        sevenzip::writer w(sink);
        for (const auto& [name, link] : items) {
            sevenzip::entry_info info;
            info.symlink = link;
            w.add(sgcl::string(name), bytes(std::string(link ? "x" : "data")), info);
        }
        auto r = w.close();
        return !r && r.error().code() == errc::invalid_argument;
    };
    EXPECT_TRUE(sevenzip_refuses({{"t", true}, {"t/evil.sh", false}}));
    EXPECT_TRUE(sevenzip_refuses({{"t/evil.sh", false}, {"t", true}}));
    EXPECT_FALSE(sevenzip_refuses({{"d/f", false}, {"d/l", true}, {"m", true}}));
    // a 7z link made by its attributes alone, as extract takes it (entry::is_symlink)
    for (bool link_first : {true, false}) {
        sgcl::io::buffer sink;
        sevenzip::writer w(sink);
        sevenzip::entry_info link;
        link.attributes = 0x8000u | (0120777u << 16);
        if (link_first) {
            w.add("t", bytes(std::string("x")), link);
        }
        w.add("t/evil.sh", bytes(std::string("data")));
        if (!link_first) {
            w.add("t", bytes(std::string("x")), link);
        }
        auto r = w.close();
        ASSERT_FALSE(r) << link_first;
        EXPECT_EQ(r.error().code(), errc::invalid_argument);
    }
}

// The check of the archive's links costs what a name's bytes do: a name of
// many parts ("a/a/a/…") is hashed and kept a part at a time, not a prefix
// at a time (each prefix kept whole was about 1 GB for a zip name of
// 65 535 bytes; a tar name is held to 1 MiB by its pax records)
TEST(CompressEncoderBounds_Tests, NameCheckLinearInTheNamesBytes) {
    auto deep = [](size_t n) {
        std::string s;
        s.reserve(n + 1);
        while (s.size() + 2 <= n) {
            s += "a/";
        }
        return s + "f";
    };
    auto zip_one = [](const std::string& name) {
        sgcl::io::buffer sink;
        zip::writer w(sink);
        return w.create(sgcl::string(name)).has_value() && w.close().has_value();
    };
    auto tar_one = [](const std::string& name) {
        sgcl::io::buffer sink;
        tar::writer w(sink);
        tar::entry e;
        e.name = sgcl::string(name);
        return w.write_header(e).has_value() && w.close().has_value();
    };
    EXPECT_TRUE(zip_one(deep(65535)));
    EXPECT_TRUE(tar_one(deep(1000000)));
    {
        sgcl::io::buffer sink;
        sevenzip::writer w(sink);
        w.add(sgcl::string(deep(65535)), bytes(std::string("x")));
        EXPECT_TRUE(w.close());
    }
    EXPECT_LINEAR(deep, zip_one, linearity::Options{.n = 2048, .max_n = 65535});
    EXPECT_LINEAR(deep, tar_one, linearity::Options{.n = 8192, .max_n = size_t(1) << 19});
}

namespace {
    // The offsets of a matcher's sequences as the decoder takes them (RFC
    // 8878, 3.1.1.5): a value past 3 the distance + 3, else one of the
    // three last offsets, shifted when the sequence has no literals (3 then
    // the first less one); the three moved on as the decoder moves them
    uint32_t taken_offset(uint32_t value, uint32_t literals, uint32_t (&rep)[3]) {
        uint32_t o;
        unsigned which;   // 0..2 the repeat taken, 3 a new offset
        if (value > 3) {
            o = value - 3;
            which = 3;
        } else if (literals) {
            which = value - 1;
            o = rep[which];
        } else if (value < 3) {
            which = value;
            o = rep[which];
        } else {
            o = rep[0] - 1;
            which = 3;
        }
        if (which == 1) {
            std::swap(rep[0], rep[1]);
        } else if (which >= 2) {
            rep[2] = rep[1];
            rep[1] = rep[0];
            rep[0] = o;
        }
        return o;
    }

    // What a frame's matches reach: the matcher driven block by block over
    // buf as zstd_compress_frame drives it, the first `history` bytes a
    // dictionary loaded before them (its three offsets `rep`), each
    // sequence's offset taken as the decoder takes it
    struct Reach {
        uint32_t most = 0;          // the largest offset
        size_t past = 0;            // offsets of the window or more
        size_t before = 0;          // offsets past the buffer's first byte
        size_t unequal = 0;         // matches whose bytes differ from their source's
        size_t covering[2] = {};    // matches of `want` back over the positions `at`
    };

    Reach reached(const std::string& buf, size_t history, int level, uint8_t window_log, const uint32_t (&start)[3], uint32_t want, const size_t (&at)[2]) {
        namespace d = sgcl::compress::detail;
        const d::ZstdParams params = d::zstd_params(level, buf.size() - history, window_log);
        EXPECT_EQ(params.window_log, window_log);
        auto m = std::make_unique<d::ZstdMatcher>();
        m->configure(params);
        const uint8_t* const p = reinterpret_cast<const uint8_t*>(buf.data());
        const d::MatchOrigin o {p, 0};
        if (history >= 8) {
            m->load(o, p + history);
        }
        const uint64_t window = uint64_t(1) << window_log;
        const size_t block = std::min<size_t>(size_t(window), d::ZstdBlockMax);
        std::vector<d::ZstdSequence> seqs(block / 3 + 1);
        std::vector<uint8_t> lits(block + d::ZstdOutSlack);
        uint32_t rep[3] = {start[0], start[1], start[2]};
        uint32_t taken[3] = {start[0], start[1], start[2]};
        Reach r;
        for (size_t first = history; first < buf.size();) {
            const size_t k = std::min(block, buf.size() - first);
            d::ZstdSink sink {seqs.data(), lits.data()};
            m->parse(o, p + first, k, rep, sink);
            size_t pos = first;
            for (const d::ZstdSequence* s = seqs.data(); s != sink.seq; ++s) {
                pos += s->literals;
                const uint32_t off = taken_offset(s->value, s->literals, taken);
                r.most = std::max(r.most, off);
                r.past += off >= window;
                if (off > pos) {
                    ++r.before;
                } else {
                    r.unequal += buf.compare(pos, s->length, buf, pos - off, s->length) != 0;
                    for (int i = 0; i < 2; ++i) {
                        r.covering[i] += off == want && pos <= at[i] && at[i] < pos + s->length;
                    }
                }
                pos += s->length;
            }
            EXPECT_TRUE(rep[0] == taken[0] && rep[1] == taken[1] && rep[2] == taken[2]) << "the offsets as the decoder moves them";
            first += k;
        }
        return r;
    }
}

// Every offset is smaller than the window (RFC 8878, 3.1.1.4), measured
// from the byte it starts: a block's byte reaches 2^window_log - 1 back
// (DESIGN 1345). Noise of three blocks with a copy exactly 2^window_log - 1
// back at the second block's first byte and one in the third block's
// middle, and a copy exactly 2^window_log back beside it, which no offset
// may name: every level finds the copy at the window's edge at the block's
// first byte, and the one in the middle where its tables hold the whole
// window, and writes no offset of the window or more (the
// code before measured the window from the block's end and found neither; a
// reach of the window itself names the third copy). The decoders take an
// offset up to a block past the window (zstd_fuzz.cpp), so the sequences
// are read here, as the decoder takes them
TEST(CompressEncoderBounds_Tests, ZstdMatchesReachTheWindowLessOne) {
    const uint32_t none[3] = {1, 4, 8};
    for (uint8_t window_log : {uint8_t(10), uint8_t(12), uint8_t(16), uint8_t(17)}) {
        const size_t b = size_t(1) << window_log;
        std::mt19937 rng(window_log);
        std::string buf(3 * b, '\0');
        for (auto& c : buf) {
            c = char(rng());
        }
        const size_t copy = 64;
        const size_t edge = b, middle = 2 * b + b / 2, beyond = 2 * b + b / 4;
        buf.replace(edge, copy, buf.substr(edge - (b - 1), copy));
        buf.replace(middle, copy, buf.substr(middle - (b - 1), copy));
        buf.replace(beyond, copy, buf.substr(beyond - b, copy));
        const size_t copies[2] = {edge, middle};
        for (int level : {-5, -1, 1, 2, 3, 4, 5, 6, 8, 13, 16, 18, 19}) {
            SCOPED_TRACE("level " + std::to_string(level) + ", window_log " + std::to_string(window_log));
            const Reach r = reached(buf, 0, level, window_log, none, uint32_t(b - 1), copies);
            EXPECT_EQ(r.most, b - 1);
            EXPECT_EQ(r.past, 0u);
            EXPECT_EQ(r.before, 0u);
            EXPECT_EQ(r.unequal, 0u);
            EXPECT_EQ(r.covering[0], 1u) << "the copy at the block's first byte";
            if (window_log <= 16) {
                // at 2^17 the rows of levels 5 to 8 and the tree of 13 keep
                // fewer positions than the window holds
                EXPECT_EQ(r.covering[1], 1u) << "the copy in the block's middle";
            }
        }
    }
}

// A dictionary's three last offsets may lie past a window smaller than it:
// until the frame's matches have replaced them, the blocks reach back only
// to a window before their end (zstd_match.cpp, ZstdMatcher::parse), and no
// repeat of them names a byte past the window. A dictionary of 8 KiB, its
// offsets 1500, 2600 and 3700 against a window of 2^10, and data whose
// bytes repeat the dictionary's 1500, 2600 and 3700 back at a block's first
// byte and in its middle: no offset of the window or more, every match's
// bytes their source's
TEST(CompressEncoderBounds_Tests, ZstdDictionaryOffsetsPastTheWindowStayOut) {
    const uint32_t offsets[3] = {1500, 2600, 3700};
    const size_t history = 8192, b = 1024;
    std::mt19937 rng(5);
    std::string buf(history + 4 * b, '\0');
    for (auto& c : buf) {
        c = char(rng());
    }
    for (size_t i = 0; i < 3; ++i) {
        for (size_t at : {history + i * b, history + i * b + 600}) {
            buf.replace(at, 96, buf.substr(at - offsets[i], 96));
        }
    }
    for (int level : {-5, -1, 1, 2, 3, 4, 5, 6, 8, 13, 16, 18, 19}) {
        SCOPED_TRACE("level " + std::to_string(level));
        const size_t nowhere[2] = {0, 0};
        const Reach r = reached(buf, history, level, 10, offsets, 0, nowhere);
        EXPECT_LT(r.most, b);
        EXPECT_EQ(r.past, 0u);
        EXPECT_EQ(r.before, 0u);
        EXPECT_EQ(r.unequal, 0u);
    }
}
