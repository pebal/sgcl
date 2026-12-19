//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// bzip2: Go's test vectors and test data, and the system's libbz2 as the
// oracle (it compresses what we decompress, at every block size; it and
// bzip2(1) read what a writer leaves when cut after a flush).
#include <tests/compress/common.h>

#include <bzlib.h>

#include <optional>

using namespace compress_test;
using compress::bzip2;

namespace {
    std::string from_hex(const std::string& h) {
        std::string s;
        for (size_t i = 0; i + 1 < h.size(); i += 2) {
            s += char(std::stoi(h.substr(i, 2), nullptr, 16));
        }
        return s;
    }

    std::string from_base64(const std::string& t) {
        static const std::string digits = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::string s;
        uint32_t acc = 0;
        int n = 0;
        for (char c : t) {
            auto k = digits.find(c);
            if (k == std::string::npos) {
                continue;
            }
            acc = acc << 6 | uint32_t(k);
            n += 6;
            if (n >= 8) {
                n -= 8;
                s += char(acc >> n);
            }
        }
        return s;
    }

    std::string bz_compress(const std::string& in, int block = 9, int work = 30) {
        unsigned size = unsigned(in.size() + in.size() / 100 + 600);
        std::string out(size, 0);
        int r = BZ2_bzBuffToBuffCompress(out.data(), &size, const_cast<char*>(in.data()), unsigned(in.size()), block, 0, work);
        EXPECT_EQ(r, BZ_OK);
        out.resize(size);
        return out;
    }

    // libbz2's decompression of one stream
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

    // The runs RLE1 shortens, of every length around its four and its 255
    std::string runs() {
        std::string s;
        for (int n = 1; n < 300; ++n) {
            s += std::string(size_t(n), char('a' + n % 7));
            s += char(n);
        }
        for (int n : {3, 4, 5, 258, 259, 260, 1000}) {
            s += std::string(size_t(n), 'z');
            s += std::string(size_t(n), 'z' - 1);
        }
        return s;
    }

    std::string all_bytes() {
        std::string s;
        for (int k = 0; k < 40; ++k) {
            for (int b = 0; b < 256; ++b) {
                s += char((b * 31 + k) & 255);
            }
        }
        return s;
    }

    std::string read_all(bzip2::reader& r) {
        std::string got;
        std::byte buf[5000];
        for (;;) {
            auto n = r.read(buf);
            if (!n || *n == 0) {
                break;
            }
            got.append(reinterpret_cast<const char*>(buf), *n);
        }
        return got;
    }
}

// Go's own vectors (compress/bzip2/bzip2_test.go): what they decode to,
// and the ones that must fail
TEST(Bzip2_Tests, GoVectors) {
    std::string hello = from_hex("425a68393141592653594eece83600000251800010400006449080200031064c4101a7a9a580bb9431f8bb9229c28482776741b0");
    struct Case {
        std::string name, input, output;
        bool fail;
    };
    std::vector<Case> cases = {
        {"hello world", hello, "hello world\n", false},
        {"concatenated", hello + hello, "hello world\nhello world\n", false},
        {"32B zeros", from_hex("425a6839314159265359b5aa5098000000600040000004200021008283177245385090b5aa5098"), std::string(32, '\0'), false},
        {"1MiB zeros", from_hex("425a683931415926535938571ce50008084000c0040008200030cc0529a60806c4201e2ee48a70a12070ae39ca"), std::string(1 << 20, '\0'), false},
        {"RLE1 stage", from_hex("425a6839314159265359d992d0f60000137dfe84020310091c1e280e100e042801099210094806c0110002e70806402000546034000034000000f2830000032000d3403264049270eb7a9280d308ca06ad28f6981bee1bf8160727c7364510d73a1e123083421b63f031f63993a0f40051fbf177245385090d992d0f60"),
            from_hex("92d5652616ac444a4a04af1a8a3964aca0450d43d6cf233bd03233f4ba92f8719e6c2a2bd4f5f88db07ecd0da3a33b263483db9b2c158786ad6363be35d17335ba"), false},
        {"out-of-range selector (issue 8363)", from_hex("425a68393141592653594eece83600000251800010400006449080200031064c4101a7a9a580bb943117724538509000000000"), "", true},
        {"bad block size (issue 13941)", from_hex("425a683131415926535936dc55330063ffc0006000200020a40830008b0008b8bb9229c28481b6e2a998"), "", true},
        {"bad huffman delta", from_hex("425a6836314159265359b1f7404b000000400040002000217d184682ee48a70a12163ee80960"), "", true},
    };
    for (auto& c : cases) {
        auto got = bzip2::decompress(bytes(c.input));
        EXPECT_EQ(!got, c.fail) << c.name << (got ? "" : ": " + std::string(got.error().message().as_string_view()));
        if (got && !c.fail) {
            EXPECT_EQ(text(*got), c.output) << c.name;
        }
        bzip2::reader r(dribble{c.input, 3});
        auto all = r.read_all();
        EXPECT_EQ(!all, c.fail) << c.name;
        if (all && !c.fail) {
            EXPECT_EQ(text(*all), c.output) << c.name;
        }
    }
    // Go's TestZeroRead: an empty read is 0 and no error
    bzip2::reader r(dribble{cases[2].input, 100});
    std::byte none[1];
    auto zero = r.read(sgcl::span<std::byte>(none, size_t(0)));
    ASSERT_TRUE(zero);
    EXPECT_EQ(*zero, 0u);
}

