//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// LZW: Go's compress/lzw as the oracle. The files in
// ~/Programming/oracles/go-compress/lzw are inputs of each literal width
// and what Go's writer makes of them in both bit orders (made by the
// program in ~/Programming/oracles/go-compress/lzw-oracle): we decompress
// them and make the same bytes, so Go decompresses what we make; and Go's
// reader itself, run by the test, over what a cut or failed writer leaves.
#include <tests/compress/common.h>

#include <optional>
#include <stdexcept>

using namespace compress_test;
using compress::lzw;

namespace {
    const char* const Names[] = {"empty", "one", "e", "gettysburg", "random", "run", "sawtooth", "long", "small"};

    std::string order_name(lzw::order o) {
        return o == lzw::order::lsb ? "lsb" : "msb";
    }

    // Codes packed as a stream of the format: the widths as a decoder
    // reads them, for streams no compressor makes
    struct packer {
        lzw::order o;
        int literal_width;
        uint32_t width = 0, next = 0, bits = 0, count = 0;
        bool previous = false;
        std::string out;

        packer(lzw::order o, int lw) : o(o), literal_width(lw) {
            start_over();
        }

        void start_over() {
            width = uint32_t(literal_width) + 1;
            next = (1u << literal_width) + 2;
            previous = false;
        }

        void put(uint32_t code) {
            if (o == lzw::order::msb) {
                bits = bits << width | code;
                count += width;
                while (count >= 8) {
                    count -= 8;
                    out += char(bits >> count);
                }
            } else {
                bits |= code << count;
                count += width;
                while (count >= 8) {
                    out += char(bits);
                    bits >>= 8;
                    count -= 8;
                }
            }
        }

        // a code, and what the decoder does after it
        void code(uint32_t c) {
            put(c);
            if (c == (1u << literal_width)) {
                start_over();
                return;
            }
            if (previous) {
                ++next;
                if (next == (1u << width) && width < 12) {
                    ++width;
                }
            }
            previous = true;
        }

        std::string end() {
            put((1u << literal_width) + 1);
            if (count) {
                out += o == lzw::order::msb ? char(bits << (8 - count)) : char(bits);
            }
            return out;
        }
    };
}

// Go's streams decompress to the input, and ours are Go's, byte for byte
TEST(Lzw_Tests, GoBothWaysAtEveryWidthAndOrder) {
    size_t files = 0;
    for (int w = 2; w <= 8; ++w) {
        for (auto name : Names) {
            std::string base = "lzw/lw" + std::to_string(w) + "-" + name;
            std::string in = read_oracle(base + ".in");
            for (auto o : {lzw::order::lsb, lzw::order::msb}) {
                std::string go = read_oracle(base + "." + order_name(o) + ".lzw");
                ASSERT_FALSE(go.empty()) << base;
                auto got = lzw::decompress(bytes(go), o, w);
                ASSERT_TRUE(got) << base << " " << order_name(o) << ": " << got.error().message().as_string_view();
                ASSERT_EQ(text(*got), in) << base << " " << order_name(o);
                auto ours = lzw::compress(bytes(in), o, w);
                ASSERT_EQ(text(ours), go) << base << " " << order_name(o);
                ++files;
            }
        }
    }
    EXPECT_EQ(files, 7u * 9u * 2u);
}

// The writer in pieces of any size, the reader fed a byte, two, three and
// seven at a time
TEST(Lzw_Tests, StreamsInPiecesOfAnySize) {
    for (int w : {2, 5, 8}) {
        for (auto name : {"gettysburg", "small", "long", "empty"}) {
            std::string base = "lzw/lw" + std::to_string(w) + "-" + name;
            std::string in = read_oracle(base + ".in");
            if (in.size() > 100000) {
                in.resize(100000);
            }
            for (auto o : {lzw::order::lsb, lzw::order::msb}) {
                std::string whole = text(lzw::compress(bytes(in), o, w));
                for (size_t step : {size_t(1), size_t(7), size_t(1000), in.size() + 1}) {
                    sgcl::io::buffer sink;
                    lzw::writer wr(sink, o, w);
                    for (size_t i = 0; i < in.size(); i += step) {
                        ASSERT_TRUE(wr.write(bytes(in.substr(i, step))));
                    }
                    ASSERT_TRUE(wr.close());
                    ASSERT_TRUE(wr.close());
                    std::string c(reinterpret_cast<const char*>(sink.data().data()), sink.size());
                    ASSERT_EQ(c, whole) << base << " step " << step;
                }
                for (size_t feed : {size_t(1), size_t(2), size_t(3), size_t(7), size_t(1) << 20}) {
                    lzw::reader r(dribble{whole, feed}, o, w);
                    auto all = r.read_all();
                    ASSERT_TRUE(all) << base << " feed " << feed;
                    ASSERT_EQ(text(*all), in) << base << " feed " << feed;
                }
                // a reader's buffer of one byte, with strings far longer
                lzw::reader r(dribble{whole, 5}, o, w);
                std::string got;
                std::byte one[1];
                for (;;) {
                    auto n = r.read(one);
                    ASSERT_TRUE(n);
                    if (*n == 0) {
                        break;
                    }
                    got += char(one[0]);
                }
                ASSERT_EQ(got, in) << base;
            }
        }
    }
}

