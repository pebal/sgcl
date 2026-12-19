//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Snappy: blocks and framed streams written by hand from the specification
// (every kind of element and chunk), both ways through ourselves over the
// corpus, every kind of damage, the limits, the streams in pieces and in a
// task. No reference library to link is on this machine (no Homebrew
// snappy, none in Go's standard library): the vectors are the format's own
// rules, and the one reference there is, the Go package
// github.com/klauspost/compress/snappy of the module cache, is run by a
// program of the test's own (KlauspostReadsOursAndWeReadItsOwn), skipped
// with a count where it is absent; what a prefix cut at a chunk reads as.
#include <tests/compress/common.h>

#include <optional>

using namespace compress_test;

namespace {
    using sgcl::byte;
    namespace io = sgcl::io;
    using snappy = compress::snappy;

    std::string contents(const io::buffer& b) {
        auto d = b.data();
        return std::string(reinterpret_cast<const char*>(d.data()), d.size());
    }

    std::string prose(size_t n, unsigned seed = 1) {
        std::mt19937 rng(seed);
        static const char* words[] = {"snappy ", "chunk ", "copy ", "of ", "a ", "literal ", "offset\n", "tag "};
        std::string s;
        while (s.size() < n) {
            s += words[rng() % 8];
        }
        s.resize(n);
        return s;
    }

    // The masked CRC-32C as framing_format.txt defines it
    uint32_t masked(const std::string& data) {
        uint32_t c = sgcl::hash::crc32c::of(bytes(data));
        return ((c >> 15) | (c << 17)) + 0xa282ead8u;
    }

    std::string le(uint32_t v, int n) {
        std::string s;
        for (int i = 0; i < n; ++i) {
            s += char(uint8_t(v >> (8 * i)));
        }
        return s;
    }

    const std::string identifier("\xff\x06\x00\x00sNaPpY", 10);

    std::string chunk(uint8_t type, const std::string& body) {
        return std::string(1, char(type)) + le(uint32_t(body.size()), 3) + body;
    }

    std::string block_text(const std::string& block, size_t limit = SIZE_MAX) {
        auto r = snappy::decompress_block(bytes(block), compress::limits{.max_size = limit});
        return r ? text(*r) : "error: " + std::string(r.error().message().as_string_view());
    }
}

// Every kind of element written by hand: literals of every length form,
// copies with offsets of one, two and four bytes, overlapping copies
TEST(Snappy_Tests, BlocksByHand) {
    EXPECT_EQ(block_text(std::string("\x00", 1)), "");
    EXPECT_EQ(block_text(std::string("\x04\x0c" "abcd", 6)), "abcd");
    // a 1-byte offset copy of 8 from 4 back: tag 1 | (8-4)<<2, offset 4
    EXPECT_EQ(block_text(std::string("\x0c\x0c" "abcd\x11\x04", 8)), "abcdabcdabcd");
    // a 2-byte offset copy of 6 from 4 back: tag (6-1)<<2 | 2
    EXPECT_EQ(block_text(std::string("\x0a\x0c" "abcd\x16\x04\x00", 9)), "abcdabcdab");
    // a 4-byte offset copy of 2 from 3 back
    EXPECT_EQ(block_text(std::string("\x05\x08" "xyz\x07\x03\x00\x00\x00", 10)), "xyzxy");
    // an offset of 1: a run
    EXPECT_EQ(block_text(std::string("\x07\x00" "a\x16\x01\x00", 6)), "aaaaaaa");
    // literals of 60 (tag 59<<2), 61 (one length byte, tag 60<<2), 300 (two bytes, tag 61<<2)
    for (size_t n : {60, 61, 256, 257, 300, 70000}) {
        std::string lit(n, 'q');
        std::string b;
        uint64_t v = n;
        while (v >= 0x80) {
            b += char(uint8_t(v | 0x80));
            v >>= 7;
        }
        b += char(uint8_t(v));
        size_t m = n - 1;
        if (m < 60) {
            b += char(uint8_t(m << 2));
        } else {
            int k = m < 256 ? 1 : m < 65536 ? 2 : 3;
            b += char(uint8_t((59 + k) << 2));
            b += le(uint32_t(m), k);
        }
        EXPECT_EQ(block_text(b + lit), lit) << n;
    }
    // what we write for those, and the length read from the head
    auto b = snappy::compress_block("abcdabcdabcdabcdabcdabcd");
    EXPECT_EQ(*snappy::decompressed_size(b), 24u);
    EXPECT_EQ(text(*snappy::decompress_block(b)), "abcdabcdabcdabcdabcdabcd");
    EXPECT_LT(b.size(), 24u);
}

