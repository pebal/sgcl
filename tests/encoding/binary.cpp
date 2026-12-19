//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// big_endian, little_endian and varint. The varints against Go's
// encoding/binary: the bytes of every number named, signed and not, and
// what a read makes of bytes that are cut or too long, from a slice and
// from a stream. What big_endian and little_endian write, read by Python's
// struct.
#include <tests/encoding/common.h>
#include <tests/encoding/encoding_tests.h>
#if !defined(_WIN32)
#include <tests/encoding/reference_runs.h>
#endif

using namespace sgcl::encoding;

#include <bit>
#include <cmath>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

using namespace enc_test;

TEST(Binary_Tests, ByteOrders) {
    sgcl::vector<byte> b(8);
    big_endian::write_u32(b, 0xCAFEBABE);
    EXPECT_EQ(hex::encode(b), "cafebabe00000000");
    EXPECT_EQ(big_endian::read_u32(b), 0xCAFEBABEu);
    EXPECT_EQ(little_endian::read_u32(b), 0xBEBAFECAu);
    EXPECT_EQ(big_endian::read_u16(b), 0xCAFEu);
    little_endian::write_u64(b, 0x0102030405060708ull);
    EXPECT_EQ(hex::encode(b), "0807060504030201");
    EXPECT_EQ(big_endian::read_u64(b), 0x0807060504030201ull);
    EXPECT_EQ(little_endian::read_u64(b), 0x0102030405060708ull);
    little_endian::write_u16(b.as_slice(6), 0xABCD);
    EXPECT_EQ(hex::encode(b), "080706050403cdab");
    big_endian::write_u16(b, 0xFFFF);
    EXPECT_EQ(little_endian::read_u16(b), 0xFFFFu);

    sgcl::vector<byte> out;
    big_endian::append_u16(out, 0x0102);
    big_endian::append_u32(out, 0x03040506);
    big_endian::append_u64(out, 0x0708090A0B0C0D0Eull);
    little_endian::append_u16(out, 0x0102);
    little_endian::append_u32(out, 0x03040506);
    little_endian::append_u64(out, 0x0708090A0B0C0D0Eull);
    EXPECT_EQ(hex::encode(out), "0102030405060708090a0b0c0d0e" "0201060504030e0d0c0b0a090807");
    // a read at an offset: the slice from there
    EXPECT_EQ(big_endian::read_u32(out.as_slice(2)), 0x03040506u);
    EXPECT_EQ(little_endian::read_u32(out.as_slice(16)), 0x03040506u);
}

TEST(Binary_Tests, UvarintsAgainstGo) {
    for (auto& c : oracle::Uvarints) {
        sgcl::vector<byte> out;
        varint::append(out, c.value);
        EXPECT_EQ(hex::encode(out), c.hex) << c.value;
        byte room[varint::max_size];
        size_t n = varint::write(span<byte>(room, varint::max_size), c.value);
        EXPECT_EQ(hex::encode(span<const byte>(room, n)), c.hex) << c.value;
        auto r = varint::read(out);
        ASSERT_TRUE(r.has_value());
        EXPECT_EQ(r->first, c.value);
        EXPECT_EQ(r->second, out.size());
    }
}

TEST(Binary_Tests, SignedVarintsAgainstGo) {
    for (auto& c : oracle::Varints) {
        sgcl::vector<byte> out;
        varint::append_signed(out, c.value);
        EXPECT_EQ(hex::encode(out), c.hex) << c.value;
        byte room[varint::max_size];
        size_t n = varint::write_signed(span<byte>(room, varint::max_size), c.value);
        EXPECT_EQ(hex::encode(span<const byte>(room, n)), c.hex) << c.value;
        auto r = varint::read_signed(out);
        ASSERT_TRUE(r.has_value());
        EXPECT_EQ(r->first, c.value);
        EXPECT_EQ(r->second, out.size());
    }
}