// What follows the end code is not read; a stream with no end code, cut
// short, or with a code past the table fails
TEST(Lzw_Tests, TheEndAndCorruptData) {
    std::string in = read_oracle("lzw/lw8-gettysburg.in");
    std::string c = text(lzw::compress(bytes(in), lzw::order::lsb, 8));
    auto after = lzw::decompress(bytes(c + "garbage after the end"), lzw::order::lsb, 8);
    ASSERT_TRUE(after);
    EXPECT_EQ(text(*after), in);
    for (size_t n = 0; n + 1 < c.size(); ++n) {
        auto cut = lzw::decompress(bytes(c.substr(0, n)), lzw::order::lsb, 8);
        ASSERT_FALSE(cut) << n;
        EXPECT_EQ(cut.error().code(), compress::errc::unexpected_end) << n;
    }
    // a code past the table: after a clear, the first code must be a literal
    packer p(lzw::order::lsb, 8);
    p.code(256);
    p.code(258);
    auto past = lzw::decompress(bytes(p.end()), lzw::order::lsb, 8);
    ASSERT_FALSE(past);
    EXPECT_EQ(past.error().code(), compress::errc::corrupt);
    // KwKwK: the code being made, used at once, is the one code past the table allowed
    packer k(lzw::order::msb, 8);
    k.code(256);
    k.code('a');
    k.code(258);   // "aa"
    k.code(260);   // past the table: 259 is next
    auto kwk = lzw::decompress(bytes(k.end()), lzw::order::msb, 8);
    ASSERT_FALSE(kwk);
    packer ok(lzw::order::msb, 8);
    ok.code(256);
    ok.code('a');
    ok.code(258);
    auto good = lzw::decompress(bytes(ok.end()), lzw::order::msb, 8);
    ASSERT_TRUE(good) << good.error().message().as_string_view();
    EXPECT_EQ(text(*good), "aaa");
    // every bit flipped: an error or other bytes, never a crash (ASan)
    std::string small = text(lzw::compress(bytes(std::string("abracadabra abracadabra abracadabra")), lzw::order::lsb, 8));
    for (size_t bit = 0; bit < small.size() * 8; ++bit) {
        auto flipped = small;
        flipped[bit / 8] = char(flipped[bit / 8] ^ (1 << (bit % 8)));
        (void)lzw::decompress(bytes(flipped), lzw::order::lsb, 8);
        lzw::reader r(dribble{flipped, 3}, lzw::order::lsb, 8);
        (void)r.read_all();
    }
    lzw::reader r(dribble{c.substr(0, c.size() / 2), 3}, lzw::order::lsb, 8);
    ASSERT_FALSE(r.read_all());
    ASSERT_TRUE(r.last_error());
    EXPECT_EQ(r.last_error()->code(), compress::errc::unexpected_end);
}