// A framed stream written by hand: the identifier, an uncompressed chunk,
// a compressed one, padding and a skippable chunk, the identifier again
TEST(Snappy_Tests, FramesByHand) {
    const std::string hello = "hello";
    std::string s = identifier + chunk(0x01, le(masked(hello), 4) + hello);
    auto r = snappy::decompress(bytes(s));
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(text(*r), "hello");
    const std::string body = text(snappy::compress_block(", world"));
    s += chunk(0x00, le(masked(", world"), 4) + body);
    s += chunk(0xfe, std::string(7, '\0'));
    s += chunk(0x80, "anything");
    s += identifier + chunk(0x01, le(masked("!"), 4) + "!");
    r = snappy::decompress(bytes(s));
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(text(*r), "hello, world!");
    snappy::reader rd(dribble{s, 3});
    auto all = rd.read_all();
    ASSERT_TRUE(all) << all.error().message();
    EXPECT_EQ(text(*all), "hello, world!");
    // ours begins with the identifier and checks the same way
    auto ours = text(snappy::compress("hello"));
    EXPECT_EQ(ours.substr(0, 10), identifier);
    EXPECT_EQ(ours, identifier + chunk(0x01, le(masked(hello), 4) + hello));   // five bytes go uncompressed
    // just the identifier: a stream of no data
    EXPECT_EQ(snappy::decompress(bytes(identifier))->size(), 0u);
}

TEST(Snappy_Tests, RoundTripsOverTheCorpus) {
    auto corp = corpus();
    corp.push_back({"prose", prose(500000)});
    for (auto& [name, plain] : corp) {
        SCOPED_TRACE(name);
        auto b = snappy::compress_block(bytes(plain));
        EXPECT_LE(b.size(), 32 + plain.size() + plain.size() / 6);
        EXPECT_EQ(*snappy::decompressed_size(b), plain.size());
        auto d = snappy::decompress_block(b);
        ASSERT_TRUE(d) << d.error().message();
        ASSERT_EQ(text(*d), plain);
        auto f = snappy::compress(bytes(plain));
        auto e = snappy::decompress(f);
        ASSERT_TRUE(e) << e.error().message();
        ASSERT_EQ(text(*e), plain);
        snappy::reader r(dribble{text(f), 1000});
        auto all = r.read_all();
        ASSERT_TRUE(all) << all.error().message();
        EXPECT_EQ(text(*all), plain);
    }
    // text compresses, random bytes go as they are (the framing stores them)
    auto t = prose(100000);
    EXPECT_LT(snappy::compress(bytes(t)).size(), t.size() / 2);
}

