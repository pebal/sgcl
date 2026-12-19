//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// codec: PDF417 (barcode.h, detail/pdf417.h). The pattern tables against the
// standard's rules (17 modules, four bars and four spaces of 1 to 6, each
// cluster's number, no pattern twice); then every symbol read back by a
// reader of the test's own: its rows and their clusters, the row indicators
// (rows, columns, level), the Reed–Solomon syndromes over GF(929) all zero,
// the length descriptor, and the compactions undone (text in its four
// sub-modes, bytes, digits) to the data; then Vision (the system's reader)
// reads the symbols to their data: texts, digits, bytes, every level, the
// columns, compact symbols, an IATA boarding pass and an AAMVA record; the
// refusals and the bounds.
#include <tests/codec/oracle.h>
#include <src/codec/detail/pdf417.h>   // PDF417's tables and encoder (the library's, DESIGN 571)
#include <src/codec/detail/pdf417_patterns.h>

#include <algorithm>
#include <cstring>
#include <map>
#include <random>
#include <string>
#include <vector>

using namespace sgcl;
using namespace codec_test;

namespace {
    std::string scratch(const std::string& name) {
        return (scratch_path("sgcl_codec_pdf417_tests") / name).string();
    }

    unsigned widths_cluster(uint32_t p) {
        // p: 17 bits, the first module (a bar) the highest; the 8 widths
        int w[8] = {};
        int e = 0;
        int bit = 1;
        for (int i = 16; i >= 0; --i) {
            const int b = (p >> i) & 1;
            if (i < 16 && b != bit) {
                ++e;
                bit = b;
            }
            if (e < 8) {
                ++w[e];
            }
        }
        return unsigned((w[0] - w[2] + w[4] - w[6] + 9) % 9);
    }

    struct Read {
        bool ok = false;
        std::string why;
        uint32_t rows = 0, cols = 0;
        int level = -1;
        std::vector<unsigned> words;
    };

    // the symbol's codewords from its modules
    Read read_symbol(const codec::barcode& b, bool compact) {
        Read r;
        std::map<uint32_t, unsigned> inverse[3];
        for (unsigned k = 0; k < 3; ++k) {
            for (unsigned v = 0; v < 929; ++v) {
                inverse[k][0x10000u | codec::detail::Pdf417Patterns[k][v]] = v;
            }
        }
        if (b.height() % 3) {
            r.why = "height not three a row";
            return r;
        }
        r.rows = b.height() / 3;
        const uint32_t w = b.width();
        const uint32_t cols = compact ? (w - 1) / 17 - 2 : (w - 35) / 17 - 2;
        if ((compact ? 17 * (cols + 2) + 1 : 17 * (cols + 2) + 35) != w) {
            r.why = "width";
            return r;
        }
        r.cols = cols;
        std::vector<unsigned> left(r.rows), right(r.rows);
        for (uint32_t row = 0; row < r.rows; ++row) {
            for (uint32_t k = 1; k < 3; ++k) {
                for (uint32_t x = 0; x < w; ++x) {
                    if (b.dark(x, 3 * row + k) != b.dark(x, 3 * row)) {
                        r.why = "a row's lines differ";
                        return r;
                    }
                }
            }
            auto pattern = [&](uint32_t at) {
                uint32_t p = 0;
                for (uint32_t i = 0; i < 17; ++i) {
                    p = p << 1 | uint32_t(b.dark(at + i, 3 * row));
                }
                return p;
            };
            if (pattern(0) != 0x1fea8) {   // 81111113
                r.why = "start pattern";
                return r;
            }
            const unsigned cluster = row % 3;
            auto value = [&](uint32_t at, unsigned& v) {
                const uint32_t p = pattern(at);
                if (widths_cluster(p) != 3 * cluster) {
                    return false;
                }
                auto it = inverse[cluster].find(p);
                if (it == inverse[cluster].end()) {
                    return false;
                }
                v = it->second;
                return true;
            };
            if (!value(17, left[row])) {
                r.why = "left indicator";
                return r;
            }
            for (uint32_t c = 0; c < cols; ++c) {
                unsigned v;
                if (!value(34 + 17 * c, v)) {
                    r.why = "codeword";
                    return r;
                }
                r.words.push_back(v);
            }
            if (compact) {
                if (!b.dark(w - 1, 3 * row)) {
                    r.why = "compact end";
                    return r;
                }
            } else {
                if (!value(34 + 17 * cols, right[row])) {
                    r.why = "right indicator";
                    return r;
                }
                std::string stop;
                for (uint32_t i = w - 18; i < w; ++i) {
                    stop += b.dark(i, 3 * row) ? '1' : '0';
                }
                if (stop != "111111101000101001") {   // 711311121
                    r.why = "stop pattern";
                    return r;
                }
            }
        }
        // the indicators: rows, columns and level spread over three rows
        const unsigned rr = r.rows - 1, cc = cols - 1;
        int level = -1;
        for (uint32_t row = 0; row < r.rows; ++row) {
            const unsigned x = 30 * (row / 3), cl = row % 3;
            const unsigned l = left[row] - x;
            if (left[row] < x) {
                r.why = "indicator base";
                return r;
            }
            if (cl == 0 && l != rr / 3) {
                r.why = "left indicator rows";
                return r;
            }
            if (cl == 2 && l != cc) {
                r.why = "left indicator columns";
                return r;
            }
            if (cl == 1) {
                if ((l - rr % 3) % 3 != 0) {
                    r.why = "left indicator level";
                    return r;
                }
                level = int((l - rr % 3) / 3);
            }
            if (!compact) {
                const unsigned q = right[row] - x;
                if ((cl == 0 && q != cc) || (cl == 1 && q != rr / 3) || (cl == 2 && q != unsigned(level) * 3 + rr % 3)) {
                    r.why = "right indicator";
                    return r;
                }
            }
        }
        r.level = level;
        // Reed–Solomon: the codewords as a polynomial, zero at 3^1..3^k
        const size_t k = size_t(2) << level;
        unsigned root = 1;
        for (size_t j = 1; j <= k; ++j) {
            root = root * 3 % 929;
            uint64_t s = 0;
            for (unsigned c : r.words) {
                s = (s * root + c) % 929;
            }
            if (s) {
                r.why = "syndrome " + std::to_string(j);
                return r;
            }
        }
        if (r.words[0] != r.words.size() - k) {
            r.why = "length descriptor";
            return r;
        }
        r.ok = true;
        return r;
    }

