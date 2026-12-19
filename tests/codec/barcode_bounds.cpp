//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// codec: what the barcode writers take (DESIGN 1009, the module review's C1,
// C2, D1, D9, and round 1's R1-R3). Each linear symbology holds what its own
// reader reads back, one constant for the writer and the reader
// (src/codec/detail/barcode_linear.h): a symbol at the bound drawn by
// to_image() with its defaults, kept as PNG and decoded under the default
// limits reads back; one past it is errc::too_large. The check characters at
// the bound against a reference of the symbology's rule computed here in 64
// bits. A symbol keeps its modules, text and data in managed memory: a
// dropped one keeps nothing the collector's trigger does not count. GS1
// element strings are written strictly against the GS1 General
// Specifications (Release 26.0): an AI the specification assigns, its data of
// its format (each part of its character set and length), the decimal point
// within its data, GS1-128's 48 data characters; the specification's own
// examples as known answers.
#include <tests/codec/common.h>
#include <tests/codec/md5.h>
#include <tests/common/memory_meter.h>
#include <tests/common/plain_per_object.h>
#include <tests/expected_access.h>

#include <src/codec/detail/barcode_linear.h>
#include <src/codec/detail/barcode_more.h>
#include <src/codec/detail/datamatrix.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

using namespace sgcl;
using codec::barcode;

namespace {
    std::string str(const string& s) {
        return std::string(s.data(), s.size());
    }

    std::string data_of(const barcode& b) {
        std::string s;
        for (byte x : b.data()) {
            s += char(uint8_t(x));
        }
        return s;
    }

    // The modules [at, at + n) of a linear symbol, as '0' and '1'
    std::string modules(const barcode& b, uint32_t at, uint32_t n) {
        std::string s;
        for (uint32_t x = at; x < at + n; ++x) {
            s += b.dark(x, 0) ? '1' : '0';
        }
        return s;
    }

    template<class F>
    std::string modules_of(F&& draw) {
        codec::detail::BarcodeSymbol s;
        draw(s);
        std::string out;
        for (uint8_t m : s.modules) {
            out += m ? '1' : '0';
        }
        return out;
    }

    codec::errc code_of(const expected<barcode, codec::error>& r) {
        return r ? codec::errc{} : r.error().code();
    }

    // Each writer of element strings: GS1-128, GS1 DataMatrix, DataBar Expanded
    const auto gs1_writers = {+[](string_view t) { return barcode::gs1_128(t); }, +[](string_view t) { return barcode::gs1_datamatrix(t); },
                              +[](string_view t) { return barcode::databar_expanded(t); }};

    std::string letters(size_t n) {
        std::string t;
        for (size_t i = 0; i < n; ++i) {
            t += char('A' + i * 7 % 26);
        }
        return t;
    }

    std::string digits(size_t n) {
        std::string t;
        for (size_t i = 0; i < n; ++i) {
            t += char('0' + i * 7 % 10);
        }
        return t;
    }

    // Code 128's dearest text: a letter of set B and a control of set A by
    // turns, the control a shift and its value, 3 symbol characters a pair
    std::string shifted(size_t n) {
        std::string t;
        for (size_t i = 0; i < n; ++i) {
            t += i % 2 ? char(1 + i % 26) : char('a' + i % 26);
        }
        return t;
    }

    // Code 39's dearest with its check: full ASCII's pairs, a letter to fill
    // the last symbol character
    std::string full_ascii_and_one(size_t pairs) {
        std::string t;
        for (size_t i = 0; i < pairs; ++i) {
            t += char('a' + i % 26);
        }
        return t + "A";
    }

    struct LinearCase {
        const char* name;
        std::function<expected<barcode, codec::error>(const std::string&)> make;
        std::string at;     // the longest text of the case that reads back
        std::string past;   // the shortest refused
        barcode::code39_options code39;   // how it is read (read_options holds a managed vector: not here, RULES 3.1)
        const char* bound;   // the figure the refusal names
    };

