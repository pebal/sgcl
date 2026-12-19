//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The shared text kernels (src/core/detail/text_simd.h, src/core/text_simd.cpp)
// against byte-at-a-time oracles written here from the definitions: every
// length 0..80 and the block boundaries (16, 32, 64), unaligned starts,
// every byte value, random texts. The UTF-8 oracle follows the table of
// well-formed sequences of RFC 3629 §4 (Unicode Table 3-7).
#include <tests/types.h>
#include <src/core/detail/text_simd.h>

#include <cstring>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {
    namespace ts = sgcl::detail::text_simd;

    // RFC 3629 §4: the ranges of each byte of a well-formed sequence
    bool oracle_valid(std::string_view s) {
        auto in = [](unsigned char b, unsigned lo, unsigned hi) { return b >= lo && b <= hi; };
        size_t i = 0;
        while (i < s.size()) {
            auto b = [&](size_t k) { return i + k < s.size() ? static_cast<unsigned char>(s[i + k]) : 0x100u; };
            unsigned c0 = b(0);
            if (c0 <= 0x7F) {
                i += 1;
            } else if (in(c0, 0xC2, 0xDF)) {
                if (!in(b(1), 0x80, 0xBF)) return false;
                i += 2;
            } else if (c0 == 0xE0) {
                if (!in(b(1), 0xA0, 0xBF) || !in(b(2), 0x80, 0xBF)) return false;
                i += 3;
            } else if (in(c0, 0xE1, 0xEC) || in(c0, 0xEE, 0xEF)) {
                if (!in(b(1), 0x80, 0xBF) || !in(b(2), 0x80, 0xBF)) return false;
                i += 3;
            } else if (c0 == 0xED) {
                if (!in(b(1), 0x80, 0x9F) || !in(b(2), 0x80, 0xBF)) return false;
                i += 3;
            } else if (c0 == 0xF0) {
                if (!in(b(1), 0x90, 0xBF) || !in(b(2), 0x80, 0xBF) || !in(b(3), 0x80, 0xBF)) return false;
                i += 4;
            } else if (in(c0, 0xF1, 0xF3)) {
                if (!in(b(1), 0x80, 0xBF) || !in(b(2), 0x80, 0xBF) || !in(b(3), 0x80, 0xBF)) return false;
                i += 4;
            } else if (c0 == 0xF4) {
                if (!in(b(1), 0x80, 0x8F) || !in(b(2), 0x80, 0xBF) || !in(b(3), 0x80, 0xBF)) return false;
                i += 4;
            } else {
                return false;
            }
        }
        return true;
    }

    // utf8_valid, and on x86 its SSSE3 form called whatever the gate says
    // (the form a machine with the `wide` gate takes from 32 bytes on): a
    // disagreement is reported as a wrong answer
    bool kernel_valid(std::string_view s) {
        bool v = sgcl::detail::utf8_valid(s.data(), s.size());
#if defined(SGCL_CPU_X86)
        if (__builtin_cpu_supports("ssse3")) {
            bool w = ts::utf8_valid_wide(s.data(), s.size());
            EXPECT_EQ(w, v) << "the SSSE3 form disagrees, " << s.size() << " bytes";
        }
#endif
        return v;
    }

    // A random well-formed text: ASCII with code points of every width
    std::string random_text(std::mt19937& rng, size_t points, int ascii_percent) {
        std::string s;
        std::uniform_int_distribution<int> pct(0, 99);
        for (size_t k = 0; k < points; ++k) {
            char32_t c;
            if (pct(rng) < ascii_percent) {
                c = char32_t(rng() % 0x80);
            } else {
                switch (rng() % 3) {
                case 0: c = char32_t(0x80 + rng() % (0x800 - 0x80)); break;
                case 1: do { c = char32_t(0x800 + rng() % (0x10000 - 0x800)); } while (c >= 0xD800 && c <= 0xDFFF); break;
                default: c = char32_t(0x10000 + rng() % (0x110000 - 0x10000)); break;
                }
            }
            char b[4];
            s.append(b, utf8::encode(c, b));
        }
        return s;
    }

    // The text at an unaligned place of a larger buffer, so that the
    // kernels' loads start anywhere
    struct Placed {
        std::vector<char> buffer;
        std::string_view view;

        Placed(std::string_view s, size_t offset) : buffer(s.size() + offset + 1, '\x55') {
            std::copy(s.begin(), s.end(), buffer.begin() + std::ptrdiff_t(offset));
            view = std::string_view(buffer.data() + offset, s.size());
        }
    };
}