    // the data from the codewords: text, bytes, digits
    std::string undo(const std::vector<unsigned>& all) {
        const std::vector<unsigned> cw(all.begin() + 1, all.begin() + all[0]);
        std::string out;
        static const char Mixed[] = "0123456789&\r\t,:#-.$/+%*=^";
        static const char Punct[] = ";<>@[\\]_`~!\r\t,:\n-.$/\"|*()?{}'";
        size_t i = 0;
        int mode = 900;
        while (i < cw.size()) {
            if (cw[i] >= 900) {
                mode = int(cw[i++]);
                continue;
            }
            size_t end = i;
            while (end < cw.size() && cw[end] < 900) {
                ++end;
            }
            if (mode == 900) {
                std::vector<int> v;
                for (size_t j = i; j < end; ++j) {
                    v.push_back(int(cw[j] / 30));
                    v.push_back(int(cw[j] % 30));
                }
                int sub = 0, shift = -1;   // 0 alpha, 1 lower, 2 mixed, 3 punct
                for (size_t j = 0; j < v.size(); ++j) {
                    const int s = shift >= 0 ? shift : sub;
                    const int x = v[j];
                    shift = -1;
                    if (s == 0 || s == 1) {
                        if (x < 26) {
                            out += char((s == 0 ? 'A' : 'a') + x);
                        } else if (x == 26) {
                            out += ' ';
                        } else if (x == 27) {
                            if (s == 0) {
                                sub = 1;
                            } else {
                                shift = 0;
                            }
                        } else if (x == 28) {
                            sub = 2;
                        } else {
                            shift = 3;
                        }
                    } else if (s == 2) {
                        if (x < 25) {
                            out += Mixed[x];
                        } else if (x == 25) {
                            sub = 3;
                        } else if (x == 26) {
                            out += ' ';
                        } else if (x == 27) {
                            sub = 1;
                        } else if (x == 28) {
                            sub = 0;
                        } else {
                            shift = 3;
                        }
                    } else {
                        if (x < 29) {
                            out += Punct[x];
                        } else {
                            sub = 0;
                        }
                    }
                }
            } else if (mode == 901 || mode == 924) {
                const size_t n = end - i;
                const size_t singles = mode == 924 ? 0 : (n % 5 ? n % 5 : 5);
                size_t j = i;
                for (; j + singles < end; j += 5) {
                    uint64_t v = 0;
                    for (int q = 0; q < 5; ++q) {
                        v = v * 900 + cw[j + size_t(q)];
                    }
                    for (int q = 5; q >= 0; --q) {
                        out += char((v >> (8 * q)) & 0xff);
                    }
                }
                for (; j < end; ++j) {
                    out += char(cw[j]);
                }
            } else if (mode == 902) {
                for (size_t j = i; j < end; j += 15) {
                    std::vector<unsigned> dec(1, 0);   // little-endian decimal
                    for (size_t q = j; q < std::min(end, j + 15); ++q) {
                        unsigned carry = cw[q];
                        for (auto& d : dec) {
                            const unsigned t = d * 900 + carry;
                            d = t % 10;
                            carry = t / 10;
                        }
                        while (carry) {
                            dec.push_back(carry % 10);
                            carry /= 10;
                        }
                    }
                    for (size_t q = dec.size() - 1; q-- > 0;) {   // the leading 1 dropped
                        out += char('0' + dec[q]);
                    }
                }
            }
            i = end;
        }
        return out;
    }