TEST(Bzip2_Tests, GoTestData) {
    auto check = [](const std::string& file, const std::string& want) {
        auto c = read_oracle("bzip2/" + file);
        ASSERT_FALSE(c.empty()) << file;
        auto got = bzip2::decompress(bytes(c));
        ASSERT_TRUE(got) << file << ": " << got.error().message().as_string_view();
        EXPECT_EQ(text(*got), want) << file;
    };
    check("pass-random1.bz2", read_oracle("bzip2/pass-random1.bin"));
    check("pass-random2.bz2", read_oracle("bzip2/pass-random2.bin"));
    std::string saw(1 << 20, 0);
    for (size_t i = 0; i < saw.size(); ++i) {
        saw[i] = char(i);
    }
    check("pass-sawtooth.bz2", saw);
    check("e.txt.bz2", read_oracle("compress/e.txt"));
    // no plain text of these two: libbz2 says what they hold
    for (auto f : {"Isaac.Newton-Opticks.txt.bz2", "random.data.bz2"}) {
        auto c = read_oracle(std::string("bzip2/") + f);
        check(f, bz_decompress(c));
    }
    // Go's issue 5747: a run of RLE2 past the block
    auto bad = from_base64(read_oracle("bzip2/fail-issue5747.bz2.base64"));
    ASSERT_GT(bad.size(), 1000u);
    auto got = bzip2::decompress(bytes(bad));
    ASSERT_FALSE(got);
    EXPECT_EQ(got.error().code(), compress::errc::corrupt) << got.error().message().as_string_view();
}

// libbz2 compresses at every block size (and its fallback sort, which
// makes other blocks), we decompress
TEST(Bzip2_Tests, WhatLibbz2MakesAtEveryBlockSize) {
    auto c = corpus();
    c.push_back({"runs", runs()});
    c.push_back({"all bytes", all_bytes()});
    std::string big;
    for (int i = 0; i < 12; ++i) {
        big += read_oracle("compress/e.txt");
    }
    c.push_back({"big", big});   // 1.2 MB: several blocks at every size
    for (auto& [name, t] : c) {
        for (int block = 1; block <= 9; ++block) {
            if (t.size() < 200000 && block != 1 && block != 9) {
                continue;
            }
            for (int work : {30, 1}) {
                auto z = bz_compress(t, block, work);
                auto got = bzip2::decompress(bytes(z));
                ASSERT_TRUE(got) << name << " block " << block << ": " << got.error().message().as_string_view();
                ASSERT_EQ(text(*got), t) << name << " block " << block;
            }
        }
    }
}

// Huffman code lengths no prefix code has, taken as libbz2 takes them: a
// stream the fuzzer made whose tables oversubscribe the code, and whose
// data decodes with the CRCs right (1024 bytes, 0..255 four times, as
// libbz2 says)
TEST(Bzip2_Tests, AnOversubscribedCodeAsLibbz2ReadsIt) {
    std::string z = from_hex(
        "425a6831314159265359e5a3c1ec000001ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffc0021c000126000980"
        "00980000000000000000008a00000000000000000000000000000000000000930004c0004c0000000000000000000000000000000000000000000000"
        "00000000004980026000260000000000000000000000000000000000000000000000000000000005555404c04c000000000000000000000000000000"
        "000000000000000000000000000000fe90120440c821053fe20c41c8410921442c861ff90d21c43c8811122444c8a11522c45c8c11923446c8e11d23"
        "c47c9012124448c9212524c49c941292544ac9612d25c4bc981312644cc9a13526c4dc9c1392744ec9e13d27c4fca014128450ca214528c51ca41492"
        "9452ca614d29c53ca81512a454caa1552ac55cac1592b456cae15d2bc57cb01612c458cb21652cc59cb41692d45acb616d2dc5bcb81712e45ccba175"
        "2ec5dcbc1792f45ecbe17d2fc5fcc018130460cc218530c61cc418931462cc618d31c63cc819132464cca19532c65ccc19933466cce19d33c67cd01a"
        "134468cd21a534c69cd41a93546acd61ad35c6bcd81b13646ccda1b536c6dcdc1b93746ecde1bd37c6fce01c138470ce21c538c71ce41c939472ce61"
        "cd39c73ce81d13a474cea1d53ac75cec1d93b476cee1dd3bc77cf01e13c478cf21e53cc79cf41e93d47acf61ed3dc7bcf81f13e47ccfa1f53ec7dcfc"
        "1f93f47ecfe1fd3fc2ee48a70a121cb4783d80");
    ASSERT_EQ(z.size(), 559u);
    auto got = bzip2::decompress(bytes(z));
    ASSERT_TRUE(got) << got.error().message().as_string_view();
    EXPECT_EQ(text(*got), bz_decompress(z));
    EXPECT_EQ(got->size(), 1024u);
}

// The reader fed a byte, two, three and seven at a time, several blocks
// and several streams, read into buffers of any size
TEST(Bzip2_Tests, TheReaderInPiecesOfAnySize) {
    std::string t = read_oracle("compress/e.txt") + runs() + all_bytes() + read_oracle("compress/gettysburg.txt");
    std::string z = bz_compress(t, 1) + bz_compress("", 3) + bz_compress("second stream", 9);
    std::string want = t + "second stream";
    for (size_t feed : {size_t(1), size_t(2), size_t(3), size_t(7), size_t(1) << 20}) {
        bzip2::reader r(dribble{z, feed});
        auto all = r.read_all();
        ASSERT_TRUE(all) << "feed " << feed;
        ASSERT_EQ(text(*all), want) << "feed " << feed;
    }
    for (size_t out : {size_t(1), size_t(7), size_t(4096)}) {
        bzip2::reader r(dribble{z, 1000});
        std::string got;
        std::vector<std::byte> buf(out);
        for (;;) {
            auto n = r.read(sgcl::span<std::byte>(buf.data(), buf.size()));
            ASSERT_TRUE(n);
            if (*n == 0) {
                break;
            }
            got.append(reinterpret_cast<const char*>(buf.data()), *n);
        }
        ASSERT_EQ(got, want) << "out " << out;
    }
}