    std::vector<LinearCase> linear_cases() {
        auto c128 = [](const std::string& t) { return barcode::code128(t); };
        auto c39 = [](const std::string& t) { return barcode::code39(t); };
        auto c39c = [](const std::string& t) { return barcode::code39(t, {.check = true}); };
        auto c39x = [](const std::string& t) { return barcode::code39(t, {.full_ascii = true}); };
        auto c39xc = [](const std::string& t) { return barcode::code39(t, {.check = true, .full_ascii = true}); };
        auto c93 = [](const std::string& t) { return barcode::code93(t); };
        auto bar = [](const std::string& t) { return barcode::codabar(t); };
        auto itf = [](const std::string& t) { return barcode::itf(t); };
        return {
            {"code128 letters", c128, letters(199), letters(200), {}, "199"},
            {"code128 digits", c128, digits(398), digits(400), {}, "199"},
            {"code128 shifts", c128, shifted(133), shifted(134), {}, "199"},
            {"code39", c39, letters(100), letters(101), {}, "100"},
            {"code39 check", c39c, letters(99), letters(100), {.check = true}, "100"},
            {"code39 full ascii", c39x, std::string(50, 'a'), std::string(51, 'a'), {.full_ascii = true}, "100"},
            {"code39 full ascii check", c39xc, full_ascii_and_one(49), full_ascii_and_one(49) + "A", {.check = true, .full_ascii = true}, "100"},
            {"code93 letters", c93, letters(118), letters(119), {}, "118"},
            {"code93 full ascii", c93, std::string(59, 'a'), std::string(60, 'a'), {}, "118"},
            {"codabar", bar, "A" + digits(99) + "B", "A" + digits(100) + "B", {}, "101"},
            {"codabar no ends", bar, digits(99), digits(100), {}, "101"},
            {"itf", itf, digits(82), digits(84), {}, "82"},
        };
    }

    // What the symbol read back carries: data() (Code 128's controls are
    // spaces in text()); Codabar's data its start and stop with it
    std::string carried(const std::string& name, const std::string& text) {
        if (name == "codabar no ends") {
            return "A" + text + "A";
        }
        return text;
    }
}

// ---------------------------------------------------------------- the linear bounds (C1; DESIGN 1009 round 1)

// Every linear symbology at its bound, drawn by to_image() with its defaults
// (scale 2, the quiet zone, the nominal height of 15 % of the length), kept
// as PNG and decoded under the default limits, reads back to what it was
// made of; one character more is errc::too_large, the message naming the
// bound; a text far past it is refused at entry. The largest default drawing
// of them is printed: what the bounds leave of R2's quadratic drawing
TEST(CodecBarcodeBounds_Tests, EveryLinearSymbologyAtItsBoundReadsBack) {
    uint64_t most_pixels = 0;
    std::string most;
    for (const LinearCase& c : linear_cases()) {
        SCOPED_TRACE(c.name);
        auto made = c.make(c.at);
        ASSERT_TRUE(made) << made.error().message().as_string_view();
        const codec::image drawn = made->to_image();
        if (uint64_t(drawn.width()) * drawn.height() > most_pixels) {
            most_pixels = uint64_t(drawn.width()) * drawn.height();
            most = c.name;
        }
        auto file = codec::png::encode(drawn);
        ASSERT_TRUE(file);
        auto back = codec::png::decode(file->as_span());
        ASSERT_TRUE(back);
        auto read = barcode::read(*back, {.code39 = c.code39});
        ASSERT_TRUE(read);
        EXPECT_EQ(read->type(), made->type());
        EXPECT_EQ(data_of(*read), carried(c.name, c.at));
        auto refused = c.make(c.past);
        ASSERT_FALSE(refused);
        EXPECT_EQ(refused.error().code(), codec::errc::too_large);
        EXPECT_NE(std::string(refused.error().message().as_string_view()).find(c.bound), std::string::npos) << refused.error().message().as_string_view();
        // far past it: refused at entry, whatever the characters
        EXPECT_EQ(code_of(c.make(std::string(size_t(4) << 20, '\x01'))), codec::errc::too_large);
    }
    std::printf("the largest default drawing at the bounds: %s, %llu pixels\n", most.c_str(), (unsigned long long)most_pixels);
    EXPECT_LT(most_pixels, uint64_t(4'000'000));
    EXPECT_EQ(code_of(barcode::itf(digits(81))), codec::errc::invalid_argument);   // odd, within the bound
    // the element strings of DataBar Expanded and GS1 DataMatrix: refused
    // at entry past what their symbols could hold
    EXPECT_EQ(code_of(barcode::databar_expanded("(91)" + std::string(122, 'A'))), codec::errc::too_large);
    EXPECT_EQ(code_of(barcode::gs1_datamatrix("(91)" + std::string(65535, 'A'))), codec::errc::too_large);
}