// Bytes Go reads as a uvarint: the same value and length, or the same
// failure — cut short (n 0) or past 64 bits (n -k, at byte k - 1); from a
// stream, nullopt where Go says io.EOF, unexpected_eof where it says
// io.ErrUnexpectedEOF. One difference, by name: a tenth byte with its high
// bit set is past 64 bits whatever follows, and is refused at that byte;
// Go's Uvarint calls ten such bytes cut short and names the eleventh when
// there is one (its ReadUvarint refuses at the tenth, as this does)
TEST(Binary_Tests, ReadsAgainstGo) {
    for (auto& c : oracle::VarintReads) {
        auto bytes = from_hex(c.hex);
        auto r = varint::read(as_span(bytes));
        if (c.n > 0) {
            ASSERT_TRUE(r.has_value()) << c.hex;
            EXPECT_EQ(r->first, c.value) << c.hex;
            EXPECT_EQ(r->second, size_t(c.n)) << c.hex;
        } else if (bytes.size() >= varint::max_size && (c.n == 0 || c.n < -int(varint::max_size))) {
            ASSERT_FALSE(r.has_value()) << c.hex;
            EXPECT_EQ(r.error().code(), encoding::errc::out_of_range) << c.hex;
            EXPECT_EQ(r.error().offset(), varint::max_size - 1) << c.hex;
        } else if (c.n == 0) {
            ASSERT_FALSE(r.has_value()) << c.hex;
            EXPECT_EQ(r.error().code(), encoding::errc::unexpected_end) << c.hex;
            EXPECT_EQ(r.error().offset(), bytes.size()) << c.hex;
        } else {
            ASSERT_FALSE(r.has_value()) << c.hex;
            EXPECT_EQ(r.error().code(), encoding::errc::out_of_range) << c.hex;
            EXPECT_EQ(r.error().offset(), uint64_t(-c.n - 1)) << c.hex;
        }

        io::buffered_reader in(make_tracked<dribble>(std::string(view_of(bytes)), 1));
        auto s = varint::read(in);
        switch (c.stream) {
            case 'v':
                ASSERT_TRUE(s.has_value()) << c.hex;
                ASSERT_TRUE(s->has_value()) << c.hex;
                EXPECT_EQ(**s, c.value) << c.hex;
                break;
            case 'E':
                ASSERT_TRUE(s.has_value()) << c.hex;
                EXPECT_FALSE(s->has_value()) << c.hex;
                break;
            case 'U':
                ASSERT_FALSE(s.has_value()) << c.hex;
                EXPECT_TRUE(s.error().is_eof()) << c.hex;
                break;
            case 'O':
                ASSERT_FALSE(s.has_value()) << c.hex;
                EXPECT_EQ(s.error().code(), make_error_code(encoding::errc::out_of_range)) << c.hex;
                break;
        }
    }
}

// A stream of numbers read to its end, blocking and in a task
TEST(Binary_Tests, StreamOfVarints) {
    sgcl::vector<byte> out;
    std::vector<int64_t> values;
    for (int64_t v = -300; v <= 300; v += 7) {
        values.push_back(v * v * v);
        varint::append_signed(out, v * v * v);
    }
    auto text = std::string(reinterpret_cast<const char*>(out.data()), out.size());
    for (size_t piece : {1, 2, 3, 7, 4096}) {
        io::buffered_reader in(make_tracked<dribble>(text, piece));
        std::vector<int64_t> got;
        for (;;) {
            auto r = varint::read_signed(in);
            ASSERT_TRUE(r.has_value());
            if (!*r) {
                break;
            }
            got.push_back(**r);
        }
        EXPECT_EQ(got, values);
    }
    auto t = sgcl::async::spawn([](std::string text, std::vector<int64_t> values) -> async::task<int> {
        io::buffered_reader in(make_tracked<dribble>(text, 3));
        std::vector<int64_t> got;
        for (;;) {
            auto r = co_await varint::async_read_signed(in);
            if (!r) {
                co_return -1;
            }
            if (!*r) {
                break;
            }
            got.push_back(**r);
        }
        auto u = co_await varint::async_read(in);
        if (!u || u->has_value()) {
            co_return -2;
        }
        co_return got == values ? 1 : -3;
    }(text, values));
    EXPECT_EQ(t.wait(), 1);
    sgcl::async::scheduler::stop();
}

namespace {
    // A reader living in a managed object of the caller's
    struct reader_box {
        io::buffered_reader in;
        explicit reader_box(const io::reader& r)
        : in(r) {
        }
    };
}