// A table filled to its 4096 codes is read, and codes after it with no
// clear are read against the full table, which gains nothing (the
// deferred clear of GIF encoders, as Go reads it); a clear starts over
TEST(Lzw_Tests, AFullTableStaysFullUntilAClear) {
    for (auto o : {lzw::order::lsb, lzw::order::msb}) {
        for (int w : {2, 8}) {
            uint32_t clear = 1u << w;
            packer full(o, w);
            full.code(clear);
            std::string want;
            // literals only: each code after the first makes one, up to 4095
            uint32_t codes = 4096 - (clear + 2) + 1;
            for (uint32_t i = 0; i < codes; ++i) {
                full.code(i % clear);
                want += char(i % clear);
            }
            ASSERT_EQ(full.next, 4096u);
            packer more = full;
            packer cleared = full;
            auto filled = lzw::decompress(bytes(full.end()), o, w);
            ASSERT_TRUE(filled) << filled.error().message().as_string_view();
            EXPECT_EQ(text(*filled), want);
            more.code(1);
            more.code(clear + 2);   // an entry of the full table: the first string made after the clear
            auto over = lzw::decompress(bytes(more.end()), o, w);
            ASSERT_TRUE(over) << over.error().message().as_string_view();
            EXPECT_EQ(text(*over), want + char(1) + want.substr(0, 2));
            // with a clear between, it goes on
            cleared.code(clear);
            cleared.code(1);
            auto again = lzw::decompress(bytes(cleared.end()), o, w);
            ASSERT_TRUE(again) << again.error().message().as_string_view();
            EXPECT_EQ(text(*again), want + char(1));
        }
    }
}

// Input on which every byte misses the table: the cyclic de Bruijn
// sequence of order 2 over the 256 bytes (every pair of adjacent bytes
// once), so each byte makes a code and a clear comes every 3838 of them.
// A block of 8192 such bytes holds three clears; the encoder gathered a
// block's codes in room for two (audit compress-enc 1: a stack buffer
// overflow, seen by ASan, on 65537 bytes, the 8th block). The stream
// decompresses to the input, at once and through the writer in pieces.
TEST(Lzw_Tests, InputThatMissesTheTableOnEveryByte) {
    std::string cycle;   // the least de Bruijn sequence: the Lyndon words i and ij (i < j) in order
    for (int i = 0; i < 256; ++i) {
        cycle += char(i);
        for (int j = i + 1; j < 256; ++j) {
            cycle += char(i);
            cycle += char(j);
        }
    }
    ASSERT_EQ(cycle.size(), 65536u);
    std::string once = cycle + cycle[0];   // every one of the 65536 pairs, the last block holding three clears
    std::string thrice = cycle + cycle + cycle;
    for (auto o : {lzw::order::lsb, lzw::order::msb}) {
        for (const std::string* in : {&once, &thrice}) {
            auto c = lzw::compress(bytes(*in), o, 8);
            EXPECT_GT(c.size(), in->size());   // a code of 9..12 bits a byte
            auto back = lzw::decompress(bytes(text(c)), o, 8);
            ASSERT_TRUE(back) << order_name(o) << ": " << back.error().message().as_string_view();
            EXPECT_EQ(text(*back), *in) << order_name(o);
            sgcl::io::buffer sink;
            lzw::writer w(sink, o, 8);
            for (size_t at = 0; at < in->size(); at += 20000) {   // blocks that start elsewhere
                ASSERT_TRUE(w.write(bytes(in->substr(at, 20000))));
            }
            ASSERT_TRUE(w.close());
            EXPECT_EQ(std::string(reinterpret_cast<const char*>(sink.data().data()), sink.size()), text(c)) << order_name(o);
        }
    }
}

// A literal width outside 2..8 is the program's mistake; a byte the width
// cannot hold is thrown by compress and the writer's error
TEST(Lzw_Tests, WidthsAndBytesPastThem) {
    for (int w : {-1, 0, 1, 9, 12}) {
        EXPECT_THROW(lzw::compress(bytes(std::string("a")), lzw::order::lsb, w), std::invalid_argument);
        EXPECT_THROW((void)lzw::decompress(bytes(std::string("a")), lzw::order::lsb, w), std::invalid_argument);
        EXPECT_THROW(lzw::reader(dribble{"", 1}, lzw::order::msb, w), std::invalid_argument);
        sgcl::io::buffer sink;
        EXPECT_THROW(lzw::writer(sink, lzw::order::msb, w), std::invalid_argument);
    }
    EXPECT_THROW(lzw::compress(bytes(std::string("\x04", 1)), lzw::order::lsb, 2), std::invalid_argument);
    EXPECT_NO_THROW(lzw::compress(bytes(std::string("\x03", 1)), lzw::order::lsb, 2));
    sgcl::io::buffer sink;
    lzw::writer wr(sink, lzw::order::lsb, 7);
    ASSERT_TRUE(wr.write(bytes(std::string("ascii"))));
    auto bad = wr.write(bytes(std::string("\xC3\xA9")));
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().code(), compress::make_error_code(compress::errc::invalid_argument));
    EXPECT_FALSE(wr.write(bytes(std::string("more"))));
    EXPECT_FALSE(wr.close());
}