TEST(TextSimd_Tests, Utf8EveryPairAtEveryBlockEdge) {
    // Every two bytes after ASCII and before ASCII, at the places where a
    // block ends (the context crosses from one block to the next)
    for (size_t at : {0, 14, 15, 16, 31, 32, 47, 62, 63, 64}) {
        std::string s(at + 2 + 70, 'a');
        for (unsigned a = 0x80; a < 0x100; ++a) {
            for (unsigned b = 0; b < 0x100; ++b) {
                s[at] = char(a);
                s[at + 1] = char(b);
                ASSERT_EQ(kernel_valid(s), oracle_valid(s)) << "at " << at << " bytes " << a << " " << b;
                // the pair at the very end: a sequence the text does not finish
                std::string_view tail(s.data(), at + 2);
                ASSERT_EQ(kernel_valid(tail), oracle_valid(tail)) << "end at " << at << " bytes " << a << " " << b;
            }
        }
    }
}

TEST(TextSimd_Tests, Utf8EveryTripleAcrossABlock) {
    // Every leading byte with every second and third byte, the sequence
    // across the edge of the first block
    std::string s(13, 'x');
    s += "...";
    s += std::string(40, 'y');
    for (unsigned a = 0xC0; a < 0x100; ++a) {
        for (unsigned b = 0x70; b < 0xC8; ++b) {
            for (unsigned c = 0x70; c < 0xC8; ++c) {
                s[13] = char(a);
                s[14] = char(b);
                s[15] = char(c);
                ASSERT_EQ(kernel_valid(s), oracle_valid(s)) << a << " " << b << " " << c;
            }
        }
    }
}

TEST(TextSimd_Tests, Utf8RandomTextsAndMutations) {
    std::mt19937 rng(20261014);
    for (int round = 0; round < 3000; ++round) {
        std::string s = random_text(rng, rng() % 120, int(rng() % 101));
        Placed placed(s, rng() % 16);
        ASSERT_TRUE(kernel_valid(placed.view)) << round;
        ASSERT_TRUE(oracle_valid(s));
        if (s.empty()) {
            continue;
        }
        // one byte changed, one cut at the end, one byte inserted
        std::string m = s;
        m[rng() % m.size()] = char(rng());
        ASSERT_EQ(kernel_valid(m), oracle_valid(m)) << round;
        std::string cut = s.substr(0, rng() % s.size());
        ASSERT_EQ(kernel_valid(cut), oracle_valid(cut)) << round;
        std::string ins = s;
        ins.insert(ins.begin() + std::ptrdiff_t(rng() % (ins.size() + 1)), char(0x80 + rng() % 0x80));
        ASSERT_EQ(kernel_valid(ins), oracle_valid(ins)) << round;
    }
    // random bytes, every length to 80
    for (int round = 0; round < 20000; ++round) {
        std::string s(rng() % 81, '\0');
        for (char& c : s) {
            c = char(rng());
        }
        ASSERT_EQ(kernel_valid(s), oracle_valid(s)) << round;
    }
}

TEST(TextSimd_Tests, Utf8Boundaries) {
    EXPECT_TRUE(kernel_valid({}));
    EXPECT_TRUE(utf8::valid(std::string_view("\xEF\xBF\xBD")));   // U+FFFD itself
    EXPECT_TRUE(utf8::valid(std::string_view("\xF4\x8F\xBF\xBF")));   // U+10FFFF
    EXPECT_FALSE(utf8::valid(std::string_view("\xF4\x90\x80\x80")));   // past U+10FFFF
    EXPECT_FALSE(utf8::valid(std::string_view("\xED\xA0\x80")));       // a surrogate
    EXPECT_FALSE(utf8::valid(std::string_view("\xC0\xAF")));           // overlong
    EXPECT_FALSE(utf8::valid(std::string_view("\xE0\x80\xAF")));
    EXPECT_FALSE(utf8::valid(std::string_view("\xF0\x80\x80\xAF")));
    // a sequence cut by the end of the text, the text a block long exactly
    for (size_t n : {16, 32, 64, 128}) {
        for (std::string_view seq : {"\xC3", "\xE2\x82", "\xF0\x9F\x98"}) {
            std::string s(n - seq.size(), 'a');
            s += seq;
            EXPECT_FALSE(kernel_valid(s)) << n;
            EXPECT_TRUE(kernel_valid(s + "\x80")) << n;   // the sequence finished
            EXPECT_FALSE(kernel_valid(s + std::string(70, 'b')));
        }
    }
    // a valid text a long ASCII run after a sequence ending a block of 64
    std::string s(62, 'a');
    s += "\xC3\xB3";
    s += std::string(200, 'b');
    EXPECT_TRUE(kernel_valid(s));
    s[63] = 'c';
    EXPECT_FALSE(kernel_valid(s));
}