// async_read takes the reader by reference (its position is what the read
// moves on); a reader living in a managed object is kept by the task's
// frame, which the collector traces conservatively: made while the caller
// has the box, started after the caller has let it go and the collector has
// run, the task still reads
TEST(Binary_Tests, AsyncReadHoldsTheReadersObject) {
    sgcl::vector<byte> out;
    varint::append(out, 300);
    varint::append_signed(out, -12345);
    auto text = std::string(reinterpret_cast<const char*>(out.data()), out.size());
    sgcl::async::task<expected<optional<uint64_t>, io::error>> first;
    sgcl::async::task<expected<optional<int64_t>, io::error>> second;
    off_frame([&] {
        sgcl::tracked_ptr box = make_tracked<reader_box>(make_tracked<dribble>(text, 1));
        first = varint::async_read(box->in);
        second = varint::async_read_signed(box->in);
    });
    collector::clear_stack();
    for (int i = 0; i < 3; ++i) {
        collector::force_collect(true);
    }
    for (int i = 0; i < 1000; ++i) {
        (void)make_tracked<reader_box>(make_tracked<dribble>(std::string(64, 'x'), 1));   // what the dead box's memory would go to
    }
    auto a = sgcl::async::spawn(std::move(first)).wait();
    ASSERT_TRUE(a && *a);
    EXPECT_EQ(**a, 300u);
    auto b = sgcl::async::spawn(std::move(second)).wait();
    ASSERT_TRUE(b && *b);
    EXPECT_EQ(**b, -12345);
    sgcl::async::scheduler::stop();
}

// The buffered streams are handles: one word, copied, the copies one
// reader (one block, one position) or one writer
TEST(Binary_Tests, BufferedStreamsAreHandles) {
    static_assert(sizeof(io::buffered_reader) == sizeof(sgcl::tracked_ptr<void>) && std::is_copy_constructible_v<io::buffered_reader>);
    static_assert(sizeof(io::buffered_writer) == sizeof(sgcl::tracked_ptr<void>) && std::is_copy_constructible_v<io::buffered_writer>);
    io::buffered_reader in(make_tracked<dribble>(std::string("\x05\x06"), 1));
    io::buffered_reader copy = in;
    EXPECT_TRUE(copy == in);
    EXPECT_EQ(**varint::read(in), 5u);
    EXPECT_EQ(**varint::read(copy), 6u);   // the same position
}