// Damage: elements cut short, copies before the start, lengths that differ,
// checksums, chunk types, the identifier; every prefix ends early, cleanly
TEST(Snappy_Tests, DamageIsFound) {
    auto code = [](const std::string& s) {
        auto r = snappy::decompress_block(bytes(s));
        return r ? compress::errc{} : r.error().code();
    };
    EXPECT_EQ(code(""), compress::errc::unexpected_end);
    EXPECT_EQ(code(std::string("\x80", 1)), compress::errc::unexpected_end);
    EXPECT_EQ(code(std::string("\xff\xff\xff\xff\xff\x01", 6)), compress::errc::corrupt);   // a varint past five bytes
    EXPECT_EQ(code(std::string("\xff\xff\xff\xff\x7f", 5)), compress::errc::corrupt);       // past 2^32
    EXPECT_EQ(code(std::string("\x04\x0c" "ab", 4)), compress::errc::unexpected_end);       // a literal cut
    EXPECT_EQ(code(std::string("\x05\x0c" "abcd", 6)), compress::errc::corrupt);            // less data than said
    EXPECT_EQ(code(std::string("\x03\x0c" "abcd", 6)), compress::errc::corrupt);            // more data than said
    EXPECT_EQ(code(std::string("\x08\x0c" "abcd\x01\x00", 8)), compress::errc::corrupt);    // offset 0
    EXPECT_EQ(code(std::string("\x08\x0c" "abcd\x01\x05", 8)), compress::errc::corrupt);    // before the start
    EXPECT_EQ(code(std::string("\x08\x0c" "abcd\x01", 7)), compress::errc::unexpected_end); // the offset cut
    EXPECT_EQ(code(std::string("\x08\x0c" "abcd\x0e\x04", 8)), compress::errc::unexpected_end);
    EXPECT_EQ(code(std::string("\x08\x0c" "abcd\x0f\x04\x00\x00", 10)), compress::errc::unexpected_end);
    auto fcode = [](const std::string& s) {
        auto r = snappy::decompress(bytes(s));
        return r ? compress::errc{} : r.error().code();
    };
    const std::string hello = "hello";
    const std::string good = identifier + chunk(0x01, le(masked(hello), 4) + hello);
    EXPECT_EQ(fcode(""), compress::errc::unexpected_end);
    EXPECT_EQ(fcode(chunk(0x01, le(masked(hello), 4) + hello)), compress::errc::invalid_header);   // no identifier
    EXPECT_EQ(fcode(std::string("\xff\x06\x00\x00sNaPpX", 10)), compress::errc::invalid_header);
    EXPECT_EQ(fcode(std::string("\xff\x05\x00\x00sNaPp", 9)), compress::errc::invalid_header);
    EXPECT_EQ(fcode(identifier + chunk(0x01, le(masked(hello) ^ 1, 4) + hello)), compress::errc::checksum);
    EXPECT_EQ(fcode(identifier + chunk(0x02, "x")), compress::errc::corrupt);    // reserved, not skippable
    EXPECT_EQ(fcode(identifier + chunk(0x7f, "x")), compress::errc::corrupt);
    EXPECT_EQ(fcode(identifier + chunk(0x01, "abc")), compress::errc::corrupt);   // no room for the checksum
    std::string big(65537, 'z');
    EXPECT_EQ(fcode(identifier + chunk(0x01, le(masked(big), 4) + big)), compress::errc::corrupt);
    auto big_block = text(snappy::compress_block(bytes(big)));
    EXPECT_EQ(fcode(identifier + chunk(0x00, le(masked(big), 4) + big_block)), compress::errc::corrupt);
    // a compressed chunk whose block is damaged
    auto body = text(snappy::compress_block(", world"));
    body[1] = char(0xfc);   // the first tag: a literal longer than the chunk
    EXPECT_EQ(fcode(identifier + chunk(0x00, le(masked(", world"), 4) + body)), compress::errc::corrupt);
    // after a good stream, bytes that are no chunk
    EXPECT_EQ(fcode(good + "\x01"), compress::errc::unexpected_end);
    // every prefix of a stream ends early, never anything else
    const std::string plain = prose(200000, 2);
    const std::string f = text(snappy::compress(bytes(plain)));
    for (size_t n = 1; n < f.size(); n += (n < 64 ? 1 : 1009)) {
        if (n == 10) {
            continue;   // the identifier alone is a whole stream
        }
        bool at_chunk = false;
        for (size_t at = 10; at < f.size(); at += 4 + (uint8_t(f[at + 1]) | uint8_t(f[at + 2]) << 8 | uint8_t(f[at + 3]) << 16)) {
            at_chunk = at_chunk || at == n;
        }
        auto r = snappy::decompress(bytes(f.substr(0, n)));
        if (at_chunk) {
            EXPECT_TRUE(r) << n;   // the stream ends between two chunks: what is there is whole
            continue;
        }
        ASSERT_FALSE(r) << n;
        EXPECT_EQ(r.error().code(), compress::errc::unexpected_end) << n;
        snappy::reader rd(dribble{f.substr(0, n), 4096});
        EXPECT_FALSE(rd.read_all()) << n;
        EXPECT_EQ(rd.last_error()->code(), compress::errc::unexpected_end) << n;
    }
}