// The check characters at the bound against the symbology's rule, computed
// here in 64 bits: Code 128's start value and each value times its position
// modulo 103 (ISO/IEC 15417 4.7.2), Code 93's C and K over weights 1..20 and
// 1..15 from the right modulo 47, Code 39's sum modulo 43
TEST(CodecBarcodeBounds_Tests, CheckCharactersAtTheBoundAsTheRuleComputesThem) {
    {
        const std::string text(199, 'A');
        std::vector<int> elements(text.begin(), text.end());
        std::vector<int> v = codec::detail::code128_values(elements);
        ASSERT_EQ(v.size(), 199u + 3);   // start B, the letters, check, stop
        uint64_t sum = uint64_t(v[0]);
        for (size_t k = 1; k + 2 < v.size(); ++k) {
            sum += uint64_t(k) * uint64_t(v[k]);
        }
        const int check = int(sum % 103);
        EXPECT_EQ(v[v.size() - 2], check);
        auto b = barcode::code128(text);
        ASSERT_TRUE(b);
        // the check character: 11 modules before the stop's 13
        EXPECT_EQ(modules(*b, b->width() - 24, 11), modules_of([&](auto& s) { s.bars(codec::detail::Code128Patterns[check]); }));
    }
    {
        const std::string text(118, 'Z');   // value 35
        auto check_of = [](const std::vector<int>& v, int max) {
            uint64_t sum = 0, w = 1;
            for (size_t i = v.size(); i-- > 0;) {
                sum += uint64_t(v[i]) * w;
                w = w == uint64_t(max) ? 1 : w + 1;
            }
            return int(sum % 47);
        };
        std::vector<int> v(118, 35);
        const int c = check_of(v, 20);
        v.push_back(c);
        const int k = check_of(v, 15);
        auto b = barcode::code93(text);
        ASSERT_TRUE(b);
        // C and K: 9 modules each before the stop's 9 and the termination bar
        const uint32_t w = b->width();
        EXPECT_EQ(modules(*b, w - 28, 9), modules_of([&](auto& s) { codec::detail::code93_char(s, c); }));
        EXPECT_EQ(modules(*b, w - 19, 9), modules_of([&](auto& s) { codec::detail::code93_char(s, k); }));
        // the runs of the weights against the reference at every length to the bound and past it
        std::vector<int> any;
        for (size_t n = 0; n < 300; ++n) {
            any.push_back(int(n * 13 % 47));
            ASSERT_EQ(codec::detail::code93_check(any, 20), check_of(any, 20));
            ASSERT_EQ(codec::detail::code93_check(any, 15), check_of(any, 15));
        }
    }
    {
        const std::string text(99, 'Z');
        const int check = int(uint64_t(35) * 99 % 43);
        auto b = barcode::code39(text, {.check = true});
        ASSERT_TRUE(b);
        // the check: 15 modules, a gap and the stop's 15 after it
        EXPECT_EQ(modules(*b, b->width() - 31, 15), modules_of([&](auto& s) { codec::detail::code39_char(s, check); }));
    }
}

// ---------------------------------------------------------------- what a symbol holds (C2, R1, R3)