TEST(TextSimd_Tests, AsciiPrefixEveryPlaceAndOffset) {
    for (size_t n = 0; n <= 100; ++n) {
        for (size_t offset = 0; offset < 16; offset += 5) {
            std::string s(n, 'q');
            Placed all(s, offset);
            ASSERT_EQ(sgcl::detail::ascii_prefix(all.view.data(), n), n);
            ASSERT_EQ(utf8::ascii_run(all.view), n);
            for (size_t k = 0; k < n; ++k) {
                for (unsigned high : {0x80u, 0xC3u, 0xFFu}) {
                    std::string t = s;
                    t[k] = char(high);
                    Placed placed(t, offset);
                    ASSERT_EQ(sgcl::detail::ascii_prefix(placed.view.data(), n), k) << n << " " << k;
                    ASSERT_EQ(utf8::ascii_run(placed.view), k) << n << " " << k;
                    ASSERT_EQ(utf8::ascii_run(placed.view, k), 0u);
                    if (k + 1 <= n) {
                        ASSERT_EQ(utf8::ascii_run(placed.view, k + 1), n - k - 1);
                    }
                }
            }
        }
    }
    EXPECT_EQ(utf8::ascii_run("abc", 3), 0u);
    EXPECT_EQ(utf8::ascii_run("abc", std::string_view::npos), 0u);
}

TEST(TextSimd_Tests, SmallSetAndClassEveryByte) {
    // Each byte value as the only member found, at every place of texts of
    // every length to 80 (the rest a filler not in the sets)
    const auto set = ts::small_set('&', '<', '\0');
    constexpr ts::ByteClass cls = ts::byte_class("\\`*_[]!<&\n\r");
    static_assert(cls.exact);
    for (size_t n = 0; n <= 80; ++n) {
        std::string s(n, 'z');
        for (unsigned b = 0; b < 256; ++b) {
            for (size_t k : {size_t(0), n / 3, n > 0 ? n - 1 : 0}) {
                if (k >= n) {
                    continue;
                }
                std::string t = s;
                t[k] = char(b);
                Placed placed(t, (b + k) % 16);
                const char* p = placed.view.data();
                const char* end = p + n;
                bool in_set = b == '&' || b == '<' || b == 0;
                ASSERT_EQ(ts::find_first_of(p, end, set) - p, std::ptrdiff_t(in_set ? k : n)) << n << " " << b << " " << k;
                bool in_class = std::string_view("\\`*_[]!<&\n\r").find(char(b)) != std::string_view::npos;
                ASSERT_EQ(ts::find_in_class(p, end, cls) - p, std::ptrdiff_t(in_class ? k : n)) << n << " " << b << " " << k;
#if defined(SGCL_CPU_X86)
                if (__builtin_cpu_supports("ssse3")) {
                    ASSERT_EQ(ts::find_in_nibbles_wide(p, end, cls.low, cls.high, cls.member) - p,
                              std::ptrdiff_t(in_class ? k : n));
                }
#endif
                ASSERT_EQ(ts::find_non_ascii(p, end) - p, std::ptrdiff_t(b >= 0x80 ? k : n));
            }
        }
    }
}