    void expect_reads(const codec::barcode& b, const std::string& data, bool compact, const std::string& what) {
        const Read r = read_symbol(b, compact);
        ASSERT_TRUE(r.ok) << what << ": " << r.why;
        EXPECT_EQ(undo(r.words), data) << what;
    }

    // what Vision reads (its payload text), empty when nothing
    std::string vision(const codec::barcode& b, uint32_t scale, const std::string& name) {
        const std::string& exe = barcode_oracle();
        const std::string path = scratch(name + ".png");
        if (exe.empty() || !b.to_image(scale).save(path.c_str())) {
            return {};
        }
        auto out = run_text("'" + exe + "' '" + path + "'");
        if (!out) {
            return {};
        }
        const size_t tab = out->find('\t');
        if (tab == std::string::npos || out->substr(0, tab).find("PDF417") == std::string::npos) {
            return {};
        }
        std::string bytes;
        for (size_t i = tab + 1; i + 1 < out->size() && (*out)[i] != '\n'; i += 2) {
            bytes += char(std::stoi(out->substr(i, 2), nullptr, 16));
        }
        return bytes;
    }

    const std::string Bcbp = "M1DESMARAIS/LUC       EABC123 YULFRAAC 0834 326J001A0025 100";
    const std::string Aamva = std::string("@\n\x1e\rANSI 636000090002DL00410278ZV03190008DL") +
                              "DAQT64235789\nDCSSAMPLE\nDDEN\nDACMICHAEL\nDDFN\nDADJOHN\nDDGN\nDCUJR\nDCAD\nDCBK\nDCDPH\nDBD06062016\n"
                              "DBB06061986\nDBA12102024\nDBC1\nDAU068 in\nDAYBRO\nDAG2300 WEST BROAD STREET\nDAIRICHMOND\nDAJVA\n"
                              "DAK232690000  \nDCF2424244747474786102204\nDCGUSA\nDCK123456789\nDDAF\nDDB06062008\nDDC06062009\nDDD1\r";
}

TEST(CodecPdf417, PatternTables) {
    for (unsigned k = 0; k < 3; ++k) {
        std::map<uint32_t, int> seen;
        for (unsigned v = 0; v < 929; ++v) {
            const uint32_t p = 0x10000u | codec::detail::Pdf417Patterns[k][v];
            ASSERT_EQ(p & 1, 0u) << k << " " << v;   // ends in a space
            // four bars and four spaces, each 1 to 6 modules
            int runs = 1, len = 1, longest = 1;
            for (int i = 15; i >= 0; --i) {
                if (((p >> i) & 1) == ((p >> (i + 1)) & 1)) {
                    longest = std::max(longest, ++len);
                } else {
                    ++runs;
                    len = 1;
                }
            }
            ASSERT_EQ(runs, 8) << k << " " << v;
            ASSERT_LE(longest, 6) << k << " " << v;
            ASSERT_EQ(widths_cluster(p), 3 * k) << k << " " << v;
            ASSERT_TRUE(seen.emplace(p, int(v)).second) << k << " " << v << " also " << seen[p];
        }
    }
}