// The two forms read a first chunk that is not the stream identifier in
// different orders, as their pages say: the framing format's chunk is a type
// byte, a length of three bytes (little-endian) and the body. 00 10 00 00
// 61 62 is a compressed chunk of 16 bytes of which 2 are there: decompress
// takes a chunk whole before it looks at its kind (unexpected_end), the
// reader looks at the kind at the chunk's header (invalid_header). Whole,
// 00 02 00 00 61 62, it is invalid_header to both; its header cut, 00 10 00,
// unexpected_end to both
TEST(Snappy_Tests, AFirstChunkOfAnotherKindByEachForm) {
    auto by_memory = [](const std::string& s) {
        auto r = snappy::decompress(bytes(s));
        return r ? compress::errc{} : r.error().code();
    };
    auto by_reader = [](const std::string& s) {
        snappy::reader rd(dribble{s, 4096});
        auto r = rd.read_all();
        return r ? compress::errc{} : rd.last_error()->code();
    };
    const std::string cut("\x00\x10\x00\x00" "ab", 6);
    EXPECT_EQ(by_memory(cut), compress::errc::unexpected_end);
    EXPECT_EQ(by_reader(cut), compress::errc::invalid_header);
    const std::string whole("\x00\x02\x00\x00" "ab", 6);
    EXPECT_EQ(by_memory(whole), compress::errc::invalid_header);
    EXPECT_EQ(by_reader(whole), compress::errc::invalid_header);
    const std::string header_cut("\x00\x10\x00", 3);
    EXPECT_EQ(by_memory(header_cut), compress::errc::unexpected_end);
    EXPECT_EQ(by_reader(header_cut), compress::errc::unexpected_end);
}

TEST(Snappy_Tests, TheLimits) {
    const std::string plain = prose(300000, 3);
    auto b = snappy::compress_block(bytes(plain));
    EXPECT_TRUE(snappy::decompress_block(b, compress::limits{.max_size = plain.size()}));
    EXPECT_EQ(snappy::decompress_block(b, compress::limits{.max_size = plain.size() - 1}).error().code(), compress::errc::too_large);
    // a head that says 4 GB is refused before anything is made
    EXPECT_EQ(snappy::decompress_block(bytes(std::string("\xff\xff\xff\xff\x0f", 5))).error().code(), compress::errc::too_large);
    auto f = snappy::compress(bytes(plain));
    EXPECT_TRUE(snappy::decompress(f, compress::limits{.max_size = plain.size()}));
    EXPECT_EQ(snappy::decompress(f, compress::limits{.max_size = plain.size() - 1}).error().code(), compress::errc::too_large);
    EXPECT_TRUE(snappy::decompress(snappy::compress(""), compress::limits{.max_size = 0}));
    EXPECT_EQ(snappy::decompress(snappy::compress("x"), compress::limits{.max_size = 0}).error().code(), compress::errc::too_large);
    EXPECT_EQ(snappy::decompressed_size(bytes(std::string())).error().code(), compress::errc::unexpected_end);
}

TEST(Snappy_Tests, StreamsInPiecesAndFlushes) {
    const std::string plain = prose(400000, 4);
    io::buffer sink;
    snappy::writer w(sink);
    std::mt19937 rng(4);
    size_t at = 0;
    while (at < plain.size()) {
        size_t k = std::min<size_t>(rng() % 90000, plain.size() - at);
        ASSERT_TRUE(w.write(bytes(plain.substr(at, k))));
        at += k;
        if (rng() % 3 == 0) {
            ASSERT_TRUE(w.flush());
            auto now = snappy::decompress(bytes(contents(sink)));
            ASSERT_TRUE(now) << now.error().message();
            EXPECT_EQ(text(*now), plain.substr(0, at));
        }
    }
    ASSERT_TRUE(w.close());
    auto all = snappy::decompress(bytes(contents(sink)));
    ASSERT_TRUE(all);
    EXPECT_EQ(text(*all), plain);
}