TEST(Bzip2_Tests, StreamsOneAfterAnotherAndWhatFollowsThem) {
    std::string a = bz_compress("first ", 1), b = bz_compress("second", 9), empty = bz_compress("", 5);
    EXPECT_EQ(text(value_of(bzip2::decompress(bytes(a + empty + b + empty)))), "first second");
    EXPECT_EQ(text(value_of(bzip2::decompress(bytes(empty)))), "");
    // data after the end that is not a stream, and a stream cut short in its magic
    auto garbage = bzip2::decompress(bytes(a + "PK\x03\x04"));
    ASSERT_FALSE(garbage);
    EXPECT_EQ(garbage.error().code(), compress::errc::invalid_header);
    auto zeros = bzip2::decompress(bytes(a + std::string(8, '\0')));
    ASSERT_FALSE(zeros);
    EXPECT_EQ(zeros.error().code(), compress::errc::invalid_header);
    auto cut = bzip2::decompress(bytes(a + "B"));
    ASSERT_FALSE(cut);
    EXPECT_EQ(cut.error().code(), compress::errc::unexpected_end);
    bzip2::reader r(dribble{a + "PK\x03\x04", 2});
    EXPECT_EQ(read_all(r), "first ");
    ASSERT_TRUE(r.last_error());
    EXPECT_EQ(r.last_error()->code(), compress::errc::invalid_header);
    // the error again, as an io::error of the compress category
    std::byte buf[16];
    auto again = r.read(buf);
    ASSERT_FALSE(again);
    EXPECT_EQ(again.error().code(), compress::make_error_code(compress::errc::invalid_header));
    EXPECT_FALSE(bzip2::decompress(bytes(std::string())));
    auto header = bzip2::decompress(bytes(std::string("BZh0") + a.substr(4)));
    ASSERT_FALSE(header);
    EXPECT_EQ(header.error().code(), compress::errc::invalid_header);
    auto gz = bzip2::decompress(bytes(std::string("\x1F\x8B\x08\x00", 4)));
    ASSERT_FALSE(gz);
    EXPECT_EQ(gz.error().code(), compress::errc::invalid_header);
}

TEST(Bzip2_Tests, CorruptAndTruncatedDataFail) {
    std::string t = "hello, bzip2 " + runs().substr(0, 3000);
    std::string z = bz_compress(t, 1);
    // every length short of the whole: an error, never bytes it did not check
    for (size_t n = 0; n < z.size(); ++n) {
        auto got = bzip2::decompress(bytes(z.substr(0, n)));
        ASSERT_FALSE(got) << "cut at " << n;
        EXPECT_EQ(got.error().code(), compress::errc::unexpected_end) << "cut at " << n << ": " << got.error().message().as_string_view();
    }
    // every bit flipped: an error, or (in the padding of the last byte) the same data
    size_t failed = 0;
    for (size_t bit = 0; bit < z.size() * 8; ++bit) {
        auto flipped = z;
        flipped[bit / 8] = char(flipped[bit / 8] ^ (1 << (bit % 8)));
        auto got = bzip2::decompress(bytes(flipped));
        if (!got) {
            ++failed;
        } else {
            EXPECT_EQ(text(*got), t) << "bit " << bit;
        }
        bzip2::reader r(dribble{flipped, 7});
        (void)r.read_all();
    }
    EXPECT_GE(failed + 8, z.size() * 8);
    // the block's CRC (bytes 10..13) and the stream's (the last 32 bits before the padding)
    auto block = z;
    block[12] = char(block[12] ^ 0x10);
    auto b = bzip2::decompress(bytes(block));
    ASSERT_FALSE(b);
    EXPECT_EQ(b.error().code(), compress::errc::checksum);
    auto stream = z;
    stream[stream.size() - 2] = char(stream[stream.size() - 2] ^ 0x01);
    auto s = bzip2::decompress(bytes(stream));
    ASSERT_FALSE(s);
    EXPECT_EQ(s.error().code(), compress::errc::checksum);
    EXPECT_NE(std::string(s.error().message().as_string_view()).find("stream CRC"), std::string::npos);
    // the randomised bit, just after the block's CRC
    auto randomised = z;
    randomised[14] = char(randomised[14] | 0x80);
    auto rnd = bzip2::decompress(bytes(randomised));
    ASSERT_FALSE(rnd);
    EXPECT_EQ(rnd.error().code(), compress::errc::unsupported);
}

namespace {
    // A block written by hand, for what no compressor writes: the bytes in
    // use 'a' (and 'b'), two tables whose codes are all two bits (so a
    // symbol is its own number), every selector the first table, and the
    // symbols given, the last the end of the block. Nothing after it: the
    // decoder must fail before it needs more.
    std::string crafted(int level, bool two_bytes, const std::vector<int>& symbols) {
        std::string out = "BZh" + std::string(1, char('0' + level));
        uint64_t acc = 0;
        int count = 0;
        auto put = [&](uint64_t v, int n) {
            for (int i = n - 1; i >= 0; --i) {
                acc = acc << 1 | ((v >> i) & 1);
                if (++count == 8) {
                    out += char(acc);
                    acc = 0;
                    count = 0;
                }
            }
        };
        put(0x314159265359, 48);
        put(0, 32);   // the block's CRC
        put(0, 1);
        put(0, 24);   // the original pointer
        put(0x8000 >> 6, 16);   // 0x60..0x6F
        put(two_bytes ? (0x8000 >> 1 | 0x8000 >> 2) : 0x8000 >> 1, 16);
        int alphabet = two_bytes ? 4 : 3;
        size_t selectors = (symbols.size() + 49) / 50;
        put(2, 3);
        put(selectors, 15);
        for (size_t i = 0; i < selectors; ++i) {
            put(0, 1);
        }
        for (int t = 0; t < 2; ++t) {
            put(2, 5);
            for (int i = 0; i < alphabet; ++i) {
                put(0, 1);
            }
        }
        for (int sym : symbols) {
            put(uint64_t(sym), 2);
        }
        put(0, 64);
        return out;
    }