// nibble_tables against the definition: the groups of high nibbles with
// the same set of low nibbles, in the order of their first high nibble,
// a bit each; more than eight groups refused with zero tables
TEST(TextSimd_Tests, NibbleTablesMatchTheDefinition) {
    std::mt19937_64 rng(5);
    for (int round = 0; round < 2000; ++round) {
        uint64_t member[4] = {};
        const int shape = round % 5;
        for (auto& w : member) {
            w = shape == 0 ? rng() : shape == 1 ? rng() & rng() & rng() : shape == 2 ? (rng() & 0xFFFF000000000000ull) : 0;
        }
        if (shape >= 3) {
            for (int k = 0, n = 1 + int(rng() % (shape == 3 ? 10 : 40)); k < n; ++k) {
                unsigned b = unsigned(rng() % 256);
                member[b >> 6] |= uint64_t(1) << (b & 63);
            }
        }
        uint8_t low[16], high[16];
        const bool fits = sgcl::detail::nibble_tables(member, low, high);
        uint16_t rows[16] = {}, groups[16] = {};
        unsigned count = 0;
        uint8_t want_high[16] = {};
        for (unsigned b = 0; b < 256; ++b) {
            if ((member[b >> 6] >> (b & 63)) & 1) {
                rows[b >> 4] = uint16_t(rows[b >> 4] | (1u << (b & 15)));
            }
        }
        for (unsigned h = 0; h < 16; ++h) {
            if (!rows[h]) {
                continue;
            }
            unsigned g = 0;
            while (g < count && groups[g] != rows[h]) {
                ++g;
            }
            if (g == count) {
                groups[count++] = rows[h];
            }
            want_high[h] = uint8_t(g < 8 ? 1u << g : 0);
        }
        ASSERT_EQ(fits, count <= 8) << round;
        for (unsigned k = 0; k < 16; ++k) {
            uint8_t want_low = 0;
            for (unsigned g = 0; g < count && g < 8; ++g) {
                want_low = uint8_t(want_low | (((groups[g] >> k) & 1u) << g));
            }
            ASSERT_EQ(low[k], fits ? want_low : 0) << round << " " << k;
            ASSERT_EQ(high[k], fits ? want_high[k] : 0) << round << " " << k;
        }
    }
    // in a constant expression too (byte_class of a literal)
    static_assert(ts::byte_class("0123456789").exact);
}

TEST(TextSimd_Tests, ByteClassRandomSets) {
    std::mt19937 rng(7);
    int exact = 0;
    for (int round = 0; round < 400; ++round) {
        ts::ByteClass cls;
        bool member[256] = {};
        size_t size = 1 + rng() % (round % 4 == 0 ? 120 : 12);
        for (size_t k = 0; k < size; ++k) {
            unsigned b = rng() % 256;
            member[b] = true;
            cls.add(uint8_t(b));
        }
        cls.finish();
        exact += cls.exact;
        if (cls.exact) {
            // the tables answer exactly the members
            for (unsigned b = 0; b < 256; ++b) {
                ASSERT_EQ((cls.low[b & 15] & cls.high[b >> 4]) != 0, member[b]) << round << " " << b;
            }
        }
        std::string s(rng() % 200, '\0');
        for (char& c : s) {
            c = char(rng() % 256);
        }
        for (size_t from = 0; from <= s.size(); from += 1 + rng() % 7) {
            size_t expect = from;
            while (expect < s.size() && !member[uint8_t(s[expect])]) {
                ++expect;
            }
            ASSERT_EQ(size_t(ts::find_in_class(s.data() + from, s.data() + s.size(), cls) - s.data()), expect);
        }
    }
    EXPECT_GT(exact, 200);
}

TEST(TextSimd_Tests, BlockScannerMatchesEveryDelimiter) {
    std::mt19937 rng(11);
    for (int round = 0; round < 2000; ++round) {
        size_t n = round < 200 ? size_t(round) : rng() % 600;
        std::string s(n, 'a');
        int density = 1 + int(rng() % 40);
        for (char& c : s) {
            unsigned r = rng() % 100;
            c = r < unsigned(density) ? '\n' : r < unsigned(density) + 3 ? '\r' : char('a' + rng() % 26);
        }
        Placed placed(s, rng() % 16);
        const char* p = placed.view.data();
        const char* end = p + n;
        auto lines = ts::block_scanner(p, end, ts::small_set('\n'));
        auto both = ts::block_scanner(p, end, ts::small_set('\n', '\r'));
        for (size_t i = 0; i <= n; ++i) {
            if (i == n || s[i] == '\n') {
                ASSERT_EQ(lines.next() - p, std::ptrdiff_t(i)) << round;
            }
            if (i == n || s[i] == '\n' || s[i] == '\r') {
                ASSERT_EQ(both.next() - p, std::ptrdiff_t(i)) << round;
            }
        }
        ASSERT_EQ(lines.next(), end);   // and stays at the end
        // skip_to: from a random place on, the next delimiter at or after it
        auto skipping = ts::block_scanner(p, end, ts::small_set('\n'));
        for (size_t at = 0; at < n; at += 1 + rng() % 90) {
            skipping.skip_to(p + at);
            size_t expect = s.find('\n', at);
            const char* got = skipping.next();
            ASSERT_EQ(got - p, std::ptrdiff_t(expect == std::string::npos ? n : expect)) << round << " " << at;
            if (got == end) {
                break;
            }
            at = size_t(got - p);
        }
    }
}