namespace {
    // The largest symbol of each kind the state holds: each linear
    // symbology's dearest text at its bound, and the largest 2D symbols
    // (PDF417 of 30 columns and 90 rows, 579 x 90 modules; Aztec of 32
    // layers, 151 x 151; Data Matrix 144 x 144)
    std::vector<std::pair<const char*, std::function<barcode()>>> largest() {
        return {
            {"code128 shifts", [] { return barcode::code128(shifted(133)).value(); }},
            {"code128 letters", [] { return barcode::code128(letters(199)).value(); }},
            {"code39 full ascii check", [] { return barcode::code39(full_ascii_and_one(49), {.check = true, .full_ascii = true}).value(); }},
            {"code93 full ascii", [] { return barcode::code93(std::string(59, 'a')).value(); }},
            {"codabar", [] { return barcode::codabar("A" + digits(99) + "B").value(); }},
            {"itf", [] { return barcode::itf(digits(82)).value(); }},
            {"pdf417 30 x 90", [] { return barcode::pdf417(digits(2446), {.columns = 30}).value(); }},
            {"aztec 151", [] { return barcode::aztec(digits(3832)).value(); }},
            {"datamatrix 144", [] { return barcode::datamatrix(digits(3116)).value(); }},
        };
    }
}

// A dropped symbol keeps no plain memory of its size: its modules, text and
// data are managed, counted by the collector's trigger (RULES 3.2, pitfall
// 34). On 4a0644d01 they were plain: 70 656 B a PDF417 of 30 x 90 (52 110
// modules), 31 744 B a Data Matrix of 144 x 144, 4544 B a Code 128 of 199
// letters
TEST(CodecBarcodeBounds_Tests, ASymbolKeepsItsModulesInManagedMemory) {
    for (const auto& [name, make] : largest()) {
        const double plain = plain_bytes_per_object(name, 8, [&](size_t) { return make(); });
        EXPECT_LT(plain, 256.0) << name;
    }
}

// The let-go loop (pitfall 34; the review's R1): 1000 of the largest symbols
// made and dropped, Code 128's dearest at its bound and PDF417's largest; the
// malloc heap's peak above its start stays under 4 MB, since the symbols'
// bytes are the collector's to count and free (1088 B measured). On
// 4a0644d01 the plain bytes of every dropped symbol stayed until a
// collection that only managed allocation starts: 75 072 000 B
TEST(CodecBarcodeBounds_Tests, SymbolsLetGoOfKeepNoPlainMemory) {
    collector::force_collect(true);
    const size_t start = memory_meter::process_heap_in_use();
    size_t peak = start;
    for (int i = 0; i < 1000; ++i) {
        {
            auto a = barcode::code128(shifted(133));
            auto b = barcode::pdf417(digits(2446), {.columns = 30});
            ASSERT_TRUE(a && b);
        }
        peak = std::max(peak, memory_meter::process_heap_in_use());
    }
    std::printf("1000 symbols let go of: the malloc heap's peak %zu B above its start\n", peak - start);
    EXPECT_LT(peak - start, size_t(4) << 20);
}

// The managed bytes of a symbol grow with its text and no faster (counted in
// Debug only): Code 128 of the dearest text, 33 and 132 characters, its
// modules sized exactly (11 a symbol character and 2, a byte each), its text
// and data; then the managed bytes of the largest symbol of each kind,
// printed by this code (the blocks the size classes give) and held under
// their figure. On 4a0644d01 a symbol's bytes were plain: 0 managed
TEST(CodecBarcodeBounds_Tests, ASymbolsManagedBytesGrowWithItsText) {
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "managed memory is counted in Debug only";
    }
    auto gen = [](size_t n) { return shifted(n); };
    auto f = [](const std::string& t) {
        auto b = barcode::code128(t);
        memory_linearity::keep(&b);
        EXPECT_TRUE(b);
    };
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.n = 33, .peak_per_unit = 64, .allocated_per_unit = 64, .which = memory_linearity::memory::managed});
    for (const auto& [name, make] : largest()) {
        memory_meter m;
        auto b = make();
        m.stop();
        const size_t bytes = m.managed().allocated_bytes;
        const size_t modules = size_t(b.width()) * b.height();
        std::printf("%s: %u x %u modules, %zu managed bytes\n", name, b.width(), b.height(), bytes);
        EXPECT_GE(bytes, modules) << name;   // a byte a module, in managed memory
        EXPECT_LT(bytes, modules + modules / 4 + 16384) << name;   // exact modules, their text and the state
    }
}