TEST(Snappy_Tests, TheAsyncForms) {
    const std::string plain = prose(300000, 5);
    auto task = sgcl::async::spawn([](std::string t) -> sgcl::async::task<std::string> {
        io::buffer sink;
        snappy::writer w(sink);
        for (size_t i = 0; i < t.size(); i += 70000) {
            if (!co_await w.async_write(bytes(t.substr(i, 70000)))) {
                co_return "write failed";
            }
        }
        if (!co_await w.async_flush() || !co_await w.async_close()) {
            co_return "close failed";
        }
        snappy::reader r(dribble{contents(sink), 1000});
        auto all = co_await r.async_read_all();
        co_return all ? text(*all) : std::string("read failed");
    }(plain));
    EXPECT_EQ(task.wait(), plain);
    sgcl::async::scheduler::stop();
}

namespace {
    // The one reference of Snappy on this machine: the Go package
    // github.com/klauspost/compress/snappy of the module cache (v1.17.11),
    // run and never read (RULES section 7), through a program of this
    // file's own text that the test builds. Its modes: dframe and dblock
    // read the framing and the block format, eframe and eblock write them;
    // the input is the file named second, the result standard output; a
    // refusal is "ERROR <what>" on standard error and status 1
    const char* const KlauspostSource = R"GO(package main

import (
	"bytes"
	"fmt"
	"io"
	"os"

	"github.com/klauspost/compress/snappy"
)

func main() {
	in, err := os.ReadFile(os.Args[2])
	if err != nil {
		fail(err)
	}
	var out []byte
	switch os.Args[1] {
	case "dframe":
		out, err = io.ReadAll(snappy.NewReader(bytes.NewReader(in)))
	case "dblock":
		out, err = snappy.Decode(nil, in)
	case "eframe":
		var b bytes.Buffer
		w := snappy.NewBufferedWriter(&b)
		if _, err = w.Write(in); err == nil {
			err = w.Close()
		}
		out = b.Bytes()
	case "eblock":
		out = snappy.Encode(nil, in)
	default:
		err = fmt.Errorf("unknown mode %s", os.Args[1])
	}
	if err != nil {
		fail(err)
	}
	os.Stdout.Write(out)
}

func fail(err error) {
	fmt.Fprintln(os.Stderr, "ERROR", err)
	os.Exit(1)
}
)GO";

    const go_built& klauspost() {
        static const go_built b = build_go_program("snappy_oracle", KlauspostSource, "github.com/klauspost/compress v1.17.11");
        return b;
    }

    // What the reference made of `in`, nullopt when it refused it; `capped`
    // counts the queries its time cap ended
    std::optional<std::string> klauspost_run(const std::string& mode, const std::string& in, int& capped) {
        const capped_run r = run_capped("'" + klauspost().path + "' " + mode + " '" + oracle_input("snappy_oracle_in", in) + "'");
        capped += r.capped ? 1 : 0;
        return r.status == 0 ? std::optional<std::string>(r.out) : std::nullopt;
    }

    std::string shown(const std::optional<std::string>& r) {
        return r ? std::to_string(r->size()) + " bytes" : std::string("refused");
    }

    // The chunks of a framed stream, by framing_format.txt: where each one
    // ends and how many bytes of data the stream holds up to there (a
    // stored chunk's length less its checksum; a compressed one's, the
    // varint at the head of its block)
    struct ChunkEnd {
        size_t at;
        size_t data;
    };

    std::vector<ChunkEnd> chunk_ends(const std::string& framed) {
        std::vector<ChunkEnd> ends;
        size_t at = 0, data = 0;
        while (at + 4 <= framed.size()) {
            const uint8_t type = uint8_t(framed[at]);
            const size_t length = size_t(uint8_t(framed[at + 1])) | size_t(uint8_t(framed[at + 2])) << 8 | size_t(uint8_t(framed[at + 3])) << 16;
            if (type == 0x01) {
                data += length - 4;
            } else if (type == 0x00) {
                uint64_t v = 0;
                for (size_t i = at + 8, shift = 0;; ++i, shift += 7) {
                    v |= uint64_t(uint8_t(framed[i]) & 0x7f) << shift;
                    if (!(uint8_t(framed[i]) & 0x80)) {
                        break;
                    }
                }
                data += size_t(v);
            }
            at += 4 + length;
            ends.push_back({at, data});
        }
        return ends;
    }

    std::string noise(size_t n, unsigned seed) {
        std::mt19937 rng(seed);
        std::string s(n, '\0');
        for (auto& c : s) {
            c = char(rng());
        }
        return s;
    }
}