    // n in bijective base 2: RUNA (0) is a digit 1, RUNB (1) a digit 2
    std::vector<int> run_of(uint64_t n) {
        std::vector<int> v;
        while (n) {
            if (n & 1) {
                v.push_back(0);
                n = (n - 1) / 2;
            } else {
                v.push_back(1);
                n = (n - 2) / 2;
            }
        }
        return v;
    }
}

// A block of more bytes than its header allows, as literals and as a run;
// a run of 32 digits whose value is 2^32 + 5 (5 in 32 bits) fails as it
// passes the block, not later at the checksum
TEST(Bzip2_Tests, ABlockPastItsSizeFails) {
    std::vector<int> literals(100001, 2);   // 'b', 'a', 'b'...: position 1 each time
    literals.push_back(3);
    auto big = bzip2::decompress(bytes(crafted(1, true, literals)));
    ASSERT_FALSE(big);
    EXPECT_EQ(big.error().code(), compress::errc::corrupt);
    EXPECT_NE(std::string(big.error().message().as_string_view()).find("larger than its header"), std::string::npos) << big.error().message().as_string_view();
    auto run = run_of(100001);
    run.push_back(2);
    auto long_run = bzip2::decompress(bytes(crafted(1, false, run)));
    ASSERT_FALSE(long_run);
    EXPECT_EQ(long_run.error().code(), compress::errc::corrupt);
    auto wrap = run_of((uint64_t(1) << 32) + 5);
    ASSERT_EQ(wrap.size(), 32u);   // its last digit a 2 of weight 2^31
    wrap.push_back(2);
    auto wrapped = bzip2::decompress(bytes(crafted(9, false, wrap)));
    ASSERT_FALSE(wrapped);
    EXPECT_EQ(wrapped.error().code(), compress::errc::corrupt) << wrapped.error().message().as_string_view();
    // the same blocks within their size are read up to the (wrong) checksum
    std::vector<int> fits(1000, 2);
    fits.push_back(3);
    auto ok = bzip2::decompress(bytes(crafted(1, true, fits)));
    ASSERT_FALSE(ok);
    EXPECT_EQ(ok.error().code(), compress::errc::checksum);
}

// review 2026-10-14 finding 1: a run set aside counts towards the block's
// size. Level 1 allows 100 000 symbols; a first run of 99 990 (past the first
// room, so set aside) and 1 001 symbols after it make 100 991 symbols, which
// libbzip2 refuses (BZ_DATA_ERROR); the old decoder took them while they fit
// the room it had. 99 000 + 1 000 is exactly the block's size: it is read up
// to the (wrong, zero) checksum
TEST(Bzip2_Tests, ARunSetAsideCountsTowardsTheBlock) {
    auto past = run_of(99990);
    past.insert(past.end(), 1001, 2);
    past.push_back(3);
    auto big = bzip2::decompress(bytes(crafted(1, true, past)));
    ASSERT_FALSE(big);
    EXPECT_EQ(big.error().code(), compress::errc::corrupt);
    EXPECT_NE(std::string(big.error().message().as_string_view()).find("larger than its header"), std::string::npos) << big.error().message().as_string_view();
    auto exact = run_of(99000);
    exact.insert(exact.end(), 1000, 2);
    exact.push_back(3);
    auto ok = bzip2::decompress(bytes(crafted(1, true, exact)));
    ASSERT_FALSE(ok);
    EXPECT_EQ(ok.error().code(), compress::errc::checksum) << ok.error().message().as_string_view();
}

TEST(Bzip2_Tests, TheLimitStopsABomb) {
    std::string zeros(50 << 20, '\0');
    auto z = bz_compress(zeros, 9);
    EXPECT_LT(z.size(), 1000u);
    auto limited = bzip2::decompress(bytes(z), compress::limits{1 << 20});
    ASSERT_FALSE(limited);
    EXPECT_EQ(limited.error().code(), compress::errc::too_large);
    auto whole = bzip2::decompress(bytes(z), compress::limits{UINT64_MAX});
    ASSERT_TRUE(whole);
    EXPECT_EQ(whole->size(), zeros.size());
    // the limit exactly, and one byte short of it
    std::string t = runs();
    auto zt = bz_compress(t, 1);
    EXPECT_TRUE(bzip2::decompress(bytes(zt), compress::limits{t.size()}));
    auto shy = bzip2::decompress(bytes(zt), compress::limits{t.size() - 1});
    ASSERT_FALSE(shy);
    EXPECT_EQ(shy.error().code(), compress::errc::too_large);
}

TEST(Bzip2_Tests, TheAsyncForm) {
    std::string t = read_oracle("compress/e.txt") + runs();
    std::string z = bz_compress(t, 1) + bz_compress("tail", 2);
    auto task = sgcl::async::spawn([](std::string z) -> sgcl::async::task<std::string> {
        bzip2::reader r(dribble{z, 999});
        auto all = co_await r.async_read_all();
        if (!all) {
            co_return "read failed";
        }
        // a buffer larger than a portion: portions with yields between them
        bzip2::reader big(dribble{z, 1 << 20});
        sgcl::vector<std::byte> buf(300000);   // an async read keeps its buffer: a managed one
        std::string got;
        for (;;) {
            auto n = co_await big.async_read(buf.as_slice());
            if (!n || *n == 0) {
                break;
            }
            got.append(reinterpret_cast<const char*>(buf.data()), *n);
        }
        co_return got == text(*all) ? got : std::string("portions differ");
    }(z));
    EXPECT_EQ(task.wait(), t + "tail");
    sgcl::async::scheduler::stop();
}