// ---------------------------------------------------------------- Data Matrix at entry (D9)

TEST(CodecBarcodeBounds_Tests, DataMatrixHoldsAtMostTheLargestSymbolsDigits) {
    static_assert(codec::detail::DataMatrixMostBytes == 3116);   // 144 x 144: 1558 data codewords, two digits each
    EXPECT_TRUE(barcode::datamatrix(std::string(3116, '7')));
    EXPECT_EQ(code_of(barcode::datamatrix(std::string(3117, '7'))), codec::errc::too_large);
    const std::vector<std::byte> digits(3116, std::byte{'7'}), more(3117, std::byte{'7'});
    EXPECT_TRUE(barcode::datamatrix(span<const byte>(digits.data(), digits.size())));
    EXPECT_EQ(code_of(barcode::datamatrix(span<const byte>(more.data(), more.size()))), codec::errc::too_large);
    // GS1: a text past 3116 x 5 / 3 holds more data characters than any symbol
    EXPECT_EQ(code_of(barcode::gs1_datamatrix("(91)" + std::string(5190, '7'))), codec::errc::too_large);
    EXPECT_EQ(code_of(barcode::gs1_datamatrix("(91)" + std::string(91, '7'))), codec::errc::invalid_argument);   // 91 holds 90
}

// ---------------------------------------------------------------- GS1 element strings (D1)

// The review's probe p4, each made on 6c5115d11, each refused now by every
// writer of element strings
TEST(CodecBarcodeBounds_Tests, ElementStringsOutsideTheSpecificationAreRefused) {
    const std::string refused[] = {
        "(10)" + std::string(30, 'A'),   // AI 10 is X..20
        "(10)A#B$C@D",                   // # $ @ are outside character set 82
        "(10)A B",                       // so is the space
        "(21)" + std::string(60, '7'),   // AI 21 is X..20
        "(17)ABCDEF",                    // a date of letters: N6
        "(04)123456789012345",           // an AI the specification does not assign
        "(5000)1",
        "(3106)123456",                  // 310n of N6: at most 5 decimal places (7.8.7)
        "(4330)01234",                   // N6+[-]: six digits
        "(4330)012345+",                 // the sign is '-'
        "(8010)abc",                     // CPID: character set 39, no small letters
        "(8030)AB+C",                    // DigSig: set 64, no '+'
        "(253)123456789012",             // GDTI: N13 first
        "(01)09501101530004",            // a GTIN whose check digit does not match
    };
    for (const std::string& t : refused) {
        for (auto write : gs1_writers) {
            auto r = write(t);
            ASSERT_FALSE(r) << t;
            EXPECT_EQ(r.error().code(), codec::errc::invalid_argument) << t;
        }
    }
}