#if !defined(_WIN32)
// big_endian and little_endian read by Python's struct (inventory 1273,
// encoding.8; tests/encoding/oracle/struct_read.py, run under the cap of
// tests/common/capped_run.h): every width written by write_ and append_,
// in both orders, of the unsigned limits, the signed limits as two's
// complement (struct reads them as 'h', 'i', 'q'), patterns whose bytes all
// differ, and the floats of 32 and 64 bits by their bits (zeros of both
// signs, the smallest subnormal, the largest finite, both infinities, a
// quiet and a signalling NaN). One query: the bytes and their list
// together. Runs in about 0.1 s.
TEST(Binary_Tests, ByteOrdersReadByPythonStruct) {
    const std::string python = enc_ref::first_of({"python3"});
    if (python.empty()) {
        GTEST_SKIP() << "no python3";
    }
    struct number {
        char kind;   // 'u' an unsigned, 's' a signed, 'f' a float of its width
        int width;
        uint64_t bits;
    };
    std::vector<number> numbers;
    auto add_widths = [&](uint64_t v) {
        numbers.push_back({'u', 2, v & 0xFFFF});
        numbers.push_back({'u', 4, v & 0xFFFFFFFF});
        numbers.push_back({'u', 8, v});
    };
    for (uint64_t v : {uint64_t(0), uint64_t(1), uint64_t(0x7F), uint64_t(0x80), uint64_t(0xFF), uint64_t(0x0102030405060708ull),
                       uint64_t(0xF1E2D3C4B5A69788ull), uint64_t(0x8000000000000000ull), ~uint64_t(0)}) {
        add_widths(v);
    }
    for (int64_t s : {int64_t(INT16_MIN), int64_t(INT16_MAX), int64_t(-1)}) {
        numbers.push_back({'s', 2, uint64_t(s) & 0xFFFF});
    }
    for (int64_t s : {int64_t(INT32_MIN), int64_t(INT32_MAX), int64_t(-1), int64_t(-2)}) {
        numbers.push_back({'s', 4, uint64_t(s) & 0xFFFFFFFF});
    }
    for (int64_t s : {INT64_MIN, INT64_MAX, int64_t(-1), int64_t(-1234567890123)}) {
        numbers.push_back({'s', 8, uint64_t(s)});
    }
    for (float f : {0.0f, -0.0f, 1.0f, -1.5f, std::numeric_limits<float>::denorm_min(), std::numeric_limits<float>::max(),
                    std::numeric_limits<float>::lowest(), INFINITY, -INFINITY, 0.1f}) {
        numbers.push_back({'f', 4, std::bit_cast<uint32_t>(f)});
    }
    numbers.push_back({'f', 4, 0x7FC00001u});   // a quiet NaN with a payload
    numbers.push_back({'f', 4, 0x7F800001u});   // a signalling NaN
    for (double d : {0.0, -0.0, 1.0, -1.5, std::numeric_limits<double>::denorm_min(), std::numeric_limits<double>::max(),
                     std::numeric_limits<double>::lowest(), double(INFINITY), -double(INFINITY), 0.1, 1e-300}) {
        numbers.push_back({'f', 8, std::bit_cast<uint64_t>(d)});
    }
    numbers.push_back({'f', 8, 0x7FF8000000000001ull});
    numbers.push_back({'f', 8, 0x7FF0000000000001ull});

    // every number four times: big and little endian, by write_ into a
    // span and by append_
    sgcl::vector<byte> data;
    std::string list;
    std::vector<std::string> want;
    for (const number& n : numbers) {
        for (bool big : {true, false}) {
            for (bool append : {false, true}) {
                const size_t at = data.size();
                if (append) {
                    if (n.width == 2) {
                        big ? big_endian::append_u16(data, uint16_t(n.bits)) : little_endian::append_u16(data, uint16_t(n.bits));
                    } else if (n.width == 4) {
                        big ? big_endian::append_u32(data, uint32_t(n.bits)) : little_endian::append_u32(data, uint32_t(n.bits));
                    } else {
                        big ? big_endian::append_u64(data, n.bits) : little_endian::append_u64(data, n.bits);
                    }
                } else {
                    data.resize(at + size_t(n.width));
                    auto room = span<byte>(data.data() + at, size_t(n.width));
                    if (n.width == 2) {
                        big ? big_endian::write_u16(room, uint16_t(n.bits)) : little_endian::write_u16(room, uint16_t(n.bits));
                    } else if (n.width == 4) {
                        big ? big_endian::write_u32(room, uint32_t(n.bits)) : little_endian::write_u32(room, uint32_t(n.bits));
                    } else {
                        big ? big_endian::write_u64(room, n.bits) : little_endian::write_u64(room, n.bits);
                    }
                }
                ASSERT_EQ(data.size(), at + size_t(n.width));
                const char code = n.kind == 'f' ? (n.width == 4 ? 'f' : 'd')
                                                : (n.width == 2 ? 'h' : n.width == 4 ? 'i' : 'q') - (n.kind == 'u' ? 32 : 0);
                list += std::string(1, big ? '>' : '<') + code + " " + std::to_string(at) + "\n";
                // what the number is, in struct_read.py's form
                if (n.kind == 'u') {
                    want.push_back(std::to_string(n.bits));
                } else if (n.kind == 's') {
                    const int shift = 64 - 8 * n.width;
                    want.push_back(std::to_string(int64_t(n.bits << shift) >> shift));
                } else {
                    const double d = n.width == 4 ? double(std::bit_cast<float>(uint32_t(n.bits))) : std::bit_cast<double>(n.bits);
                    char b[24];
                    std::snprintf(b, sizeof b, "%016llx", (unsigned long long)std::bit_cast<uint64_t>(d));
                    want.push_back(std::isnan(d) ? std::string("nan") : std::string(b));
                }
            }
        }
    }
    sgcl_test::TempDir dir("binary-struct");
    enc_ref::put(dir.path() / "data.bin", std::string(reinterpret_cast<const char*>(data.data()), data.size()));
    enc_ref::put(dir.path() / "list.txt", list);
    enc_ref::runs runs("big_endian/little_endian by struct");
    auto r = runs(python + " -I " + enc_ref::q(enc_ref::source("tests/encoding/oracle/struct_read.py")) + " " +
                  enc_ref::q((dir.path() / "data.bin").string()) + " " + enc_ref::q((dir.path() / "list.txt").string()), 60);
    ASSERT_EQ(r.status, 0) << r.err;
    std::istringstream got(r.out);
    std::string line;
    size_t i = 0;
    for (; std::getline(got, line); ++i) {
        ASSERT_LT(i, want.size());
        EXPECT_EQ(line, want[i]) << "number " << i / 4 << ", form " << i % 4;
    }
    EXPECT_EQ(i, want.size());
    EXPECT_EQ(want.size(), numbers.size() * 4);
}
#endif
