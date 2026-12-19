//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/txt/transliterate.h (DESIGN 615): UTS #35 Part 2's
// transform rules read and run, from the standard's text. A transform is a
// list of steps — a pass of conversion rules, another transform, a
// normalization, a case mapping — each run over the whole text in turn,
// within a filter where one is given. A pass of rules runs a cursor over the
// text: at each place the first rule in order whose key matches there (with
// its contexts before and after) is applied, the cursor goes past what it
// wrote (or to the rule's |), and the rules are tried again from the first;
// where none matches the cursor goes one code point on.
#include <sgcl/core/detail/hash_bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/unique_ptr.h>
#include <sgcl/txt/transliterate.h>
#include <sgcl/txt/case.h>
#include <sgcl/txt/normalize.h>
#include <sgcl/txt/properties.h>
#include <sgcl/txt/segment.h>
#include <sgcl/txt/detail/regex_tables.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/utf8.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/detail/text_checks.h>   // escape_controls (RULES 4 "Errors")
#include <sgcl/core/detail/work_budget.h>
#include <src/txt/detail/cldr_transforms.h>
#include <src/txt/detail/translit_bounds.h>

#include <algorithm>

#if defined(__aarch64__) && defined(__ARM_NEON)
#include <arm_neon.h>
#define SGCL_TRANSLIT_NEON 1
#elif defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#define SGCL_TRANSLIT_SSE2 1
#endif
#include <array>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace sgcl::inline v1::txt {
    namespace detail {
        constinit std::atomic<uint64_t> transform_work_spent{0};   // translit_bounds.h
        constinit std::atomic<uint64_t> rules_set_work_spent{0};   // translit_bounds.h

        namespace translit {
            using U32 = std::u32string;

            // the bounds of rules read from outside (transliterate.h)
            constexpr size_t MaxRulesBytes = size_t(1) << 20;
            constexpr size_t MaxRules = 65536;
            constexpr int MaxNesting = 64;
            // what a compile may make, in bytes (its patterns' elements, sets and
            // their ranges): 48 a code point of the rules and 1 MiB (the built-in
            // rules make 20 at most, a short one's, Han-Latin's 9.1); past it the
            // rules are refused (sets of properties combined, each distinct: a
            // set of a script's ranges from a few bytes of text)
            constexpr size_t CompileRoom = 48;
            constexpr size_t CompileFloor = size_t(1) << 20;
            // the work of a compile's sets (Reader::set_work, translit_bounds.h)
            constexpr uint64_t SetWorkRoom = RulesSetWorkPerCodePoint;
            constexpr uint64_t SetWorkFloor = RulesSetWorkFloor;
            constexpr int MaxStall = 64;                   // rule applications at one place before it is passed
            constexpr long long StallsPerCodePoint = 16;   // and in a pass, a code point of its text: past them it stops
            // the work of a transform call (Context::Budget): 1024 a code point
            // of its text and 1 Mi (translit_bounds.h). The built-in transforms
            // stayed below it over all of Unicode and U+FDFA of any length
            // (Transliterate.BuiltInsOverTheWholeOfUnicode): measured, not
            // proved; their tables prove no bound (DESIGN 1063)
            constexpr uint64_t WorkPerCodePoint = TransformWorkPerCodePoint;
            constexpr uint64_t WorkFloor = TransformWorkFloor;
            // a step through the library's string API (a normalization, a case
            // mapping, Any-BreakInternal) costs 8 a code point: it makes two
            // managed copies of its text, which the collector frees later, so
            // their bytes are bounded with the work (8 000 ::Lower; steps on a
            // short text held 5.7 MB of them at a 1 Mi floor of 1 a code point)
            constexpr uint64_t StringStepWeight = TransformStringStepWeight;

            //------------------------------------------------------------
            // Text
            //------------------------------------------------------------
            // A block of 16 ASCII bytes widened to code points (true), or not
            // all ASCII (false)
            inline bool widen16(const unsigned char* p, char32_t* out) noexcept {
#if defined(SGCL_TRANSLIT_NEON)
                const uint8x16_t v = vld1q_u8(p);
                if (vmaxvq_u8(v) >= 0x80) {
                    return false;
                }
                const uint16x8_t lo = vmovl_u8(vget_low_u8(v)), hi = vmovl_u8(vget_high_u8(v));
                vst1q_u32(reinterpret_cast<uint32_t*>(out), vmovl_u16(vget_low_u16(lo)));
                vst1q_u32(reinterpret_cast<uint32_t*>(out + 4), vmovl_u16(vget_high_u16(lo)));
                vst1q_u32(reinterpret_cast<uint32_t*>(out + 8), vmovl_u16(vget_low_u16(hi)));
                vst1q_u32(reinterpret_cast<uint32_t*>(out + 12), vmovl_u16(vget_high_u16(hi)));
                return true;
#elif defined(SGCL_TRANSLIT_SSE2)
                const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p));
                if (_mm_movemask_epi8(v) != 0) {
                    return false;
                }
                const __m128i zero = _mm_setzero_si128();
                const __m128i lo = _mm_unpacklo_epi8(v, zero), hi = _mm_unpackhi_epi8(v, zero);
                _mm_storeu_si128(reinterpret_cast<__m128i*>(out), _mm_unpacklo_epi16(lo, zero));
                _mm_storeu_si128(reinterpret_cast<__m128i*>(out + 4), _mm_unpackhi_epi16(lo, zero));
                _mm_storeu_si128(reinterpret_cast<__m128i*>(out + 8), _mm_unpacklo_epi16(hi, zero));
                _mm_storeu_si128(reinterpret_cast<__m128i*>(out + 12), _mm_unpackhi_epi16(hi, zero));
                return true;
#else
                unsigned char any = 0;
                for (int k = 0; k < 16; ++k) {
                    any |= p[k];
                }
                if (any >= 0x80) {
                    return false;
                }
                for (int k = 0; k < 16; ++k) {
                    out[k] = p[k];
                }
                return true;
#endif
            }

            // 16 code points below U+0080 narrowed to bytes (true), or not all ASCII (false)
            inline bool narrow16(const char32_t* q, char* out) noexcept {
#if defined(SGCL_TRANSLIT_NEON)
                const uint32_t* w = reinterpret_cast<const uint32_t*>(q);
                const uint32x4_t a = vld1q_u32(w), b = vld1q_u32(w + 4), c = vld1q_u32(w + 8), d = vld1q_u32(w + 12);
                if (vmaxvq_u32(vmaxq_u32(vmaxq_u32(a, b), vmaxq_u32(c, d))) >= 0x80) {
                    return false;
                }
                const uint16x8_t ab = vcombine_u16(vmovn_u32(a), vmovn_u32(b));
                const uint16x8_t cd = vcombine_u16(vmovn_u32(c), vmovn_u32(d));
                vst1q_u8(reinterpret_cast<uint8_t*>(out), vcombine_u8(vmovn_u16(ab), vmovn_u16(cd)));
                return true;
#elif defined(SGCL_TRANSLIT_SSE2)
                const __m128i* w = reinterpret_cast<const __m128i*>(q);
                const __m128i a = _mm_loadu_si128(w), b = _mm_loadu_si128(w + 1), c = _mm_loadu_si128(w + 2),
                              d = _mm_loadu_si128(w + 3);
                const __m128i high = _mm_set1_epi32(int(0xFFFFFF80));
                const __m128i any = _mm_or_si128(_mm_or_si128(_mm_and_si128(a, high), _mm_and_si128(b, high)),
                                                 _mm_or_si128(_mm_and_si128(c, high), _mm_and_si128(d, high)));
                if (_mm_movemask_epi8(_mm_cmpeq_epi32(any, _mm_setzero_si128())) != 0xFFFF) {
                    return false;
                }
                // each lane below 0x80: the signed packs keep it
                const __m128i ab = _mm_packs_epi32(a, b), cd = _mm_packs_epi32(c, d);
                _mm_storeu_si128(reinterpret_cast<__m128i*>(out), _mm_packus_epi16(ab, cd));
                return true;
#else
                char32_t any = 0;
                for (int k = 0; k < 16; ++k) {
                    any |= q[k];
                }
                if (any >= 0x80) {
                    return false;
                }
                for (int k = 0; k < 16; ++k) {
                    out[k] = char(q[k]);
                }
                return true;
#endif
            }

            // UTF-8 to code points: 16 bytes at a time where two ASCII bytes
            // begin them (a text of another script, ASCII spaces between, stays
            // on the code point at a time path), each bad byte U+FFFD
            U32 decode(std::string_view s) {
                U32 out;
                out.reserve(s.size());
                const unsigned char* p = reinterpret_cast<const unsigned char*>(s.data());
                const size_t n = s.size();
                alignas(16) char32_t wide[16];
                for (size_t i = 0; i < n;) {
                    if (p[i] < 0x80 && i + 16 <= n && p[i + 1] < 0x80 && widen16(p + i, wide)) {
                        out.append(wide, 16);
                        i += 16;
                        continue;
                    }
                    auto [c, k] = utf8::decode(s, i);
                    out.push_back(c);
                    i += k ? k : 1;
                }
                return out;
            }

            // Code points to UTF-8: the bytes counted first, then written in
            // place, 16 ASCII code points at a time
            std::string encode(const U32& s) {
                size_t bytes = 0;
                for (char32_t c : s) {
                    bytes += 1 + size_t(c >= 0x80) + size_t(c >= 0x800) + size_t(c >= 0x10000);
                }
                std::string out;
                out.resize(bytes);
                char* o = out.data();
                size_t k = 0;
                const size_t n = s.size();
                for (size_t i = 0; i < n;) {
                    if (s[i] < 0x80 && i + 16 <= n && narrow16(s.data() + i, o + k)) {
                        i += 16;
                        k += 16;
                        continue;
                    }
                    const char32_t c = s[i++];
                    if (c < 0x80) {
                        o[k++] = char(c);
                    } else {
                        k += utf8::encode(c, o + k);
                    }
                }
                out.resize(k);   // a value past U+10FFFF is written as U+FFFD, 3 bytes
                return out;
            }

            bool pattern_space(char32_t c) noexcept {
                return c == ' ' || (c >= 0x09 && c <= 0x0D) || c == 0x85 || c == 0x200E || c == 0x200F
                    || c == 0x2028 || c == 0x2029;
            }

            char32_t lower_ascii(char32_t c) noexcept {
                return c >= 'A' && c <= 'Z' ? c + 32 : c;
            }

            std::string lower(std::string_view s) {
                std::string out(s);
                for (char& c : out) {
                    if (c >= 'A' && c <= 'Z') {
                        c = char(c + 32);
                    }
                }
                return out;
            }

            //------------------------------------------------------------
            // Sets of code points (UTS #35 Part 2, 10.3.3: UnicodeSets)
            //------------------------------------------------------------
            // The order of a set's strings: the longer first (a rule's set
            // matches its longest string), then by code point
            struct StringOrder {
                bool operator()(const U32& a, const U32& b) const noexcept {
                    return a.size() != b.size() ? a.size() > b.size() : a < b;
                }
            };

            using Range = std::pair<char32_t, char32_t>;

            // The first range at or after `from` that ends at c or after: a
            // gallop (1, 2, 4 … ranges on, then a binary search), so a walk
            // of a short list over a long one costs the short one's length
            // times the log of the long one's, not the long one's length
            inline size_t first_ending_at(const std::vector<Range>& r, size_t from, char32_t c) noexcept {
                const size_t n = r.size();
                if (from >= n || r[from].second >= c) {
                    return from;
                }
                size_t lo = from + 1, step = 1;
                while (lo + step < n && r[lo + step].second < c) {
                    lo += step;
                    step *= 2;
                }
                const size_t hi = std::min(n, lo + step + 1);
                return size_t(std::lower_bound(r.begin() + long(lo), r.begin() + long(hi), c,
                                               [](const Range& x, char32_t v) { return x.second < v; })
                              - r.begin());
            }

            struct USet {
                // plain: a set stands in the process's cache of property sets too (cache_map below, a static std::map, where no tracked word may live, RULES 3.1); a compile's own sets go with its Patterns (DESIGN 886)
                std::vector<std::pair<char32_t, char32_t>> ranges;   // sorted, apart
                // plain: as ranges (the cache's sets)
                std::vector<U32> strings;                             // members of more than one code point

                bool has(char32_t c) const noexcept {
                    auto it = std::upper_bound(ranges.begin(), ranges.end(), c,
                                               [](char32_t v, const std::pair<char32_t, char32_t>& r) {
                                                   return v < r.first;
                                               });
                    return it != ranges.begin() && (it - 1)->second >= c;
                }

                void add(char32_t lo, char32_t hi) {
                    ranges.push_back({lo, hi});
                }

                void normalize() {
                    std::sort(ranges.begin(), ranges.end());
                    size_t kept = 0;   // joined in place: the ranges kept before [kept]
                    for (size_t k = 0; k < ranges.size(); ++k) {
                        const auto r = ranges[k];
                        if (kept && r.first <= ranges[kept - 1].second + 1) {
                            ranges[kept - 1].second = std::max(ranges[kept - 1].second, r.second);
                        } else {
                            ranges[kept++] = r;
                        }
                    }
                    ranges.resize(kept);
                    std::sort(strings.begin(), strings.end(), StringOrder{});
                    strings.erase(std::unique(strings.begin(), strings.end()), strings.end());
                }

                bool empty() const noexcept {
                    return ranges.empty() && strings.empty();
                }

                size_t count() const noexcept {
                    size_t n = 0;
                    for (auto r : ranges) {
                        n += size_t(r.second - r.first) + 1;
                    }
                    return n;
                }

                void complement() {
                    std::vector<std::pair<char32_t, char32_t>> out;
                    char32_t next = 0;
                    for (auto r : ranges) {
                        if (r.first > next) {
                            out.push_back({next, r.first - 1});
                        }
                        next = r.second + 1;
                    }
                    if (next <= 0x10FFFF) {
                        out.push_back({next, 0x10FFFF});
                    }
                    ranges.swap(out);
                    strings.clear();
                }

            };

            // The operations of two normalized sets (ranges sorted and apart,
            // strings in StringOrder, each once) into a normalized set: one
            // walk of the shorter list, the longer one galloped over where
            // they do not meet, each string of the shorter list found by a
            // binary search. The work, in ranges and strings passed, is added
            // to `work`

            // a ∪ b, a's and b's members moved out
            inline void unite_sets(USet& a, USet& b, USet& out, uint64_t& work) {
                work += a.ranges.size() + b.ranges.size() + a.strings.size() + b.strings.size();
                std::vector<Range> r;
                r.reserve(a.ranges.size() + b.ranges.size());
                auto put = [&r](Range x) {
                    if (!r.empty() && x.first <= r.back().second + 1) {
                        r.back().second = std::max(r.back().second, x.second);
                    } else {
                        r.push_back(x);
                    }
                };
                size_t i = 0, j = 0;
                while (i < a.ranges.size() || j < b.ranges.size()) {
                    if (j == b.ranges.size() || (i < a.ranges.size() && a.ranges[i].first <= b.ranges[j].first)) {
                        put(a.ranges[i++]);
                    } else {
                        put(b.ranges[j++]);
                    }
                }
                std::vector<U32> s;
                if (a.strings.empty() || b.strings.empty()) {
                    s = std::move(a.strings.empty() ? b.strings : a.strings);
                } else {
                    s.reserve(a.strings.size() + b.strings.size());
                    std::merge(std::make_move_iterator(a.strings.begin()), std::make_move_iterator(a.strings.end()),
                               std::make_move_iterator(b.strings.begin()), std::make_move_iterator(b.strings.end()),
                               std::back_inserter(s), StringOrder{});
                    s.erase(std::unique(s.begin(), s.end()), s.end());
                }
                out.ranges = std::move(r);
                out.strings = std::move(s);
            }

            // a ∩ b
            inline USet cut_sets(const USet& a, const USet& b, uint64_t& work) {
                USet out;
                const std::vector<Range>& x = a.ranges.size() <= b.ranges.size() ? a.ranges : b.ranges;
                const std::vector<Range>& y = a.ranges.size() <= b.ranges.size() ? b.ranges : a.ranges;
                size_t i = 0, j = 0;
                uint64_t steps = 0;
                while (i < x.size() && j < y.size()) {
                    ++steps;
                    if (y[j].second < x[i].first) {
                        j = first_ending_at(y, j, x[i].first);
                        continue;
                    }
                    if (x[i].second < y[j].first) {
                        i = first_ending_at(x, i, y[j].first);
                        continue;
                    }
                    out.ranges.push_back({std::max(x[i].first, y[j].first), std::min(x[i].second, y[j].second)});
                    if (x[i].second < y[j].second) {
                        ++i;
                    } else {
                        ++j;
                    }
                }
                const std::vector<U32>& s = a.strings.size() <= b.strings.size() ? a.strings : b.strings;
                const std::vector<U32>& t = a.strings.size() <= b.strings.size() ? b.strings : a.strings;
                if (!t.empty()) {
                    for (const U32& str : s) {
                        if (std::binary_search(t.begin(), t.end(), str, StringOrder{})) {
                            out.strings.push_back(str);
                        }
                    }
                }
                work += steps + s.size();
                return out;
            }

            // a − b
            inline USet minus_sets(const USet& a, const USet& b, uint64_t& work) {
                USet out;
                const std::vector<Range>& y = b.ranges;
                size_t j = 0;
                uint64_t steps = a.ranges.size();
                for (const Range& r : a.ranges) {
                    char32_t lo = r.first;
                    const char32_t hi = r.second;
                    j = first_ending_at(y, j, lo);
                    bool gone = false;
                    while (j < y.size() && y[j].first <= hi) {
                        ++steps;
                        if (y[j].first > lo) {
                            out.ranges.push_back({lo, y[j].first - 1});
                        }
                        if (y[j].second >= hi) {
                            gone = true;   // y[j] may reach the next range of a too
                            break;
                        }
                        lo = y[j].second + 1;
                        ++j;
                    }
                    if (!gone) {
                        out.ranges.push_back({lo, hi});
                    }
                }
                for (const U32& str : a.strings) {
                    if (!std::binary_search(b.strings.begin(), b.strings.end(), str, StringOrder{})) {
                        out.strings.push_back(str);
                    }
                }
                work += steps + a.strings.size();
                return out;
            }

            //------------------------------------------------------------
            // Properties: the sets [:Latin:], [:Lu:], \p{ccc=above} name
            //------------------------------------------------------------
            // A property's set, made by asking each code point once. Planes 4
            // to 13 and the rest of 14 are unassigned, 15 and 16 private use
            // but for their last two: each such range answers as its first
            template<class F>
            USet scan(F&& has) {
                USet s;
                auto run = [&](char32_t lo, char32_t hi) {
                    char32_t start = 0;
                    bool in = false;
                    for (char32_t c = lo; c < hi; ++c) {
                        bool h = has(c);
                        if (h && !in) {
                            start = c;
                        } else if (!h && in) {
                            s.add(start, c - 1);
                        }
                        in = h;
                    }
                    if (in) {
                        s.add(start, hi - 1);
                    }
                };
                auto uniform = [&](char32_t lo, char32_t hi) {
                    if (has(lo)) {
                        s.add(lo, hi - 1);
                    }
                };
                run(0, 0x40000);
                uniform(0x40000, 0xE0000);
                run(0xE0000, 0xE1000);
                uniform(0xE1000, 0xF0000);
                uniform(0xF0000, 0xFFFFE);
                run(0xFFFFE, 0x100000);
                uniform(0x100000, 0x10FFFE);
                run(0x10FFFE, 0x110000);
                s.normalize();
                return s;
            }

            struct CombiningName {
                std::string_view name;
                uint8_t ccc;
            };

            constexpr CombiningName CombiningNames[] = {
                {"not_reordered", 0}, {"nr", 0}, {"overlay", 1}, {"ov", 1}, {"han_reading", 6}, {"hanr", 6},
                {"nukta", 7}, {"nk", 7}, {"kana_voicing", 8}, {"kv", 8}, {"virama", 9}, {"vr", 9},
                {"attached_below_left", 200}, {"atbl", 200}, {"attached_below", 202}, {"atb", 202},
                {"attached_above", 214}, {"ata", 214}, {"attached_above_right", 216}, {"atar", 216},
                {"below_left", 218}, {"bl", 218}, {"below", 220}, {"b", 220}, {"below_right", 222}, {"br", 222},
                {"left", 224}, {"l", 224}, {"right", 226}, {"r", 226}, {"above_left", 228}, {"al", 228},
                {"above", 230}, {"a", 230}, {"above_right", 232}, {"ar", 232}, {"double_below", 233},
                {"db", 233}, {"double_above", 234}, {"da", 234}, {"iota_subscript", 240}, {"is", 240},
            };

            // the blocks a rule may name (the one CLDR's names, and a few)
            struct BlockName {
                std::string_view name;
                char32_t lo, hi;
            };

            constexpr BlockName BlockNames[] = {
                {"basic_latin", 0x0000, 0x007F}, {"latin_1_supplement", 0x0080, 0x00FF},
                {"greek_and_coptic", 0x0370, 0x03FF}, {"cyrillic", 0x0400, 0x04FF}, {"hebrew", 0x0590, 0x05FF},
                {"arabic", 0x0600, 0x06FF}, {"devanagari", 0x0900, 0x097F}, {"thai", 0x0E00, 0x0E7F},
                {"hiragana", 0x3040, 0x309F}, {"katakana", 0x30A0, 0x30FF},
            };

            // A property a rule names, resolved: what it is (a script, a mask of
            // general categories, a combining class, a block, a binary property
            // of PropList.txt, Any, ASCII, Assigned) and which. The sets are
            // cached for the process by this key, never by the spelling: the
            // spellings of one property are endless (case, spaces, - and _),
            // the properties a few hundred
            enum class PropKind : uint8_t { none, script, category, ccc, block, binary, any, ascii, assigned };

            struct Prop {
                PropKind kind = PropKind::none;
                uint32_t value = 0;

                uint64_t key() const noexcept {
                    return uint64_t(kind) << 32 | value;
                }
            };

            // Unicode's loose matching of names (UAX #44 LM3): case, spaces, -
            // and _ do not count
            std::string loose(std::string_view s) {
                std::string out;
                out.reserve(s.size());
                for (char c : s) {
                    if (c != '_' && c != '-' && c != ' ') {
                        out.push_back(c >= 'A' && c <= 'Z' ? char(c + 32) : c);
                    }
                }
                return out;
            }

            // The names of one kind, loosely written, sorted: a binary search
            struct Names {
                std::vector<std::pair<std::string, uint32_t>> list;

                void add(std::string_view name, uint32_t value) {
                    list.push_back({loose(name), value});
                }

                void sort() {
                    std::stable_sort(list.begin(), list.end(),
                                     [](const auto& a, const auto& b) { return a.first < b.first; });
                }

                bool find(const std::string& name, uint32_t& value) const {
                    auto it = std::lower_bound(list.begin(), list.end(), name,
                                               [](const auto& e, const std::string& n) { return e.first < n; });
                    if (it == list.end() || it->first != name) {
                        return false;
                    }
                    value = it->second;
                    return true;
                }
            };

            struct PropNames {
                Names scripts, categories, cccs, blocks, binaries;
            };

            const PropNames& prop_names() {
                static const PropNames names = [] {
                    PropNames n;
                    for (size_t i = 0; i < std::size(ScriptNames); ++i) {
                        n.scripts.add(ScriptNames[i], uint32_t(i));
                        n.scripts.add(ScriptCodes[i], uint32_t(i));
                    }
                    for (const auto& a : ScriptAliases) {
                        n.scripts.add(a.name, a.script);
                    }
                    // a category: its code, its long name; a group by its letter or name
                    uint32_t letter_mask[26] = {};
                    for (size_t i = 0; i < std::size(CategoryNames); ++i) {
                        const char l = CategoryNames[i][0];
                        if (l >= 'A' && l <= 'Z') {
                            letter_mask[l - 'A'] |= 1u << i;
                        }
                    }
                    static constexpr std::pair<std::string_view, char> groups[] = {
                        {"letter", 'L'}, {"mark", 'M'}, {"combining_mark", 'M'}, {"number", 'N'},
                        {"punctuation", 'P'}, {"symbol", 'S'}, {"separator", 'Z'}, {"other", 'C'},
                    };
                    for (char l = 'A'; l <= 'Z'; ++l) {
                        if (letter_mask[l - 'A']) {
                            n.categories.add(std::string_view(&l, 1), letter_mask[l - 'A']);
                        }
                    }
                    for (auto& g : groups) {
                        n.categories.add(g.first, letter_mask[g.second - 'A']);
                    }
                    const uint32_t lc = (1u << uint32_t(category::uppercase_letter)) | (1u << uint32_t(category::lowercase_letter))
                                      | (1u << uint32_t(category::titlecase_letter));
                    n.categories.add("LC", lc);
                    n.categories.add("cased_letter", lc);
                    for (size_t i = 0; i < std::size(CategoryNames); ++i) {
                        if (CategoryNames[i].size() == 2) {
                            n.categories.add(CategoryNames[i], 1u << i);
                        }
                        n.categories.add(CategoryLongNames[i], 1u << i);
                    }
                    for (auto& c : CombiningNames) {
                        n.cccs.add(c.name, c.ccc);
                    }
                    for (size_t b = 0; b < std::size(BlockNames); ++b) {
                        n.blocks.add(BlockNames[b].name, uint32_t(b));
                    }
                    for (size_t k = 0; k < UcdBinaryPropertyCount; ++k) {
                        n.binaries.add(UcdBinaryProperties[k].name, uint32_t(k));
                    }
                    n.scripts.sort();
                    n.categories.sort();
                    n.cccs.sort();
                    n.blocks.sort();
                    n.binaries.sort();
                    return n;
                }();
                return names;
            }

            // The property a name stands for: name=value (script, gc, ccc,
            // block, and their long names) or a name alone (a category, a
            // script, a binary property, Any, ASCII, Assigned)
            Prop resolve_property(std::string_view text) {
                const PropNames& names = prop_names();
                size_t eq = text.find_first_of("=:");
                const std::string name = loose(eq == std::string_view::npos ? text : text.substr(0, eq));
                const std::string_view raw_value = eq == std::string_view::npos ? std::string_view() : text.substr(eq + 1);
                const std::string value = loose(raw_value);
                Prop p;
                uint32_t v = 0;
                if (!raw_value.empty()) {
                    if (name == "script" || name == "sc" || name == "scx" || name == "scriptextensions") {
                        if (names.scripts.find(value, v)) {
                            p = {PropKind::script, v};
                        }
                    } else if (name == "generalcategory" || name == "gc") {
                        if (names.categories.find(value, v)) {
                            p = {PropKind::category, v};
                        }
                    } else if (name == "canonicalcombiningclass" || name == "ccc") {
                        if (raw_value.find_first_not_of("0123456789") == std::string_view::npos && raw_value.size() <= 3) {
                            v = 0;
                            for (char d : raw_value) {
                                v = v * 10 + uint32_t(d - '0');
                            }
                            if (v <= 255) {
                                p = {PropKind::ccc, v};
                            }
                        } else if (names.cccs.find(value, v)) {
                            p = {PropKind::ccc, v};
                        }
                    } else if (name == "block" || name == "blk") {
                        if (names.blocks.find(value, v)) {
                            p = {PropKind::block, v};
                        }
                    }
                } else if (name == "any") {
                    p = {PropKind::any, 0};
                } else if (name == "ascii") {
                    p = {PropKind::ascii, 0};
                } else if (name == "assigned") {
                    p = {PropKind::assigned, 0};
                } else if (names.categories.find(name, v)) {
                    p = {PropKind::category, v};
                } else if (names.scripts.find(name, v)) {
                    p = {PropKind::script, v};
                } else if (names.binaries.find(name, v)) {
                    p = {PropKind::binary, v};
                }
                return p;
            }

            USet make_property(Prop p) {
                USet s;
                switch (p.kind) {
                    case PropKind::script: {
                        const uint32_t i = p.value;
                        return scan([i](char32_t c) { return uint32_t(script_of_fn(c)) == i; });
                    }
                    case PropKind::category: {
                        const uint32_t mask = p.value;
                        return scan([mask](char32_t c) { return (mask >> uint32_t(category_of_fn(c))) & 1u; });
                    }
                    case PropKind::ccc: {
                        const uint32_t v = p.value;
                        return scan([v](char32_t c) { return uint32_t(ccc_fn(c)) == v; });
                    }
                    case PropKind::block:
                        s.add(BlockNames[p.value].lo, BlockNames[p.value].hi);
                        break;
                    case PropKind::binary: {
                        const auto& b = UcdBinaryProperties[p.value];
                        for (size_t r = 0; r < b.count; ++r) {
                            s.add(b.ranges[2 * r], b.ranges[2 * r + 1]);
                        }
                        s.normalize();
                        break;
                    }
                    case PropKind::any:
                        s.add(0, 0x10FFFF);
                        break;
                    case PropKind::ascii:
                        s.add(0, 0x7F);
                        break;
                    case PropKind::assigned:
                        return scan([](char32_t c) { return category_of_fn(c) != category::unassigned; });
                    case PropKind::none:
                        break;
                }
                return s;
            }

            // the sets made once for the process (plain data), by the
            // property: a few hundred at most, whatever the spellings
            std::mutex& cache_lock() {
                static std::mutex m;
                return m;
            }

            std::map<uint64_t, std::unique_ptr<USet>>& cache_map() {
                static std::map<uint64_t, std::unique_ptr<USet>> m;
                return m;
            }

            // The set a name of a property stands for, or its complement
            // (negate: [:^name:], \P{name}), made once for the process as the
            // set is: every use refers to it; null for a name that is none
            const USet* property_set(std::string_view text, bool negate) {
                const Prop p = resolve_property(text);
                if (p.kind == PropKind::none) {
                    return nullptr;
                }
                const uint64_t key = p.key() | (negate ? uint64_t(1) << 40 : 0);   // kind < 2^8 at bit 32
                {
                    std::lock_guard<std::mutex> g(cache_lock());
                    auto it = cache_map().find(key);
                    if (it != cache_map().end()) {
                        return it->second.get();
                    }
                }
                USet made = make_property(p);
                if (negate) {
                    made.complement();
                }
                std::lock_guard<std::mutex> g(cache_lock());
                auto [it, fresh] = cache_map().try_emplace(key, nullptr);
                if (fresh) {
                    it->second = std::make_unique<USet>(std::move(made));
                }
                return it->second.get();
            }

            //------------------------------------------------------------
            // The compiled form
            //------------------------------------------------------------
            struct Transform;

            // an element of a pattern: a code point, a set, a segment, a
            // quantified group, a group (a variable's content)
            // a sequence of nodes: its indices, a run of RuleSet::pool (one
            // room for all, not a vector a node or a rule part)
            struct Seq {
                uint32_t begin = 0;
                uint32_t size = 0;
            };

            struct Node {
                enum Kind : uint8_t { lit, cset, segment, quant, group };
                Kind kind = lit;
                uint8_t seg = 0;         // 1 … 9
                char32_t c = 0;
                uint32_t set = 0;        // in RuleSet::sets
                uint32_t min = 0, max = 0;
                Seq seq;
                uint32_t slot = 0;       // a quantifier's: its run's memo in a pass (Runner::run_of)
            };

            // a piece of what a rule writes (48 bytes)
            struct OutList;
            struct Out {
                enum Kind : uint8_t { text, segref, call, cursor, var };
                Kind kind = text;
                uint8_t ref = 0;
                int offset = 0;                        // cursor: the @ before it (negative) or after it
                U32 chars;
                // call: the transform of &Id( … ) and what is written inside;
                // var: a variable's pieces, read once and written where it is
                // used (never copied into each use: a variable of two of the
                // one before, 24 deep, is 24 lists, not 16 Mi code points)
                tracked_ptr<const OutList> list;
            };

            // A compile's pieces are managed objects, immutable once made,
            // shared where the rules share them: a variable's list by every
            // use, a pattern pool by the passes of one compile, a built-in
            // transform by every transform that names it (the process's
            // table below). They reach nothing but each other and form no
            // cycle (an ID names only what is made before it); the
            // containers that hold them are the library's
            struct OutList {
                vector<Out> pieces;
                tracked_ptr<const Transform> fn;   // a call's
            };

            struct Rule {
                Seq ante, key, post;
                bool at_start = false;    // ^
                bool at_end = false;      // $ after the context after the key
                vector<Out> out;
                uint8_t segments = 0;
            };

            // the elements of a compile's patterns, every pass's: a variable's
            // elements made once serve each pass that uses it
            // (the lists in managed memory, as the record that holds them: a
            // dropped transform's tables are counted by the collector's
            // trigger, DESIGN 886)
            struct Patterns {
                vector<Node> nodes;
                vector<uint32_t> pool;   // the nodes of every Seq
                vector<USet> sets;
                uint32_t quants = 0;     // the quantifiers: the slots of a pass's memos of runs
            };

            struct RuleSet {
                tracked_ptr<const Patterns> pat;
                vector<Rule> rules;
                // the rules a code point may begin (index below): exactly (pairs of
                // the code point and the rule, sorted: a binary search, never a hash
                // of code points the rules chose), by its low byte (the byte above
                // the rule's index, sorted), or any (the rules tried everywhere)
                vector<std::pair<char32_t, uint32_t>> exact;
                vector<uint32_t> buckets;
                vector<uint32_t> any;
            };

            // A step of a transform, 32 bytes: its filter, rare, a record of its
            // own (a set held in the step was 80 bytes a step, and a compile of
            // 8 000 ::Lower; steps, read both ways, allocated 6.8 MB; DESIGN 946),
            // one record for the steps of one filter (filter_record)
            struct Step {
                enum Kind : uint8_t { rules, nested, nfd, nfc, nfkd, nfkc, lower, upper, title, null, remove,
                                      break_internal, any_latin };
                Kind kind = null;
                tracked_ptr<const RuleSet> rs;
                tracked_ptr<const Transform> sub;
                tracked_ptr<const USet> filter;   // null: none
            };

            struct Transform {
                std::optional<USet> filter;
                vector<Step> steps;
            };

            //------------------------------------------------------------
            // Running a pass of rules
            //------------------------------------------------------------
            // What a run of the text is changed within, and what its rules
            // see around it: the text before it (pieces, the earliest first)
            // and after it (the nearest first). A filter's run and a script's
            // run of Any-Latin see the text around them, as in ICU; past the
            // whole text a set is asked for U+FFFF (UTS #35's ETHER, $ in a
            // set: a complement holds it)
            struct Context {
                std::vector<std::u32string_view> before;
                std::vector<std::u32string_view> after;
                size_t at = 0;   // where the run begins in the text a filter parted (0 without one)
                // the growth a transform call may make, every step and run together (31
                // times its input and 1 Mi: the text at most 32 times it and 1 Mi,
                // translit_bounds.h), so passes and filtered runs cannot multiply it;
                // null: unbounded
                struct Budget {
                    long long used = 0;
                    long long max = 0;
                    // the work of the call (WorkPerCodePoint): the elements of
                    // patterns tried, the rules tried, the code points the cursor
                    // went back over, the text of each step, a quarter step a
                    // quantifier of a text of rules for its memos' room (once a
                    // call); past it the call answers limit_exceeded
                    sgcl::detail::WorkBudget work{UINT64_MAX};
                    // the bound passed, its sentence (null: none), and the
                    // code point of the text where the run being transformed
                    // began (the call's own filter's run; 0 without one):
                    // what transform answers (DESIGN 1013: every bound
                    // passed is an error, never the rest as it is)
                    const char* stopped = nullptr;
                    size_t run_at = 0;
                    int depth = 0;   // run_transform's nesting: 1 the call's own

                    void stop(const char* why) noexcept {
                        if (!stopped) {
                            stopped = why;
                        }
                    }

                    // The memos of runs (Runner::Memo) of each compiled text of
                    // rules the call runs (its Patterns: every rule set of
                    // one text numbers its quantifiers in one sequence), made
                    // once a call: a pass stamps what it writes with its own
                    // number, so a pass begins without zeroing them (review of
                    // DESIGN 1013, D2: made and zeroed each pass, a rule set of
                    // 20 000 quantifiers over 16 000 passes ran out of work
                    // where the base answered in 2 ms). Plain memory the call
                    // frees on return (RULES 3.2). A room is found by its
                    // Patterns' address in a keyed table, the last one used
                    // first, at no charge (the review's round 1, R1: a scan of
                    // the rooms charged a step for each, a room each rule set
                    // sized by every quantifier of its text, so a filter's run
                    // of S :: steps cost S^2; 58 quantified steps were refused
                    // where 75 passed before). Making one is charged, a quarter
                    // step a quantifier of its text: the room is zeroed, 80
                    // bytes a quantifier, once a call
                    struct MemoRoom;
                    std::unordered_map<uintptr_t, std::unique_ptr<MemoRoom>, sgcl::detail::KeyedHash> memo_rooms;
                    MemoRoom* last_room = nullptr;
                    MemoRoom* memo_room(const RuleSet& rs, uint64_t& spent);
                };
                Budget* budget = nullptr;

                bool stopped() const noexcept {
                    return budget && budget->stopped;
                }

                size_t before_size() const noexcept {
                    size_t n = 0;
                    for (auto p : before) {
                        n += p.size();
                    }
                    return n;
                }

                size_t after_size() const noexcept {
                    size_t n = 0;
                    for (auto p : after) {
                        n += p.size();
                    }
                    return n;
                }

                // the k-th code point before the run (0 the nearest)
                char32_t before_at(size_t k) const noexcept {
                    for (size_t i = before.size(); i-- > 0;) {
                        if (k < before[i].size()) {
                            return before[i][before[i].size() - 1 - k];
                        }
                        k -= before[i].size();
                    }
                    return 0xFFFF;
                }

                char32_t after_at(size_t k) const noexcept {
                    for (auto p : after) {
                        if (k < p.size()) {
                            return p[k];
                        }
                        k -= p.size();
                    }
                    return 0xFFFF;
                }
            };

            U32 run_transform(const Transform& t, const U32& text, const Context& ctx);

            // the bounds a transform call stops at, as transform_error says them
            constexpr const char* StopWork = "transform: past the work of 1 024 steps a code point of the text and 1 Mi";
            constexpr const char* StopOutput = "transform: the text would grow past 32 times its length and 1 Mi code points";
            constexpr const char* StopLoop = "transform: the rules apply without moving on (64 times at one place, or 16 times a code point in a pass)";

            // How far a quantifier's run reached (Runner::run_of)
            struct RunMemo {
                long top = 0, stop = 0;   // the run's first code point and the one it stopped at
                long hi = 0;              // the place `hi` stood at, forward
                uint64_t epoch = 0;       // backward: done_epoch when read
                uint64_t pass = 0;        // the pass that read it (its stamp); 0: none
            };

            struct Context::Budget::MemoRoom {
                const Patterns* pat = nullptr;
                std::vector<RunMemo> memos;   // two a quantifier of the text of rules
                uint64_t passes = 0;          // the stamp of the last pass begun
            };

            Context::Budget::MemoRoom* Context::Budget::memo_room(const RuleSet& rs, uint64_t& spent) {
                const Patterns* pat = rs.pat.get();
                if (last_room && last_room->pat == pat) {
                    return last_room;   // the text of rules of the pass before
                }
                std::unique_ptr<MemoRoom>& room = memo_rooms[reinterpret_cast<uintptr_t>(pat)];
                if (!room) {
                    room = std::make_unique<MemoRoom>();
                    room->pat = pat;
                    room->memos.resize(size_t(rs.pat->quants) * 2);
                    spent += rs.pat->quants / 4;   // their room, made once a call
                }
                last_room = room.get();
                return last_room;
            }

            struct Runner {
                const RuleSet& rs;
                const Patterns& pat;
                const Context& ctx;
                U32 done;      // before the cursor, in order
                U32 rest;      // after it, backwards: rest.back() is at the cursor
                // the segments the rule being matched took, as places around the
                // cursor ([from, to)), copied only when the rule is written: a
                // copy at each place a rule was tried cost the text's length at
                // each (a ([ab]*) c over (ab)^64000 read 4.1 G code points
                // uncounted, 9.4 s). A segment the match did not take is
                // empty, as in ICU (it was the text of an earlier match)
                long cap_from[10] = {}, cap_to[10] = {};
                uint16_t caps_taken = 0;   // bit n: segment n taken by this match

                size_t cap_size(int n) const noexcept {
                    return caps_taken >> n & 1 ? size_t(cap_to[n] - cap_from[n]) : 0;
                }
                U32 written;   // what the rule being applied writes
                // the call's work (Context::Budget), counted here as `spent` of
                // `limit` (what was left of it) and given back to it before a call
                // runs another transform and when the pass ends
                sgcl::detail::WorkBudget* work = nullptr;
                sgcl::detail::WorkBudget unbounded{UINT64_MAX};
                uint64_t spent = 0, limit = 0;

                void settle() noexcept {
                    work->spend(spent);
                    spent = 0;
                    limit = work->exhausted() ? 0 : work->left();
                }
                size_t before_n = 0, after_n = 0;
                long hi = 0;   // the first place past what may be read forward (the key: the run's end)

                // How far a quantifier's run reached, so that a rule tried at
                // every place of a long run does not read it again from each
                // (module review txt, finding 2; DESIGN 1013): "a* b > x;" over
                // 5 000 'a' read 12.5 M code points and stopped at the work's
                // bound, the rest left as it was. A quantifier of one code
                // point or one set of code points (no strings), as many as
                // there are, is possessive: from any place inside the run it
                // matched, it ends where that run ended. The run is kept as
                // the places of its first and of its stopping code point, in
                // places that do not move while the cursor goes on: forward,
                // the index of `rest` from its bottom (the text after the
                // run's end below it, negative), which an application changes
                // only above where it pops, so a run read entirely below
                // `low`, the least size `rest` has had in the pass, is the
                // text still; backward, the index of `done` (the text before
                // the run negative), which changes only where the cursor
                // backs up, each time a new `done_epoch`
                using Memo = RunMemo;
                // two a quantifier (its slot): forward, backward; the call's
                // (Context::Budget::memo_room), or the pass's own without a budget
                Context::Budget::MemoRoom* room = nullptr;
                std::unique_ptr<Context::Budget::MemoRoom> own_room;
                uint64_t pass = 0;   // this pass's stamp in the room
                size_t low = 0;
                uint64_t done_epoch = 1;

                // one code point of a run: a code point or a set without strings
                bool one(const Node& e, long& g, int dir) const noexcept {
                    long at_g = dir > 0 ? g : g - 1;
                    if (where(at_g) != 0) {
                        return false;   // past what may be read; past the text a set takes nothing
                    }
                    char32_t c = at(at_g);
                    if (e.kind == Node::lit ? c != e.c : !pat.sets[e.set].has(c)) {
                        return false;
                    }
                    g += dir;
                    return true;
                }

                bool run_of(const Node& q, const Node& e, long& g, int dir) {
                    if (!room) {
                        // the call's room of this rule set, made at its first pass
                        if (ctx.budget) {
                            room = ctx.budget->memo_room(rs, spent);
                        } else {
                            own_room = std::make_unique<Context::Budget::MemoRoom>();
                            own_room->memos.resize(size_t(pat.quants) * 2);
                            room = own_room.get();
                        }
                        pass = ++room->passes;   // what earlier passes wrote is not this pass's
                    }
                    Memo& m = room->memos[size_t(q.slot) * 2 + (dir < 0)];
                    const long r = long(rest.size()), d = long(done.size());
                    const long h = r - 1 - hi;
                    auto place = [&](long x) { return dir > 0 ? r - 1 - x : d + x - 1; };   // of the code point read at x
                    const long start = g;
                    long count = 0;
                    for (;;) {
                        const long p = place(g);
                        if (m.pass == pass && m.stop < p && p <= m.top
                            && (dir > 0 ? m.hi == h && p < long(low) : m.epoch == done_epoch)) {
                            g += dir * (p - m.stop);   // the rest of a run read before
                            count += p - m.stop;
                            break;
                        }
                        if (++spent > limit) {
                            return false;
                        }
                        if (!one(e, g, dir)) {
                            break;
                        }
                        ++count;
                    }
                    const long top = place(start);
                    if (dir < 0 || top < long(low)) {
                        m = Memo{top, place(g), h, done_epoch, pass};
                    }
                    return uint64_t(count) >= q.min;
                }

                // g a place relative to the cursor: g >= 0 the code point after
                // it, g < 0 before it. 0: within reach; 1: past the whole
                // text (U+FFFF); 2: past what this part may read
                int where(long g) const noexcept {
                    if (g >= 0) {
                        if (g < long(rest.size())) {
                            return 0;
                        }
                        if (g >= hi) {
                            return hi == long(rest.size() + after_n) ? 1 : 2;
                        }
                        return 0;
                    }
                    return size_t(-g) <= done.size() + before_n ? 0 : 1;
                }

                char32_t at(long g) const noexcept {
                    if (g >= 0) {
                        return size_t(g) < rest.size() ? rest[rest.size() - 1 - size_t(g)]
                                                       : ctx.after_at(size_t(g) - rest.size());
                    }
                    size_t k = size_t(-g);
                    return k <= done.size() ? done[done.size() - k] : ctx.before_at(k - done.size() - 1);
                }

                U32 slice(long from, long to) const {
                    U32 s;
                    for (long g = from; g < to; ++g) {
                        s.push_back(at(g));
                    }
                    return s;
                }

                // a string of a set at g, forward or backward
                bool string_at(const U32& s, long& g, int dir) const noexcept {
                    long n = long(s.size());
                    if (dir > 0) {
                        for (long k = 0; k < n; ++k) {
                            if (where(g + k) != 0 || at(g + k) != s[size_t(k)]) {
                                return false;
                            }
                        }
                        g += n;
                    } else {
                        for (long k = 0; k < n; ++k) {
                            if (where(g - 1 - k) != 0 || at(g - 1 - k) != s[size_t(n - 1 - k)]) {
                                return false;
                            }
                        }
                        g -= n;
                    }
                    return true;
                }

                bool node(uint32_t i, long& g, int dir) {
                    if (++spent > limit) {
                        return false;   // past the call's work: no match, and the pass stops
                    }
                    const Node& n = pat.nodes[i];
                    switch (n.kind) {
                        case Node::lit: {
                            long at_g = dir > 0 ? g : g - 1;
                            if (where(at_g) != 0 || at(at_g) != n.c) {
                                return false;
                            }
                            g += dir;
                            return true;
                        }
                        case Node::cset: {
                            const USet& s = pat.sets[n.set];
                            for (const U32& str : s.strings) {
                                long h = g;
                                if (++spent > limit) {
                                    return false;
                                }
                                if (string_at(str, h, dir)) {
                                    g = h;
                                    return true;
                                }
                            }
                            long at_g = dir > 0 ? g : g - 1;
                            int w = where(at_g);
                            if (w == 1) {
                                return s.has(0xFFFF);   // past an end: taking nothing
                            }
                            if (w != 0 || !s.has(at(at_g))) {
                                return false;
                            }
                            g += dir;
                            return true;
                        }
                        case Node::segment: {
                            long start = g;
                            // rules-lint: ok 147 levels at most: a variable read is a group and its quantifier (64 deep, var_node), a segment and its quantifier (nine a rule), one quantifier more (quantify folds a stack of them); TxtRecursionRows.TransliterateOnASmallStack
                            if (!seq(n.seq, g, dir)) {
                                return false;
                            }
                            cap_from[n.seg] = dir > 0 ? start : g;
                            cap_to[n.seg] = dir > 0 ? g : start;
                            caps_taken |= uint16_t(1u << n.seg);
                            return true;
                        }
                        case Node::group:
                            // rules-lint: ok 147 levels at most: a variable read is a group and its quantifier (64 deep, var_node), a segment and its quantifier (nine a rule), one quantifier more (quantify folds a stack of them); TxtRecursionRows.TransliterateOnASmallStack
                            return seq(n.seq, g, dir);
                        case Node::quant: {
                            if (n.max == UINT32_MAX && n.seq.size == 1) {
                                const Node& e = pat.nodes[pat.pool[n.seq.begin]];
                                if (e.kind == Node::lit || (e.kind == Node::cset && pat.sets[e.set].strings.empty())) {
                                    return run_of(n, e, g, dir);
                                }
                            }
                            uint32_t count = 0;
                            while (count < n.max) {
                                long save = g;
                                // rules-lint: ok 147 levels at most: a variable read is a group and its quantifier (64 deep, var_node), a segment and its quantifier (nine a rule), one quantifier more (quantify folds a stack of them); TxtRecursionRows.TransliterateOnASmallStack
                                if (!seq(n.seq, g, dir)) {
                                    g = save;
                                    break;
                                }
                                ++count;
                                if (g == save) {
                                    // matched nothing: counted once, as many
                                    // times as wanted after it, as ICU 78 takes
                                    // (X*)+ and (X?)+ (DESIGN 1028: "a(b*)+ > x;"
                                    // over "ad" is "xd"; it was "ad")
                                    break;
                                }
                            }
                            return count >= n.min;
                        }
                    }
                    return false;
                }

                bool seq(Seq s, long& g, int dir) {
                    const uint32_t* at = pat.pool.data() + s.begin;
                    if (dir > 0) {
                        for (uint32_t k = 0; k < s.size; ++k) {
                            // rules-lint: ok 147 levels at most: a variable read is a group and its quantifier (64 deep, var_node), a segment and its quantifier (nine a rule), one quantifier more (quantify folds a stack of them); TxtRecursionRows.TransliterateOnASmallStack
                            if (!node(at[k], g, dir)) {
                                return false;
                            }
                        }
                    } else {
                        for (uint32_t k = s.size; k-- > 0;) {
                            // rules-lint: ok 147 levels at most: a variable read is a group and its quantifier (64 deep, var_node), a segment and its quantifier (nine a rule), one quantifier more (quantify folds a stack of them); TxtRecursionRows.TransliterateOnASmallStack
                            if (!node(at[k], g, dir)) {
                                return false;
                            }
                        }
                    }
                    return true;
                }

                // the rule's match at the cursor: the key's length, or -1
                long match(const Rule& r) {
                    if (++spent > limit) {
                        return -1;
                    }
                    caps_taken = 0;
                    long g = 0;
                    hi = long(rest.size());   // the key within the run
                    if (!seq(r.key, g, 1)) {
                        return -1;
                    }
                    long key = g;
                    hi = long(rest.size() + after_n);
                    if (!seq(r.post, g, 1)) {
                        return -1;
                    }
                    if (r.at_end && size_t(g) != rest.size() + after_n) {
                        return -1;
                    }
                    long a = 0;
                    if (!seq(r.ante, a, -1)) {
                        return -1;
                    }
                    if (r.at_start && size_t(-a) != done.size() + before_n) {
                        return -1;
                    }
                    return key;
                }

                // How long what a rule writes is, calls aside (their output is
                // known once made, and checked then), saturating at UINT64_MAX:
                // each variable's length once an application (`lengths`), so
                // a variable of two of the one before costs its depth, not
                // 2^depth. `longest_args`: the longest text a call is given
                std::unordered_map<const OutList*, uint64_t> lengths;
                uint64_t longest_args = 0;

                static uint64_t add_saturating(uint64_t a, uint64_t b) noexcept {
                    return a > UINT64_MAX - b ? UINT64_MAX : a + b;
                }

                uint64_t length_of(const vector<Out>& out) {
                    uint64_t n = 0;
                    for (const Out& o : out) {
                        switch (o.kind) {
                            case Out::text:
                                n = add_saturating(n, o.chars.size());
                                break;
                            case Out::segref:
                                n = add_saturating(n, cap_size(o.ref));
                                break;
                            case Out::cursor:
                                break;
                            case Out::var: {
                                auto it = lengths.find(o.list.get());
                                uint64_t v = 0;
                                if (it != lengths.end()) {
                                    v = it->second;
                                } else {
                                    // rules-lint: ok 64 levels: a variable or a call a level, the reader refusing more (MaxNesting: depth_now and out_depth)
                                    v = length_of(o.list->pieces);
                                    lengths.emplace(o.list.get(), v);
                                }
                                n = add_saturating(n, v);
                                break;
                            }
                            case Out::call:
                                // rules-lint: ok 64 levels: a variable or a call a level, the reader refusing more (MaxNesting: depth_now and out_depth)
                                longest_args = std::max(longest_args, length_of(o.list->pieces));
                                break;
                        }
                    }
                    return n;
                }

                // what a rule writes, and where its cursor goes in it; false
                // where it would pass `room` code points (what is left of the
                // call's bound): it stops there, the rule not applied. Recursive
                // over variables and calls, each at most 64 deep (the reader's).
                // `room` is the output's; the member `limit` is the work's
                bool write(const vector<Out>& out, U32& text, long& cursor, bool& has_cursor, size_t room) {
                    for (const Out& o : out) {
                        switch (o.kind) {
                            case Out::text:
                                if (o.chars.size() > room - text.size()) {
                                    return false;
                                }
                                text += o.chars;
                                break;
                            case Out::segref:
                                if (cap_size(o.ref) > room - text.size()) {
                                    return false;
                                }
                                if (caps_taken >> o.ref & 1) {
                                    for (long g = cap_from[o.ref]; g < cap_to[o.ref]; ++g) {
                                        text.push_back(at(g));
                                    }
                                }
                                break;
                            case Out::cursor:
                                cursor = long(text.size()) + o.offset;
                                has_cursor = true;
                                break;
                            case Out::var:
                                // rules-lint: ok 64 levels: a variable or a call a level, the reader refusing more (MaxNesting: depth_now and out_depth)
                                if (!write(o.list->pieces, text, cursor, has_cursor, room)) {
                                    return false;
                                }
                                break;
                            case Out::call: {
                                U32 arg;
                                long c2 = 0;
                                bool h2 = false;
                                // rules-lint: ok 64 levels: a variable or a call a level, the reader refusing more (MaxNesting: depth_now and out_depth)
                                if (!write(o.list->pieces, arg, c2, h2, room)) {
                                    return false;
                                }
                                // The call's work out of the same work, its growth out of
                                // what this write has left: for the call the bound's
                                // `used` stands where the call may grow its argument to
                                // `room - text.size()` code points and no further (the
                                // pass's own growth so far is in `room`, not in `used`)
                                Context inner;
                                inner.budget = ctx.budget;
                                settle();
                                long long used = 0;
                                if (ctx.budget) {
                                    used = ctx.budget->used;
                                    ctx.budget->used = ctx.budget->max - (long long)(room - text.size()) + (long long)arg.size();
                                }
                                U32 made = run_transform(*o.list->fn, arg, inner);
                                bool cut = work->exhausted();   // the call stopped short of its work
                                if (ctx.budget) {
                                    cut = cut || ctx.budget->used > ctx.budget->max;   // or of its bound
                                    ctx.budget->used = used;   // its growth is the pass's, counted at its end
                                }
                                limit = work->exhausted() ? 0 : work->left();
                                if (work->exhausted() && ctx.budget) {
                                    ctx.budget->stop(StopWork);   // the call ran out of the work, not of the growth
                                }
                                if (cut || made.size() > room - text.size()) {
                                    return false;
                                }
                                text += made;
                                break;
                            }
                        }
                    }
                    return true;
                }

                void forward(size_t n) {
                    while (n-- && !rest.empty()) {
                        done.push_back(rest.back());
                        rest.pop_back();
                    }
                    low = std::min(low, rest.size());
                }

                U32 run(const U32& text) {
                    work = ctx.budget ? &ctx.budget->work : &unbounded;
                    spent = 0;
                    limit = work->exhausted() ? 0 : work->left();
                    rest.assign(text.rbegin(), text.rend());
                    low = rest.size();
                    done.clear();
                    done.reserve(text.size());
                    before_n = ctx.before_size();
                    after_n = ctx.after_size();
                    const long long base = (long long)text.size();
                    size_t high = 0;
                    int stall = 0;
                    // the applications that leave the cursor short of where it
                    // was (a loop, a backing up), for the pass: past them the
                    // rest is passed as it is (a rule set that loops costs a
                    // bounded multiple of its text, not 64 a code point of
                    // all it may grow to)
                    long long stalls_left = StallsPerCodePoint * (long long)text.size() + MaxStall;
                    bool over = false;   // an application would pass the call's bound
                    while (!rest.empty() && !over) {
                        if (spent > limit) {
                            if (ctx.budget) {
                                ctx.budget->stop(StopWork);   // past the call's work
                            }
                            break;
                        }
                        if (ctx.budget
                            && ctx.budget->used + (long long)(done.size() + rest.size()) - base > ctx.budget->max) {
                            ctx.budget->stop(StopOutput);   // past the bound
                            break;
                        }
                        if (ctx.stopped()) {
                            break;   // a call inside stopped: nothing after it is wanted
                        }
                        char32_t c = rest.back();
                        const size_t low_before = low;   // the least of the text left so far
                        auto [exact, exact_end] = std::equal_range(
                            rs.exact.begin(), rs.exact.end(), std::pair<char32_t, uint32_t>(c, 0),
                            [](const std::pair<char32_t, uint32_t>& a, const std::pair<char32_t, uint32_t>& b) {
                                return a.first < b.first;
                            });
                        auto [bucket, bucket_end] = std::equal_range(
                            rs.buckets.begin(), rs.buckets.end(), uint32_t(c & 0xFF) << 24,
                            [](uint32_t a, uint32_t b) { return (a >> 24) < (b >> 24); });
                        // the candidates in the rules' order
                        size_t i = 0, j = 0, k = 0;
                        const size_t ni = size_t(exact_end - exact), nj = size_t(bucket_end - bucket), nk = rs.any.size();
                        bool applied = false;
                        while (i < ni || j < nj || k < nk) {
                            uint32_t best = UINT32_MAX;
                            if (i < ni) {
                                best = std::min(best, exact[i].second);
                            }
                            if (j < nj) {
                                best = std::min(best, bucket[j] & 0xFFFFFF);
                            }
                            if (k < nk) {
                                best = std::min(best, rs.any[k]);
                            }
                            if (i < ni && exact[i].second == best) {
                                ++i;
                            }
                            if (j < nj && (bucket[j] & 0xFFFFFF) == best) {
                                ++j;
                            }
                            if (k < nk && rs.any[k] == best) {
                                ++k;
                            }
                            const Rule& r = rs.rules[best];
                            long key = match(r);
                            if (key < 0) {
                                if (spent > limit) {
                                    break;
                                }
                                continue;
                            }
                            U32& out = written;   // one buffer for every rule applied
                            out.clear();
                            long cursor = 0;
                            bool has_cursor = false;
                            // what it may write: what is left of the call's bound and the key it replaces
                            size_t room = SIZE_MAX;
                            if (ctx.budget) {
                                const long long left = ctx.budget->max - ctx.budget->used
                                                     - ((long long)(done.size() + rest.size()) - base) + key;
                                room = left > 0 ? size_t(left) : 0;
                            }
                            // what it would write measured first: past the bound it is not
                            // written at all (a buffer of the bound made and dropped)
                            lengths.clear();
                            longest_args = 0;
                            if (length_of(r.out) > room || longest_args > room
                                || !write(r.out, out, cursor, has_cursor, room)) {
                                over = true;   // past the bound
                                if (ctx.budget) {
                                    ctx.budget->stop(StopOutput);   // unless a call inside stopped first, for its own
                                }
                                break;
                            }
                            if (!has_cursor) {
                                cursor = long(out.size());
                            }
                            for (long n = 0; n < key; ++n) {
                                rest.pop_back();
                            }
                            low = std::min(low, rest.size());
                            if (cursor >= 0 && size_t(cursor) <= out.size()) {
                                done.append(out, 0, size_t(cursor));
                                for (size_t m = out.size(); m-- > size_t(cursor);) {
                                    rest.push_back(out[m]);
                                }
                            } else if (cursor > long(out.size())) {
                                done += out;
                                forward(size_t(cursor) - out.size());
                            } else {
                                for (size_t m = out.size(); m-- > 0;) {
                                    rest.push_back(out[m]);
                                }
                                spent += uint64_t(-cursor);   // the code points gone back over, read again
                                for (long n = 0; n < -cursor && !done.empty(); ++n) {
                                    rest.push_back(done.back());
                                    done.pop_back();
                                }
                                ++done_epoch;   // the runs read backward over `done` are gone
                            }
                            applied = true;
                            break;
                        }
                        if (over) {
                            break;
                        }
                        if (!applied && spent > limit) {
                            // a match the work cut short is no "no rule matched":
                            // the code point is not passed as it is, the call
                            // stops here, at the last code point of a pass or a
                            // filter's run too (review of DESIGN 1013, D1: "} a >
                            // b;" over "a" answered half a million b and the a)
                            if (ctx.budget) {
                                ctx.budget->stop(StopWork);
                            }
                            break;
                        }
                        if (!applied) {
                            forward(1);
                            stall = 0;
                        } else if (done.size() > high || low < low_before) {
                            // the cursor moved on, or the rule took text never
                            // read before (a deletion: nothing written, the
                            // text consumed)
                            stall = 0;
                        } else if (--stalls_left < 0 || ++stall >= MaxStall) {
                            // the rules loop, or do not move the cursor on
                            if (ctx.budget) {
                                ctx.budget->stop(StopLoop);
                            }
                            break;
                        }
                        high = std::max(high, done.size());
                    }
                    settle();
                    U32 result = std::move(done);
                    result.append(rest.rbegin(), rest.rend());
                    return result;
                }
            };

            //------------------------------------------------------------
            // Running a transform
            //------------------------------------------------------------
            tracked_ptr<const Transform> builtin(std::string_view id);

            U32 by_string(const U32& text, string (*f)(const string&)) {
                return decode(f(string(std::string_view(encode(text)))).as_string_view());
            }

            // The filter's runs are found sixteen code points at a time where
            // they are ASCII (the set's ASCII members as a bitmap of 16 bytes,
            // one table lookup a block), each other code point by the set's
            // ranges; or code point by code point: one switch, the scalar form
            // kept beside the vector one for the A/B (ab-pairs.md, c1-g2-fix2).
            // NEON only for now: the SSE2 form is written on the x86 machine