TEST(CodecPdf417, Compactions) {
    using namespace codec::detail::pdf417;
    auto bytes_of = [](const std::string& s) { return std::vector<uint8_t>(s.begin(), s.end()); };
    // text: two values a codeword, Alpha first; ll, ml, ps; an odd count padded
    EXPECT_EQ(compact_data(bytes_of("AB")), (std::vector<unsigned>{30 * 0 + 1}));
    EXPECT_EQ(compact_data(bytes_of("ABC")), (std::vector<unsigned>{1, 30 * 2 + 29}));
    EXPECT_EQ(compact_data(bytes_of("Ab")), (std::vector<unsigned>{30 * 0 + 27, 30 * 1 + 29}));
    EXPECT_EQ(compact_data(bytes_of("A1")), (std::vector<unsigned>{30 * 0 + 28, 30 * 1 + 29}));
    EXPECT_EQ(compact_data(bytes_of("A;")), (std::vector<unsigned>{30 * 0 + 29, 30 * 0 + 29}));
    // digits: 13 and more in numeric compaction, "1" before them, base 900
    EXPECT_EQ(compact_data(bytes_of("0000000000000")), (std::vector<unsigned>{902, 15, 217, 379, 11, 100}));   // 10^13 in base 900
    // bytes: six in five of base 900
    std::vector<uint8_t> six = {0, 0, 0, 0, 0, 1};
    EXPECT_EQ(compact_data(six), (std::vector<unsigned>{924, 0, 0, 0, 0, 1}));
    std::vector<uint8_t> seven = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x80};
    // 2^48 - 1 in base 900, then the seventh byte alone
    EXPECT_EQ(compact_data(seven), (std::vector<unsigned>{901, 429, 11, 71, 222, 855, 0x80}));
    // Reed–Solomon: the codeword polynomial is zero at 3^1..3^k
    std::mt19937 rng(1);
    for (size_t k : {2u, 4u, 8u, 64u, 512u}) {
        std::vector<unsigned> data(30);
        for (auto& d : data) {
            d = rng() % 929;
        }
        std::vector<unsigned> all = data;
        const auto ec = check(data, k);
        ASSERT_EQ(ec.size(), k);
        all.insert(all.end(), ec.begin(), ec.end());
        unsigned root = 1;
        for (size_t j = 1; j <= k; ++j) {
            root = root * 3 % 929;
            uint64_t s = 0;
            for (unsigned c : all) {
                s = (s * root + c) % 929;
            }
            ASSERT_EQ(s, 0u) << k << " " << j;
        }
    }
    EXPECT_EQ(recommended_level(40), 2);
    EXPECT_EQ(recommended_level(41), 3);
    EXPECT_EQ(recommended_level(320), 4);
    EXPECT_EQ(recommended_level(321), 5);
}

TEST(CodecPdf417, ReadBackOwnReader) {
    std::mt19937 rng(7);
    std::vector<std::string> texts = {"A", "PDF417", "Hello, World!", "lower and UPPER and 12345", "0123456789012345678901234567890123456789012345678901",
                                      "mixed: a;b<c>d@e[f]g_h`i~j!k\"l|m*n(o)p?q{r}s't\n\tz", Bcbp, Aamva};
    std::string bin;
    for (int i = 0; i < 300; ++i) {
        bin += char(rng());
    }
    texts.push_back(bin);
    texts.push_back(bin.substr(0, 6));
    texts.push_back(bin.substr(0, 12) + "TEXT RUN HERE" + "12345678901234567" + bin.substr(0, 1));
    for (const auto& t : texts) {
        for (bool compact : {false, true}) {
            auto b = codec::barcode::pdf417(span<const byte>(reinterpret_cast<const byte*>(t.data()), t.size()), {.compact = compact});
            ASSERT_TRUE(b) << t;
            EXPECT_EQ(b->type(), codec::barcode::kind::pdf417);
            EXPECT_FALSE(b->linear());
            EXPECT_EQ(b->quiet_zone(), 2u);
            EXPECT_EQ(std::string(b->text().data(), b->text().size()), t);
            expect_reads(*b, t, compact, t.substr(0, 20));
        }
    }
    // every level, columns from 1 to 30
    for (int level = 0; level <= 8; ++level) {
        auto b = codec::barcode::pdf417("LEVELS OF PDF417", {.level = level});
        ASSERT_TRUE(b) << level;
        const Read r = read_symbol(*b, false);
        ASSERT_TRUE(r.ok) << level << ": " << r.why;
        EXPECT_EQ(r.level, level);
        EXPECT_EQ(undo(r.words), "LEVELS OF PDF417");
    }
    for (uint32_t c = 1; c <= 30; ++c) {
        auto b = codec::barcode::pdf417("COLUMNS 0123456789", {.columns = c});
        ASSERT_TRUE(b) << c;
        const Read r = read_symbol(*b, false);
        ASSERT_TRUE(r.ok) << c << ": " << r.why;
        EXPECT_EQ(r.cols, c);
        EXPECT_GE(r.rows, 3u);
    }
    // the recommended level by the data's size
    EXPECT_EQ(read_symbol(*codec::barcode::pdf417("A"), false).level, 2);
    EXPECT_EQ(read_symbol(*codec::barcode::pdf417(string(std::string(400, 'x').c_str())), false).level, 4);
}