TEST(Lzw_Tests, TheLimitStopsABomb) {
    std::string zeros(10 << 20, '\0');
    auto c = lzw::compress(bytes(zeros), lzw::order::lsb, 8);
    EXPECT_LT(c.size(), 400000u);
    auto limited = lzw::decompress(bytes(text(c)), lzw::order::lsb, 8, compress::limits{1 << 20});
    ASSERT_FALSE(limited);
    EXPECT_EQ(limited.error().code(), compress::errc::too_large);
    auto whole = lzw::decompress(bytes(text(c)), lzw::order::lsb, 8, compress::limits{UINT64_MAX});
    ASSERT_TRUE(whole);
    EXPECT_EQ(whole->size(), zeros.size());
    std::string in = read_oracle("lzw/lw8-gettysburg.in");
    auto g = text(lzw::compress(bytes(in), lzw::order::msb, 8));
    EXPECT_TRUE(lzw::decompress(bytes(g), lzw::order::msb, 8, compress::limits{in.size()}));
    auto shy = lzw::decompress(bytes(g), lzw::order::msb, 8, compress::limits{in.size() - 1});
    ASSERT_FALSE(shy);
    EXPECT_EQ(shy.error().code(), compress::errc::too_large);
}

TEST(Lzw_Tests, TheAsyncForms) {
    std::string in = read_oracle("lzw/lw8-long.in");
    auto task = sgcl::async::spawn([](std::string in) -> sgcl::async::task<std::string> {
        sgcl::io::buffer sink;
        lzw::writer w(sink, lzw::order::msb, 8);
        (void)co_await w.async_write(bytes(in));
        (void)co_await w.async_close();
        std::string c(reinterpret_cast<const char*>(sink.data().data()), sink.size());
        if (c != text(lzw::compress(bytes(in), lzw::order::msb, 8))) {
            co_return "the writer's bytes differ";
        }
        lzw::reader r(dribble{c, 1000}, lzw::order::msb, 8);
        auto all = co_await r.async_read_all();
        co_return all ? text(*all) : std::string("read failed");
    }(in));
    EXPECT_EQ(task.wait(), in);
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

TEST(Lzw_Tests, CloseClosesTheSource) {
    sgcl::tracked_ptr closed = sgcl::make_tracked<bool>(false);
    lzw::reader r(closable{text(lzw::compress(bytes(std::string("xyz")), lzw::order::lsb, 8)), closed}, lzw::order::lsb, 8);
    EXPECT_EQ(text(value_of(r.read_all())), "xyz");
    ASSERT_TRUE(r.close());
    EXPECT_TRUE(*closed);
}

// reset: a new stream with the same settings, the coder's memory kept and
// nothing of the old stream carried over (the writer's table and bits, a
// failure, the closed state), as flate's, lzma's and xz's do
TEST(Lzw_Tests, ResetReusesTheWriterAndTheReader) {
    auto buffer_text = [](const sgcl::io::buffer& b) {
        return std::string(reinterpret_cast<const char*>(b.data().data()), b.size());
    };
    std::string one = read_oracle("lzw/lw8-gettysburg.in");
    for (auto o : {lzw::order::lsb, lzw::order::msb}) {
        sgcl::io::buffer a;
        sgcl::io::buffer b;
        sgcl::io::buffer c;
        lzw::writer w(a, o, 8);
        EXPECT_FALSE(w.last_error());
        ASSERT_TRUE(w.write(bytes(one)));
        ASSERT_TRUE(w.close());
        w.reset(b);
        EXPECT_FALSE(w.is_closed());
        ASSERT_TRUE(w.write(bytes(one.substr(0, 777))));   // left without its close
        w.reset(c);
        ASSERT_TRUE(w.write(bytes(std::string("two"))));
        ASSERT_TRUE(w.close());
        auto ca = buffer_text(a);
        auto cc = buffer_text(c);
        EXPECT_EQ(ca, text(lzw::compress(bytes(one), o, 8))) << order_name(o);
        EXPECT_EQ(cc, text(lzw::compress(bytes(std::string("two")), o, 8))) << order_name(o);
        lzw::reader r(dribble{ca, 1000}, o, 8);
        std::byte part[100];
        ASSERT_TRUE(r.read(part));   // the first stream left in the middle
        r.reset(dribble{cc, 1});
        EXPECT_EQ(text(value_of(r.read_all())), "two");
        r.reset(dribble{ca, 4096});
        EXPECT_EQ(text(value_of(r.read_all())), one);
    }
    // the first error kept, last_error() its whole; reset clears it
    sgcl::io::buffer d;
    sgcl::io::buffer e;
    lzw::writer narrow(d, lzw::order::lsb, 7);
    auto bad = narrow.write(bytes(std::string("\xC3\xA9")));
    ASSERT_FALSE(bad);
    ASSERT_TRUE(narrow.last_error());
    EXPECT_EQ(narrow.last_error()->code(), compress::make_error_code(compress::errc::invalid_argument));
    EXPECT_FALSE(narrow.close());
    narrow.reset(e);
    EXPECT_FALSE(narrow.last_error());
    ASSERT_TRUE(narrow.write(bytes(std::string("ascii"))));
    ASSERT_TRUE(narrow.close());
    EXPECT_EQ(text(value_of(lzw::decompress(bytes(buffer_text(e)), lzw::order::lsb, 7))), "ascii");
    // a reader's failure cleared by reset
    lzw::reader r(dribble{std::string("\xFF\xFF\xFF\xFF"), 1}, lzw::order::lsb, 8);
    EXPECT_FALSE(r.read_all());
    ASSERT_TRUE(r.last_error());
    r.reset(dribble{text(lzw::compress(bytes(std::string("fine")), lzw::order::lsb, 8)), 2});
    EXPECT_FALSE(r.last_error());
    EXPECT_EQ(text(value_of(r.read_all())), "fine");
    static_assert(!noexcept(narrow.reset(std::declval<sgcl::io::writer>())));   // an empty writer refused (DESIGN 782)
    static_assert(!noexcept(r.reset(std::declval<sgcl::io::reader>())));   // an empty reader refused (DESIGN 782)
}

namespace {
    // Go's compress/lzw run, not read back from files: a program of this
    // file's own text over the standard library alone, built by the test.
    // `go_lzw <lsb|msb> <width> <file>` reads the stream to its end code;
    // with a fourth argument n, exactly n bytes and no further (a reader
    // that stops at a known size, as a TIFF strip's). A refusal is "ERROR
    // <what>" on standard error and status 1
    const char* const GoLzwSource = R"GO(package main

import (
	"bytes"
	"compress/lzw"
	"fmt"
	"io"
	"os"
	"strconv"
)

func main() {
	order := lzw.LSB
	if os.Args[1] == "msb" {
		order = lzw.MSB
	}
	width, _ := strconv.Atoi(os.Args[2])
	in, err := os.ReadFile(os.Args[3])
	if err != nil {
		fail(err)
	}
	r := lzw.NewReader(bytes.NewReader(in), order, width)
	var out []byte
	if len(os.Args) > 4 {
		n, _ := strconv.Atoi(os.Args[4])
		out = make([]byte, n)
		_, err = io.ReadFull(r, out)
	} else {
		out, err = io.ReadAll(r)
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

    const go_built& go_lzw() {
        static const go_built b = build_go_program("lzw_oracle", GoLzwSource, "");
        return b;
    }

    std::optional<std::string> go_lzw_run(lzw::order o, int width, const std::string& in, int& capped, size_t known = SIZE_MAX) {
        const std::string args = order_name(o) + " " + std::to_string(width) + " '" + oracle_input("lzw_oracle_in", in) + "'" +
                                 (known == SIZE_MAX ? std::string() : " " + std::to_string(known));
        const capped_run r = run_capped("'" + go_lzw().path + "' " + args);
        capped += r.capped ? 1 : 0;
        return r.status == 0 ? std::optional<std::string>(r.out) : std::nullopt;
    }
}

// The end code comes only at the close (lzw.h), so what a writer whose
// output failed leaves has none: the module and Go's reader refuse every
// prefix of a stream (unexpected_end; Go's "unexpected EOF"). A reader
// that stops at a known size without asking for the end code (a TIFF
// strip's) takes a prefix that lacks only the end code as the whole data,
// Go's and the module's alike (the module's read_full of that size), and
// the module's next read gives unexpected_end: the data was whole, the
// stream was not. About 80 runs of Go's reader
TEST(Lzw_Tests, APrefixWithoutTheEndCodeAsGoReadsIt) {
    std::mt19937 rng(17);
    std::string nibbles(30000, '\0');
    for (auto& c : nibbles) {
        c = char(rng() % 16);
    }
    const std::string mixed = mixed_inputs()[2].second.substr(0, 120000);
    const bool reference = !go_lzw().path.empty();
    int capped = 0;
    for (auto [width, plain] : {std::pair<int, std::string>{8, mixed}, std::pair<int, std::string>{4, nibbles}}) {
        for (auto o : {lzw::order::lsb, lzw::order::msb}) {
            SCOPED_TRACE(std::to_string(width) + " " + order_name(o));
            const std::string whole = text(lzw::compress(bytes(plain), o, width));
            if (reference) {
                EXPECT_EQ(go_lzw_run(o, width, whole, capped).value_or("refused"), plain);
            }
            for (size_t n = 0; n < whole.size(); n += n < 8 ? 1 : whole.size() / 17 + 1) {
                const std::string prefix = whole.substr(0, n);
                auto ours = lzw::decompress(bytes(prefix), o, width);
                ASSERT_FALSE(ours) << n;
                EXPECT_EQ(ours.error().code(), compress::errc::unexpected_end) << n;
                if (reference) {
                    EXPECT_FALSE(go_lzw_run(o, width, prefix, capped)) << n;
                }
            }
            // the last byte gone: with literals of 8 bits every code has 9
            // to 12, of which the last byte holds at most 8, so every code of
            // the data is whole and the end code is not
            const std::string no_end = whole.substr(0, whole.size() - 1);
            ASSERT_FALSE(lzw::decompress(bytes(no_end), o, width));
            lzw::reader r(dribble{no_end, 1000}, o, width);
            std::string got(plain.size(), '\0');
            auto full = r.read_full(sgcl::span<std::byte>(reinterpret_cast<std::byte*>(got.data()), got.size()));
            if (width == 8) {
                ASSERT_TRUE(full) << full.error().message();
                EXPECT_EQ(*full, plain.size());
                EXPECT_EQ(got, plain);
                std::byte one[1];
                ASSERT_FALSE(r.read(one));
                ASSERT_TRUE(r.last_error());
                EXPECT_EQ(r.last_error()->code(), compress::errc::unexpected_end);
            }
            if (reference) {
                // of 4 bits the end code may have 5 to 8: whether the data is whole there is Go's to say
                auto known = go_lzw_run(o, width, no_end, capped, plain.size());
                EXPECT_EQ(known.has_value(), bool(full));
                if (width == 8) {
                    EXPECT_EQ(known.value_or("refused"), plain);
                }
                EXPECT_FALSE(go_lzw_run(o, width, no_end, capped));
            }
            // a writer whose output fails half-way: no end code, refused by both
            sgcl::tracked_ptr<keeping_failing_after> out = make_tracked<keeping_failing_after>(whole.size() / 2);
            lzw::writer w(out, o, width);
            for (size_t at = 0; at < plain.size(); at += 7000) {
                (void)w.write(bytes(plain.substr(at, 7000)));
            }
            auto c = w.close();
            ASSERT_FALSE(c);
            EXPECT_TRUE(is_eio(c.error()));
            EXPECT_EQ(out->calls_after, 0);
            EXPECT_EQ(out->kept, whole.substr(0, out->kept.size()));
            auto kept = lzw::decompress(bytes(out->kept), o, width);
            ASSERT_FALSE(kept);
            EXPECT_EQ(kept.error().code(), compress::errc::unexpected_end);
            if (reference) {
                EXPECT_FALSE(go_lzw_run(o, width, out->kept, capped));
            }
        }
    }
    EXPECT_EQ(capped, 0);
    if (!reference) {
        GTEST_SKIP() << "the module's half run; Go's reader not built: " << go_lzw().why;
    }
}