// Each kind of format, at its length accepted and one past it refused
TEST(CodecBarcodeBounds_Tests, EachKindOfFormatAtItsLengthAndOnePast) {
    struct Case {
        std::string at, past;
    };
    const Case cases[] = {
        {"(11)991231", "(11)9912311"},                                             // N6, a date
        {"(00)106141411234567897", "(00)1061414112345678970"},                     // N18 with its check
        {"(10)" + std::string(20, 'z'), "(10)" + std::string(21, 'z')},            // X..20
        {"(30)12345678", "(30)123456789"},                                         // N..8
        {"(242)123456", "(242)1234567"},                                           // N..6
        {"(253)1234567890128" + std::string(17, 'Q'), "(253)1234567890128" + std::string(18, 'Q')},   // N13+[X..17]
        {"(253)1234567890128", "(253)123456789012"},                               // its optional part left out; one digit short
        {"(4330)000250-", "(4330)000250--"},                                       // N6+[-]
        {"(4330)023020", "(4330)0230200"},
        {"(421)528" + std::string(9, 'K'), "(421)528" + std::string(10, 'K')},     // N3+X..9
        {"(8010)A#-/0" + std::string(25, 'Z'), "(8010)A#-/0" + std::string(26, 'Z')},   // Y..30
        {"(8030)" + std::string(88, '_') + "==", "(8030)" + std::string(89, '_') + "=="},   // Z..90
        {"(3929)300123456789", "(3929)3001234567890123"},                          // 392n, N..15, 9 places
        {"(3943)1020", "(3943)10200"},                                             // 394n, N4
        {"(7036)528ABC", "(7036)528" + std::string(28, 'A')},                      // 703s, N3+X..27
        {"(7258)1A2", "(7258)1A23"},                                               // N1+X1+N1
        {"(99)" + std::string(90, 'x'), "(99)" + std::string(91, 'x')},            // X..90, 91 to 99
    };
    for (const Case& c : cases) {
        SCOPED_TRACE(c.at);
        auto made = barcode::gs1_datamatrix(c.at);
        ASSERT_TRUE(made);
        EXPECT_EQ(code_of(barcode::gs1_datamatrix(c.past)), codec::errc::invalid_argument);
    }
    // character set 82, each of its characters (Table 7-20), and every other
    // printable ASCII character refused
    const std::string set82 = "!\"%&'()*+,-./0123456789:;<=>?ABCDEFGHIJKLMNOPQRSTUVWXYZ_abcdefghijklmnopqrstuvwxyz";
    ASSERT_EQ(set82.size(), 82u);
    for (unsigned c = 0; c < 128; ++c) {
        const bool in = set82.find(char(c)) != std::string::npos;
        if (c == '(') {
            continue;   // the text form starts the next element string at '('
        }
        const std::string t = std::string("(10)A") + char(c) + "B";
        EXPECT_EQ(bool(barcode::gs1_datamatrix(t)), in) << c;
    }
}

// The decimal point's position of 3xxn: at most the digits of its data less
// one, 9 at most (GS1 General Specifications 7.8.7, its examples)
TEST(CodecBarcodeBounds_Tests, ADecimalPointWithinItsData) {
    EXPECT_TRUE(barcode::gs1_datamatrix("(3105)123456"));
    EXPECT_EQ(code_of(barcode::gs1_datamatrix("(3106)123456")), codec::errc::invalid_argument);
    EXPECT_TRUE(barcode::gs1_datamatrix("(3943)1020"));
    EXPECT_EQ(code_of(barcode::gs1_datamatrix("(3944)1020")), codec::errc::invalid_argument);
    EXPECT_TRUE(barcode::gs1_datamatrix("(3923)3000200"));
    EXPECT_TRUE(barcode::gs1_datamatrix("(3926)3000200"));
    EXPECT_EQ(code_of(barcode::gs1_datamatrix("(3927)3000200")), codec::errc::invalid_argument);
    EXPECT_EQ(code_of(barcode::gs1_datamatrix("(3921)1")), codec::errc::invalid_argument);
    EXPECT_TRUE(barcode::gs1_datamatrix("(3920)1"));
}

// GS1-128 carries at most 48 data characters, the AIs and the FNC1
// separators counted, not the leading FNC1 (5.4.4.3); a text past 80
// characters is refused at entry, before it is read
TEST(CodecBarcodeBounds_Tests, Gs1_128HoldsFortyEightDataCharacters) {
    auto at = barcode::gs1_128("(91)" + std::string(46, 'A'));
    ASSERT_TRUE(at);
    EXPECT_EQ(data_of(*at).size(), 48u);
    EXPECT_EQ(code_of(barcode::gs1_128("(91)" + std::string(47, 'A'))), codec::errc::too_large);
    // with a separator: (10) of 20 and FNC1, then (91) of 23: 2 + 20 + 1 + 2 + 23
    auto separated = barcode::gs1_128("(10)" + std::string(20, 'A') + "(91)" + std::string(23, 'B'));
    ASSERT_TRUE(separated);
    EXPECT_EQ(data_of(*separated), "10" + std::string(20, 'A') + "\x1D" "91" + std::string(23, 'B'));
    EXPECT_EQ(code_of(barcode::gs1_128("(10)" + std::string(20, 'A') + "(91)" + std::string(24, 'B'))), codec::errc::too_large);
    EXPECT_EQ(code_of(barcode::gs1_128("(91)" + std::string(77, 'A'))), codec::errc::too_large);   // 81 characters
    // DataBar Expanded and GS1 DataMatrix take more
    EXPECT_TRUE(barcode::gs1_datamatrix("(91)" + std::string(47, 'A')));
}