TEST(CodecPdf417, LimitsAndRefusals) {
    EXPECT_EQ(codec::barcode::pdf417("").error().code(), codec::errc::invalid_argument);
    EXPECT_THROW((void)codec::barcode::pdf417("A", {.level = 9}), std::invalid_argument);
    EXPECT_THROW((void)codec::barcode::pdf417("A", {.level = -2}), std::invalid_argument);
    EXPECT_THROW((void)codec::barcode::pdf417("A", {.columns = 31}), std::invalid_argument);
    // the largest: 928 codewords; digits are the densest (about 2.93 a codeword)
    const std::string digits(2600, '7');
    auto big = codec::barcode::pdf417(string(digits.c_str()), {.level = 0});
    ASSERT_TRUE(big);
    expect_reads(*big, digits, false, "2600 digits");
    EXPECT_EQ(codec::barcode::pdf417(string(std::string(2800, '7').c_str()), {.level = 0}).error().code(), codec::errc::too_large);
    EXPECT_EQ(codec::barcode::pdf417(string(std::string(1200, 'x').c_str()), {.level = 8}).error().code(), codec::errc::too_large);
    // one column holds at most 90 rows
    EXPECT_EQ(codec::barcode::pdf417(string(std::string(400, 'X').c_str()), {.columns = 1}).error().code(), codec::errc::too_large);
    // the auto level comes down for a large symbol
    std::string bytes(1100, '\x01');
    auto lowered = codec::barcode::pdf417(span<const byte>(reinterpret_cast<const byte*>(bytes.data()), bytes.size()));
    ASSERT_TRUE(lowered);
    const Read r = read_symbol(*lowered, false);
    ASSERT_TRUE(r.ok) << r.why;
    EXPECT_LT(r.level, 5);
    EXPECT_LE(r.words.size(), 928u);
    // sizes: 17 a codeword and 35 or 1 more
    auto s = codec::barcode::pdf417("SIZE", {.columns = 4});
    EXPECT_EQ(s->width(), 17u * 6 + 35);
    EXPECT_EQ(s->height() % 3, 0u);
    auto c = codec::barcode::pdf417("SIZE", {.columns = 4, .compact = true});
    EXPECT_EQ(c->width(), 17u * 6 + 1);
    // the image: the quiet zone of two modules round it
    const codec::image im = s->to_image(2);
    EXPECT_EQ(im.width(), (s->width() + 4) * 2);
    EXPECT_EQ(im.height(), (s->height() + 4) * 2);
}

TEST(CodecPdf417, VisionReadsThem) {
    if (barcode_oracle().empty()) {
        GTEST_SKIP() << "no Vision";
    }
    auto expect_vision = [](const codec::barcode& b, const std::string& want, const std::string& name) {
        const std::string got = vision(b, 3, name);
        EXPECT_EQ(got, want) << name;
    };
    for (const char* t : {"PDF417", "Hello, World!", "lower and UPPER 0123 ;!?", "1234567890123456789012345678901234567890"}) {
        expect_vision(*codec::barcode::pdf417(t), t, std::string("text_") + std::to_string(std::strlen(t)));
        expect_vision(*codec::barcode::pdf417(t, {.compact = true}), t, std::string("compact_") + std::to_string(std::strlen(t)));
    }
    expect_vision(*codec::barcode::pdf417(string(Bcbp.c_str())), Bcbp, "bcbp");
    expect_vision(*codec::barcode::pdf417(string(Aamva.c_str()), {.level = 5, .columns = 8}), Aamva, "aamva");
    for (int level : {0, 1, 4, 8}) {
        expect_vision(*codec::barcode::pdf417("ERROR CORRECTION", {.level = level}), "ERROR CORRECTION", "level_" + std::to_string(level));
    }
    // Vision reads no symbol of three rows much wider than tall (nor Core
    // Image's own): the wide ones of a long text
    std::string long_text;
    std::mt19937 rng(3);
    for (int i = 0; i < 700; ++i) {
        long_text += char(32 + rng() % 95);
    }
    for (uint32_t c : {1u, 3u, 10u, 20u, 30u}) {
        const std::string t = c <= 3 ? std::string("SOME COLUMNS of text 42") : long_text;
        expect_vision(*codec::barcode::pdf417(string(t.c_str()), {.columns = c}), t, "columns_" + std::to_string(c));
    }
    // bytes of printable ASCII in byte compaction (between digit runs)
    const std::string mixed = "1234567890123456#$%&1234567890123456";
    expect_vision(*codec::barcode::pdf417(string(mixed.c_str())), mixed, "mixed_modes");
    expect_vision(*codec::barcode::pdf417(string(long_text.c_str())), long_text, "long");
}