namespace {
    struct closable {
    public:
        using families = sgcl::families<io::family::closer, io::family::reader>;

        std::string data;
        sgcl::tracked_ptr<bool> closed;   // the test's flag, shared with the copy the reader keeps
        size_t at = 0;

        sgcl::expected<size_t, sgcl::io::error> read(sgcl::span<std::byte> b) {
            size_t n = std::min(b.size(), data.size() - at);
            std::memcpy(b.data(), data.data() + at, n);
            at += n;
            return n;
        }

        sgcl::expected<void, sgcl::io::error> close() {
            *closed = true;
            return {};
        }
    };
}

TEST(Bzip2_Tests, CloseClosesTheSource) {
    sgcl::tracked_ptr closed = sgcl::make_tracked<bool>(false);
    bzip2::reader r(closable{bz_compress("x", 1), closed});
    EXPECT_EQ(read_all(r), "x");
    EXPECT_FALSE(r.last_error());
    ASSERT_TRUE(r.close());
    EXPECT_TRUE(*closed);
}

// reset: a new stream from another source, the decoder's memory kept and
// nothing of the old stream carried over, a failure cleared with it
TEST(Bzip2_Tests, ResetReadsAnotherStream) {
    std::string one = runs();
    bzip2::reader r(dribble{bz_compress(one, 1), 1000});
    std::byte part[100];
    ASSERT_TRUE(r.read(part));   // the first stream left in the middle
    r.reset(dribble{bz_compress("two", 1), 7});
    EXPECT_EQ(read_all(r), "two");
    EXPECT_FALSE(r.last_error());
    r.reset(dribble{std::string("BZh9 not bzip2"), 3});
    EXPECT_EQ(read_all(r), "");
    ASSERT_TRUE(r.last_error());
    r.reset(dribble{bz_compress(one, 9), 4096});
    EXPECT_FALSE(r.last_error());
    EXPECT_EQ(read_all(r), one);
    EXPECT_FALSE(r.last_error());
    static_assert(!noexcept(r.reset(std::declval<sgcl::io::reader>())));   // an empty reader refused (DESIGN 782)
}

// ---- the compressor ------------------------------------------------------------

namespace {
    std::string contents_of(const sgcl::io::buffer& b) {
        auto d = b.data();
        return std::string(reinterpret_cast<const char*>(d.data()), d.size());
    }
}

// Ours read by libbz2 and by ourselves at every level, over the corpus,
// the runs of RLE1 about its edges, every byte, a periodic block, blocks
// that end inside a run
TEST(Bzip2_Tests, CompressedReadByLibbz2AtEveryLevel) {
    auto corp = corpus();
    corp.push_back({"runs", runs()});
    corp.push_back({"all bytes", all_bytes()});
    corp.push_back({"periodic", std::string("abcabcabc")});
    std::string period;
    for (int i = 0; i < 50000; ++i) {
        period += "abcdefg";
    }
    corp.push_back({"powers", period});
    corp.push_back({"run across blocks", std::string(250000, 'r')});
    for (auto& [name, plain] : corp) {
        for (int level : {1, 2, 5, 9}) {
            SCOPED_TRACE(name + " level " + std::to_string(level));
            auto c = text(bzip2::compress(bytes(plain), {.level = level}));
            if (!plain.empty()) {
                EXPECT_EQ(c.substr(0, 4), "BZh" + std::to_string(level));
            }
            EXPECT_EQ(bz_decompress(c), plain);
            auto d = bzip2::decompress(bytes(c));
            ASSERT_TRUE(d) << d.error().message();
            EXPECT_EQ(text(*d), plain);
        }
    }
}

// Noise next to text at every block size, in memory and through the
// writer, read by ours and by libbz2 (RULES pitfall 13: large inputs of
// high-entropy bytes next to compressible ones, in one block and across
// blocks)
TEST(Bzip2_Tests, NoiseNextToTextAtEveryLevel) {
    for (auto& [name, plain] : mixed_inputs()) {
        for (int level : {1, 2, 9}) {
            SCOPED_TRACE(name + " level " + std::to_string(level));
            const std::string one_shot = text(bzip2::compress(bytes(plain), {.level = level}));
            const std::string streamed = written_in_pieces<bzip2::writer>(plain, bzip2::options{.level = level});
            ASSERT_FALSE(streamed.empty());
            for (const std::string* c : {&one_shot, &streamed}) {
                auto back = bzip2::decompress(bytes(*c));
                ASSERT_TRUE(back) << back.error().message();
                EXPECT_EQ(text(*back), plain);
                EXPECT_EQ(bz_decompress(*c), plain);
            }
        }
    }
}

// Sizes beside libbz2's at the same block size, on the 2 MiB of the fixed
// pages sample (tests/compress/data/pages.txt, DESIGN 1527): within one per
// cent. Measured, ours against theirs: 1.0024 at level 1, 1.0026 at 9
TEST(Bzip2_Tests, SizesBesideLibbz2) {
    const std::string plain = pages_sample();
    ASSERT_EQ(plain.size(), PagesSampleSize) << pages_sample_path();
    for (int level : {1, 9}) {
        const size_t ours = bzip2::compress(bytes(plain), {.level = level}).size();
        const size_t theirs = bz_compress(plain, level).size();
        std::printf("bzip2 %d: ours %zu theirs %zu ratio %.4f\n", level, ours, theirs, double(ours) / double(theirs));
        EXPECT_LE(ours, theirs + theirs / 100) << level;
    }
}

// The empty input is a stream of no block, as bzip2 writes it
TEST(Bzip2_Tests, TheEmptyStream) {
    auto c = text(bzip2::compress(bytes(std::string())));
    EXPECT_EQ(c, bz_compress(""));
    EXPECT_EQ(bzip2::decompress(bytes(c))->size(), 0u);
}