// The reference reads what the module writes, in both formats and through
// the writer flushed now and then, and the module reads what the reference
// writes: the corpus, the large inputs of noise next to text, 400 KB of
// prose; but for no data, which the reference writes as no bytes at all
// and the module asks its identifier of. About 130 runs of the reference
TEST(Snappy_Tests, KlauspostReadsOursAndWeReadItsOwn) {
    auto inputs = corpus();
    for (auto& m : mixed_inputs()) {
        inputs.push_back(m);
    }
    inputs.push_back({"prose 400000", prose(400000, 9)});
    if (klauspost().path.empty()) {
        GTEST_SKIP() << inputs.size() << " inputs not read by a reference: github.com/klauspost/compress v1.17.11 or Go not on this machine (" << klauspost().why << ")";
    }
    int capped = 0;
    for (auto& [name, plain] : inputs) {
        SCOPED_TRACE(name);
        EXPECT_EQ(klauspost_run("dframe", text(snappy::compress(bytes(plain))), capped).value_or("refused"), plain);
        EXPECT_EQ(klauspost_run("dblock", text(snappy::compress_block(bytes(plain))), capped).value_or("refused"), plain);
        io::buffer sink;
        snappy::writer w(sink);
        for (size_t at = 0, i = 0; at < plain.size(); at += 30000, ++i) {
            ASSERT_TRUE(w.write(bytes(plain.substr(at, 30000))));
            if (i % 3 == 1) {
                ASSERT_TRUE(w.flush());
            }
        }
        ASSERT_TRUE(w.close());
        EXPECT_EQ(klauspost_run("dframe", contents(sink), capped).value_or("refused"), plain);
        auto framed = klauspost_run("eframe", plain, capped);
        ASSERT_TRUE(framed);
        auto ours = snappy::decompress(bytes(*framed));
        if (plain.empty()) {
            // the reference writes nothing for no data, not even the identifier,
            // which the module asks for: no data is a stream that ends before
            // its identifier (the deliberate difference below)
            EXPECT_EQ(framed->size(), 0u);
            ASSERT_FALSE(ours);
            EXPECT_EQ(ours.error().code(), compress::errc::unexpected_end);
            continue;
        }
        ASSERT_TRUE(ours) << ours.error().message();
        EXPECT_EQ(text(*ours), plain);
        auto block = klauspost_run("eblock", plain, capped);
        ASSERT_TRUE(block);
        auto from_block = snappy::decompress_block(bytes(*block));
        ASSERT_TRUE(from_block) << from_block.error().message();
        EXPECT_EQ(text(*from_block), plain);
    }
    EXPECT_EQ(capped, 0);
}