TEST(TextSimd_Tests, BlockFindAgainstStd) {
    std::mt19937 rng(13);
    for (int round = 0; round < 4000; ++round) {
        // a small alphabet, so that candidates and near-matches are many
        std::string text(rng() % 300, 'a');
        for (char& c : text) {
            c = char('a' + rng() % 3);
        }
        std::string pattern(1 + rng() % 70, 'a');
        for (char& c : pattern) {
            c = char('a' + rng() % 3);
        }
        if (rng() % 3 == 0 && pattern.size() <= text.size()) {
            size_t at = rng() % (text.size() - pattern.size() + 1);
            std::copy(pattern.begin(), pattern.end(), text.begin() + std::ptrdiff_t(at));
        }
        Placed placed(text, rng() % 16);
        for (size_t from : {size_t(0), size_t(1), text.size() / 2, text.size()}) {
            ASSERT_EQ(ts::find(placed.view, pattern, from), std::string_view(text).find(pattern, from)) << round;
            size_t resume = from;
            size_t at = ts::block_find(placed.view, pattern, resume);
            size_t expect = std::string_view(text).find(pattern, from);
            if (at != std::string_view::npos) {
                ASSERT_EQ(at, expect);
            } else {
                // nothing before the place it stopped at
                ASSERT_GE(resume, from);
                ASSERT_TRUE(expect == std::string_view::npos || expect >= resume) << round;
            }
        }
    }
}

// detail::same_type_by_name (os.h; the shared build's second look of
// same_type, DESIGN 589) against a byte-at-a-time oracle written here from
// its definition: the names equal (strcmp) and none of the marks of
// internal linkage — "_GLOBAL__N" (an anonymous namespace), '$' (clang's
// unnamed type, a lambda outside an inline function), an L followed by a
// digit (a static function's or variable's name), a leading '*' (GCC's
// type local to its unit). Each name is a typeinfo made here over bytes
// that end anywhere up to the last byte of a readable page whose next page
// is mapped without access: a load past the page faults. Every length
// 0..80; a mark at every place of the first 80 bytes.
namespace {
    struct NamedInfo : std::type_info {
        explicit NamedInfo(const char* name) noexcept : std::type_info(name) {}
    };

    bool oracle_same_name(const char* a, const char* b) {
        if (std::strcmp(a, b) != 0 || *a == '*') {
            return false;
        }
        for (const char* p = a; *p; ++p) {
            if (*p == '$' || (p[0] == 'L' && p[1] >= '0' && p[1] <= '9') || std::strncmp(p, "_GLOBAL__N", 10) == 0) {
                return false;
            }
        }
        return true;
    }