// The level's range
TEST(Bzip2_Tests, LevelsAtTheirEnds) {
    for (int v : {1, 5, 9}) {
        EXPECT_EQ(bzip2::level(v).value(), v);
    }
    for (int v : {0, 10, -1, INT_MAX}) {
        EXPECT_THROW(bzip2::level{v}, std::invalid_argument);
    }
    EXPECT_EQ(bzip2::level().value(), bzip2::level::standard);
    EXPECT_EQ(text(*bzip2::decompress(bzip2::compress("hello, hello"))), "hello, hello");
    EXPECT_EQ(text(*bzip2::decompress(bzip2::compress(sgcl::string("twice twice"), {.level = 1}))), "twice twice");
}

// The writer in pieces of every size, flushed now and then: each flush ends
// a stream, and what is in the sink decodes to everything written so far,
// by the reader and by libbz2 stream after stream
TEST(Bzip2_Tests, TheWriterInPieces) {
    const std::string plain = runs() + all_bytes() + runs();
    for (int level : {1, 9}) {
        SCOPED_TRACE(level);
        sgcl::io::buffer sink;
        bzip2::writer w(sink, {.level = level});
        std::mt19937 rng {unsigned(level)};
        size_t at = 0;
        while (at < plain.size()) {
            const size_t k = std::min<size_t>(rng() % 20000, plain.size() - at);
            ASSERT_TRUE(w.write(bytes(plain.substr(at, k))));
            at += k;
            if (rng() % 4 == 0) {
                ASSERT_TRUE(w.flush());
                auto d = bzip2::decompress(bytes(contents_of(sink)));
                ASSERT_TRUE(d) << d.error().message();
                EXPECT_EQ(text(*d), plain.substr(0, at));
            }
        }
        ASSERT_TRUE(w.close());
        auto d = bzip2::decompress(bytes(contents_of(sink)));
        ASSERT_TRUE(d) << d.error().message();
        EXPECT_EQ(text(*d), plain);
        bzip2::reader r(dribble{contents_of(sink), 999});
        EXPECT_EQ(read_all(r), plain);
    }
}

TEST(Bzip2_Tests, TheWritersAsyncForm) {
    const std::string plain = runs() + all_bytes();
    auto task = sgcl::async::spawn([](std::string t) -> sgcl::async::task<std::string> {
        sgcl::io::buffer sink;
        bzip2::writer w(sink, {.level = 1});
        for (size_t i = 0; i < t.size(); i += 70000) {
            if (!co_await w.async_write(bytes(t.substr(i, 70000)))) {
                co_return "write failed";
            }
        }
        if (!co_await w.async_close()) {
            co_return "close failed";
        }
        auto d = bzip2::decompress(bytes(contents_of(sink)));
        co_return d ? text(*d) : std::string("read failed");
    }(plain));
    EXPECT_EQ(task.wait(), plain);
    sgcl::async::scheduler::stop();
}

// close-bzip2: a run of RUNA and RUNB that passes the block's room is set
// aside and put in place at the block's end (the room grows only with the
// symbols written): a long run first in the block (a block of the whole size
// made at the end), long runs after many symbols (put in place from the
// back), at every feed, and our own writer's blocks of the same data
TEST(Bzip2_Tests, LongRunsSetAsideAndPutInPlace) {
    std::mt19937 rng(7);
    auto random = [&](size_t n) {
        std::string s(n, '\0');
        for (auto& c : s) {
            c = char(rng());
        }
        return s;
    };
    std::string ab;
    for (int i = 0; i < 100000; ++i) {
        ab += "ab";
    }
    const std::string cases[] = {ab, random(140000) + ab.substr(0, 40000), ab.substr(0, 40000) + random(30000),
                                 ab.substr(0, 3000) + runs() + random(5000) + ab.substr(0, 9000)};
    for (const auto& t : cases) {
        SCOPED_TRACE("size " + std::to_string(t.size()));
        const std::string z = bz_compress(t, 9);
        auto whole = bzip2::decompress(bytes(z));
        ASSERT_TRUE(whole) << whole.error().message().as_string_view();
        EXPECT_TRUE(text(*whole) == t);
        for (size_t feed : {size_t(1), size_t(5), size_t(4096)}) {
            bzip2::reader r(dribble{z, feed});
            auto all = r.read_all();
            ASSERT_TRUE(all) << "feed " << feed;
            EXPECT_TRUE(text(*all) == t) << "feed " << feed;
        }
        auto ours = bzip2::compress(bytes(t), {.level = 1});
        EXPECT_TRUE(bz_decompress(text(ours)) == t);
        auto back = bzip2::decompress(sgcl::span<const std::byte>(ours.data(), ours.size()));
        ASSERT_TRUE(back);
        EXPECT_TRUE(text(*back) == t);
    }
}

