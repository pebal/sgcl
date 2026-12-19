//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/small_vector.h>
#include <sgcl/core/string.h>
#include <src/net/imap/detail/mime.h>
#include <src/net/imap/detail/syntax.h>
#include <src/net/imap/detail/words.h>
#include <sgcl/net/imap/types.h>
#include <sgcl/txt/case.h>

#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(__aarch64__) && defined(__ARM_NEON)
#include <arm_neon.h>
#define SGCL_IMAP_NEEDLE_NEON 1
#elif defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#define SGCL_IMAP_NEEDLE_SSE2 1
#endif

// A server's SEARCH (RFC 9051 §6.4.4, CONDSTORE's MODSEQ, WITHIN's OLDER
// and YOUNGER, SEARCHRES's "$"): the keys read into a tree, then judged
// against each message (its flags, numbers, size and dates at once, its
// header and body read only for a key that needs them); SORT and THREAD
// (RFC 5256) over the same messages. Strings match as substrings without
// regard to case (Unicode's full case folding), the encoded words of a
// header decoded first, a body's transfer encoding and charset undone.
namespace sgcl::inline v1::net::imap::detail {
    // The system flags of a message as bits
    enum : uint8_t {
        FlagSeen = 1,
        FlagAnswered = 2,
        FlagFlagged = 4,
        FlagDeleted = 8,
        FlagDraft = 16,
    };

    inline uint8_t system_flag(std::string_view f) noexcept {
        if (iequal(f, "\\Seen")) {
            return FlagSeen;
        }
        if (iequal(f, "\\Answered")) {
            return FlagAnswered;
        }
        if (iequal(f, "\\Flagged")) {
            return FlagFlagged;
        }
        if (iequal(f, "\\Deleted")) {
            return FlagDeleted;
        }
        if (iequal(f, "\\Draft")) {
            return FlagDraft;
        }
        return 0;
    }

    inline const char* system_flag_name(uint8_t bit) noexcept {
        switch (bit) {
            case FlagSeen: return "\\Seen";
            case FlagAnswered: return "\\Answered";
            case FlagFlagged: return "\\Flagged";
            case FlagDeleted: return "\\Deleted";
            case FlagDraft: return "\\Draft";
        }
        return "";
    }

    // RFC 5322 §3.3's date-time, leniently (the day name optional, a year
    // of two digits, a zone of letters): the instant; false for none
    inline bool parse_mail_date(std::string_view s, DateTime& out) noexcept {
        size_t i = 0;
        auto blank = [&] {
            for (;;) {
                while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n' || s[i] == ',')) {
                    ++i;
                }
                if (i < s.size() && s[i] == '(') {
                    skip_cfws(s, i);
                    continue;
                }
                return;
            }
        };
        auto word = [&] {
            blank();
            const size_t a = i;
            while (i < s.size() && s[i] != ' ' && s[i] != '\t' && s[i] != ',' && s[i] != '(' && s[i] != '\r' && s[i] != '\n') {
                ++i;
            }
            return s.substr(a, i - a);
        };
        auto number = [](std::string_view w, int& v) {
            if (w.empty() || w.size() > 4) {
                return false;
            }
            v = 0;
            for (char c : w) {
                if (c < '0' || c > '9') {
                    return false;
                }
                v = v * 10 + (c - '0');
            }
            return true;
        };
        std::string_view w = word();
        int day;
        if (!number(w, day)) {
            w = word();   // the day of the week
            if (!number(w, day)) {
                return false;
            }
        }
        const int month = month_of(word());
        int year;
        std::string_view yw = word();
        if (!month || !number(yw, year)) {
            return false;
        }
        if (yw.size() <= 2) {
            year += year < 50 ? 2000 : 1900;
        } else if (yw.size() == 3) {
            year += 1900;
        }
        int hh = 0, mm = 0, ss = 0;
        std::string_view t = word();
        if (!t.empty()) {
            int parts[3] = {0, 0, 0};
            int k = 0;
            size_t j = 0;
            while (j <= t.size() && k < 3) {
                size_t e = t.find(':', j);
                if (e == std::string_view::npos) {
                    e = t.size();
                }
                if (!number(t.substr(j, e - j), parts[k])) {
                    return false;
                }
                ++k;
                j = e + 1;
            }
            if (k < 2) {
                return false;
            }
            hh = parts[0];
            mm = parts[1];
            ss = parts[2];
        }
        int offset = 0;
        std::string_view z = word();
        if (z.size() == 5 && (z[0] == '+' || z[0] == '-')) {
            int v;
            if (number(z.substr(1), v)) {
                offset = (v / 100 * 60 + v % 100) * (z[0] == '-' ? -1 : 1);
            }
        } else if (iequal(z, "EST") || iequal(z, "CDT")) {
            offset = -300;
        } else if (iequal(z, "EDT")) {
            offset = -240;
        } else if (iequal(z, "CST") || iequal(z, "MDT")) {
            offset = iequal(z, "CST") ? -360 : -360;
        } else if (iequal(z, "MST") || iequal(z, "PDT")) {
            offset = -420;
        } else if (iequal(z, "PST")) {
            offset = -480;
        }
        if (day < 1 || day > 31 || hh > 23 || mm > 59 || ss > 60) {
            return false;
        }
        out.offset = offset;
        out.unix_seconds = days_from_civil(year, unsigned(month), unsigned(day)) * 86400 + hh * 3600 + mm * 60 + (ss > 59 ? 59 : ss) - int64_t(offset) * 60;
        return true;
    }

    // The days since 1970 of an instant in its own zone (SEARCH compares
    // dates "disregarding time and timezone")
    SGCL_INLINE_HOT int64_t local_days(DateTime t) noexcept {
        int64_t l = t.unix_seconds + int64_t(t.offset) * 60;
        return l >= 0 ? l / 86400 : (l - 86399) / 86400;
    }

    // --- matching ----------------------------------------------------------

    inline bool is_ascii(std::string_view s) noexcept {
        for (unsigned char c : s) {
            if (c >= 0x80) {
                return false;
            }
        }
        return true;
    }

    // A text a search looks into, with its case-folded form made once:
    // a key of TEXT or BODY folds a body past ASCII, and ten thousand
    // keys folded the same body ten thousand times
    struct SearchString {
        std::string text;
        bool ascii = true;
        bool folded_done = false;
        std::string folded_text;

        SearchString() = default;

        explicit SearchString(std::string t)
        : text(std::move(t))
        , ascii(is_ascii(text)) {
        }

        // The text in Unicode's full case folding (bytes that are not
        // UTF-8 read as replacement characters first)
        const std::string& folded() {
            if (!folded_done) {
                folded_done = true;
                std::string fixed;
                std::string_view valid = text;
                if (!valid_utf8(text)) {
                    fixed = to_utf8(text, "utf-8");
                    valid = fixed;
                }
                string f = txt::fold_case(string(valid));
                folded_text = std::string(f.as_string_view());
            }
            return folded_text;
        }
    };

    // A string looked for, as a substring without regard to case. The
    // search is the two-way algorithm of Crochemore and Perrin:
    // O(n + m) for a needle of m bytes in a text of n whatever they hold,
    // with no memory past the table; the letters of an ASCII text folded
    // as they are compared, a text past ASCII folded whole once (its
    // SearchString keeps it). A plain scan cost O(n·m): a needle of 64 MB
    // (a literal) in a message as long. The table of last places (1 KB) is
    // made only for a needle of LastTableFrom bytes or more: a SEARCH of
    // millions of short keys would carry a kilobyte each, and without the
    // table the search is the same two-way, linear all the same. A window
    // that keeps nothing of the last one is found by a vector scan for the
    // two needle bytes at the cut (NEON, SSE2; 16 places a step).
    struct Needle {
        static constexpr size_t LastTableFrom = 256;

        std::string folded;
        bool ascii = true;
        // The two-way state: the needle cut as left | right at `cut` (a
        // critical factorization), `shift` the step after the right part
        // matched (the period when the needle is periodic, else past
        // either part), `periodic` whether a window remembers the prefix
        // it already matched; `skips`: per byte, how far the window may
        // move when that byte is under the needle's last place (only for
        // needles of LastTableFrom bytes or more)
        bool periodic = false;
        size_t cut = 0;
        size_t shift = 1;
        std::unique_ptr<uint32_t[]> skips;

        SGCL_API explicit Needle(std::string_view s);

        bool in(std::string_view text) const {
            if (folded.empty()) {
                return true;
            }
            if (is_ascii(text)) {
                return ascii && _search<true>(text);
            }
            SearchString t{std::string(text)};
            return _search<false>(t.folded());
        }

        bool in(SearchString& t) const {
            if (folded.empty()) {
                return true;
            }
            if (t.ascii) {
                return ascii && _search<true>(t.text);
            }
            return _search<false>(t.folded());
        }

    private:
        static unsigned char _at(std::string_view v, size_t i) noexcept {
            return static_cast<unsigned char>(v[i]);
        }

        // The search state made from `folded`, once, by the constructor
        SGCL_API void _factor() noexcept;

        // Whether the needle is in the text; Fold: the text's ASCII
        // letters compared in lower case
        template<bool Fold>
        static SGCL_INLINE_HOT unsigned char _text_at(std::string_view t, size_t i) noexcept {
            if constexpr (Fold) {
                return static_cast<unsigned char>(lower(t[i]));
            } else {
                return _at(t, i);
            }
        }

        // A byte of the folded needle as a text byte is compared with it:
        // a letter b is met by t | 0x20 == b, which only b and its upper
        // case satisfy (Fold); any other b by itself alone
        template<bool Fold>
        static SGCL_INLINE_HOT unsigned char _case_bit(unsigned char b) noexcept {
            return Fold && b >= 'a' && b <= 'z' ? 0x20 : 0;
        }

        // The first place q of [from, end) where the text holds b0 at q and
        // (Pair) b1 at q + 1 (bytes of the folded needle, compared as
        // _case_bit says), else end; with Pair the text holds a byte at end.
        // 16 places a step (NEON, SSE2), the rest one by one.
        template<bool Fold, bool Pair>
        static SGCL_INLINE_HOT size_t _find_pair(std::string_view t, size_t from, size_t end, unsigned char b0, unsigned char b1) noexcept {
            const unsigned char m0 = _case_bit<Fold>(b0);
            const unsigned char m1 = Pair ? _case_bit<Fold>(b1) : 0xFF;   // without Pair: any byte
            b1 = Pair ? b1 : 0xFF;
            const auto* u = reinterpret_cast<const unsigned char*>(t.data());
            size_t i = from;
#if defined(SGCL_IMAP_NEEDLE_NEON)
            const uint8x16_t w0 = vdupq_n_u8(b0), w1 = vdupq_n_u8(b1);
            const uint8x16_t k0 = vdupq_n_u8(m0), k1 = vdupq_n_u8(m1);
            for (; i < end && end - i >= 16; i += 16) {
                uint8x16_t hit = vceqq_u8(vorrq_u8(vld1q_u8(u + i), k0), w0);
                if constexpr (Pair) {
                    hit = vandq_u8(hit, vceqq_u8(vorrq_u8(vld1q_u8(u + i + 1), k1), w1));
                }
                const uint64_t bits = vget_lane_u64(vreinterpret_u64_u8(vshrn_n_u16(vreinterpretq_u16_u8(hit), 4)), 0);
                if (bits) {
                    return i + (size_t(std::countr_zero(bits)) >> 2);
                }
            }
#elif defined(SGCL_IMAP_NEEDLE_SSE2)
            const __m128i w0 = _mm_set1_epi8(char(b0)), w1 = _mm_set1_epi8(char(b1));
            const __m128i k0 = _mm_set1_epi8(char(m0)), k1 = _mm_set1_epi8(char(m1));
            for (; i < end && end - i >= 16; i += 16) {
                __m128i hit = _mm_cmpeq_epi8(_mm_or_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(u + i)), k0), w0);
                if constexpr (Pair) {
                    hit = _mm_and_si128(hit, _mm_cmpeq_epi8(_mm_or_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(u + i + 1)), k1), w1));
                }
                const unsigned bits = unsigned(_mm_movemask_epi8(hit));
                if (bits) {
                    return i + size_t(std::countr_zero(bits));
                }
            }