// The specification's own element strings, written and sent as a scanner
// sends them (GS between element strings of no predefined length)
TEST(CodecBarcodeBounds_Tests, TheSpecificationsExamples) {
    struct Case {
        const char* text;
        std::string data;
    };
    const Case cases[] = {
        {"(01)09521234500001(10)ABC123(11)250504", "0109521234500001" "10ABC123\x1D" "11250504"},   // page 70
        {"(414)9521234500018(254)543LF", "4149521234500018" "254543LF"},                            // page 70
        {"(8003)09524141234564789", "800309524141234564789"},                                       // page 69
        {"(01)90614141000015(3202)000150", "0190614141000015" "3202000150"},                        // page 371
        {"(01)13112345678906(17)010615(10)A123456", "0113112345678906" "17010615" "10A123456"},     // page 392
        {"(01)03812345678908(10)ABCD123456(410)3898765432108", "0103812345678908" "10ABCD123456\x1D" "4103898765432108"},   // page 393
        {"(01)10012345678902(10)ABC123", "0110012345678902" "10ABC123"},                            // page 397
        {"(01)93712345678904(3103)001234", "0193712345678904" "3103001234"},                        // page 401
        {"(91)1A2B3C4D5E", "911A2B3C4D5E"},                                                          // page 401
        {"(21)A1B2C3D4E5F6G7H8", "21A1B2C3D4E5F6G7H8"},                                              // page 401
        {"(01)09501101530003(17)140704(10)AB-123", "0109501101530003" "17140704" "10AB-123"},
    };
    for (const Case& c : cases) {
        SCOPED_TRACE(c.text);
        for (auto write : gs1_writers) {
            auto b = write(c.text);
            if (!b && b.error().code() == codec::errc::too_large) {
                continue;   // DataBar Expanded's 22 characters
            }
            ASSERT_TRUE(b);
            EXPECT_TRUE(b->gs1());
            EXPECT_EQ(data_of(*b), c.data);
        }
    }
}

// Table 7-6's predefined lengths (by the first two digits, the separator's
// rule) and the formats of Table 3-1 held equal over every AI of the table:
// an AI of a predefined length has a fixed format of that length
TEST(CodecBarcodeBounds_Tests, PredefinedLengthsAgreeWithTheFormats) {
    size_t predefined = 0;
    for (const auto& r : codec::detail::Gs1Ais) {
        const std::string ai = r.ai;
        const int fixed = codec::detail::gs1_predefined_length(ai);
        size_t total = ai.size(), varies = 0;
        for (uint8_t k = 0; k < r.parts; ++k) {
            total += r.part[k].max;
            varies += r.part[k].optional || r.part[k].min != r.part[k].max;
        }
        if (fixed) {
            ++predefined;
            EXPECT_EQ(varies, 0u) << ai;
            EXPECT_EQ(size_t(fixed), total) << ai;
        }
        const codec::detail::Gs1Ai* found = codec::detail::gs1_ai(ai);   // the library's row: its contents, not its address (the shared build has the table in the program and in the library)
        ASSERT_NE(found, nullptr) << ai;
        EXPECT_EQ(std::string_view(found->ai), std::string_view(r.ai)) << ai;
        EXPECT_EQ(found->parts, r.parts) << ai;
    }
    EXPECT_EQ(predefined, 72u);   // 00-03, 11-17, 20, the 53 measures 310n-369n, 410-417
    EXPECT_EQ(std::size(codec::detail::Gs1Ais), 214u);
}

// ---------------------------------------------------------------- to_svg as before (D3)