// Data that ends in exactly four equal bytes: the first run-length pass
// writes the four and a count of 0 after them, so the block's last symbol
// makes no byte. Decoded into a buffer of exactly the data's size, the
// decoder has to take that last symbol with no room left and say done, as
// libbz2 does (bz_decompress is the oracle of the bytes here); it said
// need_room, and the 7z reader, which asks at an entry's size (its folder
// node's finish), refused the valid archive as "data past its size"
// (fuzz input tests/compress/fuzz/seeds/sevenzip_writer/bzip2-run-of-four-at-the-end,
// DESIGN 757). A run cut by the buffer's end inside the data goes on in
// the next call as before.
TEST(Bzip2_Tests, TheLastSymbolOfABlockMakingNothingInAnExactBuffer) {
    using sgcl::compress::detail::Bzip2Decoder;
    using sgcl::compress::detail::Bzip2Status;
    std::string fuzz_body;
    {
        static const unsigned char body[] = {
            0x00, 0x00, 0x00, 0x00, 0x6C, 0x72, 0x77, 0x65, 0x20, 0x6C, 0x6C, 0x64, 0x2C, 0x20, 0x28, 0x68,
            0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC,
            0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC,
            0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xA1, 0x00, 0x05, 0x6E, 0x2E, 0x74, 0x78, 0x74,
            0x11, 0x10, 0x23, 0x20, 0x53, 0x47, 0x43, 0x4C, 0x0A, 0x0A, 0x23, 0x23, 0x20, 0x57, 0x68, 0x61,
            0x74, 0x20, 0x69, 0x74, 0x20, 0x69, 0x73, 0x0A, 0x53, 0x47, 0x43, 0x4C, 0x20, 0x69, 0x73, 0x20,
            0x61, 0x20, 0x43, 0x2B, 0x2B, 0x32, 0x30, 0x20, 0x61, 0x70, 0x70, 0x61, 0x6D, 0x20, 0x77, 0x68,
            0x41, 0x74, 0x20, 0x51, 0x74, 0x20, 0x67, 0x69, 0x76, 0x65, 0x73, 0x20, 0x69, 0x74, 0x20, 0x6E,
            0x61, 0x65, 0x20, 0x6C, 0x28, 0x69, 0x62, 0x72, 0x61, 0x72, 0x79, 0x2C, 0x20, 0x68, 0x65, 0x61,
            0x64, 0x65, 0x72, 0x2D, 0x6F, 0x6E, 0x6C, 0x79, 0x2C, 0x20, 0x77, 0x69, 0x74, 0x68, 0x20, 0x6E,
            0x6F, 0x20, 0x64, 0x65, 0x70, 0x65, 0x6E, 0x64, 0x65, 0x6E, 0x63, 0x79, 0x20, 0x62, 0x65, 0x79,
            0x6F, 0x6E, 0x64, 0x20, 0x74, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0x68, 0x65, 0x20,
            0x73, 0x74, 0x61, 0x61, 0x20, 0x43, 0x2B, 0x2B, 0x20, 0x70, 0x72, 0x6F, 0x67, 0x72, 0x61, 0x6D,
            0x20, 0x77, 0x68, 0x61, 0x74, 0x20, 0x51, 0x74, 0x20, 0x67, 0x69, 0x76, 0x65, 0x73, 0x20, 0x69,
            0xBC, 0xBC, 0xBC, 0xBC, 0x74, 0x20, 0xED, 0xED, 0xED, 0xED, 0xED, 0xED, 0xED, 0xED, 0xED, 0xED,
            0xED, 0xED, 0xED, 0xED, 0xED, 0xED, 0xED, 0x20, 0x51, 0x74, 0x20, 0x67, 0x69, 0x76, 0x65, 0x73,
            0x20, 0x69, 0xBC, 0xBC, 0xBC, 0xBC,
        };
        fuzz_body.assign(reinterpret_cast<const char*>(body), sizeof body);
        ASSERT_EQ(fuzz_body.size(), 262u);
    }
    std::vector<std::string> data = {
        std::string(4, 'q'),
        std::string("abcd") + "xxxx",
        std::string(100, 'a') + std::string(4, 'b'),   // a run with a count before the last run
        fuzz_body,
    };
    for (const auto& d : data) {
        for (int block : {1, 9}) {
            std::string packed = bz_compress(d, block);
            ASSERT_EQ(bz_decompress(packed), d) << d.size() << " " << block;
            Bzip2Decoder dec;
            dec.reset();
            std::string out(d.size(), '\0');
            size_t pos = 0;
            const uint8_t* p = reinterpret_cast<const uint8_t*>(packed.data());
            const uint8_t* end = p + packed.size();
            auto st = dec.decode(p, end, true, reinterpret_cast<uint8_t*>(out.data()), pos, out.size());
            EXPECT_EQ(pos, d.size()) << d.size() << " " << block;
            EXPECT_TRUE(out == d) << d.size() << " " << block;
            // the data complete and the stream read to its end: done, not need_room
            EXPECT_EQ(int(st), int(Bzip2Status::done)) << d.size() << " " << block;
            // asked again with no room, the same answer
            st = dec.decode(p, end, true, reinterpret_cast<uint8_t*>(out.data()), pos, pos);
            EXPECT_EQ(int(st), int(Bzip2Status::done)) << d.size() << " " << block;
            EXPECT_EQ(p, end) << d.size() << " " << block;
        }
    }
    // a run that the buffer's end cuts at its fourth byte, with a count of
    // 0 and of 3 after it: need_room when data follows, then the rest
    for (std::string d : {std::string("xxxx") + "abc", std::string(7, 'x')}) {
        std::string packed = bz_compress(d, 9);
        Bzip2Decoder dec;
        dec.reset();
        std::string out(d.size(), '\0');
        size_t pos = 0;
        const uint8_t* p = reinterpret_cast<const uint8_t*>(packed.data());
        const uint8_t* end = p + packed.size();
        auto st = dec.decode(p, end, true, reinterpret_cast<uint8_t*>(out.data()), pos, 4);
        EXPECT_EQ(pos, 4u) << d;
        EXPECT_EQ(int(st), int(Bzip2Status::need_room)) << d;
        st = dec.decode(p, end, true, reinterpret_cast<uint8_t*>(out.data()), pos, out.size());
        EXPECT_EQ(pos, d.size()) << d;
        EXPECT_EQ(int(st), int(Bzip2Status::done)) << d;
        EXPECT_TRUE(out == d) << d;
    }
}