#endif
            for (; i < end; ++i) {
                if ((u[i] | m0) == b0 && (!Pair || (u[i + 1] | m1) == b1)) {
                    return i;
                }
            }
            return end;
        }

        // The windows of the text left to right. In each, the right part
        // is compared left to right from the cut: a mismatch at i moves the
        // window by i - cut + 1 (no start before it can put the right part
        // over what was read); a whole right part, then the left part
        // right to left: the window moves by `shift`. A periodic needle's
        // window keeps `kept`, the prefix of the needle already known to
        // match after a move by the period, so neither part is read twice.
        // Every comparison is paid for by the move that follows: at most
        // 2n of them. With the table, the byte under the last place moves
        // the window first, by as much as no start before it could match
        // (it forgets `kept`; still linear: a right part matched without
        // `kept` is followed by no other match closer than its length).
        // A window that keeps nothing starts with the two bytes at the cut:
        // the windows failing on them are passed by one vector scan.
        template<bool Fold>
        bool _search(std::string_view text) const noexcept {
            const size_t m = folded.size();
            const size_t n = text.size();
            if (m > n) {
                return false;
            }
            const char* x = folded.data();
            const uint32_t* skip = skips.get();
            size_t at = 0;
            size_t kept = 0;
            while (at <= n - m) {
                if (skip) {
                    size_t s = skip[_text_at<Fold>(text, at + m - 1)];
                    if (s != 0) {
                        at += s;
                        kept = 0;
                        continue;
                    }
                }
                size_t i;
                if (kept == 0) {
                    // no window whose bytes at the cut and after it (or
                    // before it, the cut being the last place; one byte
                    // for a needle of one) differ from the needle's can
                    // match: passed in one scan. The window found reads on
                    // after them, past every byte read before but one (the
                    // reads still advance)
                    const size_t from = cut + 1 < m ? cut : cut - (m > 1);
                    const size_t last = n - m + from;
                    const auto b0 = static_cast<unsigned char>(x[from]);
                    const size_t q = m > 1 ? _find_pair<Fold, true>(text, at + from, last + 1, b0, static_cast<unsigned char>(x[from + 1]))
                                           : _find_pair<Fold, false>(text, at + from, last + 1, b0, 0);
                    if (q > last) {
                        return false;
                    }
                    at = q - from;
                    i = from + (m > 1 ? 2 : 1);
                    i = i > cut ? i : cut;
                } else {
                    i = cut > kept ? cut : kept;
                }
                while (i < m && static_cast<unsigned char>(x[i]) == _text_at<Fold>(text, at + i)) {
                    ++i;
                }
                if (i < m) {
                    at += i - cut + 1;
                    kept = 0;
                    continue;
                }
                size_t j = cut;
                while (j > kept && static_cast<unsigned char>(x[j - 1]) == _text_at<Fold>(text, at + j - 1)) {
                    --j;
                }
                if (j <= kept) {
                    return true;
                }
                at += shift;
                kept = periodic ? m - shift : 0;
            }
            return false;
        }
    };

    // The numbers of a sequence set ("1:4,7,10:*") as a test of
    // membership that costs O(log ranges) a number: the ranges without
    // "*" sorted and joined, those with "*" kept as the least and the
    // greatest of their other ends ("*" is the largest number, known only
    // when a message is judged: n:* holds min(n, largest) to max(n,
    // largest)). A message tested against each range in turn cost a
    // FETCH of 30 000 ranges 30 000 comparisons a message.
    struct SetIndex {
        std::vector<pair<uint32_t, uint32_t>> fixed;   // ascending, disjoint, not adjacent
        bool star = false;                             // a range with "*"
        uint32_t star_low = UINT32_MAX;                // the least other end of n:*
        uint32_t star_high = 0;                        // the greatest other end of n:*

        // The ranges of a set (0 for "*"), in any order
        template<class Ranges>
        void build(const Ranges& ranges) {
            fixed.clear();
            star = false;
            star_low = UINT32_MAX;
            star_high = 0;
            for (const auto& r : ranges) {
                uint32_t a = r.first, b = r.second;
                if (a == 0 || b == 0) {
                    star = true;
                    const uint32_t other = a ? a : b;   // 0 for "*" alone
                    if (other) {
                        star_low = std::min(star_low, other);
                        star_high = std::max(star_high, other);
                    }
                    continue;
                }
                if (a > b) {
                    std::swap(a, b);
                }
                fixed.emplace_back(a, b);
            }
            std::sort(fixed.begin(), fixed.end());
            size_t w = 0;
            for (size_t i = 0; i < fixed.size(); ++i) {
                if (w && uint64_t(fixed[i].first) <= uint64_t(fixed[w - 1].second) + 1) {
                    fixed[w - 1].second = std::max(fixed[w - 1].second, fixed[i].second);
                } else {
                    fixed[w++] = fixed[i];
                }
            }
            fixed.resize(w);
        }

        bool contains(uint32_t n, uint32_t largest) const noexcept {
            if (star && (n == largest || (n < largest ? star_low <= n : star_high >= n))) {
                return true;
            }
            auto it = std::upper_bound(fixed.begin(), fixed.end(), n, [](uint32_t v, const pair<uint32_t, uint32_t>& r) { return v < r.first; });
            return it != fixed.begin() && std::prev(it)->second >= n;
        }
    };

    // --- the keys --------------------------------------------------------------

    struct SearchKey {
        enum class Op : uint8_t {
            all, and_, or_, not_, flags_set, flags_unset, keyword, unkeyword, numbers, uids, saved,
            larger, smaller, before, on, since, sent_before, sent_on, sent_since, older, younger,
            header, body, text, modseq, recent, new_, old, none
        };

        Op op = Op::all;
        uint8_t flags = 0;
        std::string arg;            // keyword, header name
        std::string value;          // the string looked for
        uint64_t number = 0;        // size, modseq, seconds, days
        SetIndex set;               // a sequence set's numbers (plain memory: a key lives in unique_ptrs)

        bool in_set(uint32_t n, uint32_t largest) const noexcept {
            return set.contains(n, largest);
        }

        bool read_set(Lexer& x) {
            sequence_set s;
            if (!SequenceAccess::read(s, x)) {
                return false;
            }
            set.build(s.ranges());
            return true;
        }
        std::vector<std::unique_ptr<SearchKey>> children;
        std::unique_ptr<Needle> needle;
    };

    struct SearchParse {
        bool uses_modseq = false;
        bool uses_saved = false;
        bool needs_content = false;
        std::string charset;        // to convert the strings from; empty: UTF-8
    };

    // What a key's head is: a key read whole, or one that holds keys (a
    // parenthesized list, its "(" read; NOT; OR), or none
    enum class SearchHead : uint8_t { fail, leaf, group, not_, or_ };

    // scratch: a std::string or a text of another allocator (a server
    // session's, sgcl::detail::CountedString)
    template<class S>
    SearchHead search_key_head(Lexer& x, SearchKey& k, SearchParse& sp, S& scratch);

    // The strings of a search in its charset, as UTF-8
    inline std::string search_string(std::string_view s, const SearchParse& sp) {
        if (sp.charset.empty()) {
            return std::string(s);
        }
        return to_utf8(s, sp.charset);
    }

    // The keys of a search, to the end or a ")" (left for the caller), into
    // k as their AND. A loop over the keys open around the one being read
    // (a parenthesized list, NOT, OR), not a call a level (DESIGN 545,
    // 1213): a client chooses the nesting, refused past 100 levels as
    // before; a frame is a key's place and its depth
    template<class S>
    bool parse_search_keys(Lexer& x, SearchKey& k, SearchParse& sp, S& scratch, int depth) {
        using Op = SearchKey::Op;
        struct Open {
            SearchKey* key;   // in its parent's children (a unique_ptr's object: it does not move)
            int depth;
        };
        sgcl::detail::SmallVector<Open, 16> open;
        k.op = Op::and_;
        open.push_back({&k, depth});
        for (;;) {
            // a key of the innermost key open
            const Open o = open[open.size() - 1];
            auto child = std::make_unique<SearchKey>();
            SearchKey& c = *child;
            o.key->children.push_back(std::move(child));
            if (o.depth + 1 > 100) {
                return false;
            }
            const SearchHead h = search_key_head(x, c, sp, scratch);
            if (h == SearchHead::fail) {
                return false;
            }
            if (h != SearchHead::leaf) {
                if (h != SearchHead::group && !x.sp()) {
                    return false;   // NOT and OR: a space before each key
                }
                open.push_back({&c, o.depth + 1});
                continue;
            }
            // a key read: the keys open around it go on or end
            for (;;) {
                const Open& p = open[open.size() - 1];
                if (p.key->op == Op::and_) {
                    if (p.key->children.size() > 10000) {
                        return false;
                    }
                    if (!x.at_end() && x.peek() != ')') {
                        if (!x.sp()) {
                            return false;
                        }
                        break;   // the list's next key
                    }
                    if (open.size() == 1) {
                        return true;
                    }
                    if (!x.eat(')')) {
                        return false;
                    }
                } else if (p.key->op == Op::or_ && p.key->children.size() == 1) {
                    if (!x.sp()) {
                        return false;
                    }
                    break;   // OR's second key
                }
                open.resize(open.size() - 1);   // a list, NOT or OR read: a key of the one around it
            }
        }
    }

    template<class S>
    bool search_key_word(Lexer& x, SearchKey& k, SearchParse& sp, S& scratch, const std::string& u);

    // A key's head: a key that holds keys is opened (its op set), its keys
    // left to parse_search_keys; any other key is read whole
    template<class S>
    SearchHead search_key_head(Lexer& x, SearchKey& k, SearchParse& sp, S& scratch) {
        using Op = SearchKey::Op;
        const char c = x.peek();
        if (c == '(') {
            x.eat('(');
            k.op = Op::and_;
            return SearchHead::group;
        }
        if ((c >= '0' && c <= '9') || c == '*' || c == '$') {
            if (x.eat('$')) {
                k.op = Op::saved;
                sp.uses_saved = true;
                return SearchHead::leaf;
            }
            k.op = Op::numbers;
            return k.read_set(x) ? SearchHead::leaf : SearchHead::fail;
        }
        std::string_view w = x.atom();
        if (w.empty()) {
            return SearchHead::fail;
        }
        std::string u = to_upper(w);
        if (u == "NOT") {
            k.op = Op::not_;
            return SearchHead::not_;
        }
        if (u == "OR") {
            k.op = Op::or_;
            return SearchHead::or_;
        }
        return search_key_word(x, k, sp, scratch, u) ? SearchHead::leaf : SearchHead::fail;
    }

    // A key that holds no keys, its word u read (upper case)
    template<class S>
    bool search_key_word(Lexer& x, SearchKey& k, SearchParse& sp, S& scratch, const std::string& u) {
        using Op = SearchKey::Op;
        auto string_arg = [&](std::string& out) {
            std::string_view v;
            if (!x.sp() || !x.astring(v, scratch)) {
                return false;
            }
            out = search_string(v, sp);
            return true;
        };
        auto date_arg = [&](uint64_t& out) {
            std::string_view v;
            if (!x.sp()) {
                return false;
            }
            if (x.peek() == '"') {
                if (!x.string(v, scratch)) {
                    return false;
                }
            } else {
                v = x.atom();
            }
            int64_t days;
            if (!parse_date(v, days)) {
                return false;
            }
            out = uint64_t(days);
            return true;
        };
        auto text_key = [&](Op op, const char* header) {
            k.op = op;
            if (header) {
                k.arg = header;
            }
            if (!string_arg(k.value)) {
                return false;
            }
            k.needle = std::make_unique<Needle>(k.value);
            sp.needs_content = true;
            return true;
        };
        if (u == "ALL") {
            k.op = Op::all;
        } else if (u == "ANSWERED" || u == "DELETED" || u == "DRAFT" || u == "FLAGGED" || u == "SEEN") {
            k.op = Op::flags_set;
            k.flags = system_flag("\\" + u);
        } else if (u == "UNANSWERED" || u == "UNDELETED" || u == "UNDRAFT" || u == "UNFLAGGED" || u == "UNSEEN") {
            k.op = Op::flags_unset;
            k.flags = system_flag("\\" + u.substr(2));
        } else if (u == "KEYWORD" || u == "UNKEYWORD") {
            std::string_view f;
            if (!x.sp() || !x.flag(f)) {
                return false;
            }
            const uint8_t sys = system_flag(f);
            if (sys) {
                k.op = u == "KEYWORD" ? Op::flags_set : Op::flags_unset;
                k.flags = sys;
            } else {
                k.op = u == "KEYWORD" ? Op::keyword : Op::unkeyword;
                k.arg = std::string(f);
            }
        } else if (u == "BCC" || u == "CC" || u == "FROM" || u == "TO" || u == "SUBJECT") {
            return text_key(Op::header, u == "BCC" ? "bcc" : u == "CC" ? "cc" : u == "FROM" ? "from" : u == "TO" ? "to" : "subject");
        } else if (u == "HEADER") {
            std::string_view f;
            if (!x.sp() || !x.astring(f, scratch)) {
                return false;
            }
            k.arg = to_lower(f);
            return text_key(Op::header, nullptr);
        } else if (u == "BODY") {
            return text_key(Op::body, nullptr);
        } else if (u == "TEXT") {
            return text_key(Op::text, nullptr);
        } else if (u == "BEFORE" || u == "ON" || u == "SINCE") {
            k.op = u == "BEFORE" ? Op::before : u == "ON" ? Op::on : Op::since;
            return date_arg(k.number);
        } else if (u == "SENTBEFORE" || u == "SENTON" || u == "SENTSINCE") {
            k.op = u == "SENTBEFORE" ? Op::sent_before : u == "SENTON" ? Op::sent_on : Op::sent_since;
            sp.needs_content = true;
            return date_arg(k.number);
        } else if (u == "LARGER" || u == "SMALLER") {
            k.op = u == "LARGER" ? Op::larger : Op::smaller;
            return x.sp() && x.number(k.number);
        } else if (u == "OLDER" || u == "YOUNGER") {
            k.op = u == "OLDER" ? Op::older : Op::younger;
            return x.sp() && x.number(k.number) && k.number > 0;
        } else if (u == "UID") {
            k.op = Op::uids;
            if (!x.sp()) {
                return false;
            }
            if (x.eat('$')) {
                k.op = Op::saved;
                k.flags = 1;   // the saved set as UIDs
                sp.uses_saved = true;
                return true;
            }
            return k.read_set(x);
        } else if (u == "MODSEQ") {
            k.op = Op::modseq;
            sp.uses_modseq = true;
            if (!x.sp()) {
                return false;
            }
            if (x.peek() == '"') {
                // entry-name entry-type-req: "/flags/\\Seen" all|shared|priv
                std::string_view name;
                if (!x.string(name, scratch) || !x.sp() || x.atom().empty() || !x.sp()) {
                    return false;
                }
            }
            return x.number(k.number);
        } else if (u == "NEW") {
            k.op = Op::new_;
        } else if (u == "OLD") {
            k.op = Op::old;
        } else if (u == "RECENT") {
            k.op = Op::recent;
        } else {
            return false;
        }
        return true;
    }

    // What a search program is judged against, for one message
    struct SearchMessage {
        uint32_t seq = 0;
        uint32_t uid = 0;
        uint8_t flags = 0;
        const std::vector<std::string>* keywords = nullptr;
        uint64_t size = 0;
        DateTime internal_date;
        uint64_t modseq = 0;
        bool recent = false;
        uint32_t largest_seq = 0;
        uint32_t largest_uid = 0;
        int64_t now = 0;
        const std::vector<uint32_t>* saved = nullptr;   // the UIDs SAVE kept
        // the content, read the first time a key needs it
        std::function<const std::string*()> content;
    };

    // A message's text for searching: the header fields' values decoded,
    // the text parts decoded into UTF-8
    struct SearchText {
        std::unique_ptr<Structure> structure;
        std::string_view bytes;
        bool body_done = false;
        std::string body;
        bool body_search_done = false;
        SearchString body_search;            // the body as keys look into it, folded once
        // The root's fields as keys look into them: a value unfolded and
        // decoded, a name copied, each at the first key that reads it and
        // once for all the keys (a SEARCH of many keys decodes a field once);
        // a key of one field (FROM, HEADER) decodes that field alone
        std::vector<std::optional<SearchString>> values;   // empty until a key reads a value, then one per root field, in their order
        std::vector<std::optional<SearchString>> names;    // the same for the names (TEXT)

        void prepare(const std::string& s) {
            if (!structure) {
                bytes = s;
                structure = std::make_unique<Structure>(bytes);
            }
        }

        // The text of the parts under root, in their order, 40 levels deep:
        // a loop over the multiparts open, not a call a level (DESIGN 545,
        // 1213); a frame is a multipart and its next part
        void collect(const Part& root, int depth) {
            struct Open {
                const Part* part;
                size_t next;
                int depth;
            };
            sgcl::detail::SmallVector<Open, 8> open;
            const Part* p = &root;
            for (;;) {
                // p, at depth, and the message it embeds, and its message...
                while (p && depth <= 40) {
                    if (p->multipart()) {
                        open.push_back({p, 0, depth});
                        break;
                    }
                    if (p->embedded_message()) {
                        const Part& inner = *p->children[0];
                        for (const auto& f : inner.fields) {
                            body += decode_words(unfold(f.value));
                            body += '\n';
                        }
                        p = &inner;
                        ++depth;
                        continue;
                    }
                    if (p->type == "text" || p->type == "message") {
                        std::string raw;
                        decoded_content(bytes.substr(p->body_begin, p->body_end - p->body_begin), p->encoding, raw);
                        const std::string* cs = p->content_type.find("charset");
                        body += to_utf8(raw, cs ? std::string_view(*cs) : std::string_view());
                        body += '\n';
                    }
                    break;
                }
                // the next part of the innermost multipart open
                p = nullptr;
                while (!open.empty()) {
                    Open& o = open[open.size() - 1];
                    if (o.next < o.part->children.size()) {
                        p = o.part->children[o.next++].get();
                        depth = o.depth + 1;
                        break;
                    }
                    open.resize(open.size() - 1);
                }
                if (!p) {
                    return;
                }
            }
        }

        const std::string& body_text() {
            if (!body_done) {
                body_done = true;
                collect(structure->root, 0);
            }
            return body;
        }

        // The body for a key to look into: collected, then kept with its
        // folded form
        SearchString& body_for_search() {
            if (!body_search_done) {
                body_search_done = true;
                body_text();
                body_search = SearchString(std::move(body));   // the keys read it from here on
            }
            return body_search;
        }

        // The root's field i for a key to look into: its value and its
        // name, made at the first key that reads them
        SearchString& value(size_t i) {
            if (values.empty()) {
                values.resize(structure->root.fields.size());
            }
            if (!values[i]) {
                values[i].emplace(decode_words(unfold(structure->root.fields[i].value)));
            }
            return *values[i];
        }

        SearchString& name(size_t i) {
            if (names.empty()) {
                names.resize(structure->root.fields.size());
            }
            if (!names[i]) {
                names[i].emplace(std::string(structure->root.fields[i].name));
            }
            return *names[i];
        }
    };

    inline bool match_header(SearchText& t, const SearchKey& k) {
        const Part& root = t.structure->root;
        for (size_t i = 0; i < root.fields.size(); ++i) {
            if (!iequal(root.fields[i].name, k.arg)) {
                continue;
            }
            if (k.value.empty()) {
                return true;
            }
            if (k.needle->in(t.value(i))) {
                return true;
            }
        }
        return false;
    }

    // A key that holds no keys, judged against m
    inline bool judge_key(const SearchKey& k, SearchMessage& m, std::unique_ptr<SearchText>& text) {
        using Op = SearchKey::Op;
        auto content = [&]() -> SearchText* {
            if (!text) {
                const std::string* s = m.content ? m.content() : nullptr;
                if (!s) {
                    return nullptr;
                }
                text = std::make_unique<SearchText>();
                text->prepare(*s);
            }
            return text.get();
        };
        switch (k.op) {
            case Op::all: return true;
            case Op::none: return false;
            case Op::and_:
            case Op::or_:
            case Op::not_: return false;   // judge's
            case Op::flags_set: return (m.flags & k.flags) == k.flags;
            case Op::flags_unset: return (m.flags & k.flags) == 0;
            case Op::keyword:
            case Op::unkeyword: {
                bool has = false;
                if (m.keywords) {
                    for (const auto& kw : *m.keywords) {
                        has |= iequal(kw, k.arg);
                    }
                }
                return k.op == Op::keyword ? has : !has;
            }
            case Op::numbers: return k.in_set(m.seq, m.largest_seq);
            case Op::uids: return k.in_set(m.uid, m.largest_uid);
            case Op::saved:
                if (!m.saved) {
                    return false;
                }
                return std::binary_search(m.saved->begin(), m.saved->end(), m.uid);
            case Op::larger: return m.size > k.number;
            case Op::smaller: return m.size < k.number;
            case Op::before: return local_days(m.internal_date) < int64_t(k.number);
            case Op::on: return local_days(m.internal_date) == int64_t(k.number);
            case Op::since: return local_days(m.internal_date) >= int64_t(k.number);
            case Op::older: return m.now - m.internal_date.unix_seconds >= int64_t(k.number);
            case Op::younger: return m.now - m.internal_date.unix_seconds <= int64_t(k.number);
            case Op::modseq: return m.modseq >= k.number;
            case Op::recent: return m.recent;
            case Op::new_: return m.recent && !(m.flags & FlagSeen);
            case Op::old: return !m.recent;
            case Op::sent_before:
            case Op::sent_on:
            case Op::sent_since: {
                SearchText* t = content();
                if (!t) {
                    return false;
                }
                const Field* f = t->structure->root.field("date");
                DateTime d;
                if (!f || !parse_mail_date(unfold(f->value), d)) {
                    return false;
                }
                const int64_t days = local_days(d);
                return k.op == Op::sent_before ? days < int64_t(k.number) : k.op == Op::sent_on ? days == int64_t(k.number) : days >= int64_t(k.number);
            }
            case Op::header: {
                SearchText* t = content();
                return t && match_header(*t, k);
            }
            case Op::body: {
                SearchText* t = content();
                return t && k.needle->in(t->body_for_search());
            }
            case Op::text: {
                SearchText* t = content();
                if (!t) {
                    return false;
                }
                for (size_t i = 0; i < t->structure->root.fields.size(); ++i) {
                    if (k.needle->in(t->value(i)) || k.needle->in(t->name(i))) {
                        return true;
                    }
                }
                return k.needle->in(t->body_for_search());
            }
        }
        return false;
    }

    // A search program judged against m: a loop over the keys open (AND,
    // OR, NOT), not a call a level (DESIGN 545, 1213), as short-circuited
    // as the calls were. The tree is the parser's, at most 101 keys deep;
    // a frame is a key and its next child
    inline bool judge(const SearchKey& root, SearchMessage& m, std::unique_ptr<SearchText>& text) {
        using Op = SearchKey::Op;
        struct Open {
            const SearchKey* key;
            size_t next;   // the child to judge next
        };
        sgcl::detail::SmallVector<Open, 16> open;
        const SearchKey* k = &root;
        for (;;) {
            bool v;
            if (k->op == Op::and_ || k->op == Op::or_ || k->op == Op::not_) {
                if (k->children.empty()) {
                    v = k->op == Op::and_;   // an empty AND holds (the parser makes none of the others empty)
                } else {
                    open.push_back({k, 1});
                    k = k->children[0].get();
                    continue;
                }
            } else {
                v = judge_key(*k, m, text);
            }
            // v answers the key judged: the keys open around it end or go on
            for (;;) {
                if (open.empty()) {
                    return v;
                }
                Open& o = open[open.size() - 1];
                const Op op = o.key->op;
                if (op == Op::not_) {
                    v = !v;
                } else if (v == (op == Op::and_) && o.next < o.key->children.size()) {
                    k = o.key->children[o.next++].get();   // AND after a true key, OR after a false one
                    break;
                }
                open.resize(open.size() - 1);
            }
        }
    }

    // --- SORT and THREAD (RFC 5256) ---------------------------------------------

    // The base subject (RFC 5256 §2.1): encoded words decoded, blanks
    // collapsed, the "(fwd)" trailers, the "Re:"/"Fw:"/"Fwd:" leaders with
    // their "[blob]"s and the "[Fwd: ...]" wrappers taken off; whether a
    // leader or trailer of a reply or a forward was there
    inline std::string base_subject(std::string_view raw, bool* was_reply = nullptr) {
        std::string s = decode_words(unfold(raw));
        // collapse blanks
        std::string c;
        bool blank = false;
        for (char ch : s) {
            if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') {
                blank = true;
                continue;
            }
            if (blank && !c.empty()) {
                c += ' ';
            }
            blank = false;
            c += ch;
        }
        bool reply = false;
        for (int guard = 0; guard < 100; ++guard) {
            bool changed = false;
            // trailers: "(fwd)" and blanks
            for (;;) {
                while (!c.empty() && c.back() == ' ') {
                    c.pop_back();
                }
                if (c.size() >= 5 && iequal(std::string_view(c).substr(c.size() - 5), "(fwd)")) {
                    c.resize(c.size() - 5);
                    reply = true;
                    continue;
                }
                break;
            }
            // leaders: blob* ("re" / "fw" / "fwd") blob? ":" and blobs
            for (;;) {
                bool step = false;
                size_t i = 0;
                while (i < c.size() && c[i] == ' ') {
                    ++i;
                }
                // subj-blob: "[" *BLOBCHAR "]" *WSP
                size_t j = i;
                auto skip_blob = [&](size_t& p) {
                    if (p < c.size() && c[p] == '[') {
                        const size_t e = c.find(']', p);
                        if (e != std::string::npos && c.find('[', p + 1) > e) {
                            p = e + 1;
                            while (p < c.size() && c[p] == ' ') {
                                ++p;
                            }
                            return true;
                        }
                    }
                    return false;
                };
                size_t k = j;
                while (skip_blob(k)) {
                }
                std::string_view rest = std::string_view(c).substr(k);
                size_t lead = 0;
                if (istarts(rest, "fwd")) {
                    lead = 3;
                } else if (istarts(rest, "fw") || istarts(rest, "re")) {
                    lead = 2;
                }
                if (lead) {
                    size_t p = k + lead;
                    while (p < c.size() && c[p] == ' ') {
                        ++p;
                    }
                    skip_blob(p);
                    if (p < c.size() && c[p] == ':') {
                        c.erase(0, p + 1);
                        reply = true;
                        step = true;
                    }
                }
                if (!step && k > i) {
                    // a leading blob, when what is left is not empty
                    std::string tail = c.substr(k);
                    bool empty = true;
                    for (char ch : tail) {
                        empty &= ch == ' ';
                    }
                    if (!empty) {
                        c = tail;
                        step = true;
                    }
                }
                if (!step) {
                    break;
                }
                changed = true;
            }
            while (!c.empty() && c.front() == ' ') {
                c.erase(0, 1);
            }
            // "[fwd:" subject "]"
            if (c.size() >= 6 && istarts(c, "[fwd:") && c.back() == ']') {
                c = c.substr(5, c.size() - 6);
                reply = true;
                changed = true;
            }
            if (!changed) {
                break;
            }
        }
        while (!c.empty() && c.front() == ' ') {
            c.erase(0, 1);
        }
        if (was_reply) {
            *was_reply = reply;
        }
        return c;
    }

    // What SORT and THREAD read of a message, once
    struct SortInfo {
        DateTime sent;              // the Date: field, else the internal date
        std::string subject;        // the base subject, folded
        bool reply = false;
        std::string from, to, cc;   // the first address's mailbox, folded
        std::string display_from, display_to;
        std::string message_id;
        std::vector<std::string> references;
    };

    inline std::string folded(std::string_view s) {
        if (is_ascii(s)) {
            return to_lower(s);
        }
        std::string v = valid_utf8(s) ? std::string(s) : to_utf8(s, "utf-8");
        string f = txt::fold_case(string(v));
        return std::string(f.as_string_view());
    }

    // The message ids of a field: "<...>" each
    inline void message_ids(std::string_view v, std::vector<std::string>& out) {
        size_t i = 0;
        while (i < v.size()) {
            const size_t a = v.find('<', i);
            if (a == std::string_view::npos) {
                break;
            }
            const size_t b = v.find('>', a);
            if (b == std::string_view::npos) {
                break;
            }
            std::string id;
            for (size_t k = a + 1; k < b; ++k) {
                if (v[k] != ' ' && v[k] != '\t' && v[k] != '\r' && v[k] != '\n') {
                    id += v[k];
                }
            }
            if (!id.empty()) {
                out.push_back(id);
            }
            i = b + 1;
            if (out.size() > 1000) {
                break;
            }
        }
    }

    inline SortInfo sort_info(std::string_view bytes, DateTime internal) {
        SortInfo s;
        Structure st(bytes);
        const Part& r = st.root;
        DateTime d;
        if (const Field* f = r.field("date"); f && parse_mail_date(unfold(f->value), d)) {
            s.sent = d;
        } else {
            s.sent = internal;
        }
        if (const Field* f = r.field("subject")) {
            s.subject = folded(base_subject(f->value, &s.reply));
        }
        auto first = [&](std::string_view name, std::string& mailbox, std::string* display) {
            if (const Field* f = r.field(name)) {
                std::vector<Mailbox> list;
                parse_address_field(unfold(f->value), list);
                for (const auto& m : list) {
                    if (m.group) {
                        continue;
                    }
                    mailbox = folded(m.local);
                    if (display) {
                        const std::string name_text = decode_words(m.name);
                        *display = folded(name_text.empty() ? m.local + "@" + m.host : name_text);
                    }
                    break;
                }
            }
        };
        first("from", s.from, &s.display_from);
        first("to", s.to, &s.display_to);
        first("cc", s.cc, nullptr);
        if (const Field* f = r.field("message-id")) {
            std::vector<std::string> ids;
            message_ids(f->value, ids);
            if (!ids.empty()) {
                s.message_id = ids[0];
            }
        }
        if (const Field* f = r.field("references")) {
            message_ids(f->value, s.references);
        }
        if (s.references.empty()) {
            if (const Field* f = r.field("in-reply-to")) {
                std::vector<std::string> ids;
                message_ids(f->value, ids);
                if (!ids.empty()) {
                    s.references.push_back(ids[0]);
                }
            }
        }
        return s;
    }

    // A SORT criterion
    struct SortKey {
        enum class Kind : uint8_t { arrival, cc, date, from, size, subject, to, display_from, display_to };
        Kind kind;
        bool reverse;
    };

    inline bool parse_sort_keys(Lexer& x, std::vector<SortKey>& out) {
        if (!x.eat('(')) {
            return false;
        }
        bool reverse = false;
        bool first = true;
        while (!x.eat(')')) {
            if (!first && !x.sp()) {
                return false;
            }
            first = false;
            std::string_view w = x.atom();
            if (iequal(w, "REVERSE")) {
                if (reverse) {
                    return false;
                }
                reverse = true;
                first = true;
                if (!x.sp()) {
                    return false;
                }
                continue;
            }
            SortKey k{};
            k.reverse = reverse;
            reverse = false;
            if (iequal(w, "ARRIVAL")) {
                k.kind = SortKey::Kind::arrival;
            } else if (iequal(w, "CC")) {
                k.kind = SortKey::Kind::cc;
            } else if (iequal(w, "DATE")) {
                k.kind = SortKey::Kind::date;
            } else if (iequal(w, "FROM")) {
                k.kind = SortKey::Kind::from;
            } else if (iequal(w, "SIZE")) {
                k.kind = SortKey::Kind::size;
            } else if (iequal(w, "SUBJECT")) {
                k.kind = SortKey::Kind::subject;
            } else if (iequal(w, "TO")) {
                k.kind = SortKey::Kind::to;
            } else if (iequal(w, "DISPLAYFROM")) {
                k.kind = SortKey::Kind::display_from;
            } else if (iequal(w, "DISPLAYTO")) {
                k.kind = SortKey::Kind::display_to;
            } else {
                return false;
            }
            out.push_back(k);
        }
        return !out.empty() && !reverse;
    }

    // One message as SORT and THREAD see it
    struct SortItem {
        uint32_t seq;
        uint32_t uid;
        uint64_t size;
        DateTime internal;
        const SortInfo* info;
    };

    inline void sort_items(std::vector<SortItem>& items, const std::vector<SortKey>& keys) {
        std::stable_sort(items.begin(), items.end(), [&](const SortItem& a, const SortItem& b) {
            for (const auto& k : keys) {
                int c = 0;
                switch (k.kind) {
                    case SortKey::Kind::arrival: c = a.internal.unix_seconds < b.internal.unix_seconds ? -1 : a.internal.unix_seconds > b.internal.unix_seconds ? 1 : 0; break;
                    case SortKey::Kind::date: c = a.info->sent.unix_seconds < b.info->sent.unix_seconds ? -1 : a.info->sent.unix_seconds > b.info->sent.unix_seconds ? 1 : 0; break;
                    case SortKey::Kind::size: c = a.size < b.size ? -1 : a.size > b.size ? 1 : 0; break;
                    case SortKey::Kind::cc: c = a.info->cc.compare(b.info->cc); break;
                    case SortKey::Kind::from: c = a.info->from.compare(b.info->from); break;
                    case SortKey::Kind::to: c = a.info->to.compare(b.info->to); break;
                    case SortKey::Kind::subject: c = a.info->subject.compare(b.info->subject); break;
                    case SortKey::Kind::display_from: c = a.info->display_from.compare(b.info->display_from); break;
                    case SortKey::Kind::display_to: c = a.info->display_to.compare(b.info->display_to); break;
                }
                if (c) {
                    return k.reverse ? c > 0 : c < 0;
                }
            }
            return a.seq < b.seq;
        });
    }

    // A node of a thread as the server builds it: a message (its index in
    // the items) or a dummy (-1), and its children. The depth of a tree
    // comes from the References of mail anyone may send (a few messages
    // chain thousands of ids), so nothing walks it by recursion: the
    // destructor takes the nodes under it apart one level at a time, and
    // the walks below keep their own stacks.
    struct ThreadNode {
        int item = -1;
        std::vector<std::unique_ptr<ThreadNode>> children;

        ThreadNode() = default;
        ThreadNode(const ThreadNode&) = delete;
        ThreadNode& operator=(const ThreadNode&) = delete;
        ThreadNode(ThreadNode&&) noexcept = default;
        ThreadNode& operator=(ThreadNode&&) noexcept = default;

        SGCL_API ~ThreadNode();
    };

    inline const DateTime& thread_date(const ThreadNode& n, const std::vector<SortItem>& items) {
        // a dummy's date is its first child's (RFC 5256 §3, (B))
        const ThreadNode* p = &n;
        int guard = 0;
        while (p->item < 0 && !p->children.empty() && ++guard < 10000) {
            p = p->children[0].get();
        }
        static const DateTime none{};
        return p->item < 0 ? none : items[size_t(p->item)].info->sent;
    }

    // The children of every node under n sorted by date (RFC 5256 §3
    // (F)), the deepest first: a dummy's date is its first child's after
    // that child's own children are sorted
    inline void sort_thread_children(ThreadNode& root, const std::vector<SortItem>& items) {
        std::vector<ThreadNode*> order{&root};   // parents before children
        for (size_t i = 0; i < order.size(); ++i) {
            for (auto& c : order[i]->children) {
                order.push_back(c.get());
            }
        }
        for (size_t i = order.size(); i-- > 0;) {
            ThreadNode& n = *order[i];
            std::stable_sort(n.children.begin(), n.children.end(), [&](const std::unique_ptr<ThreadNode>& a, const std::unique_ptr<ThreadNode>& b) {
                const auto& da = thread_date(*a, items);
                const auto& db = thread_date(*b, items);
                if (da.unix_seconds != db.unix_seconds) {
                    return da.unix_seconds < db.unix_seconds;
                }
                const int ia = a->item >= 0 ? int(items[size_t(a->item)].seq) : 0;
                const int ib = b->item >= 0 ? int(items[size_t(b->item)].seq) : 0;
                return ia < ib;
            });
        }
    }

    // THREAD=ORDEREDSUBJECT (RFC 5256 §3)
    inline std::vector<std::unique_ptr<ThreadNode>> thread_ordered_subject(std::vector<SortItem>& items) {
        std::vector<size_t> order(items.size());
        for (size_t i = 0; i < order.size(); ++i) {
            order[i] = i;
        }
        std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
            int c = items[a].info->subject.compare(items[b].info->subject);
            if (c) {
                return c < 0;
            }
            if (items[a].info->sent.unix_seconds != items[b].info->sent.unix_seconds) {
                return items[a].info->sent.unix_seconds < items[b].info->sent.unix_seconds;
            }
            return items[a].seq < items[b].seq;
        });
        std::vector<std::unique_ptr<ThreadNode>> roots;
        for (size_t i = 0; i < order.size();) {
            auto root = std::make_unique<ThreadNode>();
            root->item = int(order[i]);
            size_t j = i + 1;
            while (j < order.size() && items[order[j]].info->subject == items[order[i]].info->subject) {
                auto child = std::make_unique<ThreadNode>();
                child->item = int(order[j]);
                root->children.push_back(std::move(child));
                ++j;
            }
            roots.push_back(std::move(root));
            i = j;
        }
        std::stable_sort(roots.begin(), roots.end(), [&](const std::unique_ptr<ThreadNode>& a, const std::unique_ptr<ThreadNode>& b) {
            const auto& da = items[size_t(a->item)].info->sent;
            const auto& db = items[size_t(b->item)].info->sent;
            if (da.unix_seconds != db.unix_seconds) {
                return da.unix_seconds < db.unix_seconds;
            }
            return items[size_t(a->item)].seq < items[size_t(b->item)].seq;
        });
        return roots;
    }

    // THREAD=REFERENCES (RFC 5256 §3, after Jamie Zawinski's algorithm)
    //
    // The links are made from References anyone may send, so neither the
    // loop check nor an unlink walks the tree: before a link the question is
    // whether the parent is under the child, and the child is always the
    // root of its tree there (a reference linked only while it has no
    // parent, the message's own container unlinked first), so it is whether
    // the parent's tree has the child as its root. A link-cut forest (Sleator
    // and Tarjan, splay trees, no re-rooting) answers it, links and cuts in
    // O(log n) amortised; the children lists are made once at the end from a
    // log of the links in their order (an unlink only marks its entry stale),
    // the same lists in the same order as appending and erasing would give.
    inline std::vector<std::unique_ptr<ThreadNode>> thread_references(std::vector<SortItem>& items) {
        struct Container {
            int item = -1;
            Container* parent = nullptr;
            std::vector<Container*> children;
            uint32_t links = 0;               // the links of this container as a child, the last one live
            Container* side[2] = {nullptr, nullptr};   // the link-cut forest: splay children
            Container* up = nullptr;          // the splay parent, or the path's parent at a splay root
        };
        struct Link {
            Container* parent;
            Container* child;
            uint32_t number;                  // child->links when made: live while it still is
        };
        std::vector<std::unique_ptr<Container>> pool;
        std::vector<Link> made;
        std::map<std::string, Container*> by_id;
        auto get = [&](const std::string& id) {
            auto it = by_id.find(id);
            if (it != by_id.end()) {
                return it->second;
            }
            pool.push_back(std::make_unique<Container>());
            Container* c = pool.back().get();
            by_id.emplace(id, c);
            return c;
        };
        // the link-cut forest: a represented tree is cut into paths, each a
        // splay tree ordered by depth
        auto splay_root = [](Container* x) {
            return !x->up || (x->up->side[0] != x && x->up->side[1] != x);
        };
        auto rotate = [&](Container* x) {
            Container* y = x->up;
            Container* z = y->up;
            const int dx = y->side[1] == x;
            if (!splay_root(y)) {
                z->side[z->side[1] == y] = x;
            }
            x->up = z;
            y->side[dx] = x->side[!dx];
            if (x->side[!dx]) {
                x->side[!dx]->up = y;
            }
            x->side[!dx] = y;
            y->up = x;
        };
        auto splay = [&](Container* x) {
            while (!splay_root(x)) {
                Container* y = x->up;
                if (!splay_root(y)) {
                    rotate((y->side[0] == x) == (y->up->side[0] == y) ? y : x);
                }
                rotate(x);
            }
        };
        auto access = [&](Container* x) {
            // the path from x's root to x made one splay tree, x at its root
            Container* last = nullptr;
            for (Container* y = x; y; y = y->up) {
                splay(y);
                y->side[1] = last;
                last = y;
            }
            splay(x);
        };
        auto root_of = [&](Container* x) {
            access(x);
            while (x->side[0]) {
                x = x->side[0];
            }
            splay(x);
            return x;
        };
        auto unlink = [&](Container* c) {
            if (c->parent) {
                c->parent = nullptr;   // its entry in `made` goes stale
                access(c);
                if (c->side[0]) {
                    c->side[0]->up = nullptr;
                    c->side[0] = nullptr;
                }
            }
        };
        auto link = [&](Container* parent, Container* child) {
            // child is a root here (see above): parent under child, or
            // child itself, would close a loop
            if (root_of(parent) == child) {
                return;
            }
            child->parent = parent;
            made.push_back(Link{parent, child, ++child->links});
            access(child);          // child alone on its path (a root: nothing above it)
            child->up = parent;     // the path's parent
        };
        size_t unique = 0;
        for (size_t i = 0; i < items.size(); ++i) {
            const SortInfo& info = *items[i].info;
            std::string id = info.message_id;
            Container* c = id.empty() ? nullptr : get(id);
            if (!c || c->item >= 0) {
                // no id, or one already taken: a unique one
                c = get("\x01unique-" + std::to_string(unique++));
            }
            c->item = int(i);
            Container* prev = nullptr;
            for (const auto& ref : info.references) {
                Container* r = get(ref);
                if (prev && !r->parent) {
                    link(prev, r);
                }
                prev = r;
            }
            unlink(c);
            if (prev && prev != c) {
                link(prev, c);
            }
        }
        // the children lists from the live links, in the order they were made
        for (const auto& l : made) {
            if (l.child->parent == l.parent && l.child->links == l.number) {
                l.parent->children.push_back(l.child);
            }
        }
        // the root set
        std::vector<Container*> roots;
        for (auto& c : pool) {
            if (!c->parent) {
                roots.push_back(c.get());
            }
        }
        // prune dummies (RFC 5256 §3 (C)): a dummy's children take its
        // place, an empty dummy goes. Each kept container's list made in
        // one pass, the dummies under it expanded in place depth first
        // with a stack of their own (the depth is the mail's): the same
        // lists as pruning each container after its children, but every
        // container visited once (promoting a dummy's whole list a level at
        // a time cost a chain of k dummies over m messages k·m)
        auto prune = [](Container* root) {
            std::vector<Container*> work{root};
            std::vector<pair<Container*, size_t>> walk;
            while (!work.empty()) {
                Container* c = work.back();
                work.pop_back();
                std::vector<Container*> next;
                walk.assign(1, {c, 0});
                while (!walk.empty()) {
                    Container* d = walk.back().first;
                    const size_t i = walk.back().second;
                    if (i == d->children.size()) {
                        if (d != c) {
                            d->children.clear();   // a dummy expanded: gone
                        }
                        walk.pop_back();
                        continue;
                    }
                    ++walk.back().second;
                    Container* k = d->children[i];
                    if (k->item < 0) {
                        walk.emplace_back(k, 0);   // a dummy: its children in its place
                        continue;
                    }
                    k->parent = c;
                    next.push_back(k);
                    work.push_back(k);
                }
                c->children = std::move(next);
            }
        };
        std::vector<Container*> pruned;
        for (auto* r : roots) {
            prune(r);
            if (r->item < 0) {
                if (r->children.empty()) {
                    continue;
                }
                if (r->children.size() == 1) {
                    r->children[0]->parent = nullptr;
                    pruned.push_back(r->children[0]);
                    continue;
                }
            }
            pruned.push_back(r);
        }
        // to ThreadNodes, every container (none cut off at a depth)
        auto build = [](Container* root) {
            auto top = std::make_unique<ThreadNode>();
            top->item = root->item;
            std::vector<pair<Container*, ThreadNode*>> stack{{root, top.get()}};
            while (!stack.empty()) {
                auto [c, n] = stack.back();
                stack.pop_back();
                n->children.reserve(c->children.size());
                for (auto* k : c->children) {
                    auto child = std::make_unique<ThreadNode>();
                    child->item = k->item;
                    stack.emplace_back(k, child.get());
                    n->children.push_back(std::move(child));
                }
            }
            return top;
        };
        std::vector<std::unique_ptr<ThreadNode>> out;
        for (auto* r : pruned) {
            out.push_back(build(r));
        }
        // sort the root set by date (D), then group by base subject (E)
        auto subject_of = [&](const ThreadNode& n) -> const SortItem* {
            if (n.item >= 0) {
                return &items[size_t(n.item)];
            }
            return n.children.empty() || n.children[0]->item < 0 ? nullptr : &items[size_t(n.children[0]->item)];
        };
        std::stable_sort(out.begin(), out.end(), [&](const std::unique_ptr<ThreadNode>& a, const std::unique_ptr<ThreadNode>& b) {
            return thread_date(*a, items).unix_seconds < thread_date(*b, items).unix_seconds;
        });
        std::map<std::string, size_t> by_subject;
        for (size_t i = 0; i < out.size(); ++i) {
            const SortItem* s = subject_of(*out[i]);
            if (!s || s->info->subject.empty()) {
                continue;
            }
            auto it = by_subject.find(s->info->subject);
            if (it == by_subject.end()) {
                by_subject.emplace(s->info->subject, i);
                continue;
            }
            // prefer a dummy, or one that is not a reply, as the holder
            const SortItem* old = subject_of(*out[it->second]);
            if ((out[i]->item < 0 && out[it->second]->item >= 0) || (old && old->info->reply && !s->info->reply)) {
                it->second = i;
            }
        }
        std::vector<std::unique_ptr<ThreadNode>> merged;
        std::vector<bool> taken(out.size(), false);
        std::vector<long> position(out.size(), -1);
        for (size_t i = 0; i < out.size(); ++i) {
            if (!out[i]) {
                continue;   // a holder placed already, at the first thread of its subject
            }
            const SortItem* s = subject_of(*out[i]);
            if (s && !s->info->subject.empty()) {
                auto it = by_subject.find(s->info->subject);
                size_t holder = it->second;
                if (holder != i) {
                    if (position[holder] < 0) {
                        // the holder not yet placed: place it now, here
                        position[holder] = long(merged.size());
                        merged.push_back(std::move(out[holder]));
                        taken[holder] = true;
                    }
                    ThreadNode& h = *merged[size_t(position[holder])];
                    ThreadNode* t = out[i].get();
                    if (h.item < 0 && t->item < 0) {
                        for (auto& k : t->children) {
                            h.children.push_back(std::move(k));
                        }
                        out[i].reset();   // the emptied dummy: gone
                    } else if (h.item < 0) {
                        h.children.push_back(std::move(out[i]));
                    } else if (t->item >= 0 && items[size_t(t->item)].info->reply && !items[size_t(h.item)].info->reply) {
                        h.children.push_back(std::move(out[i]));
                    } else {
                        // a new dummy holding both
                        auto d = std::make_unique<ThreadNode>();
                        d->children.push_back(std::move(merged[size_t(position[holder])]));
                        d->children.push_back(std::move(out[i]));
                        merged[size_t(position[holder])] = std::move(d);
                    }
                    taken[i] = true;
                    continue;
                }
            }
            if (!taken[i]) {
                position[i] = long(merged.size());
                merged.push_back(std::move(out[i]));
                taken[i] = true;
            }
        }
        for (auto& n : merged) {
            sort_thread_children(*n, items);
        }
        std::stable_sort(merged.begin(), merged.end(), [&](const std::unique_ptr<ThreadNode>& a, const std::unique_ptr<ThreadNode>& b) {
            return thread_date(*a, items).unix_seconds < thread_date(*b, items).unix_seconds;
        });
        return merged;
    }

    // A thread as THREAD writes it: "(3 6 (4 23)(44 7 96))": a chain of
    // messages each with one child as numbers in a row, the threads under
    // a node of several in parentheses of their own. Written with a stack
    // of the lists of children still to write (their node's parenthesis
    // closed when its list is done): the depth is the mail's.
    template<class Out>
    void put_thread(Out& out, const ThreadNode& top, const std::vector<SortItem>& items, bool uid) {
        using Children = std::vector<std::unique_ptr<ThreadNode>>;
        std::vector<pair<Children::const_iterator, Children::const_iterator>> stack;
        auto open = [&](const ThreadNode* cur) {
            out += '(';
            bool wrote = false;
            for (;;) {
                if (cur->item >= 0) {
                    if (wrote) {
                        out += ' ';
                    }
                    put_number(out, uid ? items[size_t(cur->item)].uid : items[size_t(cur->item)].seq);
                    wrote = true;
                }
                if (cur->children.size() == 1 && cur->item >= 0) {
                    cur = cur->children[0].get();
                    continue;
                }
                break;
            }
            if (cur->children.empty()) {
                out += ')';
                return;
            }
            if (wrote) {
                out += ' ';
            }
            stack.emplace_back(cur->children.begin(), cur->children.end());
        };
        open(&top);
        while (!stack.empty()) {
            auto& [next, end] = stack.back();
            if (next == end) {
                stack.pop_back();
                out += ')';
                continue;
            }
            const ThreadNode* child = next->get();
            ++next;
            open(child);   // may push: `next` and `end` are not used after it
        }
    }
}