// to_svg is written through detail::StringBuilder, sized once at a bound of
// its output: the document is byte for byte what the code before wrote
// (6c5115d11; its MD5 and size printed by that code) for a QR code of
// version 40, a Data Matrix and a Code 128 with a border and a bar height
// of the program's
TEST(CodecBarcodeBounds_Tests, ToSvgAsBefore) {
    std::string text;
    for (int i = 0; text.size() < 2300; ++i) {
        text += "sgcl " + std::to_string(i * 7919) + " ";
    }
    auto q = codec::qr::encode(text);
    ASSERT_TRUE(q);
    ASSERT_EQ(q->version(), 40);
    const std::string qr = str(q->to_svg(7));
    const std::string dm = str(barcode::datamatrix("SGCL to_svg, a Data Matrix of some size: 0123456789").value().to_svg());
    const std::string bars = str(barcode::code128("SGCL-128 to_svg").value().to_svg(3, 17));
    EXPECT_EQ(qr.size(), 119831u);
    EXPECT_EQ(codec_test::md5(qr.data(), qr.size()), "b1c717b48f5bc41e655421136fa090b3");
    EXPECT_EQ(dm.size(), 3882u);
    EXPECT_EQ(codec_test::md5(dm.data(), dm.size()), "ba67276adaf1678a64f1293891965ab8");
    EXPECT_EQ(bars.size(), 960u);
    EXPECT_EQ(codec_test::md5(bars.data(), bars.size()), "cddefd348c53838b74cdfa544f61c55a");
}

// to_svg at its borders' limits (RULES 7 "Boundaries"): border 0 puts the
// first dark run at the origin, the largest border (UINT32_MAX) at
// 4 294 967 295 with the viewBox past 32 bits, the document's bound holding
// numbers of that size. The first runs from the symbologies: Code 128's start
// B is bars of 2, 1 and 1 modules with spaces of 1, 2 and 4 (ISO/IEC 15417
// Table 1, value 104: 211214); a QR code's finder pattern opens its first row
// with 7 dark modules (ISO/IEC 18004 6.3.3). A handle moved from is the same
// symbol (a move copies its word): the same document
TEST(CodecBarcodeBounds_Tests, ToSvgAtItsBordersAndOfAMovedFromSymbol) {
    auto b = barcode::code128("SGCL");
    ASSERT_TRUE(b);
    const uint32_t w = b->width();
    const std::string at0 = str(b->to_svg(0, 5));
    EXPECT_NE(at0.find("viewBox=\"0 0 " + std::to_string(w) + " 5\""), std::string::npos) << at0;
    EXPECT_NE(at0.find("d=\"M0 0h2v5h-2zM3 0h1v5h-1zM6 0h1v5h-1z"), std::string::npos) << at0;
    const std::string at_max = str(b->to_svg(UINT32_MAX, 5));
    const uint64_t side = uint64_t(w) + 2 * uint64_t(UINT32_MAX), tall = 5 + 2 * uint64_t(UINT32_MAX);
    EXPECT_NE(at_max.find("viewBox=\"0 0 " + std::to_string(side) + " " + std::to_string(tall) + "\""), std::string::npos) << at_max;
    EXPECT_NE(at_max.find("d=\"M4294967295 4294967295h2v5h-2z"), std::string::npos) << at_max;

    auto q = codec::qr::encode("SGCL");
    ASSERT_TRUE(q);
    const std::string q0 = str(q->to_svg(0));
    EXPECT_NE(q0.find("viewBox=\"0 0 21 21\""), std::string::npos) << q0;
    EXPECT_NE(q0.find("d=\"M0 0h7v1h-7z"), std::string::npos) << q0;
    const std::string qmax = str(q->to_svg(UINT32_MAX));
    EXPECT_NE(qmax.find("viewBox=\"0 0 8589934611 8589934611\""), std::string::npos) << qmax.substr(0, 200);
    EXPECT_NE(qmax.find("d=\"M4294967295 4294967295h7v1h-7z"), std::string::npos) << qmax.substr(0, 300);

    barcode moved = *b;
    barcode to = std::move(moved);
    EXPECT_EQ(str(moved.to_svg()), str(to.to_svg()));
    EXPECT_EQ(moved.width(), w);
    EXPECT_EQ(str(moved.text()), "SGCL");
    codec::qr qm = *q;
    codec::qr qt = std::move(qm);
    EXPECT_EQ(str(qm.to_svg()), str(qt.to_svg()));
}