// The framing format has no end mark (framing_format.txt): a stream cut at
// the end of a chunk is a whole stream of less data, to the module and to
// the reference alike, and so is what a writer whose output failed leaves
// where the failure fell between two chunks; a cut anywhere else is
// unexpected_end, refused by the reference too. A writer's first error is
// still its close's, so the program that checks the close knows. One
// difference, deliberate: no bytes at all are an empty stream to the
// reference, which a stream without its identifier is not to the module
// (no bytes are data that ends before the identifier: unexpected_end; a
// stream that starts with another chunk is invalid_header, snappy's
// page). The block format
// carries its length, so every prefix of a block is refused by both.
// About 60 runs of the reference
TEST(Snappy_Tests, APrefixEndingAtAChunkIsAShorterStream) {
    const std::string plain = prose(150000, 6) + noise(70000, 6) + prose(50000, 7);
    auto write = [&](const io::writer& out) {
        snappy::writer w(out);
        (void)w.write(bytes(plain.substr(0, 30000)));
        (void)w.flush();
        (void)w.write(bytes(plain.substr(30000, 120000)));
        (void)w.flush();
        (void)w.write(bytes(plain.substr(150000)));
        return w;
    };
    io::buffer sink;
    snappy::writer whole_writer = write(sink);
    ASSERT_TRUE(whole_writer.close());
    const std::string whole = contents(sink);
    const std::vector<ChunkEnd> ends = chunk_ends(whole);
    ASSERT_GE(ends.size(), 6u);
    ASSERT_EQ(ends.front().at, 10u);   // the identifier
    ASSERT_EQ(ends.back().at, whole.size());
    ASSERT_EQ(ends.back().data, plain.size());
    const bool reference = !klauspost().path.empty();
    int capped = 0;
    for (size_t k = 0; k < ends.size(); ++k) {
        const std::string at_end = whole.substr(0, ends[k].at);
        auto ours = snappy::decompress(bytes(at_end));
        ASSERT_TRUE(ours) << ends[k].at << ": " << ours.error().message();
        EXPECT_EQ(text(*ours), plain.substr(0, ends[k].data)) << ends[k].at;
        if (reference) {
            EXPECT_EQ(klauspost_run("dframe", at_end, capped).value_or("refused"), plain.substr(0, ends[k].data)) << ends[k].at;
        }
        if (k + 1 == ends.size()) {
            break;
        }
        const size_t a = ends[k].at, b = ends[k + 1].at;
        for (size_t cut : {a + 1, a + 4, a + 8, (a + b) / 2, b - 1}) {
            if (cut <= a || cut >= b) {
                continue;
            }
            auto r = snappy::decompress(bytes(whole.substr(0, cut)));
            ASSERT_FALSE(r) << cut;
            EXPECT_EQ(r.error().code(), compress::errc::unexpected_end) << cut << ": " << r.error().message();
            if (reference) {
                EXPECT_EQ(shown(klauspost_run("dframe", whole.substr(0, cut), capped)), "refused") << cut;
            }
        }
    }
    for (size_t cut = 0; cut < 10; ++cut) {
        EXPECT_FALSE(snappy::decompress(bytes(whole.substr(0, cut)))) << cut;
        if (reference) {
            EXPECT_EQ(shown(klauspost_run("dframe", whole.substr(0, cut), capped)), cut == 0 ? "0 bytes" : "refused") << cut;
        }
    }
    // a writer whose output fails, at a room at a chunk's end and at rooms
    // past one: the sink takes whole writes and the writer writes whole
    // chunks, so what it leaves ends at a chunk's end each time, a shorter
    // stream to both readers (a cut inside a chunk is the loop above's)
    for (size_t room : {ends[2].at, ends[2].at + 3, ends[4].at + 100}) {
        sgcl::tracked_ptr<keeping_failing_after> out = make_tracked<keeping_failing_after>(room);
        snappy::writer w = write(out);
        auto c = w.close();
        ASSERT_FALSE(c) << room;
        EXPECT_TRUE(is_eio(c.error()));
        EXPECT_EQ(out->calls_after, 0);
        EXPECT_EQ(out->kept, whole.substr(0, out->kept.size()));
        auto ours = snappy::decompress(bytes(out->kept));
        const bool at_a_chunk = std::any_of(ends.begin(), ends.end(), [&](const ChunkEnd& e) { return e.at == out->kept.size(); });
        EXPECT_TRUE(at_a_chunk) << out->kept.size();
        ASSERT_TRUE(ours) << out->kept.size() << ": " << ours.error().message();
        EXPECT_LT(ours->size(), plain.size());
        EXPECT_EQ(text(*ours), plain.substr(0, ours->size()));
        if (reference) {
            EXPECT_EQ(shown(klauspost_run("dframe", out->kept, capped)), std::to_string(ours->size()) + " bytes") << room;
        }
    }
    // the block format: every prefix refused
    const std::string block = text(snappy::compress_block(bytes(plain)));
    for (size_t cut = 0; cut < block.size(); cut += block.size() / 23 + 1) {
        EXPECT_FALSE(snappy::decompress_block(bytes(block.substr(0, cut)))) << cut;
        if (reference) {
            EXPECT_EQ(shown(klauspost_run("dblock", block.substr(0, cut), capped)), "refused") << cut;
        }
    }
    EXPECT_EQ(capped, 0);
    if (!reference) {
        GTEST_SKIP() << "the module's half run; the reference's not: github.com/klauspost/compress v1.17.11 or Go not on this machine (" << klauspost().why << ")";
    }
}