#if !defined(SGCL_TRANSLIT_FILTER_SIMD)
#if defined(SGCL_TRANSLIT_NEON)
#define SGCL_TRANSLIT_FILTER_SIMD 1
#else
#define SGCL_TRANSLIT_FILTER_SIMD 0
#endif
#endif
            struct FilterScan {
                const USet& set;
#if SGCL_TRANSLIT_FILTER_SIMD
                alignas(16) uint8_t ascii[16] = {};   // bit c & 7 of byte c >> 3: c in the set

                explicit FilterScan(const USet& s) noexcept
                : set(s) {
                    for (auto r : s.ranges) {
                        if (r.first >= 0x80) {
                            break;
                        }
                        for (char32_t c = r.first; c <= std::min<char32_t>(r.second, 0x7F); ++c) {
                            ascii[c >> 3] = uint8_t(ascii[c >> 3] | (1u << (c & 7)));
                        }
                    }
                }
#else
                explicit FilterScan(const USet& s) noexcept
                : set(s) {
                }
#endif

                // the first place at or after j where the set's answer is
                // not `in`; the text's end when there is none
                size_t run_end(const U32& text, size_t j, bool in) const noexcept {
                    const size_t n = text.size();
#if SGCL_TRANSLIT_FILTER_SIMD
                    const uint8x16_t bits = vld1q_u8(ascii);
                    const uint32_t* w = reinterpret_cast<const uint32_t*>(text.data());
                    while (n - j >= 16) {
                        const uint32x4_t a = vld1q_u32(w + j), b = vld1q_u32(w + j + 4), c = vld1q_u32(w + j + 8),
                                         d = vld1q_u32(w + j + 12);
                        // saturated to bytes: a code point past ASCII stays 0x80 or above
                        const uint8x16_t v = vcombine_u8(vqmovn_u16(vcombine_u16(vqmovn_u32(a), vqmovn_u32(b))),
                                                         vqmovn_u16(vcombine_u16(vqmovn_u32(c), vqmovn_u32(d))));
                        const uint8x16_t high = vcgeq_u8(v, vdupq_n_u8(0x80));
                        const uint8x16_t byte = vqtbl1q_u8(bits, vshrq_n_u8(v, 3));   // 0 past the table
                        const uint8x16_t bit = vshlq_u8(vdupq_n_u8(1), vreinterpretq_s8_u8(vandq_u8(v, vdupq_n_u8(7))));
                        const uint8x16_t member = vtstq_u8(byte, bit);
                        const uint8x16_t stop = vorrq_u8(in ? vmvnq_u8(member) : member, high);
                        uint64_t m = vget_lane_u64(vreinterpret_u64_u8(vshrn_n_u16(vreinterpretq_u16_u8(stop), 4)), 0);
                        if (m == 0) {
                            j += 16;
                            continue;
                        }
                        // the first lane that differs, or past ASCII: the rest of
                        // the block by the ranges
                        const size_t block_end = j + 16;
                        j += size_t(std::countr_zero(m)) / 4;
                        if (text[j] < 0x80) {
                            return j;
                        }
                        while (j < block_end && set.has(text[j]) == in) {
                            ++j;
                        }
                        if (j < block_end) {
                            return j;
                        }
                    }
#endif
                    while (j < n && set.has(text[j]) == in) {
                        ++j;
                    }
                    return j;
                }
            };

            // The runs of the text within the filter, each by f with the text
            // around it as its context; the rest as it is
            template<class F>
            U32 filtered(const USet* filter, const U32& text, const Context& ctx, F&& f) {
                if (!filter) {
                    return f(text, ctx);
                }
                const FilterScan scan(*filter);
                U32 out;
                size_t i = 0;
                while (i < text.size()) {
                    size_t j = scan.run_end(text, i, false);
                    out.append(text, i, j - i);
                    i = j;
                    j = scan.run_end(text, j, true);
                    if (j > i) {
                        Context inner;
                        inner.budget = ctx.budget;
                        inner.at = i;
                        inner.before = ctx.before;
                        inner.before.push_back(std::u32string_view(out));
                        inner.after.push_back(std::u32string_view(text).substr(j));
                        inner.after.insert(inner.after.end(), ctx.after.begin(), ctx.after.end());
                        U32 made = f(text.substr(i, j - i), inner);
                        out += made;
                    }
                    i = j;
                }
                return out;
            }

            // Any-Latin: each run of one script by that script's transform to
            // Latin, where the library has one, the text around it its
            // context; Common and Inherited code points go with the run
            // around them
            U32 any_latin(const U32& text, const Context& ctx) {
                U32 out;
                size_t i = 0;
                auto real = [](script s) { return s != script::common && s != script::inherited && s != script::unknown; };
                while (i < text.size()) {
                    script s = script_of_fn(text[i]);
                    size_t j = i;
                    if (!real(s)) {
                        while (j < text.size() && !real(script_of_fn(text[j]))) {
                            ++j;
                        }
                        s = j < text.size() ? script_of_fn(text[j]) : script::common;
                    }
                    while (j < text.size() && (script_of_fn(text[j]) == s || !real(script_of_fn(text[j])))) {
                        ++j;
                    }
                    U32 run = text.substr(i, j - i);
                    std::string name = s == script::ethiopic ? std::string("ethiopic-latin/williamson")
                                                             : std::string(ScriptNames[size_t(s)]) + "-latin";
                    tracked_ptr<const Transform> t = s == script::latin || !real(s) ? nullptr : builtin(name);
                    if (t) {
                        Context inner;
                        inner.budget = ctx.budget;
                        inner.before = ctx.before;
                        inner.before.push_back(std::u32string_view(out));
                        inner.after.push_back(std::u32string_view(text).substr(j));
                        inner.after.insert(inner.after.end(), ctx.after.begin(), ctx.after.end());
                        out += run_transform(*t, run, inner);
                    } else {
                        out += run;
                    }
                    i = j;
                }
                return out;
            }

            // Any-BreakInternal (ICU's own, of Thai-Latin): a space between
            // the words of a run of Thai, where the program has the
            // dictionary that finds them; none otherwise
            U32 break_internal(const U32& text) {
                if (!has_dictionary(script::thai)) {
                    return text;
                }
                string s{std::string_view(encode(text))};
                U32 out;
                bool prev_thai = false;
                for (auto piece : txt::word_breaks(s)) {
                    U32 w = decode(std::string_view(piece.data(), piece.size()));
                    bool thai = !w.empty() && script_of_fn(w[0]) == script::thai;
                    if (thai && prev_thai) {
                        out.push_back(U' ');
                    }
                    out += w;
                    prev_thai = thai && !w.empty() && script_of_fn(w.back()) == script::thai;
                }
                return out;
            }

            U32 apply_leaf(const Step& s, const U32& t, const Context& c);

            U32 run_step(const Step& s, const U32& text, const Context& ctx) {
                auto apply = [&](const U32& t, const Context& c) -> U32 {
                    U32 made = apply_leaf(s, t, c);
                    // (a nested transform and Any-Latin count their own steps' growth)
                    if (c.budget && s.kind != Step::nested && s.kind != Step::any_latin) {
                        const long long growth = (long long)made.size() - (long long)t.size();
                        if (s.kind != Step::rules && c.budget->used + growth > c.budget->max) {
                            // a step that would pass the call's bound (a normalization
                            // writes up to 18 code points of one) is not made, nor the
                            // steps after it; a pass of rules stops within it by itself
                            c.budget->used = c.budget->max + 1;
                            c.budget->stop(StopOutput);
                            return t;
                        }
                        c.budget->used += growth;
                    }
                    return made;
                };
                return filtered(s.filter.get(), text, ctx, apply);
            }

            U32 apply_leaf(const Step& s, const U32& t, const Context& c) {
                {
                    switch (s.kind) {
                        case Step::rules: {
                            Runner r{*s.rs, *s.rs->pat, c, {}, {}, {}, {}};
                            return r.run(t);
                        }
                        case Step::nested:
                            return run_transform(*s.sub, t, c);
                        case Step::nfd:
                            return by_string(t, [](const string& x) { return normalize(x, nfd); });
                        case Step::nfc:
                            return by_string(t, [](const string& x) { return normalize(x, nfc); });
                        case Step::nfkd:
                            return by_string(t, [](const string& x) { return normalize(x, nfkd); });
                        case Step::nfkc:
                            return by_string(t, [](const string& x) { return normalize(x, nfkc); });
                        case Step::lower:
                            return by_string(t, [](const string& x) { return to_lower_full(x); });
                        case Step::upper:
                            return by_string(t, [](const string& x) { return to_upper_full(x); });
                        case Step::title:
                            return by_string(t, [](const string& x) { return to_title(x); });
                        case Step::remove:
                            return U32();
                        case Step::break_internal:
                            return break_internal(t);
                        case Step::any_latin:
                            return any_latin(t, c);
                        case Step::null:
                            return t;
                    }
                    return t;
                }
            }

            U32 run_transform(const Transform& t, const U32& text, const Context& ctx) {
                if (ctx.budget) {
                    ++ctx.budget->depth;
                }
                U32 made = filtered(t.filter ? &*t.filter : nullptr, text, ctx, [&](const U32& run, const Context& c) {
                    if (c.budget && c.budget->depth == 1 && !c.budget->stopped) {
                        c.budget->run_at = c.at;   // the call's own run: where it begins in the text
                    }
                    U32 cur = run;
                    for (const Step& s : t.steps) {
                        const bool by_strings = s.kind != Step::rules && s.kind != Step::nested && s.kind != Step::any_latin
                                             && s.kind != Step::null && s.kind != Step::remove;
                        const uint64_t cost = uint64_t(cur.size()) * (by_strings ? StringStepWeight : 1);
                        if (c.budget && c.budget->stopped) {
                            break;
                        }
                        if (c.budget && c.budget->used > c.budget->max) {
                            c.budget->stop(StopOutput);
                            break;
                        }
                        if (c.budget && !c.budget->work.spend(cost)) {
                            c.budget->stop(StopWork);
                            break;
                        }
                        cur = run_step(s, cur, c);
                    }
                    return cur;
                });
                if (ctx.budget) {
                    --ctx.budget->depth;
                }
                return made;
            }

            //------------------------------------------------------------
            // Reading rules
            //------------------------------------------------------------
            struct Error {
                size_t offset;
                std::string message;
            };

            // which way a text of rules is read
            enum class Way : uint8_t { forward, backward };

            tracked_ptr<const Transform> resolve_id(std::string_view id, Way way, std::optional<Error>& err);

            // A set read: one the reader holds already, referred to (a
            // property's set of the process, a variable's set: [$v], [:L:],
            // [[$v]]), or one made for its place
            struct SetRead {
                const USet* ref = nullptr;
                USet own;

                const USet& get() const noexcept {
                    return ref ? *ref : own;
                }

                USet take() {
                    return ref ? *ref : std::move(own);
                }
            };

            // A union being made, by the reader (Reader::join): the one set it
            // is so far, referred to; or the members merged (`acc`,
            // normalized) and those gathered since (`pend`, as they came),
            // merged in once they outweigh the merged ones, so that each
            // member is sorted a few times at most, not once for each member
            // after it
            struct Union {
                const USet* lone = nullptr;
                USet acc;
                USet pend;
                size_t pend_strings = 0;   // the code points of pend's strings

                bool empty() const noexcept {
                    return !lone && acc.empty() && pend.empty();
                }
            };

            // a set's hash under the process's key (not one the rules can aim at)
            inline uint64_t set_hash(const USet& s) noexcept {
                uint64_t h = sgcl::detail::hash_bytes(s.ranges.data(), s.ranges.size() * sizeof(s.ranges[0]));
                for (const U32& str : s.strings) {
                    h = sgcl::detail::KeyedHash::combine(h, sgcl::detail::hash_bytes(str.data(), str.size() * sizeof(char32_t)));
                }
                return h;
            }

            // The distinct filters of a text of rules or an ID (:: [set] Id;),
            // each kept once: the steps of one filter share one record of it
            // (a set of 4 096 ranges on 2 000 steps was 2 000 copies, 138 MB).
            // A set referred to is found by its address, another by its hash
            struct Filters {
                std::vector<USet> sets;   // plain: the reader's, gone with it
                // lint-std-hash: ok set_hash's values under the process's key
                std::unordered_map<uint64_t, uint32_t> by_hash;
                std::map<const USet*, uint32_t> by_ref;

                // its index; `fresh` where it is new (made: its bytes)
                uint32_t add(SetRead&& r, bool& fresh) {
                    fresh = false;
                    if (r.ref) {
                        auto it = by_ref.find(r.ref);
                        if (it != by_ref.end()) {
                            return it->second;
                        }
                    }
                    const USet& v = r.get();
                    const uint64_t h = set_hash(v);
                    auto [it, added] = by_hash.try_emplace(h, uint32_t(sets.size()));
                    if (added || sets[it->second].ranges != v.ranges || sets[it->second].strings != v.strings) {
                        it->second = uint32_t(sets.size());   // new, or another set of that hash: the later found
                        sets.push_back(r.take());
                        fresh = true;
                    }
                    if (r.ref) {
                        by_ref.emplace(r.ref, it->second);
                    }
                    return it->second;
                }
            };

            struct Reader {
                const U32& text;
                const std::vector<uint32_t>& bytes;   // the byte of each code point
                Way way;
                std::optional<Error> err;
                // A variable: its value's text, the statement that defines it, and
                // what it is read as, made at its first use as such and kept (a
                // variable used twice in the next one, and so on, is read once
                // each, not once for each use of each)
                struct Var {
                    uint32_t from = 0, to = 0; // [from, to) of its value (rules of 1 MiB at most)
                    uint32_t at = 0;           // its statement
                    tracked_ptr<const OutList> out;   // its pieces where text is written
                    uint8_t out_refs = 0;      // the highest $n among them
                    // the levels of variables and calls its pieces nest, itself
                    // counted: a variable read once is used in a variable read
                    // later, so the reading's own depth never sees the chain
                    // (the room of the padding after out_refs)
                    uint8_t out_depth = 0;
                    // its set, where it is one in a set: its own (kept in
                    // var_sets), or the set it is (a property's, another
                    // variable's), referred to
                    const USet* set = nullptr;
                    // its elements where text is matched: one sequence, or one for
                    // each number of segments before it where it has segments of
                    // its own (their numbers follow those; nine at most a rule)
                    Seq pat{};
                    uint16_t pat_made = 0;     // which of them are made (bit: the segments before it)
                    uint8_t pat_segments = 0;  // its segments
                    uint8_t pat_base = 0;      // the segments before pat
                    uint8_t pat_depth = 0;     // the levels of variables its elements nest, itself counted (out_depth's)
                    std::vector<std::pair<uint8_t, Seq>> pat_more;   // the others, where it has segments
                };
                vector<Var> var_list;   // the library's: a variable holds its pieces by a tracked word
                // the variables' own sets (Var::set), kept apart: a Var of one
                // more word made each definition cost 328 B more (DESIGN 1310)
                std::vector<std::unique_ptr<const USet>> var_sets;
                // name (UTF-8): its index in var_list; the names are the rules',
                // so the table's hash is keyed (pitfall 23, DESIGN 548 (g))
                std::unordered_map<std::string, uint32_t, sgcl::detail::KeyedHash, std::equal_to<>> vars;
                size_t now = 0;           // the statement read: the variables defined before it are known
                uint8_t refs_seen = 0;    // the highest $n of the pieces read (a variable's)
                Patterns* pat = nullptr;   // where the patterns' elements are made
                size_t made = 0;           // their bytes (CompileRoom)
                // the work of the sets' operations, in ranges and strings
                // passed (SetWorkRoom): a set referred to is not read again
                // where a use does not change it, but one combined with others
                // is walked at each use
                uint64_t set_work = 0;
                uint64_t set_work_room = UINT64_MAX;
                int depth = 0;
                // the deepest levels of variables (and calls) met in the
                // elements and in the pieces being read: what a variable made
                // from them nests (Var::pat_depth, Var::out_depth)
                uint8_t pat_nest = 0;
                uint8_t out_nest = 0;
                uint8_t out_segments = 9;   // the segments the rule being written has

                bool fail(size_t at, std::string message) {
                    if (!err) {
                        err = Error{at < bytes.size() ? bytes[at] : (bytes.empty() ? 0 : bytes.back()), std::move(message)};
                    }
                    return false;
                }

                static bool name_char(char32_t c) noexcept {
                    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'
                        || (c >= 0x80 && is_alpha_fn(c));
                }

                static int hex(char32_t c) noexcept {
                    return c >= '0' && c <= '9' ? int(c - '0') : c >= 'a' && c <= 'f' ? int(c - 'a' + 10)
                         : c >= 'A' && c <= 'F' ? int(c - 'A' + 10) : -1;
                }

                // after a backslash at i: the code point and the index after it
                bool escape(size_t& i, size_t to, char32_t& out) {
                    size_t start = i;
                    ++i;
                    if (i >= to) {
                        return fail(start, "a backslash at the end");
                    }
                    char32_t c = text[i++];
                    auto digits = [&](size_t n, bool braced) {
                        char32_t v = 0;
                        size_t k = 0;
                        if (braced) {
                            if (i >= to || text[i] != '{') {
                                return false;
                            }
                            ++i;
                            while (i < to && text[i] != '}' && k < 8) {
                                if (hex(text[i]) < 0) {
                                    return false;
                                }
                                v = v * 16 + char32_t(hex(text[i++]));
                                ++k;
                            }
                            if (i >= to || text[i] != '}' || k == 0) {
                                return false;
                            }
                            ++i;
                        } else {
                            while (k < n && i < to && hex(text[i]) >= 0) {
                                v = v * 16 + char32_t(hex(text[i++]));
                                ++k;
                            }
                            if (k != n && n != 2) {
                                return false;
                            }
                            if (k == 0) {
                                return false;
                            }
                        }
                        if (v > 0x10FFFF) {
                            return false;
                        }
                        out = v;
                        return true;
                    };
                    switch (c) {
                        case 'u':
                            if (!digits(4, false)) {
                                return fail(start, "\\u wants four hex digits");
                            }
                            return true;
                        case 'U':
                            if (!digits(8, false)) {
                                return fail(start, "\\U wants eight hex digits");
                            }
                            return true;
                        case 'x':
                            if (i < to && text[i] == '{') {
                                if (!digits(0, true)) {
                                    return fail(start, "\\x{…} wants hex digits");
                                }
                                return true;
                            }
                            if (!digits(2, false)) {
                                return fail(start, "\\x wants hex digits");
                            }
                            return true;
                        case 't': out = '\t'; return true;
                        case 'n': out = '\n'; return true;
                        case 'r': out = '\r'; return true;
                        case 'f': out = '\f'; return true;
                        case 'v': out = '\v'; return true;
                        case 'a': out = 7; return true;
                        case 'e': out = 27; return true;
                        default: out = c; return true;
                    }
                }

                // the index after an escape at k (a backslash): \p{…}, \x{…} and
                // \N{…} whole, else the backslash and one code point
                size_t past_escape(size_t k, size_t to) const noexcept {
                    if (k + 2 < to && text[k + 2] == '{'
                        && (text[k + 1] == 'p' || text[k + 1] == 'P' || text[k + 1] == 'x' || text[k + 1] == 'N')) {
                        size_t close = k + 3;
                        while (close < to && text[close] != '}') {
                            ++close;
                        }
                        return close < to ? close + 1 : to;
                    }
                    return std::min(k + 2, to);
                }

                // the variable whose name follows the $ at i (i past the name
                // after), defined in a statement before the one read (ICU 78
                // refuses a use before the definition too); null where none is
                Var* var_at(size_t& i, size_t to) {
                    const size_t from = ++i;
                    while (i < to && name_char(text[i])) {
                        ++i;
                    }
                    auto v = vars.find(encode(text.substr(from, i - from)));
                    if (v == vars.end() || var_list[v->second].at >= now) {
                        fail(from - 1, "a variable used before it is defined");
                        return nullptr;
                    }
                    return &var_list[v->second];
                }

                //--------------------------------------------------------
                // a set: [ … ], [:name:], \p{name}, \P{name}
                //--------------------------------------------------------
                bool set_at(size_t& i, size_t to, SetRead& out) {
                    if (++depth > MaxNesting) {
                        return fail(i, "sets nested more than 64 deep");
                    }
                    // rules-lint: ok 64 levels: depth compared in set_at against MaxNesting, the variables read into a set counted with it
                    bool ok = set_inner(i, to, out);
                    --depth;
                    return ok;
                }

                bool property(size_t& i, size_t to, SetRead& out) {
                    // [:name:] [:^name:] \p{name} \P{name}
                    size_t start = i;
                    bool negate = false;
                    size_t from, end;
                    if (text[i] == '[') {
                        i += 2;
                        if (i < to && text[i] == '^') {
                            negate = true;
                            ++i;
                        }
                        from = i;
                        while (i + 1 < to && !(text[i] == ':' && text[i + 1] == ']')) {
                            ++i;
                        }
                        if (i + 1 >= to) {
                            return fail(start, "a [: that does not close with :]");
                        }
                        end = i;
                        i += 2;
                    } else {
                        negate = text[i + 1] == 'P';
                        i += 2;
                        if (i >= to || text[i] != '{') {
                            return fail(start, "\\p wants {name}");
                        }
                        from = ++i;
                        while (i < to && text[i] != '}') {
                            ++i;
                        }
                        if (i >= to) {
                            return fail(start, "a \\p{ that does not close");
                        }
                        end = i++;
                    }
                    std::string name = encode(text.substr(from, end - from));
                    const USet* s = property_set(name, negate);
                    if (!s) {
                        return fail(start, "a property no script, category or other name of Unicode's goes by: " + name);
                    }
                    out.ref = s;   // the process's set, never copied here
                    return true;
                }

                bool starts_property(size_t i, size_t to) const noexcept {
                    if (text[i] == '[' && i + 1 < to && text[i + 1] == ':') {
                        return true;
                    }
                    return text[i] == '\\' && i + 1 < to && (text[i + 1] == 'p' || text[i + 1] == 'P');
                }

                //--------------------------------------------------------
                // the operations of a set's members, left to right: a run of
                // members joined by one operator is gathered and applied once
                // (A - B - C is A - (B ∪ C), A & B & C is A & (B & C)), the
                // union's members merged as they outweigh what is merged
                //--------------------------------------------------------
                static constexpr size_t PendFloor = 64;   // members gathered before a union's first merge

                void unlone(Union& u) {
                    if (u.lone) {
                        add_members(u, *u.lone);
                        u.lone = nullptr;
                    }
                }

                // a set's members into a union's gathered ones (copied)
                void add_members(Union& u, const USet& s) {
                    u.pend.ranges.insert(u.pend.ranges.end(), s.ranges.begin(), s.ranges.end());
                    size_t points = 0;
                    for (const U32& str : s.strings) {
                        u.pend.strings.push_back(str);
                        points += str.size();
                    }
                    u.pend_strings += points;
                    set_work += s.ranges.size() + s.strings.size() + points;
                }

                void join_maybe_merge(Union& u) {
                    const size_t pend = u.pend.ranges.size() + u.pend.strings.size();
                    if (pend > PendFloor && pend > u.acc.ranges.size() + u.acc.strings.size()) {
                        merge(u);
                    }
                }

                // a member: a set (referred to or its own)
                void join(Union& u, SetRead&& s) {
                    if (s.ref && u.empty()) {
                        u.lone = s.ref;
                        return;
                    }
                    unlone(u);
                    if (s.ref) {
                        add_members(u, *s.ref);
                    } else {
                        set_work += s.own.ranges.size() + s.own.strings.size();
                        u.pend.ranges.insert(u.pend.ranges.end(), s.own.ranges.begin(), s.own.ranges.end());
                        for (U32& str : s.own.strings) {
                            u.pend_strings += str.size();
                            u.pend.strings.push_back(std::move(str));
                        }
                    }
                    join_maybe_merge(u);
                }

                // a member: code points lo to hi
                void join(Union& u, char32_t lo, char32_t hi) {
                    unlone(u);
                    u.pend.add(lo, hi);
                    ++set_work;
                    join_maybe_merge(u);
                }

                // the gathered members into the merged ones
                void merge(Union& u) {
                    if (u.pend.empty()) {
                        return;
                    }
                    set_work += u.pend_strings;   // sorting compares the strings
                    u.pend.normalize();
                    if (u.acc.empty()) {
                        // the first merge: what was gathered is the union
                        set_work += u.pend.ranges.size() + u.pend.strings.size();
                        u.acc = std::move(u.pend);
                    } else {
                        USet out;
                        unite_sets(u.acc, u.pend, out, set_work);
                        u.acc = std::move(out);
                    }
                    u.pend = USet();
                    u.pend_strings = 0;
                }

                // what a union is: the set referred to, or the merged
                const USet& value(Union& u) {
                    if (u.lone) {
                        return *u.lone;
                    }
                    merge(u);
                    return u.acc;
                }

                // a set's members, as a union is gathered: the union, then a run
                // of & and - after it (they commute: (A - B) & C is (A & C) -
                // B), kept as what it meets (the meet of its sets of &) and
                // what it takes away (the union of its sets of -), applied to
                // the union once, where a member of the union follows or the
                // set ends. The sets of & are met in pairs of equal rank, as a
                // binary counter (two of rank r make one of rank r + 1), so
                // that each takes part in log k meets of k: a meet one operand
                // at a time grew by a range for each operand that left a hole
                // and cost k² (DESIGN 1310)
                struct MeetPart {
                    const USet* ref = nullptr;   // referred to (a variable's, a property's)
                    USet own;
                    uint32_t rank = 0;

                    const USet& get() const noexcept {
                        return ref ? *ref : own;
                    }
                };

                struct Members {
                    Union all;
                    bool run = false;
                    std::vector<MeetPart> meet;   // log k parts at most
                    Union minus;
                };

                // the last two parts of the meet as one
                void meet_last_two(Members& m) {
                    const size_t n = m.meet.size();
                    MeetPart p;
                    p.own = cut_sets(m.meet[n - 2].get(), m.meet[n - 1].get(), set_work);
                    p.rank = m.meet[n - 2].rank + 1;
                    m.meet.pop_back();
                    m.meet.back() = std::move(p);
                }

                // the run open applied to what is before it
                void close_run(Members& m) {
                    if (!m.run) {
                        return;
                    }
                    while (m.meet.size() > 1) {
                        meet_last_two(m);
                    }
                    USet out;
                    const USet* left = &value(m.all);
                    if (!m.meet.empty()) {
                        out = cut_sets(*left, m.meet[0].get(), set_work);
                        left = &out;
                    }
                    if (!m.minus.empty()) {
                        out = minus_sets(*left, value(m.minus), set_work);
                    } else if (m.meet.empty()) {
                        out = *left;   // not reached: a run holds a set
                    }
                    m.all = Union();
                    m.all.acc = std::move(out);
                    m.run = false;
                    m.meet.clear();
                    m.minus = Union();
                }

                // a member after the operator op (0: none, the union)
                void apply(Members& m, char op, SetRead&& s) {
                    if (op == 0) {
                        close_run(m);
                        join(m.all, std::move(s));
                        return;
                    }
                    m.run = true;
                    if (op == '-') {
                        join(m.minus, std::move(s));
                        return;
                    }
                    MeetPart p;
                    if (s.ref) {
                        p.ref = s.ref;
                    } else {
                        p.own = std::move(s.own);
                    }
                    m.meet.push_back(std::move(p));
                    while (m.meet.size() > 1 && m.meet[m.meet.size() - 2].rank == m.meet.back().rank) {
                        meet_last_two(m);
                    }
                }

                // a member of code points lo to hi, with no operator before it
                void apply(Members& m, char32_t lo, char32_t hi) {
                    close_run(m);
                    join(m.all, lo, hi);
                }

                bool set_inner(size_t& i, size_t to, SetRead& out) {
                    if (starts_property(i, to)) {
                        return property(i, to, out);
                    }
                    size_t start = i;
                    ++i;   // [
                    bool negate = false;
                    if (i < to && text[i] == '^') {
                        negate = true;
                        ++i;
                    }
                    Members m;
                    char op = 0;            // & or - before the next set
                    bool have_last = false; // a code point before a - of a range
                    char32_t last = 0;
                    bool first = true;
                    for (;;) {
                        if (set_work > set_work_room) {
                            return fail(start, set_work_message());
                        }
                        while (i < to && pattern_space(text[i])) {
                            ++i;
                        }
                        if (i >= to) {
                            return fail(start, "a set that does not close");
                        }
                        char32_t c = text[i];
                        if (c == ']') {
                            if (op == '-' && !have_last) {
                                apply(m, '-', '-');   // a - before ] is itself
                            }
                            ++i;
                            break;
                        }
                        SetRead operand;
                        bool is_set = false;
                        if (c == '[' || starts_property(i, to)) {
                            // rules-lint: ok 64 levels: depth compared in set_at against MaxNesting, the variables read into a set counted with it
                            if (!set_at(i, to, operand)) {
                                return false;
                            }
                            is_set = true;
                        } else if (c == '$' && (i + 1 >= to || !name_char(text[i + 1]))) {
                            apply(m, 0xFFFF, 0xFFFF);   // $ alone in a set: the text's ends (ETHER, U+FFFF)
                            ++i;
                            first = false;
                            continue;
                        } else if (c == '$' && i + 1 < to && name_char(text[i + 1])) {
                            const size_t from = i + 1;
                            Var* v = var_at(i, to);
                            if (!v) {
                                return false;
                            }
                            if (!v->set && !var_set(*v, from)) {
                                return false;
                            }
                            operand.ref = v->set;   // referred to: [$v] is v's set, not a copy
                            is_set = true;
                        } else if (c == '{') {
                            size_t close = i + 1;
                            U32 s;
                            while (close < to && text[close] != '}') {
                                if (text[close] == '\\') {
                                    char32_t e = 0;
                                    if (!escape(close, to, e)) {
                                        return false;
                                    }
                                    s.push_back(e);
                                    continue;
                                }
                                if (!pattern_space(text[close])) {
                                    s.push_back(text[close]);
                                }
                                ++close;
                            }
                            if (close >= to) {
                                return fail(i, "a {string} of a set that does not close");
                            }
                            i = close + 1;
                            if (s.size() == 1) {
                                operand.own.add(s[0], s[0]);
                            } else {
                                operand.own.strings.push_back(std::move(s));
                            }
                            is_set = true;
                        } else if ((c == '&' || c == '-') && !first) {
                            if (c == '-' && have_last) {
                                // a range: last - next
                                ++i;
                                while (i < to && pattern_space(text[i])) {
                                    ++i;
                                }
                                if (i < to && text[i] == ']') {
                                    apply(m, '-', '-');
                                    continue;
                                }
                                char32_t hi = 0;
                                if (!one_char(i, to, hi)) {
                                    return false;
                                }
                                if (hi < last) {
                                    return fail(i, "a range of a set backwards");
                                }
                                apply(m, last, hi);
                                have_last = false;
                                continue;
                            }
                            op = char(c);
                            ++i;
                            continue;
                        } else {
                            char32_t ch = 0;
                            if (!one_char(i, to, ch)) {
                                return false;
                            }
                            if (op) {
                                operand.own.add(ch, ch);
                                is_set = true;
                            } else {
                                apply(m, ch, ch);
                                have_last = true;
                                last = ch;
                                first = false;
                                continue;
                            }
                        }
                        if (is_set) {
                            apply(m, op, std::move(operand));
                            op = 0;
                            have_last = false;
                            first = false;
                        }
                    }
                    close_run(m);
                    const USet& all = value(m.all);
                    if (negate) {
                        USet c = all;
                        set_work += c.ranges.size() + c.strings.size();
                        c.complement();
                        out.own = std::move(c);
                    } else if (m.all.lone) {
                        out.ref = m.all.lone;   // [$v], [[:L:]]: the set itself
                    } else {
                        out.own = std::move(m.all.acc);
                    }
                    if (set_work > set_work_room) {
                        return fail(start, set_work_message());
                    }
                    return true;
                }

                static std::string set_work_message() {
                    return "rules whose sets take more than " + std::to_string(SetWorkRoom) + " steps a code point of them and "
                         + std::to_string(SetWorkFloor >> 20) + " Mi (sets of variables and properties combined)";
                }

                static std::string room_message() {
                    return "rules that compile to more than 48 bytes a byte of them and 1 MiB "
                           "(sets of properties combined, variables)";
                }

                // what a set kept by the compile is counted as (CompileRoom)
                static size_t set_bytes(const USet& s) noexcept {
                    size_t n = sizeof(USet) + 32 + s.ranges.size() * sizeof(s.ranges[0]);
                    for (const U32& str : s.strings) {
                        n += sizeof(U32) + str.size() * sizeof(char32_t);
                    }
                    return n;
                }

                // A variable's set, read once, as of its definition: each use
                // refers to it (a set of two of the one before, 31 deep, was read
                // 2^31 times; a set of 4 096 ranges used in 4 000 rules was
                // copied 4 000 times). Its own set is counted in what the
                // compile makes (CompileRoom)
                bool var_set(Var& v, size_t from) {
                    const size_t vto = v.to;
                    size_t vi = v.from;
                    while (vi < vto && pattern_space(text[vi])) {
                        ++vi;
                    }
                    SetRead got;
                    const size_t saved_now = now;
                    now = v.at;
                    bool ok = true;
                    if (vi < vto && (text[vi] == '[' || starts_property(vi, vto))) {
                        if (++depth > MaxNesting) {
                            return fail(from, "variables nested more than 64 deep");
                        }
                        ok = set_at(vi, vto, got);
                        --depth;
                    } else {
                        // a variable of text: its code points, or the string of them
                        U32 chars;
                        ok = literal_run(vi, vto, chars);
                        if (chars.size() > 1) {
                            got.own.strings.push_back(std::move(chars));
                        } else if (chars.size() == 1) {
                            got.own.add(chars[0], chars[0]);
                        }
                    }
                    now = saved_now;
                    if (!ok) {
                        return false;
                    }
                    if (got.ref) {
                        v.set = got.ref;
                        return true;
                    }
                    got.own.normalize();
                    made += set_bytes(got.own);
                    var_sets.push_back(std::make_unique<const USet>(std::move(got.own)));
                    v.set = var_sets.back().get();
                    if (pat && made > room) {
                        return fail(from - 1, room_message());
                    }
                    return true;
                }

                // one code point of a set: an escape, a quoted one, itself
                bool one_char(size_t& i, size_t to, char32_t& out) {
                    if (text[i] == '\\') {
                        return escape(i, to, out);
                    }
                    out = text[i++];   // an apostrophe too: in a set it is itself
                    return true;
                }

                // literal text (a variable's value of text): quotes and escapes
                bool literal_run(size_t& i, size_t to, U32& out) {
                    while (i < to) {
                        char32_t c = text[i];
                        if (pattern_space(c)) {
                            ++i;
                        } else if (c == '\\') {
                            char32_t e = 0;
                            if (!escape(i, to, e)) {
                                return false;
                            }
                            out.push_back(e);
                        } else if (c == '\'') {
                            if (!quoted(i, to, out)) {
                                return false;
                            }
                        } else {
                            out.push_back(c);
                            ++i;
                        }
                    }
                    return true;
                }

                // '…' at i: its code points ('' within it an apostrophe; '' alone one too)
                bool quoted(size_t& i, size_t to, U32& out) {
                    size_t start = i;
                    ++i;
                    if (i < to && text[i] == '\'') {
                        out.push_back('\'');
                        ++i;
                        return true;
                    }
                    for (;;) {
                        if (i >= to) {
                            return fail(start, "a quote that does not close");
                        }
                        if (text[i] == '\'') {
                            if (i + 1 < to && text[i + 1] == '\'') {
                                out.push_back('\'');
                                i += 2;
                                continue;
                            }
                            ++i;
                            return true;
                        }
                        out.push_back(text[i++]);
                    }
                }

                //--------------------------------------------------------
                // a pattern (a rule's side read as what it matches)
                //--------------------------------------------------------
                uint32_t add_node(Node n) {
                    pat->nodes.push_back(std::move(n));
                    made += sizeof(Node);
                    return uint32_t(pat->nodes.size() - 1);
                }

                Seq pooled(const std::vector<uint32_t>& v) {
                    Seq q{uint32_t(pat->pool.size()), uint32_t(v.size())};
                    pat->pool.insert(pat->pool.end(), v.begin(), v.end());
                    made += v.size() * sizeof(uint32_t);
                    return q;
                }

                // a set of the rules: one copy of each distinct set of the rule
                // set (the . of every rule, a variable's set at each use), found
                // by its hash under the process's key (not one the rules can
                // aim at), the set compared where the hash is the same
                uint32_t add_set(USet s) {
                    const uint64_t h = set_hash(s);
                    auto [it, fresh] = interned.try_emplace(h, uint32_t(pat->sets.size()));
                    if (!fresh) {
                        const USet& o = pat->sets[it->second];
                        if (o.ranges == s.ranges && o.strings == s.strings) {
                            return it->second;
                        }
                        it->second = uint32_t(pat->sets.size());   // another set of that hash: the later found
                    }
                    s.ranges.shrink_to_fit();
                    made += set_bytes(s);
                    pat->sets.push_back(std::move(s));
                    return uint32_t(pat->sets.size() - 1);
                }

                // a set read: one referred to (a variable's, a property's) is
                // found by its address after its first use, not hashed again
                uint32_t add_set(SetRead&& r) {
                    if (!r.ref) {
                        return add_set(std::move(r.own));
                    }
                    auto it = ref_sets.find(r.ref);
                    if (it != ref_sets.end()) {
                        return it->second;
                    }
                    set_work += r.ref->ranges.size() + r.ref->strings.size();   // copied once
                    const uint32_t k = add_set(USet(*r.ref));
                    ref_sets.emplace(r.ref, k);
                    return k;
                }

                // the sets referred to (a variable's, a property's, which live
                // as long as the reader): their index in pat->sets, by address
                std::map<const USet*, uint32_t> ref_sets;

                // the keyed hash of a set: its index in pat->sets (keyed values,
                // so the table's own hash of them is not one the rules can aim at)
                // lint-std-hash: ok add_set's hash_bytes and KeyedHash::combine of the set: values under the process's key
                std::unordered_map<uint64_t, uint32_t> interned;
                size_t room = 0;           // what `made` may reach (CompileRoom)

                struct Side {
                    std::vector<uint32_t> ante, key, post;
                    bool at_start = false, at_end = false;
                    uint8_t segments = 0;
                };

                // the elements of [i, to) into seq; braces split it into
                // contexts (pattern), the segments numbered from `segs`
                bool pattern(size_t i, size_t to, Side& side) {
                    struct Group {
                        std::vector<uint32_t> seq;
                        size_t at;
                        uint8_t seg;
                    };
                    std::vector<Group> groups;
                    std::vector<uint32_t> cur;
                    int part = 0;           // 0 the ante (until {), 1 the key, 2 the post
                    bool braces = false;
                    // with no {, what there is is the key; } ends the key either way
                    std::vector<uint32_t>* parts[3] = {&side.ante, &side.key, &side.post};
                    {
                        // a { of the rule's own: not in a quote, a set or an escape
                        bool quote = false;
                        int sets = 0;
                        for (size_t k = i; k < to && !braces; ++k) {
                            char32_t c = text[k];
                            if (c == '\\' && !quote) {
                                k = past_escape(k, to) - 1;
                            } else if (c == '\'' && sets == 0) {
                                quote = !quote;   // in a set an apostrophe is itself
                            } else if (!quote && c == '[') {
                                ++sets;
                            } else if (!quote && c == ']' && sets > 0) {
                                --sets;
                            } else if (!quote && sets == 0 && c == '{') {
                                braces = true;
                            }
                        }
                    }
                    if (!braces) {
                        part = 1;
                    }
                    auto close_part = [&](int next) {
                        *parts[part] = std::move(cur);
                        cur.clear();
                        part = next;
                    };
                    bool any = false;
                    while (i < to) {
                        if (made > room) {
                            return fail(i, room_message());
                        }
                        char32_t c = text[i];
                        if (pattern_space(c)) {
                            ++i;
                            continue;
                        }
                        if (c == '{' && groups.empty()) {
                            if (part != 0) {
                                return fail(i, "a second {");
                            }
                            close_part(1);
                            ++i;
                            continue;
                        }
                        if (c == '}' && groups.empty()) {
                            if (part == 2) {
                                return fail(i, "a second }");
                            }
                            if (part == 0) {
                                close_part(1);
                            }
                            close_part(2);
                            ++i;
                            continue;
                        }
                        if (c == '^' && !any && part != 2) {
                            side.at_start = true;
                            ++i;
                            continue;
                        }
                        if (c == '(') {
                            if (side.segments >= 9) {
                                return fail(i, "more than nine segments");
                            }
                            if (int(groups.size()) >= MaxNesting) {
                                return fail(i, "groups nested more than 64 deep");
                            }
                            groups.push_back({std::move(cur), i, ++side.segments});
                            cur.clear();
                            ++i;
                            continue;
                        }
                        if (c == ')') {
                            if (groups.empty()) {
                                return fail(i, "a ) with no ( before it");
                            }
                            const uint32_t seg = segment_node(cur, groups.back().seg);
                            cur = std::move(groups.back().seq);
                            groups.pop_back();
                            cur.push_back(seg);
                            ++i;
                            continue;
                        }
                        if (c == '*' || c == '+' || c == '?') {
                            if (cur.empty()) {
                                return fail(i, "a quantifier after nothing");
                            }
                            quantify(cur, c);
                            ++i;
                            continue;
                        }
                        if (c == '|' || c == '@') {
                            ++i;   // the cursor: the other side's, where this one is written
                            continue;
                        }
                        any = true;
                        if (c == '[' || starts_property(i, to)) {
                            if (!set_node(i, to, cur)) {
                                return false;
                            }
                            continue;
                        }
                        if (c == '$') {
                            if (i + 1 < to && text[i + 1] >= '0' && text[i + 1] <= '9') {
                                return fail(i, "a segment's $n where text is matched");
                            }
                            if (i + 1 < to && name_char(text[i + 1])) {
                                if (!var_node(i, to, side, cur)) {
                                    return false;
                                }
                                continue;
                            }
                            // $ at the end of the context after the key: the end of the text
                            side.at_end = true;
                            ++i;
                            continue;
                        }
                        if (c == '.') {
                            dot_node(cur);
                            ++i;
                            continue;
                        }
                        if (c == '&') {
                            return fail(i, "a function where text is matched");
                        }
                        if (!literal_nodes(i, to, cur)) {
                            return false;
                        }
                    }
                    if (!groups.empty()) {
                        return fail(groups.back().at, "a ( that does not close");
                    }
                    close_part(part);
                    return true;
                }

                // The pieces of pattern() each in a function of its own, so that
                // its frame, which a variable within a variable repeats (64 deep
                // at most), holds none of their locals (a Debug frame keeps each)
                uint32_t segment_node(const std::vector<uint32_t>& inside, uint8_t seg) {
                    Node n;
                    n.kind = Node::segment;
                    n.seg = seg;
                    n.seq = pooled(inside);
                    return add_node(std::move(n));
                }

                void quantify(std::vector<uint32_t>& cur, char32_t c) {
                    const uint32_t min = c == '+' ? 1 : 0;
                    const uint32_t max = c == '?' ? 1 : UINT32_MAX;
                    Node& last = pat->nodes[cur.back()];
                    if (last.kind == Node::quant) {
                        // a quantifier of a quantifier is one: matched as far as
                        // they go, X** X*? X+* X?* X*+ X+? X?+ are X*, X?? X?,
                        // X++ X+ (a stack of them nests no deeper)
                        last.min = last.min && min ? 1 : 0;
                        last.max = last.max == 1 && max == 1 ? 1 : UINT32_MAX;
                        return;
                    }
                    Node n;
                    n.kind = Node::quant;
                    n.min = min;
                    n.max = max;
                    n.slot = pat->quants++;
                    n.seq = pooled({cur.back()});
                    cur.back() = add_node(std::move(n));
                }

                bool set_node(size_t& i, size_t to, std::vector<uint32_t>& cur) {
                    SetRead s;
                    if (!set_at(i, to, s)) {
                        return false;
                    }
                    Node n;
                    n.kind = Node::cset;
                    n.set = add_set(std::move(s));
                    cur.push_back(add_node(std::move(n)));
                    return true;
                }

                void dot_node(std::vector<uint32_t>& cur) {
                    USet s;
                    s.add('\n', '\n');
                    s.add('\r', '\r');
                    s.normalize();
                    s.complement();
                    Node n;
                    n.kind = Node::cset;
                    n.set = add_set(std::move(s));
                    cur.push_back(add_node(std::move(n)));
                }

                // a code point, a quoted text or an escape at i: a literal each
                bool literal_nodes(size_t& i, size_t to, std::vector<uint32_t>& cur) {
                    const char32_t c = text[i];
                    U32 chars;
                    if (c == '\'') {
                        if (!quoted(i, to, chars)) {
                            return false;
                        }
                    } else if (c == '\\') {
                        char32_t e = 0;
                        if (!escape(i, to, e)) {
                            return false;
                        }
                        chars.push_back(e);
                    } else {
                        chars.push_back(c);
                        ++i;
                    }
                    for (char32_t ch : chars) {
                        Node n;
                        n.kind = Node::lit;
                        n.c = ch;
                        cur.push_back(add_node(std::move(n)));
                    }
                    return true;
                }

                // a variable where text is matched: a group of its elements, made once
                bool var_node(size_t& i, size_t to, Side& side, std::vector<uint32_t>& cur) {
                    const size_t from = i + 1;
                    Var* v = var_at(i, to);
                    if (!v) {
                        return false;
                    }
                    // its elements made once (for the segments before it, where
                    // it has its own): a variable of two of the one before, 30
                    // deep, is 30 groups, not 2^30 elements
                    const uint8_t base = side.segments;
                    const bool shared = (v->pat_made & 1) && v->pat_segments == 0;
                    const uint8_t slot = shared ? 0 : base;
                    if (!((v->pat_made >> slot) & 1)) {
                        if (++depth > MaxNesting) {
                            return fail(from, "variables nested more than 64 deep");
                        }
                        Side inner;
                        inner.segments = base;
                        const size_t saved_now = now;
                        const uint8_t outer_nest = pat_nest;
                        now = v->at;
                        pat_nest = 0;
                        bool ok = pattern_flat(v->from, v->to, inner);
                        const uint8_t below = pat_nest;
                        now = saved_now;
                        pat_nest = outer_nest;
                        --depth;
                        if (!ok) {
                            return false;
                        }
                        // the levels its elements nest, those of the variables
                        // made before it counted: a chain of definitions each
                        // used once in order is as deep as it is long, where the
                        // reading above goes one level a variable (DESIGN 1212)
                        if (below >= MaxNesting) {
                            return fail(from, "variables nested more than 64 deep");
                        }
                        v->pat_depth = std::max(v->pat_depth, uint8_t(below + 1));
                        v->pat_segments = uint8_t(inner.segments - base);
                        const uint8_t into = v->pat_segments == 0 ? 0 : base;
                        const Seq made_seq = pooled(inner.key);
                        if (!v->pat_made) {
                            v->pat = made_seq;
                            v->pat_base = into;
                        } else {
                            v->pat_more.push_back({into, made_seq});
                        }
                        v->pat_made = uint16_t(v->pat_made | (1u << into));
                    }
                    if (base + v->pat_segments > 9) {
                        return fail(from - 1, "more than nine segments");
                    }
                    pat_nest = std::max(pat_nest, v->pat_depth);
                    side.segments = uint8_t(base + v->pat_segments);
                    Node n;
                    n.kind = Node::group;
                    const uint8_t want = v->pat_segments == 0 ? 0 : base;
                    n.seq = v->pat;
                    for (auto& [b, q] : v->pat_more) {
                        if (b == want && v->pat_base != want) {
                            n.seq = q;
                        }
                    }
                    cur.push_back(add_node(std::move(n)));
                    return true;
                }

                // a variable's value as elements: no contexts of its own
                bool pattern_flat(size_t i, size_t to, Side& side) {
                    Side s;
                    s.segments = side.segments;
                    if (!pattern(i, to, s)) {
                        return false;
                    }
                    if (!s.ante.empty() || !s.post.empty()) {
                        return fail(i, "a variable holding a context");
                    }
                    side.key = std::move(s.key);
                    side.segments = s.segments;
                    return true;
                }

                //--------------------------------------------------------
                // what a rule writes (a side read as output)
                //--------------------------------------------------------
                bool output(size_t i, size_t to, vector<Out>& out, int depth_now = 0) {
                    // with braces, only what is between them is written
                    {
                        size_t open = U32::npos, close = U32::npos;
                        bool quote = false;
                        int sets = 0;
                        size_t parens = 0;      // the ( not closed yet, and where the first is
                        size_t first_open = to;
                        for (size_t k = i; k < to; ++k) {
                            char32_t c = text[k];
                            if (c == '\\' && !quote) {
                                k = past_escape(k, to) - 1;
                                continue;
                            }
                            if (c == '\'' && sets == 0) {
                                quote = !quote;
                            }
                            if (quote) {
                                continue;
                            }
                            if (c == '[') {
                                ++sets;
                            } else if (c == ']' && sets > 0) {
                                --sets;
                            } else if (sets == 0 && c == '{' && open == U32::npos) {
                                open = k;
                            } else if (sets == 0 && c == '}' && close == U32::npos) {
                                close = k;
                            } else if (sets == 0 && c == '(') {
                                first_open = parens++ == 0 ? k : first_open;
                            } else if (sets == 0 && c == ')') {
                                if (parens == 0) {
                                    return fail(k, "a ) with no ( before it");
                                }
                                --parens;
                            }
                        }
                        if (parens != 0) {
                            return fail(first_open, "a ( that does not close");
                        }
                        if (open != U32::npos || close != U32::npos) {
                            size_t from = open == U32::npos ? i : open + 1;
                            size_t until = close == U32::npos ? to : close;
                            i = from;
                            to = until;
                        }
                    }
                    int before = 0;      // @ before a |
                    bool cursor_seen = false;
                    auto text_piece = [&](U32 chars) {
                        if (!out.empty() && out.back().kind == Out::text) {
                            out.back().chars += chars;
                        } else {
                            Out o;
                            o.kind = Out::text;
                            o.chars = std::move(chars);
                            out.push_back(std::move(o));
                        }
                    };
                    while (i < to) {
                        char32_t c = text[i];
                        if (pattern_space(c)) {
                            ++i;
                            continue;
                        }
                        if (c == '@') {
                            if (cursor_seen) {
                                if (out.back().kind != Out::cursor) {
                                    return fail(i, "an @ that is not next to the |");
                                }
                                ++out.back().offset;   // after the |: further on
                            } else {
                                ++before;
                            }
                            ++i;
                            continue;
                        }
                        if (c == '|') {
                            if (cursor_seen) {
                                return fail(i, "a second |");
                            }
                            cursor_seen = true;
                            Out o;
                            o.kind = Out::cursor;
                            o.offset = -before;
                            out.push_back(std::move(o));
                            before = 0;
                            ++i;
                            continue;
                        }
                        if (c == '(' || c == ')' || c == '*' || c == '+' || c == '?' || c == '^') {
                            ++i;   // the pattern's, where this side is matched
                            continue;
                        }
                        if (c == '[' || starts_property(i, to)) {
                            return fail(i, "a set where text is written");
                        }
                        if (c == '$') {
                            if (i + 1 < to && text[i + 1] >= '1' && text[i + 1] <= '9') {
                                if (uint8_t(text[i + 1] - '0') > out_segments) {
                                    return fail(i, "a $n of a segment the rule does not have");
                                }
                                refs_seen = std::max(refs_seen, uint8_t(text[i + 1] - '0'));
                                Out o;
                                o.kind = Out::segref;
                                o.ref = uint8_t(text[i + 1] - '0');
                                out.push_back(std::move(o));
                                i += 2;
                                continue;
                            }
                            if (i + 1 < to && name_char(text[i + 1])) {
                                // rules-lint: ok 64 levels: a variable or a call a level, the reader refusing more (MaxNesting: depth_now and out_depth)
                                if (!out_var(i, to, out, depth_now)) {
                                    return false;
                                }
                                continue;
                            }
                            ++i;   // the end anchor of the other side
                            continue;
                        }
                        if (c == '&') {
                            // rules-lint: ok 64 levels: a variable or a call a level, the reader refusing more (MaxNesting: depth_now and out_depth)
                            if (!out_call(i, to, out, depth_now)) {
                                return false;
                            }
                            continue;
                        }
                        U32 chars;
                        if (c == '\'') {
                            if (!quoted(i, to, chars)) {
                                return false;
                            }
                        } else if (c == '\\') {
                            char32_t e = 0;
                            if (!escape(i, to, e)) {
                                return false;
                            }
                            chars.push_back(e);
                        } else {
                            chars.push_back(c);
                            ++i;
                        }
                        if (before && !cursor_seen) {
                            return fail(i, "an @ that is not next to the |");
                        }
                        text_piece(std::move(chars));
                    }
                    return true;
                }

                // A variable where text is written (read once) and a call &Id( … ):
                // pieces of output() in functions of their own, so that its frame,
                // which a variable or a call within another repeats (64 deep at
                // most), holds none of their locals
                bool out_var(size_t& i, size_t to, vector<Out>& out, int depth_now) {
                    const size_t from = i + 1;
                    Var* v = var_at(i, to);
                    if (!v) {
                        return false;
                    }
                    if (!v->out) {
                        // read once, as of its definition; every use writes the same pieces
                        if (depth_now >= MaxNesting) {
                            return fail(from, "variables nested more than 64 deep");
                        }
                        unique_ptr<OutList> pieces = make_tracked<OutList>();
                        const size_t saved_now = now;
                        const uint8_t saved_segments = out_segments, saved_refs = refs_seen, outer_nest = out_nest;
                        now = v->at;
                        out_segments = 9;   // its $n checked where it is used
                        refs_seen = 0;
                        out_nest = 0;
                        // rules-lint: ok 64 levels: a variable or a call a level, the reader refusing more (MaxNesting: depth_now and out_depth)
                        const bool ok = output(v->from, v->to, pieces->pieces, depth_now + 1);
                        now = saved_now;
                        out_segments = saved_segments;
                        v->out_refs = refs_seen;
                        refs_seen = saved_refs;
                        const uint8_t below = out_nest;
                        out_nest = outer_nest;
                        if (!ok) {
                            return false;
                        }
                        v->out_depth = uint8_t(below + 1);   // below <= 63: depth_now + 1 + below <= MaxNesting
                        v->out = std::move(pieces);
                    }
                    // where it is used: the levels it nests under the ones
                    // read here, those of a variable read before counted (a
                    // chain of definitions each used once in order; DESIGN 1212)
                    if (depth_now + v->out_depth > MaxNesting) {
                        return fail(from, "variables nested more than 64 deep");
                    }
                    out_nest = std::max(out_nest, v->out_depth);
                    if (v->out_refs > out_segments) {
                        return fail(from - 1, "a $n of a segment the rule does not have");
                    }
                    refs_seen = std::max(refs_seen, v->out_refs);
                    if (!v->out->pieces.empty()) {
                        Out o;
                        o.kind = Out::var;
                        o.list = v->out;
                        out.push_back(std::move(o));
                    }
                    return true;
                }

                bool out_call(size_t& i, size_t to, vector<Out>& out, int depth_now) {
                    // &Id( … ): the text written inside, by the transform
                    size_t from = ++i;
                    while (i < to && text[i] != '(') {
                        ++i;
                    }
                    if (i >= to) {
                        return fail(from - 1, "a function without its (");
                    }
                    std::string id = encode(text.substr(from, i - from));
                    size_t close = i + 1;
                    int d = 1;
                    for (; close < to && d > 0; ++close) {
                        if (text[close] == '(') {
                            ++d;
                        } else if (text[close] == ')') {
                            --d;
                        }
                    }
                    if (d) {
                        return fail(i, "a function's ( that does not close");
                    }
                    unique_ptr<OutList> call = make_tracked<OutList>();
                    std::optional<Error> e;
                    call->fn = resolve_id(id, Way::forward, e);
                    if (!call->fn) {
                        return fail(from, e ? e->message : "no transform of that name");
                    }
                    const uint8_t outer_nest = out_nest;
                    out_nest = 0;
                    // rules-lint: ok 64 levels: a variable or a call a level, the reader refusing more (MaxNesting: depth_now and out_depth)
                    if (depth_now >= MaxNesting || !output(i + 1, close - 1, call->pieces, depth_now + 1)) {
                        return err ? false : fail(i, "functions nested more than 64 deep");
                    }
                    out_nest = std::max(outer_nest, uint8_t(out_nest + 1));
                    Out o;
                    o.kind = Out::call;
                    o.list = std::move(call);
                    out.push_back(std::move(o));
                    i = close;
                    return true;
                }

                //--------------------------------------------------------
                // statements
                //--------------------------------------------------------
                // the statements of [0, size): each [from, to) without its ;
                std::vector<std::pair<size_t, size_t>> statements() {
                    std::vector<std::pair<size_t, size_t>> out;
                    size_t from = 0;
                    bool quote = false;
                    int sets = 0;
                    size_t i = 0;
                    while (i < text.size()) {
                        char32_t c = text[i];
                        if (c == '\\' && !quote) {   // in a quote a backslash is itself
                            i += 2;
                            continue;
                        }
                        if (c == '\'' && sets == 0) {
                            quote = !quote;
                        } else if (!quote) {
                            if (c == '[') {
                                ++sets;
                            } else if (c == ']' && sets > 0) {
                                --sets;
                            } else if (c == '#' && sets == 0) {
                                // a comment to the line's end: taken out of the statement
                                size_t end = i;
                                while (end < text.size() && text[end] != '\n' && text[end] != '\r') {
                                    ++end;
                                }
                                comments.push_back({i, end});
                                i = end;
                                continue;
                            } else if (c == ';' && sets == 0) {
                                out.push_back({from, i});
                                from = i + 1;
                            }
                        }
                        ++i;
                    }
                    if (from < text.size()) {
                        out.push_back({from, text.size()});
                    }
                    return out;
                }

                std::vector<std::pair<size_t, size_t>> comments;
            };

            //------------------------------------------------------------
            // A text of rules compiled one way
            //------------------------------------------------------------
            // A statement's text without its comments (the reader works on
            // the rules with comments blanked: a # comment is spaces)
            void blank_comments(U32& out) {
                bool quote = false;
                int sets = 0;
                for (size_t i = 0; i < out.size(); ++i) {
                    char32_t c = out[i];
                    if (c == '\\' && !quote) {
                        ++i;
                        continue;
                    }
                    if (c == '\'' && sets == 0) {
                        quote = !quote;
                    } else if (!quote) {
                        if (c == '[') {
                            ++sets;
                        } else if (c == ']' && sets > 0) {
                            --sets;
                        } else if (c == '#' && sets == 0) {
                            while (i < out.size() && out[i] != '\n' && out[i] != '\r') {
                                out[i++] = ' ';
                            }
                        } else if (c == '\n' || c == '\r') {
                            quote = false;   // a quote does not run past a line
                        }
                    }
                }
            }

            // What a key may begin with, for the index: a few code points
            // (exact), or past them their low bytes (a few), or past those any
            // (wide); and whether it may match nothing. Of a bounded size
            // whatever the key (a set of the whole of Unicode is "wide")
            constexpr uint32_t MaxExact = 64;   // code points listed a rule, at most
            // the index's bytes a compile: 8 a code point of the rules and 64 KiB
            // (the built-in rules use 4.64 a code point at most, Han-Latin's)
            constexpr size_t IndexRoom = 8;
            constexpr size_t IndexFloor = size_t(64) << 10;
            constexpr uint32_t MaxLow = 255;    // low bytes a rule, at most (256: tried everywhere)

            struct Firsts {
                bool wide = false;
                bool lows = false;      // the code points past MaxExact: their low bytes stand for them
                uint8_t n = 0;
                char32_t cps[MaxExact] = {};
                uint64_t low[4] = {};

                void set_low(char32_t c) noexcept {
                    low[(c & 0xFF) >> 6] |= uint64_t(1) << (c & 63);
                }

                void to_lows() noexcept {
                    lows = true;
                    for (uint8_t k = 0; k < n; ++k) {
                        set_low(cps[k]);
                    }
                    n = 0;
                }

                void check_lows() noexcept {
                    int bits = 0;
                    for (uint64_t w : low) {
                        bits += __builtin_popcountll(w);
                    }
                    wide = wide || bits > int(MaxLow);
                }

                void add(char32_t c) noexcept {
                    if (wide) {
                        return;
                    }
                    if (!lows) {
                        for (uint8_t k = 0; k < n; ++k) {
                            if (cps[k] == c) {
                                return;
                            }
                        }
                        if (n < MaxExact) {
                            cps[n++] = c;
                            return;
                        }
                        to_lows();
                    }
                    set_low(c);
                    check_lows();
                }

                void add(char32_t lo, char32_t hi) noexcept {
                    if (hi - lo >= MaxLow) {
                        wide = true;   // every low byte
                        return;
                    }
                    char32_t c = lo;
                    for (; !wide && !lows && c <= hi; ++c) {
                        add(c);   // listed while they fit (MaxExact)
                    }
                    if (wide || c > hi) {
                        return;
                    }
                    // past them, the range's low bytes at once (fewer than 255:
                    // one run, or two where it wraps past 0xFF)
                    const uint32_t a = c & 0xFF, b = hi & 0xFF;
                    if (a <= b) {
                        set_lows(a, b);
                    } else {
                        set_lows(a, 0xFF);
                        set_lows(0, b);
                    }
                    check_lows();
                }

                // the low bytes a to b (a <= b) set
                void set_lows(uint32_t a, uint32_t b) noexcept {
                    for (uint32_t w = a >> 6; w <= b >> 6; ++w) {
                        const uint32_t from = w == a >> 6 ? a & 63 : 0;
                        const uint32_t to = w == b >> 6 ? b & 63 : 63;
                        const uint64_t ones = to - from == 63 ? ~uint64_t(0) : ((uint64_t(1) << (to - from + 1)) - 1);
                        low[w] |= ones << from;
                    }
                }

                void add(const Firsts& o) noexcept {
                    if (o.wide) {
                        wide = true;
                        return;
                    }
                    if (o.lows) {
                        if (!lows) {
                            to_lows();
                        }
                        for (int w = 0; w < 4; ++w) {
                            low[w] |= o.low[w];
                        }
                        check_lows();
                        return;
                    }
                    for (uint8_t k = 0; k < o.n && !wide; ++k) {
                        add(o.cps[k]);
                    }
                }

                void add(const USet& s) noexcept {
                    for (auto r : s.ranges) {
                        add(r.first, r.second);
                        if (wide) {
                            return;
                        }
                    }
                    for (const U32& str : s.strings) {
                        if (!str.empty()) {
                            add(str[0]);
                        }
                    }
                }
            };

            // What a group's sequence may begin with, once a compile: a
            // variable's elements serve each use, and a variable of two of the
            // one before (each may match nothing) would be 2^k walks
            struct FirstsFrame {
                Seq seq;
                uint32_t k;
                bool group;    // a group's: kept in the memo when left
                Firsts found;
            };

            struct FirstsMemo {
                // what a group found, kept small: its code points in `cps`
                struct Got {
                    uint64_t low[4];
                    uint32_t cps_at;
                    uint8_t n;
                    bool wide, lows, may_be_empty;
                };
                std::unordered_map<uint64_t, uint32_t, sgcl::detail::KeyedHash> at;   // its Seq (begin, size): index in got
                std::vector<Got> got;
                std::vector<char32_t> cps;
                std::vector<FirstsFrame> stack;                                        // firsts' own, kept between keys

                // what a set of the patterns begins with: [k] the uses walked so
                // far (0, 1, 2), then its index in got + Kept, so that a set used
                // by many rules is walked three times at most. The index takes
                // each rule's first code points twice (a count, then a fill): a
                // set of one rule is walked twice and keeps nothing more (a
                // record of 40 B and its code points kept for each made every
                // set cost about 100 B more, DESIGN 1310)
                static constexpr uint32_t Kept = 3;
                std::vector<uint32_t> set_got;

                uint32_t store(const Firsts& f, bool may_be_empty) {
                    Got g{{f.low[0], f.low[1], f.low[2], f.low[3]}, uint32_t(cps.size()), f.n, f.wide, f.lows, may_be_empty};
                    cps.insert(cps.end(), f.cps, f.cps + f.n);
                    got.push_back(g);
                    return uint32_t(got.size() - 1);
                }

                void keep(Seq seq, const Firsts& f, bool may_be_empty) {
                    at.try_emplace(uint64_t(seq.begin) << 32 | seq.size, uint32_t(got.size()));
                    store(f, may_be_empty);
                }

                // what set k of the patterns begins with, into f
                void add_set(const Patterns& pat, uint32_t k, Firsts& f) {
                    if (set_got.size() <= k) {
                        set_got.resize(pat.sets.size(), 0);
                    }
                    if (set_got[k] < Kept - 1) {
                        ++set_got[k];   // its first two uses: walked, not kept
                        f.add(pat.sets[k]);
                        return;
                    }
                    if (set_got[k] == Kept - 1) {
                        Firsts o;
                        o.add(pat.sets[k]);
                        set_got[k] = store(o, false) + Kept;
                    }
                    bool unused = false;
                    give(set_got[k] - Kept, f, unused);
                }

                // what the group of `seq` found, into f; whether it may match nothing; false where not kept
                bool find(Seq seq, Firsts& f, bool& may_be_empty) const {
                    auto m = at.find(uint64_t(seq.begin) << 32 | seq.size);
                    if (m == at.end()) {
                        return false;
                    }
                    give(m->second, f, may_be_empty);
                    return true;
                }

                void give(uint32_t k, Firsts& f, bool& may_be_empty) const {
                    const Got& g = got[k];
                    Firsts o;
                    o.wide = g.wide;
                    o.lows = g.lows;
                    o.n = g.n;
                    std::copy(cps.begin() + g.cps_at, cps.begin() + g.cps_at + g.n, o.cps);
                    std::copy(g.low, g.low + 4, o.low);
                    f.add(o);
                    may_be_empty = g.may_be_empty;
                }
            };

            // The first-code-point analysis of a key. Iterative: an explicit
            // stack of the sequences entered (a group, a segment, a
            // quantifier's), each at its element, each with what it found
            void firsts(const Patterns& pat, Seq seq, Firsts& out, bool& empty, FirstsMemo& memo) {
                std::vector<FirstsFrame>& stack = memo.stack;
                stack.clear();
                stack.push_back({seq, 0, false, {}});
                bool inner_empty = false;   // what the sequence just left may match
                bool back = false;          // a sequence was just left: its element decides
                auto leave = [&](bool may_be_empty) {
                    FirstsFrame& f = stack.back();
                    if (f.group) {
                        memo.keep(f.seq, f.found, may_be_empty);
                    }
                    if (stack.size() > 1) {
                        stack[stack.size() - 2].found.add(f.found);
                    } else {
                        out.add(f.found);
                    }
                    stack.pop_back();
                    inner_empty = may_be_empty;
                    back = true;
                };
                while (!stack.empty()) {
                    FirstsFrame& f = stack.back();
                    if (back) {
                        back = false;
                        const Node& n = pat.nodes[pat.pool[f.seq.begin + f.k]];
                        // past the element only where it may match nothing
                        if (!inner_empty && (n.kind != Node::quant || n.min > 0)) {
                            leave(false);
                            continue;
                        }
                        ++f.k;
                    }
                    if (f.k == f.seq.size) {
                        leave(true);
                        continue;
                    }
                    const Node& n = pat.nodes[pat.pool[f.seq.begin + f.k]];
                    if (n.kind == Node::lit || n.kind == Node::cset) {
                        if (n.kind == Node::lit) {
                            f.found.add(n.c);
                        } else {
                            memo.add_set(pat, n.set, f.found);
                        }
                        leave(false);
                        continue;
                    }
                    if (n.kind == Node::group && memo.find(n.seq, f.found, inner_empty)) {
                        back = true;
                        continue;
                    }
                    stack.push_back({n.seq, 0, n.kind == Node::group, {}});   // a segment, a group, a quantifier's
                }
                empty = inner_empty;
            }

            // Each rule under what its key may begin with: its code points
            // (MaxExact at most, 8 bytes each), its low bytes (4 bytes each), or
            // in the list tried everywhere (a key that may match nothing, or may
            // begin with any low byte). The entries of a compile come out of
            // `room` (bytes: 16 a code point of the rules and 1 MiB, which the
            // built-in rules use a fraction of): a variable's set used by many
            // rules of a few bytes each, or ranges of many low bytes, cannot
            // make the index heavier than that; a rule past it is tried
            // everywhere (the work bounded by the call's, transform)
            void index(RuleSet& rs, size_t& room, FirstsMemo& memo) {
                // twice: the entries counted, then made in lists of their size
                // (a list grown by doubling holds up to twice its entries)
                const size_t start = room;
                for (int fill = 0; fill < 2; ++fill) {
                    size_t exact = 0, buckets = 0, any = 0;
                    room = start;
                    for (uint32_t r = 0; r < rs.rules.size(); ++r) {
                        Firsts f;
                        bool empty = false;
                        firsts(*rs.pat, rs.rules[r].key, f, empty, memo);
                        size_t lows = 0;
                        for (uint64_t w : f.low) {
                            lows += size_t(__builtin_popcountll(w));
                        }
                        const size_t bytes = f.lows ? 4 * lows : 8 * size_t(f.n);
                        if (empty || f.wide || bytes > room) {
                            ++any;
                            if (fill) {
                                rs.any.push_back(r);
                            }
                            continue;
                        }
                        room -= bytes;
                        if (!f.lows) {
                            exact += f.n;
                            for (uint8_t k = 0; fill && k < f.n; ++k) {
                                rs.exact.push_back({f.cps[k], r});
                            }
                        } else {
                            buckets += lows;
                            for (uint32_t b = 0; fill && b < 256; ++b) {
                                if ((f.low[b >> 6] >> (b & 63)) & 1) {
                                    rs.buckets.push_back(b << 24 | r);
                                }
                            }
                        }
                    }
                    if (!fill) {
                        rs.exact.reserve(exact);
                        rs.buckets.reserve(buckets);
                        rs.any.reserve(any);
                    }
                }
                std::sort(rs.exact.begin(), rs.exact.end());       // by the code point, each one's rules in order
                std::sort(rs.buckets.begin(), rs.buckets.end());   // by the low byte, each one's rules in order
            }

            struct Compiled {
                tracked_ptr<const Transform> t;
                std::optional<Error> err;
                uint64_t set_work = 0;   // the work of its sets (SetWorkRoom)
            };

            // A step of :: (an ID, a filter, an inverse)
            constexpr uint32_t NoFilter = UINT32_MAX;

            struct IdStep {
                uint32_t filter = NoFilter;   // in the Filters of the text read
                std::string id;           // empty: none
                bool has_inverse = false; // ( … ) given
                std::string inverse;      // the ( … )'s ID, empty for ()
                uint32_t inverse_filter = NoFilter;
            };

            // The record of each filter a step holds, made once ([k]: of
            // filters.sets[k])
            tracked_ptr<const USet> filter_record(const Filters& filters, vector<tracked_ptr<const USet>>& records, uint32_t k) {
                if (k == NoFilter) {
                    return tracked_ptr<const USet>();
                }
                if (records.size() < filters.sets.size()) {
                    records.resize(filters.sets.size());
                }
                if (!records[k]) {
                    records[k] = make_tracked<USet>(filters.sets[k]);
                }
                return records[k];
            }

            Compiled compile_read(Reader& rd, U32& text, Way way);

            Compiled compile_rules(U32& text, const std::vector<uint32_t>& bytes, Way way) {
                blank_comments(text);
                Reader rd{text, bytes, way};
                rd.set_work_room = SetWorkRoom * text.size() + SetWorkFloor;
                Compiled out = compile_read(rd, text, way);
                out.set_work = rd.set_work;
                return out;
            }

            Compiled compile_read(Reader& rd, U32& text, Way way) {
                Compiled out;
                tracked_ptr<Patterns> patterns = make_tracked<Patterns>();
                rd.pat = patterns.get();
                rd.room = CompileRoom * text.size() + CompileFloor;
                RuleSet* rs_now = nullptr;
                auto statements = rd.statements();
                // the transform's steps, made in place (a list of items moved
                // into the steps afterwards was a second list a step, DESIGN 946),
                // and the rule sets among them, in the same order, to be indexed
                // once read: each is held by its step
                vector<Step> steps;
                std::vector<RuleSet*> rule_sets;
                Filters filters;
                vector<tracked_ptr<const USet>> filter_records;
                uint32_t filter = NoFilter, inverse_filter = NoFilter;
                // a filter of :: read into `filters`; a new one counted in what
                // the compile makes
                auto read_filter = [&](size_t& k, size_t to, uint32_t& into) {
                    SetRead f;
                    if (!rd.set_at(k, to, f)) {
                        return false;
                    }
                    const size_t at_set = k;
                    bool fresh = false;
                    into = filters.add(std::move(f), fresh);
                    if (fresh) {
                        rd.made += Reader::set_bytes(filters.sets[into]);
                        if (rd.made > rd.room) {
                            return rd.fail(at_set, Reader::room_message());
                        }
                    }
                    return true;
                };
                size_t rule_count = 0;
                bool started = false;
                size_t at = 0;
                for (auto [from, to] : statements) {
                    rd.now = ++at;   // the statement read: variables of earlier ones are known
                    size_t i = from;
                    while (i < to && pattern_space(text[i])) {
                        ++i;
                    }
                    size_t end = to;
                    while (end > i && pattern_space(text[end - 1])) {
                        --end;
                    }
                    if (i >= end) {
                        continue;
                    }
                    if (text[i] == ':' && i + 1 < end && text[i + 1] == ':') {
                        // :: [filter] Id (inverse) ;
                        size_t k = i + 2;
                        auto skip = [&] {
                            while (k < end && pattern_space(text[k])) {
                                ++k;
                            }
                        };
                        skip();
                        IdStep s;
                        if (k < end && (text[k] == '[' || rd.starts_property(k, end))) {
                            if (!read_filter(k, end, s.filter)) {
                                out.err = rd.err;
                                return out;
                            }
                            skip();
                        }
                        size_t id_from = k;
                        while (k < end && text[k] != '(' && !pattern_space(text[k])) {
                            ++k;
                        }
                        s.id = encode(text.substr(id_from, k - id_from));
                        skip();
                        if (k < end && text[k] == '(') {
                            s.has_inverse = true;
                            size_t close = k + 1;
                            int d = 1;
                            for (; close < end && d; ++close) {
                                if (text[close] == '(') {
                                    ++d;
                                } else if (text[close] == ')') {
                                    --d;
                                }
                            }
                            if (d) {
                                rd.fail(k, "a ( of :: that does not close");
                                out.err = rd.err;
                                return out;
                            }
                            size_t a = k + 1, b = close - 1;
                            while (a < b && pattern_space(text[a])) {
                                ++a;
                            }
                            if (a < b && (text[a] == '[' || rd.starts_property(a, b))) {
                                if (!read_filter(a, b, s.inverse_filter)) {
                                    out.err = rd.err;
                                    return out;
                                }
                                while (a < b && pattern_space(text[a])) {
                                    ++a;
                                }
                            }
                            while (b > a && pattern_space(text[b - 1])) {
                                --b;
                            }
                            s.inverse = encode(text.substr(a, b - a));
                            k = close;
                        }
                        skip();
                        if (k < end) {
                            rd.fail(k, "text after a :: statement");
                            out.err = rd.err;
                            return out;
                        }
                        // a filter of the whole: [set] alone, first; its inverse's ([set]) alone
                        if (s.id.empty() && !s.has_inverse && s.filter != NoFilter) {
                            if (started) {
                                rd.fail(i, "a filter of the whole rules after other rules");
                                out.err = rd.err;
                                return out;
                            }
                            filter = s.filter;
                            continue;
                        }
                        if (s.id.empty() && s.has_inverse && s.inverse.empty() && s.inverse_filter != NoFilter
                            && s.filter == NoFilter) {
                            inverse_filter = s.inverse_filter;
                            continue;
                        }
                        started = true;
                        if (++rule_count > MaxRules) {   // a step is a rule of the bound too: each runs over the text
                            rd.fail(i, "more than 65 536 rules");
                            out.err = rd.err;
                            return out;
                        }
                        std::string use = way == Way::forward ? s.id : s.inverse;
                        uint32_t use_filter = way == Way::forward ? s.filter : s.inverse_filter;
                        if (way == Way::backward && !s.has_inverse) {
                            use = s.id;   // the ID's inverse, below
                            use_filter = s.filter;
                        }
                        Step step;
                        if (use.empty()) {
                            step.kind = Step::null;
                        } else {
                            std::optional<Error> e;
                            Way w = way == Way::backward && !s.has_inverse ? Way::backward : Way::forward;
                            auto t = resolve_id(use, w, e);
                            if (!t) {
                                rd.fail(i, e ? e->message : "no transform of that name");
                                out.err = rd.err;
                                return out;
                            }
                            step.kind = Step::nested;
                            step.sub = t;
                        }
                        step.filter = filter_record(filters, filter_records, use_filter);
                        steps.push_back(std::move(step));
                        continue;
                    }
                    // $name = value
                    if (text[i] == '$' && i + 1 < end && Reader::name_char(text[i + 1])) {
                        size_t k = i + 1;
                        while (k < end && Reader::name_char(text[k])) {
                            ++k;
                        }
                        size_t name_end = k;
                        while (k < end && pattern_space(text[k])) {
                            ++k;
                        }
                        if (k < end && text[k] == '=') {
                            auto [it, fresh] = rd.vars.try_emplace(encode(text.substr(i + 1, name_end - i - 1)),
                                                                   uint32_t(rd.var_list.size()));
                            if (!fresh) {
                                rd.fail(i, "a variable defined twice");   // ICU 78 refuses it too
                                out.err = rd.err;
                                return out;
                            }
                            rd.var_list.push_back({uint32_t(k + 1), uint32_t(end), uint32_t(at), nullptr, 0, 0, nullptr, {}, 0, 0, 0, 0, {}});
                            continue;
                        }
                    }
                    // a conversion rule: the arrow at the top level
                    started = true;
                    if (++rule_count > MaxRules) {
                        rd.fail(i, "more than 65 536 rules");
                        out.err = rd.err;
                        return out;
                    }
                    size_t op = U32::npos, op_len = 0;
                    int dir = 0;   // 1 forward, 2 backward, 3 both
                    {
                        bool quote = false;
                        int sets = 0;
                        for (size_t k = i; k < end && op == U32::npos; ++k) {
                            char32_t c = text[k];
                            if (c == '\\' && !quote) {
                                ++k;
                                continue;
                            }
                            if (c == '\'' && sets == 0) {
                                quote = !quote;
                                continue;
                            }
                            if (quote) {
                                continue;
                            }
                            if (c == '[') {
                                ++sets;
                            } else if (c == ']' && sets > 0) {
                                --sets;
                            } else if (sets == 0) {
                                if (c == 0x2192 || c == '>') {
                                    op = k, op_len = 1, dir = 1;
                                } else if (c == 0x2194) {
                                    op = k, op_len = 1, dir = 3;
                                } else if (c == 0x2190) {
                                    op = k, op_len = 1, dir = 2;
                                } else if (c == '<') {
                                    if (k + 1 < end && text[k + 1] == '>') {
                                        op = k, op_len = 2, dir = 3;
                                    } else {
                                        op = k, op_len = 1, dir = 2;
                                    }
                                }
                            }
                        }
                    }
                    if (op == U32::npos) {
                        // why no arrow was found: a set or a quote that runs to the end
                        bool quote = false;
                        int sets = 0;
                        for (size_t k = i; k < end; ++k) {
                            char32_t c = text[k];
                            if (c == '\\' && !quote) {
                                ++k;
                            } else if (c == '\'' && sets == 0) {
                                quote = !quote;
                            } else if (!quote && c == '[') {
                                ++sets;
                            } else if (!quote && c == ']' && sets > 0) {
                                --sets;
                            }
                        }
                        rd.fail(i, sets ? "a set that does not close" : quote ? "a quote that does not close"
                                                                       : "a rule without an arrow");
                        out.err = rd.err;
                        return out;
                    }
                    bool used = way == Way::forward ? (dir & 1) != 0 : (dir & 2) != 0;
                    if (!used) {
                        continue;
                    }
                    // the pattern side and the side written
                    size_t pf = i, pt = op, of = op + op_len, ot = end;
                    if (way == Way::backward) {
                        std::swap(pf, of);
                        std::swap(pt, ot);
                    }
                    if (steps.empty() || steps.back().kind != Step::rules) {
                        tracked_ptr<RuleSet> rs = make_tracked<RuleSet>();
                        rs->pat = patterns;
                        rs_now = rs.get();
                        rule_sets.push_back(rs_now);
                        Step step;
                        step.kind = Step::rules;
                        step.rs = rs;
                        steps.push_back(std::move(step));
                    }
                    Reader::Side side;
                    if (!rd.pattern(pf, pt, side)) {
                        out.err = rd.err;
                        return out;
                    }
                    Rule r;
                    r.ante = rd.pooled(side.ante);
                    r.key = rd.pooled(side.key);
                    r.post = rd.pooled(side.post);
                    r.at_start = side.at_start;
                    r.at_end = side.at_end;
                    r.segments = side.segments;
                    rd.out_segments = r.segments;
                    bool written = rd.output(of, ot, r.out);
                    rd.out_segments = 9;
                    if (!written) {
                        out.err = rd.err;
                        return out;
                    }
                    rs_now->rules.push_back(std::move(r));
                }
                tracked_ptr<Transform> t = make_tracked<Transform>();
                const uint32_t whole = way == Way::forward ? filter : inverse_filter;
                if (whole != NoFilter) {
                    t->filter = std::move(filters.sets[whole]);   // the steps' records are made already
                }
                if (way == Way::backward) {
                    std::reverse(steps.begin(), steps.end());
                    std::reverse(rule_sets.begin(), rule_sets.end());
                }
                patterns->nodes.shrink_to_fit();
                patterns->pool.shrink_to_fit();
                patterns->sets.shrink_to_fit();
                size_t room = IndexRoom * text.size() + IndexFloor;   // index(): the entries' bytes
                FirstsMemo memo;
                for (RuleSet* rs : rule_sets) {
                    index(*rs, room, memo);
                }
                t->steps = std::move(steps);
                out.t = t;
                return out;
            }

            Compiled compile_text(std::string_view rules, Way way) {
                U32 text;
                std::vector<uint32_t> bytes;   // at most 1 MiB of rules (from_rules)
                text.reserve(rules.size());
                bytes.reserve(rules.size() + 1);
                for (size_t i = 0; i < rules.size();) {
                    auto [c, n] = utf8::decode(rules, i);
                    text.push_back(c);
                    bytes.push_back(uint32_t(i));
                    i += n ? n : 1;
                }
                bytes.push_back(uint32_t(rules.size()));
                return compile_rules(text, bytes, way);
            }

            //------------------------------------------------------------
            // The registry of the built-in transforms
            //------------------------------------------------------------
            struct Entry {
                std::string id;            // its first name
                int cldr = -1;             // in CldrTransforms
                bool forward = true;       // read forward or backward
                Step::Kind engine = Step::null;
                std::string inverse;       // the name of its inverse; empty: none
            };

            struct Registry {
                // lint-std-hash: ok the names of the built-in transforms, made once (registry()); a name looked up meets only the fixed names of its bucket
                std::unordered_map<std::string, Entry> by_name;   // lowercased
                std::vector<std::string> ids;
            };

            const Registry& registry() {
                static const Registry r = [] {
                    Registry reg;
                    auto add_name = [&](const std::string& name, const Entry& e) {
                        reg.by_name.try_emplace(lower(name), e);
                    };
                    for (size_t k = 0; k < CldrTransformCount; ++k) {
                        const CldrTransform& t = CldrTransforms[k];
                        std::vector<std::string> fw, bw;
                        for (std::string_view s = t.forward; !s.empty();) {
                            size_t sp = s.find(' ');
                            fw.emplace_back(s.substr(0, sp));
                            s = sp == std::string_view::npos ? std::string_view() : s.substr(sp + 1);
                        }
                        for (std::string_view s = t.backward; !s.empty();) {
                            size_t sp = s.find(' ');
                            bw.emplace_back(s.substr(0, sp));
                            s = sp == std::string_view::npos ? std::string_view() : s.substr(sp + 1);
                        }
                        // the name a person writes: the one with the scripts' long names
                        // (not a BCP 47 form, and not of the four-letter codes: Han-Latin, not Hani-Latn)
                        auto pick = [](const std::vector<std::string>& names) {
                            auto coded = [](std::string_view n) {
                                n = n.substr(0, n.find('/'));
                                size_t dash = n.find('-');
                                return dash == 4 && n.size() == 9 && n[0] >= 'A' && n[0] <= 'Z' && n[5] >= 'A'
                                    && n[5] <= 'Z';
                            };
                            for (const auto& n : names) {
                                if (n.rfind("und", 0) != 0 && !coded(n)) {
                                    return n;
                                }
                            }
                            for (const auto& n : names) {
                                if (n.rfind("und", 0) != 0) {
                                    return n;
                                }
                            }
                            return names.empty() ? std::string() : names[0];
                        };
                        Entry f;
                        f.cldr = int(k);
                        f.forward = true;
                        f.id = pick(fw);
                        f.inverse = bw.empty() ? std::string() : pick(bw);
                        for (const auto& n : fw) {
                            add_name(n, f);
                        }
                        if (!bw.empty()) {
                            Entry b;
                            b.cldr = int(k);
                            b.forward = false;
                            b.id = pick(bw);
                            b.inverse = f.id;
                            for (const auto& n : bw) {
                                add_name(n, b);
                            }
                        }
                    }
                    struct Own {
                        const char* names;
                        Step::Kind kind;
                        const char* inverse;
                    };
                    static constexpr Own own[] = {
                        {"Any-NFD NFD", Step::nfd, "Any-NFC"}, {"Any-NFC NFC", Step::nfc, "Any-NFD"},
                        {"Any-NFKD NFKD", Step::nfkd, "Any-NFKC"}, {"Any-NFKC NFKC", Step::nfkc, "Any-NFKD"},
                        {"Any-Lower Lower", Step::lower, "Any-Upper"}, {"Any-Upper Upper", Step::upper, "Any-Lower"},
                        {"Any-Title Title", Step::title, "Any-Lower"}, {"Any-Null Null", Step::null, "Any-Null"},
                        {"Any-Remove Remove", Step::remove, "Any-Null"},
                        {"Any-BreakInternal", Step::break_internal, "Any-Null"},
                        {"Any-Latin Latin und-Latn", Step::any_latin, ""},
                    };
                    for (const Own& o : own) {
                        Entry e;
                        e.engine = o.kind;
                        std::string_view names = o.names;
                        e.id = std::string(names.substr(0, names.find(' ')));
                        e.inverse = o.inverse;
                        for (std::string_view s = names; !s.empty();) {
                            size_t sp = s.find(' ');
                            add_name(std::string(s.substr(0, sp)), e);
                            s = sp == std::string_view::npos ? std::string_view() : s.substr(sp + 1);
                        }
                    }
                    std::vector<std::string> ids;
                    for (const auto& [name, e] : reg.by_name) {
                        if (lower(e.id) == name && e.id.find("InterIndic") == std::string::npos
                            && e.id.find("ThaiLogical") == std::string::npos && e.id.find("ThaiSemi") == std::string::npos
                            && e.id.find("ConjoiningJamo") == std::string::npos && e.id.find("Spacedhan") == std::string::npos) {
                            ids.push_back(e.id);
                        }
                    }
                    std::sort(ids.begin(), ids.end());
                    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
                    reg.ids = std::move(ids);
                    return reg;
                }();
                return r;
            }

            const Entry* entry_of(std::string_view name) {
                const Registry& r = registry();
                auto it = r.by_name.find(lower(name));
                if (it == r.by_name.end() && name.find('-') == std::string_view::npos) {
                    it = r.by_name.find("any-" + lower(name));
                }
                return it == r.by_name.end() ? nullptr : &it->second;
            }

            // the compiled built-ins, made once each: a table of the process,
            // a managed object held from static storage by a root that
            // lives as long as the process (its target reaches nothing
            // back), keyed by the IDs of the built-in table alone (a finite
            // set the library defines)
            std::mutex& compiled_lock() {
                static std::mutex m;
                return m;
            }

            struct CompiledTable {
                sorted_map<std::string, tracked_ptr<const Transform>> by_id;
            };

            sorted_map<std::string, tracked_ptr<const Transform>>& compiled_map() {
                static root_ptr<CompiledTable>* table = new root_ptr<CompiledTable>(make_tracked<CompiledTable>());   // never destroyed
                return (*table)->by_id;
            }

            tracked_ptr<const Transform> compile_entry(const Entry& e, std::optional<Error>& err) {
                std::string key = lower(e.id);
                {
                    std::lock_guard<std::mutex> g(compiled_lock());
                    auto it = compiled_map().find(key);
                    if (it != compiled_map().end()) {
                        return it->second;
                    }
                }
                tracked_ptr<const Transform> t;
                if (e.cldr >= 0) {
                    Compiled c = compile_text(CldrTransforms[e.cldr].rules, e.forward ? Way::forward : Way::backward);
                    if (!c.t) {
                        err = Error{0, e.id + ": " + (c.err ? c.err->message : std::string("its rules"))};
                        return nullptr;
                    }
                    t = c.t;
                } else {
                    tracked_ptr<Transform> own = make_tracked<Transform>();
                    Step s;
                    s.kind = e.engine;
                    own->steps.push_back(std::move(s));
                    t = own;
                }
                std::lock_guard<std::mutex> g(compiled_lock());
                return compiled_map().try_emplace(key, t).first->second;
            }

            tracked_ptr<const Transform> builtin(std::string_view id) {
                const Entry* e = entry_of(id);
                if (!e) {
                    return nullptr;
                }
                std::optional<Error> err;
                return compile_entry(*e, err);
            }

            // A basic ID (Source-Target/Variant, or a target alone for Any-…),
            // one way: the transform, or the error
            tracked_ptr<const Transform> resolve_id(std::string_view id, Way way, std::optional<Error>& err) {
                const Entry* e = entry_of(id);
                if (!e) {
                    err = Error{0, "no transform of the name " + std::string(id)};
                    return nullptr;
                }
                if (way == Way::backward) {
                    if (e->inverse.empty()) {
                        err = Error{0, "no inverse of " + std::string(id)};
                        return nullptr;
                    }
                    e = entry_of(e->inverse);
                    if (!e) {
                        err = Error{0, "no inverse of " + std::string(id)};
                        return nullptr;
                    }
                }
                return compile_entry(*e, err);
            }

            //------------------------------------------------------------
            // IDs: "A; [:Greek:] B; C (D)"
            //------------------------------------------------------------
            struct ParsedId {
                uint32_t filter = NoFilter;
                std::vector<IdStep> steps;
                Filters filters;   // of the steps and the whole, each once
            };

            bool parse_id(std::string_view id, ParsedId& out, std::optional<Error>& err) {
                U32 text = decode(id);
                std::vector<uint32_t> bytes;
                for (size_t k = 0; k <= text.size(); ++k) {
                    bytes.push_back(0);
                }
                Reader rd{text, bytes, Way::forward};
                rd.set_work_room = SetWorkRoom * text.size() + SetWorkFloor;
                auto parts = rd.statements();
                bool first = true;
                for (auto [from, to] : parts) {
                    size_t k = from;
                    auto skip = [&] {
                        while (k < to && pattern_space(text[k])) {
                            ++k;
                        }
                    };
                    skip();
                    size_t end = to;
                    while (end > k && pattern_space(text[end - 1])) {
                        --end;
                    }
                    if (k >= end) {
                        continue;
                    }
                    IdStep s;
                    if (text[k] == '[' || rd.starts_property(k, end)) {
                        SetRead f;
                        if (!rd.set_at(k, end, f)) {
                            err = Error{0, rd.err ? rd.err->message : "a bad filter"};
                            return false;
                        }
                        bool fresh = false;
                        s.filter = out.filters.add(std::move(f), fresh);
                        skip();
                    }
                    size_t from_id = k;
                    while (k < end && text[k] != '(' && !pattern_space(text[k])) {
                        ++k;
                    }
                    s.id = encode(text.substr(from_id, k - from_id));
                    skip();
                    if (k < end && text[k] == '(') {
                        size_t close = k + 1;
                        while (close < end && text[close] != ')') {
                            ++close;
                        }
                        if (close >= end) {
                            err = Error{0, "a ( of an ID that does not close"};
                            return false;
                        }
                        s.has_inverse = true;
                        std::string inv = encode(text.substr(k + 1, close - k - 1));
                        size_t a = inv.find_first_not_of(" \t");
                        size_t b = inv.find_last_not_of(" \t");
                        s.inverse = a == std::string::npos ? std::string() : inv.substr(a, b - a + 1);
                        k = close + 1;
                        skip();
                    }
                    if (k < end) {
                        err = Error{0, "text after an ID: " + encode(text.substr(k, end - k))};
                        return false;
                    }
                    if (first && s.id.empty() && !s.has_inverse && s.filter != NoFilter) {
                        out.filter = s.filter;
                        first = false;
                        continue;
                    }
                    first = false;
                    if (s.id.empty() && !s.has_inverse) {
                        err = Error{0, "an empty ID"};
                        return false;
                    }
                    out.steps.push_back(std::move(s));
                }
                if (out.steps.empty() && out.filter == NoFilter) {
                    err = Error{0, "an empty ID"};
                    return false;
                }
                return true;
            }

            tracked_ptr<const Transform> compile_id(const ParsedId& p, Way way, std::optional<Error>& err) {
                tracked_ptr<Transform> t = make_tracked<Transform>();
                if (way == Way::forward && p.filter != NoFilter) {
                    t->filter = p.filters.sets[p.filter];
                }
                t->steps.reserve(p.steps.size());   // exact: a managed list doubled is garbage the collector waits for
                vector<tracked_ptr<const USet>> records;   // each filter's, made once for the steps that share it
                for (const IdStep& s : p.steps) {
                    Step step;
                    std::string use = way == Way::forward ? s.id : (s.has_inverse ? s.inverse : s.id);
                    Way w = way == Way::backward && !s.has_inverse ? Way::backward : Way::forward;
                    if (use.empty()) {
                        step.kind = Step::null;
                    } else {
                        auto sub = resolve_id(use, w, err);
                        if (!sub) {
                            return nullptr;
                        }
                        step.kind = Step::nested;
                        step.sub = sub;
                    }
                    step.filter = filter_record(p.filters, records, s.filter);
                    t->steps.push_back(std::move(step));
                }
                if (way == Way::backward) {
                    std::reverse(t->steps.begin(), t->steps.end());
                }
                return t;
            }

        }
    }

    //--------------------------------------------------------------------
    // transliterator
    //--------------------------------------------------------------------
    struct transliterator::State {
        string id;
        tracked_ptr<const detail::translit::Transform> forward;   // null: the identity
        // how its inverse is made: the rules read backward, or the ID's steps backward
        string rules;
        bool from_rules = false;
        bool has_inverse = false;
        tracked_ptr<const detail::translit::Transform> backward;
        string inverse_id;   // a found one's
    };

    transliterator::transliterator() noexcept
    : _s(make_tracked<State>()) {
        _s->id = string("Any-Null");
        _s->has_inverse = true;
    }

    expected<transliterator, transform_error> transliterator::find(const string& id) {
        using namespace detail::translit;
        ParsedId p;
        std::optional<Error> err;
        if (!parse_id(id.as_string_view(), p, err)) {
            return unexpected<transform_error>(transform_error(0, string(std::string_view(err->message))));
        }
        auto fwd = compile_id(p, Way::forward, err);
        if (!fwd) {
            return unexpected<transform_error>(transform_error(0, string(std::string_view(err->message))));
        }
        transliterator t;
        t._s->id = id;
        t._s->forward = fwd;
        std::optional<Error> back_err;
        t._s->backward = compile_id(p, Way::backward, back_err);
        t._s->has_inverse = bool(t._s->backward);
        if (t._s->has_inverse) {
            // the inverse's ID: the steps backward, each by its inverse's name
            std::string inv;
            for (size_t k = p.steps.size(); k-- > 0;) {
                const IdStep& s = p.steps[k];
                std::string name = s.has_inverse ? s.inverse : std::string();
                if (!s.has_inverse) {
                    const Entry* e = entry_of(s.id);
                    name = e ? e->inverse : std::string();
                }
                if (name.empty()) {
                    name = "Null";
                }
                inv += (inv.empty() ? "" : "; ") + name;
            }
            t._s->inverse_id = string(std::string_view(inv));
        }
        return t;
    }

    expected<transliterator, transform_error> transliterator::from_rules(const string& rules, const string& id) {
        using namespace detail::translit;
        if (rules.size() > MaxRulesBytes) {
            return unexpected<transform_error>(transform_error(MaxRulesBytes, string("rules of more than 1 MiB")));
        }
        Compiled c = compile_text(rules.as_string_view(), Way::forward);
        if (!c.t) {
            detail::rules_set_work_spent.store(c.set_work, std::memory_order_relaxed);
            return unexpected<transform_error>(transform_error(c.err->offset, string(std::string_view(c.err->message))));
        }
        transliterator t;
        t._s->id = id;
        t._s->forward = c.t;
        t._s->rules = rules;
        t._s->from_rules = true;
        Compiled back = compile_text(rules.as_string_view(), Way::backward);
        detail::rules_set_work_spent.store(c.set_work + back.set_work, std::memory_order_relaxed);
        t._s->backward = back.t;
        t._s->has_inverse = bool(back.t);
        return t;
    }

    transliterator::transliterator(const string& id)
    : transliterator(find(id).value()) {
    }

    expected<string, transform_error> transliterator::transform(const string& text) const {
        using namespace detail::translit;
        if (!_s->forward) {
            return text;
        }
        U32 in = decode(text.as_string_view());
        Context::Budget budget;
        budget.max = (detail::GrowthPerCodePoint - 1) * (long long)in.size() + detail::GrowthFloor;
        budget.work = sgcl::detail::WorkBudget::for_input(in.size(), WorkPerCodePoint, WorkFloor);
        const uint64_t work = budget.work.left();
        Context ctx;
        ctx.budget = &budget;
        U32 made = run_transform(*_s->forward, in, ctx);
        detail::transform_work_spent.store(work - budget.work.left(), std::memory_order_relaxed);
        if (!budget.stopped && budget.work.exhausted()) {
            // a spend went past the work wherever it was not stopped at
            // once: never a text made with less work than it needed
            budget.stop(StopWork);
        }
        if (budget.stopped) {
            // the byte of the text where the run being transformed began, as
            // decode read it (a bad byte one code point)
            const std::string_view t = text.as_string_view();
            size_t at = 0;
            for (size_t k = 0; k < budget.run_at && at < t.size(); ++k) {
                auto [c, n] = utf8::decode(t, at);
                (void)c;
                at += n ? n : 1;
            }
            return unexpected<transform_error>(
                transform_error(transform_error::reason::limit_exceeded, at, string(std::string_view(budget.stopped))));
        }
        return string(std::string_view(encode(made)));
    }

    transliterator transliterator::inverse() const {
        transliterator t;
        if (!_s->has_inverse || !_s->backward) {
            return t;
        }
        t._s->id = _s->from_rules ? _s->id : _s->inverse_id;
        t._s->inverse_id = _s->id;
        t._s->forward = _s->backward;
        t._s->backward = _s->forward;
        t._s->has_inverse = bool(_s->forward);
        t._s->rules = _s->rules;
        t._s->from_rules = _s->from_rules;
        return t;
    }

    bool transliterator::has_inverse() const noexcept {
        return _s->has_inverse;
    }

    const string& transliterator::id() const noexcept {
        return _s->id;
    }

    vector<string> transliterator::ids() {
        vector<string> out;
        for (const auto& id : detail::translit::registry().ids) {
            out.push_back(string(std::string_view(id)));
        }
        return out;
    }

    expected<string, transform_error> transliterate(const string& text, const string& id) {
        return transliterator(id).transform(text);
    }

    expected<string, transform_error> to_ascii(const string& text) {
        static constexpr std::string_view chain = "Any-Latin; Latin-ASCII";
        auto t = transliterator::find(string(chain));
        auto made = t.value().transform(text);
        if (!made) {
            return unexpected<transform_error>(made.error());
        }
        std::string_view latin = made->as_string_view();
        std::string out;
        bool dash = false;
        for (char c : latin) {
            char l = c >= 'A' && c <= 'Z' ? char(c + 32) : c;
            if ((l >= 'a' && l <= 'z') || (l >= '0' && l <= '9')) {
                if (dash && !out.empty()) {
                    out.push_back('-');
                }
                dash = false;
                out.push_back(l);
            } else {
                dash = true;
            }
        }
        return string(std::string_view(out));
    }
}

namespace sgcl::inline v1::txt {
    namespace {
        // The sentence of an error with what a terminal or a log would act
        // on written as \xHH, once where it is stored; unchanged, the same
        // string
        string escaped_sentence(const string& s) {
            return sgcl::detail::needs_escape(s.as_string_view()) ? string(sgcl::detail::escape_controls(s.as_string_view())) : s;
        }
    }

    transform_error::transform_error(size_t offset, const string& message) noexcept
    : _message(escaped_sentence(message))
    , _offset(offset) {
    }

    transform_error::transform_error(reason why, size_t offset, const string& message) noexcept
    : _message(escaped_sentence(message))
    , _offset(offset)
    , _reason(why) {
    }
}