    // A readable page with a page without access after it, released at the end
    struct GuardedPage {
        GuardedPage() {
#if defined(_WIN32)
            SYSTEM_INFO info;
            GetSystemInfo(&info);
            size = info.dwPageSize;
            base = static_cast<char*>(VirtualAlloc(nullptr, 2 * size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
            DWORD old = 0;
            guarded = base && VirtualProtect(base + size, size, PAGE_NOACCESS, &old);
#else
            size = size_t(sysconf(_SC_PAGESIZE));
            void* p = mmap(nullptr, 2 * size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
            base = p == MAP_FAILED ? nullptr : static_cast<char*>(p);
            guarded = base && mprotect(base + size, size, PROT_NONE) == 0;
#endif
            if (guarded) {
                std::memset(base, 'x', size);
            }
        }

        ~GuardedPage() {
#if defined(_WIN32)
            if (base) {
                VirtualFree(base, 0, MEM_RELEASE);
            }
#else
            if (base) {
                munmap(base, 2 * size);
            }
#endif
        }

        char* end() const noexcept {
            return base + size;
        }

        size_t size = 0;
        char* base = nullptr;
        bool guarded = false;
    };

    // Two names, each ending end_a (end_b) bytes before the end of its
    // guarded page (its terminator included), and the function asked
    // about them; the bytes are given back to 'x' after the call
    struct NamePages {
        bool same(const std::string& x, size_t end_a, const std::string& y, size_t end_b) {
            char* a = pa.end() - end_a;
            char* b = pb.end() - end_b;
            std::memcpy(a, x.c_str(), x.size() + 1);
            std::memcpy(b, y.c_str(), y.size() + 1);
            NamedInfo ia(a);
            NamedInfo ib(b);
            EXPECT_STREQ(ia.name(), a);
            bool same = sgcl::detail::same_type_by_name(ia, ib);
            std::memset(a, 'x', x.size() + 1);
            std::memset(b, 'x', y.size() + 1);
            return same;
        }

        GuardedPage pa;
        GuardedPage pb;
    };
}

TEST(TextSimd_Tests, SameTypeByNameAtEveryPageEdge) {
    NamePages pages;
    ASSERT_TRUE(pages.pa.guarded && pages.pb.guarded) << "no page without access after the names: the case is not reached";
    std::string body = "N4sgcl2v13net4http6detail14ServerSettingsAndMoreE";   // no mark
    while (body.size() < 81) {
        body += "Q2Wx";
    }
    for (size_t n = 0; n <= 80; ++n) {
        std::string x = body.substr(0, n);
        for (size_t ea = n + 1; ea <= n + 34; ++ea) {
            for (size_t eb = n + 1; eb <= n + 34; eb += 3) {
                EXPECT_EQ(pages.same(x, ea, x, eb), oracle_same_name(x.c_str(), x.c_str())) << x << " " << ea << " " << eb;
                if (n) {
                    std::string y = x;
                    y.back() = '#';   // a miss in the last byte
                    EXPECT_FALSE(pages.same(x, ea, y, eb)) << x << " " << ea << " " << eb;
                    EXPECT_FALSE(pages.same(x, ea, x + "E", eb + 1)) << x << " " << ea << " " << eb;   // one is longer
                }
            }
        }
    }
}

TEST(TextSimd_Tests, SameTypeByNameSeesEveryMarkAtEveryPlace) {
    NamePages pages;
    ASSERT_TRUE(pages.pa.guarded && pages.pb.guarded) << "no page without access after the names: the case is not reached";
    std::string body = "N4sgcl2v13net4http6detail14ServerSettingsAndMoreXYZWE";
    while (body.size() < 90) {
        body += "Q2Wx";
    }
    const std::vector<std::string> marks = {"$", "$_0", "L1", "L9", "_GLOBAL__N_1", "*", "L", "La", "_G", "_GLOBAL_", "_", "1L"};
    for (const auto& m : marks) {
        for (size_t at = 0; at + m.size() <= 80; ++at) {
            std::string x = (body.substr(0, at) + m + body.substr(at)).substr(0, 80);   // the mark whole, within the first 80 bytes
            for (size_t ea : {x.size() + 1, x.size() + 7, x.size() + 16, x.size() + 17, size_t(200)}) {
                EXPECT_EQ(pages.same(x, ea, x, 300), oracle_same_name(x.c_str(), x.c_str())) << x << " " << ea;
            }
        }
    }
    // the names clang gives (scratch probe, Apple clang, 2026-10-16)
    EXPECT_FALSE(pages.same("N12_GLOBAL__N_11AE", 100, "N12_GLOBAL__N_11AE", 100));
    EXPECT_FALSE(pages.same("3$_1", 100, "3$_1", 100));
    EXPECT_FALSE(pages.same("ZL1fvE1S", 100, "ZL1fvE1S", 100));
    EXPECT_FALSE(pages.same("Z2k2vE3$_0", 100, "Z2k2vE3$_0", 100));
    EXPECT_FALSE(pages.same("1WIN12_GLOBAL__N_11AEE", 100, "1WIN12_GLOBAL__N_11AEE", 100));
    EXPECT_FALSE(pages.same("*N12_GLOBAL__N_11AE", 100, "*N12_GLOBAL__N_11AE", 100));   // GCC's form of the same
    EXPECT_FALSE(pages.same("*Z4mainEUlvE_", 100, "*Z4mainEUlvE_", 100));               // GCC: a closure local to its unit
    EXPECT_TRUE(pages.same("Z1hvEUlvE_", 100, "Z1hvEUlvE_", 100));   // a lambda of an inline function: one type in every unit
    EXPECT_TRUE(pages.same("A_N4sgcl2v16detail10StringByteE", 100, "A_N4sgcl2v16detail10StringByteE", 100));
    EXPECT_FALSE(pages.same("A_N4sgcl2v16detail10StringByteE", 100, "A_N4sgcl2v16detail10StringSlotE", 100));
    // the real typeinfos: one type, two types
    EXPECT_TRUE(sgcl::detail::same_type_by_name(typeid(sgcl::detail::StringByte[]), typeid(sgcl::detail::StringByte[])));
    EXPECT_FALSE(sgcl::detail::same_type_by_name(typeid(sgcl::detail::StringByte[]), typeid(sgcl::detail::StringByte)));
}