namespace {
    // libbz2's reading of streams one after another, as bunzip2 reads a
    // file: each stream from its magic to its end; nullopt where a stream
    // is cut or what follows one is not another
    std::optional<std::string> bz_decompress_all(const std::string& in) {
        std::string out, buf(1 << 16, 0);
        size_t at = 0;
        while (at < in.size()) {
            bz_stream s{};
            BZ2_bzDecompressInit(&s, 0, 0);
            s.next_in = const_cast<char*>(in.data() + at);
            s.avail_in = unsigned(in.size() - at);
            int r;
            for (;;) {
                s.next_out = buf.data();
                s.avail_out = unsigned(buf.size());
                r = BZ2_bzDecompress(&s);
                out.append(buf.data(), buf.size() - s.avail_out);
                if (r != BZ_OK || (s.avail_in == 0 && s.avail_out != 0)) {
                    break;   // the end, an error, or more input wanted where there is none
                }
            }
            at = in.size() - s.avail_in;
            BZ2_bzDecompressEnd(&s);
            if (r != BZ_STREAM_END) {
                return std::nullopt;
            }
        }
        return out;
    }
}

// flush() ends a bzip2 stream (bzip2.h: "decodable at once"), so the bytes
// of a writer up to a flush are whole streams: cut there they read, to the
// module, to libbz2 and to bzip2(1), as the data written before that
// flush, and a writer whose output failed after a flush leaves that much
// readable. A cut anywhere else is unexpected_end, refused by both
// references. The data is never all of what was written: the stream the
// failure cut has no end of stream, and the close gives the first error.
// About 20 runs of bzip2(1)
TEST(Bzip2_Tests, APrefixEndingAtAFlushIsTheStreamsBeforeIt) {
    const std::string plain = runs() + mixed_inputs()[1].second + all_bytes() + runs();
    const size_t first = 60000, second = 210000;
    ASSERT_GT(plain.size(), second + 1000);
    std::vector<size_t> flushes;   // the bytes out after each flush
    auto write = [&](const sgcl::io::writer& out, const sgcl::io::buffer* seen) {
        bzip2::writer w(out, {.level = 1});
        (void)w.write(bytes(plain.substr(0, first)));
        (void)w.flush();
        if (seen) {
            flushes.push_back(seen->size());
        }
        (void)w.write(bytes(plain.substr(first, second - first)));
        (void)w.flush();
        if (seen) {
            flushes.push_back(seen->size());
        }
        (void)w.write(bytes(plain.substr(second)));
        return w;
    };
    sgcl::io::buffer sink;
    bzip2::writer done = write(sink, &sink);
    ASSERT_TRUE(done.close());
    const std::string whole = contents_of(sink);
    ASSERT_EQ(flushes.size(), 2u);
    const size_t data_at[] = {first, second, plain.size()};
    const size_t ends[] = {flushes[0], flushes[1], whole.size()};
    std::vector<size_t> cuts = {1, 3, 4, 10};
    for (size_t e : ends) {
        for (size_t d : {size_t(0), size_t(1), size_t(4), size_t(10)}) {
            cuts.push_back(e - d);
            cuts.push_back(e + d);
        }
    }
    for (size_t n = 0; n < whole.size(); n += whole.size() / 41 + 1) {
        cuts.push_back(n);
    }
    const bool tool = tool_available("bzip2 --help");
    int capped = 0;
    for (size_t n : cuts) {
        if (n == 0 || n > whole.size()) {
            continue;
        }
        const std::string prefix = whole.substr(0, n);
        auto ours = bzip2::decompress(bytes(prefix));
        auto theirs = bz_decompress_all(prefix);
        const auto e = std::find(std::begin(ends), std::end(ends), n);
        if (e != std::end(ends)) {
            const std::string want = plain.substr(0, data_at[e - std::begin(ends)]);
            ASSERT_TRUE(ours) << n << ": " << ours.error().message();
            EXPECT_EQ(text(*ours), want) << n;
            EXPECT_EQ(theirs.value_or("refused"), want) << n;
            if (tool) {
                const capped_run r = run_capped("bzip2 -dc '" + oracle_input("bzip2_prefix.bz2", prefix) + "'");
                capped += r.capped ? 1 : 0;
                EXPECT_EQ(r.status, 0) << n;
                EXPECT_EQ(r.out, want) << n;
            }
        } else {
            ASSERT_FALSE(ours) << n;
            EXPECT_EQ(ours.error().code(), compress::errc::unexpected_end) << n << ": " << ours.error().message();
            EXPECT_FALSE(theirs) << n;
            if (tool && n % 5 == 0) {
                const capped_run r = run_capped("bzip2 -dc '" + oracle_input("bzip2_prefix.bz2", prefix) + "'");
                capped += r.capped ? 1 : 0;
                EXPECT_NE(r.status, 0) << n;
            }
        }
    }
    // a writer whose output fails after the first flush, after the second,
    // and inside the last stream
    for (size_t room : {flushes[0] + 10, flushes[1], whole.size() - 1}) {
        sgcl::tracked_ptr<keeping_failing_after> out = make_tracked<keeping_failing_after>(room);
        bzip2::writer w = write(out, nullptr);
        auto c = w.close();
        ASSERT_FALSE(c) << room;
        EXPECT_TRUE(is_eio(c.error()));
        EXPECT_EQ(out->calls_after, 0);
        EXPECT_EQ(out->kept, whole.substr(0, out->kept.size()));
        auto ours = bzip2::decompress(bytes(out->kept));
        const bool at_a_flush = out->kept.size() == flushes[0] || out->kept.size() == flushes[1];
        EXPECT_EQ(bool(ours), at_a_flush) << out->kept.size();
        if (ours) {
            EXPECT_LT(ours->size(), plain.size());
            EXPECT_EQ(text(*ours), plain.substr(0, ours->size()));
        }
        EXPECT_EQ(bz_decompress_all(out->kept).has_value(), at_a_flush);
    }
    EXPECT_EQ(capped, 0);
    if (!tool) {
        GTEST_SKIP() << "libbz2 and the module run; bzip2(1) not on this machine";
    }
}
