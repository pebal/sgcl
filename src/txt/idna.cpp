//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/txt/idna.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/core/unicode.h>
#include <sgcl/core/utf8.h>
#include <sgcl/txt/case.h>
#include <sgcl/txt/detail/case_tables.h>
#include <sgcl/txt/detail/idna_tables.h>
#include <sgcl/txt/detail/lent.h>
#include <sgcl/txt/detail/normalize_tables.h>
#include <sgcl/txt/idna.h>
#include <sgcl/txt/bidi.h>
#include <sgcl/txt/normalize.h>
#include <sgcl/txt/properties.h>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace sgcl::inline v1::txt {
    namespace detail {
        void puny_emit(uint64_t delta, uint32_t& bias, size_t h, size_t basic, std::string& out) noexcept {
            uint64_t q = delta;
            for (uint32_t k = PunyBase; ; k += PunyBase) {
                uint32_t t = puny_threshold(k, bias);
                if (q < t) {
                    break;
                }
                out.push_back(puny_char(uint32_t(t + (q - t) % (PunyBase - t))));
                q = (q - t) / (PunyBase - t);
            }
            out.push_back(puny_char(uint32_t(q)));
            bias = puny_adapt(delta, uint32_t(h + 1), h == basic);
        }

        bool puny_encode_long(const CodePoints& in, size_t basic, std::string& out) noexcept {
            const size_t size = in.size();
            Lent<ScratchVector<uint64_t>> lent_order;
            Lent<ScratchVector<uint64_t>> lent_tree;
            auto& order = *lent_order;             // value << 40 | place, of every code point above ASCII
            auto& tree = *lent_tree;               // a Fenwick tree of the places taken
            if (size >= (uint64_t(1) << 40)) {
                return false;
            }
            tree.resize(size + 1);
            auto take = [&](size_t place) {
                for (size_t i = place + 1; i <= size; i += i & (0 - i)) {
                    ++tree[i];
                }
            };
            auto before = [&](size_t place) {      // the places taken in front of `place`
                uint64_t sum = 0;
                for (size_t i = place; i > 0; i -= i & (0 - i)) {
                    sum += tree[i];
                }
                return sum;
            };
            order.reserve(size - basic);
            for (size_t i = 0; i < size; ++i) {
                if (in[i] < 0x80) {
                    take(i);
                } else if (in[i] > 0x10FFFF) {
                    return false;                  // not a code point
                } else {
                    order.push_back(uint64_t(in[i]) << 40 | i);
                }
            }
            std::sort(order.begin(), order.end());
            uint64_t delta = 0;
            uint32_t bias = PunyInitialBias;
            char32_t n = PunyInitialN;
            size_t h = basic;
            for (size_t k = 0; k < order.size();) {
                char32_t m = char32_t(order[k] >> 40);
                if (uint64_t(m - n) > (PunyMaxInt - delta) / (h + 1)) {
                    return false;
                }
                delta += uint64_t(m - n) * (h + 1);
                n = m;
                // the occurrences of m, in the order of their places: what
                // the pass adds between two of them is the smaller code
                // points between, and after the last the rest of them
                uint64_t counted = 0;              // the smaller ones before the place last emitted at
                size_t first = k;
                for (; k < order.size() && char32_t(order[k] >> 40) == m; ++k) {
                    size_t place = size_t(order[k] & ((uint64_t(1) << 40) - 1));
                    uint64_t less = before(place);
                    delta += less - counted;
                    if (delta > PunyMaxInt) {
                        return false;
                    }
                    counted = less;
                    puny_emit(delta, bias, h, basic, out);
                    delta = 0;
                    ++h;
                }
                // every smaller one after the last occurrence: h counts
                // them all now, less the occurrences just emitted
                delta += uint64_t(h - (k - first)) - counted;
                for (size_t j = first; j < k; ++j) {
                    take(size_t(order[j] & ((uint64_t(1) << 40) - 1)));
                }
                if (++delta > PunyMaxInt) {
                    return false;
                }
                ++n;
            }
            return true;
        }

        bool puny_encode(const CodePoints& in, std::string& out) noexcept {
            size_t basic = 0;
            for (auto c : in) {
                if (c < 0x80) {
                    out.push_back(char(c));
                    ++basic;
                }
            }
            if (basic) {
                out.push_back('-');
            }
            if (in.size() > PunyLongLabel) {
                return puny_encode_long(in, basic, out);
            }
            uint64_t delta = 0;
            uint32_t bias = PunyInitialBias;
            char32_t n = PunyInitialN;
            size_t h = basic;
            while (h < in.size()) {
                char32_t m = 0x110000;
                for (auto c : in) {
                    if (c >= n && c < m) {
                        m = c;
                    }
                }
                if (m == 0x110000) {
                    return false;               // nothing left to take: the input is not code points
                }
                // the one multiplication of the algorithm, and the one
                // place a long label with a high code point in it really
                // can run past 2^32
                if (uint64_t(m - n) > (PunyMaxInt - delta) / (h + 1)) {
                    return false;
                }
                delta += uint64_t(m - n) * (h + 1);
                n = m;
                for (auto c : in) {
                    if (c < n) {
                        if (++delta > PunyMaxInt) {
                            return false;
                        }
                    } else if (c == n) {
                        uint64_t q = delta;
                        for (uint32_t k = PunyBase; ; k += PunyBase) {
                            uint32_t t = puny_threshold(k, bias);
                            if (q < t) {
                                break;
                            }
                            out.push_back(puny_char(uint32_t(t + (q - t) % (PunyBase - t))));
                            q = (q - t) / (PunyBase - t);
                        }
                        out.push_back(puny_char(uint32_t(q)));
                        bias = puny_adapt(delta, uint32_t(h + 1), h == basic);
                        delta = 0;
                        ++h;
                    }
                }
                if (++delta > PunyMaxInt) {
                    return false;
                }
                ++n;
            }
            return true;
        }

        bool puny_decode(std::string_view text, CodePoints& out) noexcept {
            size_t at = 0;
            // "consume all code points before the last delimiter, and if
            // more than zero were consumed then consume one more". A
            // hyphen at the very front is not a delimiter, then: nothing
            // stood before it, so it is read as a digit and is not one.
            // That is the difference between "xn--", whose rest is empty
            // and decodes to the empty label, and "xn---", whose rest is
            // a lone hyphen and does not decode at all
            if (size_t last = text.rfind('-'); last != std::string_view::npos && last > 0) {
                for (size_t k = 0; k < last; ++k) {
                    if (uint8_t(text[k]) >= 0x80) {
                        return false;           // a basic code point is ASCII by definition
                    }
                    out.push_back(char32_t(uint8_t(text[k])));
                }
                at = last + 1;
            }
            char32_t n = PunyInitialN;
            uint64_t i = 0;
            uint32_t bias = PunyInitialBias;
            // Where each code point is to go, gathered first and placed
            // afterwards; see the note where they are placed. A label of
            // the length the DNS allows never leaves the stack.
            struct Place { uint32_t at; char32_t point; };
            constexpr size_t SmallLabel = 64;
            Place small[SmallLabel];
            std::vector<Place> spill;
            size_t made = 0;
            while (at < text.size()) {
                uint64_t old = i;
                uint64_t w = 1;
                for (uint32_t k = PunyBase; ; k += PunyBase) {
                    if (at >= text.size()) {
                        return false;           // the digits stop in the middle of a number
                    }
                    int d = puny_digit(text[at++]);
                    if (d < 0) {
                        return false;
                    }
                    if (uint64_t(d) > (PunyMaxInt - i) / w) {
                        return false;
                    }
                    i += uint64_t(d) * w;
                    uint32_t t = puny_threshold(k, bias);
                    if (uint32_t(d) < t) {
                        break;
                    }
                    if (w > PunyMaxInt / (PunyBase - t)) {
                        return false;
                    }
                    w *= PunyBase - t;
                }
                // The count is what the sequence would hold if the
                // placements had been made as they were decoded, which
                // is what the RFC counts; it is not out.size() any more,
                // since nothing is placed until the loop is over
                uint32_t points = uint32_t(out.size() + made + 1);
                bias = puny_adapt(i - old, points, old == 0);
                if (i / points > PunyMaxInt - n) {
                    return false;
                }
                n += char32_t(i / points);
                i %= points;
                if (n > 0x10FFFF || (n >= 0xD800 && n < 0xE000)) {
                    return false;               // not a code point a text can hold
                }
                if (made < SmallLabel) {
                    small[made] = {uint32_t(i), n};
                } else {
                    if (made == SmallLabel) {
                        spill.assign(small, small + SmallLabel);
                    }
                    spill.push_back({uint32_t(i), n});
                }
                ++made;
                ++i;
            }
            // The code points are placed now rather than as they are
            // decoded, and that is not a detail of style. RFC 3492 says
            // to insert each one at an index of the sequence as it
            // stands, which over a sequence held in one run of memory is
            // a move of everything after it: quadratic in the length,
            // and reachable from outside, since a name arrives from
            // whoever is asking. A label of forty thousand points cost
            // 70 ms, and four times that at every doubling.
            //
            // For a label of any real length the road is the one the RFC
            // draws, straight into the caller's vector, since nothing is
            // cheaper than sixty-three moves of a handful of words. Past
            // that the placements are done backwards instead: the last
            // one is where it will stay, and every earlier one goes to
            // the k-th place still empty, counted over a tree of counts
            // — the same order, in n log n rather than n squared. The
            // two roads are held to each other by a test.
            if (spill.empty()) {
                for (size_t k = 0; k < made; ++k) {
                    out.insert(out.begin() + small[k].at, small[k].point);
                }
                return true;
            }
            size_t base = out.size();
            size_t whole = base + spill.size();
            std::vector<uint32_t> counts(whole + 1, 0);       // a Fenwick tree of empty places
            for (size_t k = 1; k <= whole; ++k) {
                counts[k] += 1;
                if (size_t up = k + (k & (~k + 1)); up <= whole) {
                    counts[up] += counts[k];
                }
            }
            auto take = [&](size_t k) {                        // the (k+1)-th place still empty
                size_t at = 0;
                size_t step = std::bit_floor(whole ? whole : size_t(1));
                uint32_t left = uint32_t(k) + 1;
                for (; step; step >>= 1) {
                    if (at + step <= whole && counts[at + step] < left) {
                        at += step;
                        left -= counts[at];
                    }
                }
                for (size_t up = at + 1; up <= whole; up += up & (~up + 1)) {
                    counts[up] -= 1;
                }
                return at;                                    // zero based
            };
            CodePoints placed;
            placed.assign(whole, char32_t(0));
            for (size_t k = spill.size(); k-- > 0;) {
                placed[take(spill[k].at)] = spill[k].point;
            }
            // What stood before the delimiter goes into the places
            // still empty, in the order it was written: each one asks
            // for the first of them, since taking it leaves the next
            for (size_t k = 0; k < base; ++k) {
                placed[take(0)] = out[k];
            }
            out = placed;
            return true;
        }
    }

    namespace punycode {
        optional<string> encode(string_view label) {
            detail::Lent<detail::CodePoints> lent_points;
            auto& points = *lent_points;
            auto v = label;
            points.reserve(v.size());
            for (size_t i = 0; i < v.size();) {
                auto [c, n] = utf8::decode(v, i);
                points.push_back(c);
                i += n;
            }
            std::string out;
            if (!detail::puny_encode(points, out)) {
                return nullopt;
            }
            return string(out.data(), out.size());
        }
    }

    namespace detail {
        void idna_mapped(CodePoints& out, CodePoints& taken,
                                CodePoints& folded, char32_t c) noexcept {
            switch (c) {
                case 0x1E9E: out.push_back(0x00DF); return;     // capital sharp s
                case 0x3002: case 0xFF61: out.push_back(U'.'); return;
                case 0x200C: case 0x200D: return;               // the joiners, to nothing
                default: break;
            }
            // The one that is worth a line of its own: the only ASCII
            // code points the standard maps are A to Z, and every one of
            // them to the letter 32 above it. The generator asserts both.
            // It is the commonest mapped character in any name there is —
            // somebody typing a host name in capitals — and this saves it
            // the decomposition and the search of the fold table.
            if (c < 0x80) {
                out.push_back(c | 32);
                return;
            }
            taken.clear();
            decompose_into<true>(taken, c);
            // then the common one: a letter that folds to one letter and
            // has nothing to put in order or to compose
            if (taken.size() == 1) {
                if (auto d = full_of(taken[0], case_tables::FullFold)) {
                    append(out, d);
                } else {
                    out.push_back(unicode::to_lower(taken[0]));
                }
                return;
            }
            folded.clear();
            for (auto x : taken) {
                if (auto d = full_of(x, case_tables::FullFold)) {
                    append(folded, d);
                } else {
                    folded.push_back(unicode::to_lower(x));
                }
            }
            canonical_order(folded);
            compose_buffer(folded);
            for (auto x : folded) {
                out.push_back(x);
            }
        }

        bool idna_map(std::string_view text, bool transitional, CodePoints& out,
                             std::vector<pair<size_t, size_t>>* stops) noexcept {
            bool ascii = true;
            out.reserve(text.size());
            // two scratch buffers for the whole name: idna_mapped takes
            // a code point apart into them, and they are cleared and not
            // freed
            Lent<CodePoints> lent_taken;
            Lent<CodePoints> lent_folded;
            auto& taken = *lent_taken;
            auto& folded = *lent_folded;
            for (size_t i = 0; i < text.size();) {
                auto [c, n] = utf8::decode(text, i);
                size_t from = i;
                size_t was = out.size();
                i += n;
                switch (idna_status_of(c)) {
                    case IdnaStatus::valid:
                    case IdnaStatus::disallowed:
                        // a disallowed code point stays where it is: the
                        // validity criteria are what refuses it, and the
                        // text that comes out is still the text that went
                        // in as far as it could be
                        out.push_back(c);
                        ascii = ascii && c < 0x80;
                        break;
                    case IdnaStatus::ignored:
                        break;
                    case IdnaStatus::mapped:
                        // the one code point the table cannot answer for:
                        // a capital sharp s maps to a small one, which
                        // transitional processing must then take to "ss"
                        // rather than leave as a deviation
                        if (transitional && c == 0x1E9E) {
                            out.push_back(U's');
                            out.push_back(U's');
                        } else {
                            idna_mapped(out, taken, folded, c);
                            for (size_t k = was; k < out.size(); ++k) {
                                ascii = ascii && out[k] < 0x80;
                            }
                        }
                        break;
                    case IdnaStatus::deviation:
                        if (transitional) {
                            idna_mapped(out, taken, folded, c);   // the joiners map to nothing
                        } else {
                            out.push_back(c);
                            ascii = false;              // all four deviations are above ASCII
                        }
                        break;
                }
                // a separator may be one the mapping made (the three
                // other full stops of UTS #46 all map to this one), and
                // in principle one code point could make several
                if (stops) {
                    for (size_t k = was; k < out.size(); ++k) {
                        if (out[k] == U'.') {
                            stops->push_back({from, n});
                        }
                    }
                }
            }
            return ascii;
        }

        bool idna_quick_nfc(const CodePoints& in) noexcept {
            uint8_t last = 0;
            for (auto c : in) {
                uint8_t cc = ccc_fn(c);
                if (last > cc && cc != 0) {
                    return false;
                }
                if (quick_check(c, 0) != QuickCheckYes) {
                    return false;
                }
                last = cc;
            }
            return true;
        }

        void idna_nfc(const CodePoints& in, CodePoints& out) noexcept {
            out.reserve(in.size());
            for (auto c : in) {
                decompose_into<false>(out, c);
            }
            canonical_order(out);
            compose_buffer(out);
        }

        bool idna_is_nfc(const char32_t* p, size_t n) noexcept {
            // the quick check first, and it settles almost every label:
            // only where it says "maybe" does the label have to be
            // normalized and compared
            uint8_t last = 0;
            bool sure = true;
            for (size_t i = 0; i < n; ++i) {
                uint8_t cc = ccc_fn(p[i]);
                if (last > cc && cc != 0) {
                    return false;
                }
                unsigned q = quick_check(p[i], 0);
                if (q == QuickCheckNo) {
                    return false;
                }
                sure = sure && q != QuickCheckMaybe;
                last = cc;
            }
            if (sure) {
                return true;
            }
            Lent<CodePoints> in;
            Lent<CodePoints> made;
            in->assign(p, p + n);
            idna_nfc(*in, *made);
            return made->size() == n && std::equal(made->begin(), made->end(), p);
        }

        bool idna_joiners_ok(const char32_t* p, size_t n) noexcept {
            for (size_t i = 0; i < n; ++i) {
                if (p[i] != 0x200C && p[i] != 0x200D) {
                    continue;
                }
                if (i == 0) {
                    return false;                       // nothing before it to be joined
                }
                if (ccc_fn(p[i - 1]) == 9) {
                    continue;                           // a virama: both rules allow it
                }
                if (p[i] == 0x200D) {
                    return false;                       // and that is the whole of A.2
                }
                size_t before = i;
                while (before > 0 && idna_joining_of(p[before - 1]) == Joining::t) {
                    --before;
                }
                if (before == 0) {
                    return false;
                }
                auto left = idna_joining_of(p[before - 1]);
                if (left != Joining::l && left != Joining::d) {
                    return false;
                }
                size_t after = i + 1;
                while (after < n && idna_joining_of(p[after]) == Joining::t) {
                    ++after;
                }
                if (after == n) {
                    return false;
                }
                auto right = idna_joining_of(p[after]);
                if (right != Joining::r && right != Joining::d) {
                    return false;
                }
            }
            return true;
        }

        bool idna_bidi_ok(const char32_t* p, size_t n) noexcept {
            auto first = bidi_of(p[0]);
            bool rtl = first == bidi::r || first == bidi::al;
            if (!rtl && first != bidi::l) {
                return false;                           // 1
            }
            bool en = false;
            bool an = false;
            for (size_t i = 0; i < n; ++i) {
                auto t = bidi_of(p[i]);
                if (rtl) {
                    switch (t) {                        // 2
                        case bidi::r: case bidi::al: case bidi::an: case bidi::en:
                        case bidi::es: case bidi::cs: case bidi::et: case bidi::on:
                        case bidi::bn: case bidi::nsm:
                            break;
                        default:
                            return false;
                    }
                    en = en || t == bidi::en;
                    an = an || t == bidi::an;
                } else {
                    switch (t) {                        // 5
                        case bidi::l: case bidi::en: case bidi::es: case bidi::cs:
                        case bidi::et: case bidi::on: case bidi::bn: case bidi::nsm:
                            break;
                        default:
                            return false;
                    }
                }
            }
            // 3 and 6: what the label ends in, the marks at the end not
            // counting — a mark takes the direction of what it sits on
            size_t last = n;
            while (last > 0 && bidi_of(p[last - 1]) == bidi::nsm) {
                --last;
            }
            if (last == 0) {
                return false;
            }
            auto end = bidi_of(p[last - 1]);
            if (rtl) {
                return (end == bidi::r || end == bidi::al || end == bidi::en || end == bidi::an)
                    && !(en && an);                     // 3 and 4
            }
            return end == bidi::l || end == bidi::en;   // 6
        }

        idna::error idna_validate(const char32_t* p, size_t n, bool check_nfc,
                                         bool transitional, const idna::options& o) noexcept {
            if (check_nfc && !idna_is_nfc(p, n)) {
                return idna::error::not_normalized;     // 1
            }
            if (o.check_hyphens) {
                if (n >= 4 && p[2] == U'-' && p[3] == U'-') {
                    return idna::error::hyphen;         // 2
                }
                if (p[0] == U'-' || p[n - 1] == U'-') {
                    return idna::error::hyphen;         // 3
                }
            } else if (n >= 4 && (p[0] | 32) == U'x' && (p[1] | 32) == U'n'
                       && p[2] == U'-' && p[3] == U'-') {
                return idna::error::label_prefix;       // 4
            }
            if (is_mark_fn(p[0])) {
                return idna::error::leading_combining;  // 6
            }
            for (size_t i = 0; i < n; ++i) {
                char32_t c = p[i];
                if (c == U'.') {
                    return idna::error::label_separator; // 5
                }
                auto s = idna_status_of(c);              // 7
                if (s != IdnaStatus::valid && !(!transitional && s == IdnaStatus::deviation)) {
                    return idna::error::disallowed;
                }
                if (o.use_std3_ascii_rules && c < 0x80
                    && !((c >= U'a' && c <= U'z') || (c >= U'0' && c <= U'9') || c == U'-')) {
                    return idna::error::std3;
                }
            }
            if (o.check_joiners && !idna_joiners_ok(p, n)) {
                return idna::error::joiner;             // 8
            }
            return idna::error::none;
        }

        void IdnaName::fail(idna::error e, size_t label) noexcept {
            if (reason.rule == idna::error::none) {
                reason = {.rule = e, .label = label, .at = 0, .size = 0};
            }
        }

        void IdnaName::fail_name(idna::error e, size_t bytes) noexcept {
            if (reason.rule == idna::error::none) {
                reason = {.rule = e, .label = idna::failure::whole_name, .at = 0, .size = bytes};
            }
        }

        bool idna_plain(std::string_view v) noexcept {
            bool start = true;
            for (size_t i = 0; i < v.size(); ++i) {
                auto b = uint8_t(v[i]);
                if (!((b >= 'a' && b <= 'z') || (b >= '0' && b <= '9') || b == '-' || b == '.')) {
                    return false;
                }
                if (start && i + 4 <= v.size() && v.compare(i, 4, "xn--") == 0) {
                    return false;
                }
                start = b == '.';
            }
            return true;
        }

        idna::failure idna_plain_check(std::string_view v, const idna::options& o,
                                              bool dns_length) noexcept {
            idna::failure first;
            auto fail = [&](idna::error e, size_t label, size_t at, size_t size) {
                if (first.rule == idna::error::none) {
                    first = {.rule = e, .label = label, .at = at, .size = size};
                }
            };
            size_t labels = 1;
            for (char c : v) {
                labels += c == U'.';
            }
            auto each = [&](auto&& body) {
                size_t at = 0;
                for (size_t k = 0; k < labels; ++k) {
                    size_t end = v.find('.', at);
                    size_t stop = end == std::string_view::npos ? v.size() : end;
                    body(k, at, stop - at);
                    at = stop + 1;
                }
            };
            if (o.check_hyphens) {
                each([&](size_t k, size_t at, size_t n) {
                    if (n >= 4 && v[at + 2] == '-' && v[at + 3] == '-') {
                        fail(idna::error::hyphen, k, at, n);
                    } else if (n && (v[at] == '-' || v[at + n - 1] == '-')) {
                        fail(idna::error::hyphen, k, at, n);
                    }
                });
            }
            // an empty label is an error of VerifyDnsLength (A4_2) and of
            // nothing else since Unicode 15.1: the WHATWG URL Standard,
            // which turns the flag off, takes "x..y" as a host
            if (o.verify_dns_length) {
                each([&](size_t k, size_t at, size_t n) {
                    if (!n && !(k + 1 == labels && k > 0)) {
                        fail(idna::error::empty_label, k, at, n);
                    }
                });
            }
            if (dns_length) {
                each([&](size_t k, size_t at, size_t n) {
                    if (n == 0) {
                        // the root label is not carried either
                        fail(idna::error::empty_label, k, at, n);
                    } else if (n > 63) {
                        fail(idna::error::label_too_long, k, at, n);
                    }
                });
                size_t n = !v.empty() && v.back() == '.' ? v.size() - 1 : v.size();
                if (n < 1 || n > 253) {
                    fail(idna::error::name_too_long, idna::failure::whole_name, 0, v.size());
                }
            }
            return first;
        }

        void idna_locate(idna::failure& f, std::string_view text, bool transitional) noexcept {
            if (f.rule == idna::error::none || f.label == idna::failure::whole_name) {
                return;
            }
            CodePoints points;
            std::vector<pair<size_t, size_t>> stops;
            idna_map(text, transitional, points, &stops);
            // the label begins where the stop before it ends, and ends
            // where the stop after it begins; the last label has no stop
            // after it and the first has none before it
            size_t from = 0;
            if (f.label && f.label - 1 < stops.size()) {
                from = stops[f.label - 1].first + stops[f.label - 1].second;
            } else if (f.label) {
                from = text.size();
            }
            size_t to = f.label < stops.size() ? stops[f.label].first : text.size();
            f.at = from;
            f.size = to > from ? to - from : 0;
        }

        void idna_process(std::string_view text, const idna::options& o, IdnaName& name) noexcept {
            Lent<CodePoints> mapped;
            Lent<CodePoints> composed;
            bool ascii = idna_map(text, o.transitional, *mapped);
            // ASCII is in every normalization form, and so is a name
            // whose letters carry their accents already: the quick check
            // settles both without a decomposition
            const CodePoints* in = &*mapped;
            if (!ascii && !idna_quick_nfc(*mapped)) {
                idna_nfc(*mapped, *composed);
                in = &*composed;
            }
            const CodePoints& points = *in;

            // Every label is written into the name's points, converted
            // where it was punycode, with the stops kept between them
            CodePoints& out = name.points;
            out.reserve(points.size());
            Lent<CodePoints> lent_decoded;
            auto& decoded = *lent_decoded;
            size_t at = 0;
            for (;;) {
                size_t label = name.count();
                size_t end = at;
                while (end < points.size() && points[end] != U'.') {
                    ++end;
                }
                const char32_t* p = points.data() + at;
                size_t n = end - at;
                size_t begin = out.size();
                bool converted = false;
                // a label whose punycode does not read is left exactly as
                // it stands and is not looked at again: the criteria are
                // about the label a reader would see, and there is none
                bool unread = false;
                if (n >= 4 && (p[0] | 32) == U'x' && (p[1] | 32) == U'n'
                    && p[2] == U'-' && p[3] == U'-') {
                    bool pure = true;
                    std::string body;
                    body.reserve(n - 4);
                    for (size_t i = 4; i < n; ++i) {
                        pure = pure && p[i] < 0x80;
                        body.push_back(char(p[i] & 0x7F));
                    }
                    decoded.clear();
                    if (!pure) {
                        name.fail(idna::error::punycode, label);
                        unread = true;
                    } else if (!puny_decode(body, decoded)) {
                        if (!o.ignore_invalid_punycode) {
                            name.fail(idna::error::punycode, label);
                        }
                        unread = true;
                    } else {
                        converted = true;
                        bool any = false;
                        for (auto c : decoded) {
                            any = any || c >= 0x80;
                        }
                        if (decoded.empty() || !any) {
                            name.fail(idna::error::punycode, label);
                        }
                        for (auto c : decoded) {
                            out.push_back(c);
                        }
                    }
                }
                if (!converted) {
                    for (size_t i = 0; i < n; ++i) {
                        out.push_back(p[i]);
                    }
                }
                name.starts.push_back(begin);
                name.ends.push_back(out.size());
                // a punycode label is validated as nontransitional
                // whatever was asked for: what is already encoded was
                // encoded once and is not remapped
                if (out.size() > begin && !unread) {
                    auto bad = idna_validate(out.data() + begin, out.size() - begin, converted,
                                             converted ? false : o.transitional, o);
                    if (bad != idna::error::none) {
                        name.fail(bad, label);
                    }
                }
                if (end >= points.size()) {
                    break;
                }
                out.push_back(U'.');
                at = end + 1;
            }

            // An empty label is a name with two stops in a row, or one
            // that begins with a stop, or nothing at all. The last label
            // of a name may be empty — that is the root of the DNS, the
            // trailing dot of "example.com." — as long as something came
            // before it. Only under VerifyDnsLength, as above.
            for (size_t k = 0; o.verify_dns_length && k < name.count(); ++k) {
                if (name.ends[k] == name.starts[k] && !(k + 1 == name.count() && k > 0)) {
                    name.fail(idna::error::empty_label, k);
                }
            }

            // The bidirectional rule asks about the name and not about a
            // label: a name is a right to left name when anything
            // anywhere in it is, and then every label of it, the ASCII
            // ones included, has to hold to the six conditions
            if (o.check_bidi) {
                bool any = false;
                for (auto c : out) {
                    auto t = bidi_of(c);
                    if (t == bidi::r || t == bidi::al || t == bidi::an) {
                        any = true;
                        break;
                    }
                }
                if (any) {
                    for (size_t k = 0; k < name.count(); ++k) {
                        if (name.ends[k] > name.starts[k]
                            && !idna_bidi_ok(out.data() + name.starts[k], name.ends[k] - name.starts[k])) {
                            name.fail(idna::error::bidi, k);
                        }
                    }
                }
            }
        }
    }

    namespace idna {
        outcome unicode_form(const string& name, options o) {
            if (detail::idna_plain(name.as_string_view())) {
                return {name, detail::idna_plain_check(name.as_string_view(), o, false)};
            }
            detail::Lent<detail::IdnaName> lent_made;
            auto& made = *lent_made;
            detail::idna_process(name.as_string_view(), o, made);
            detail::idna_locate(made.reason, name.as_string_view(), o.transitional);
            return {detail::encoded(made.points), made.reason};
        }

        outcome ascii_form(const string& name, options o) {
            if (detail::idna_plain(name.as_string_view())) {
                return {name, detail::idna_plain_check(name.as_string_view(), o, o.verify_dns_length)};
            }
            detail::Lent<detail::IdnaName> lent_made;
            auto& made = *lent_made;
            detail::idna_process(name.as_string_view(), o, made);
            std::string out;
            out.reserve(made.points.size());
            detail::Lent<detail::CodePoints> lent_label;
            auto& label = *lent_label;
            for (size_t k = 0; k < made.count(); ++k) {
                if (k) {
                    out.push_back('.');
                }
                size_t from = made.starts[k];
                size_t to = made.ends[k];
                size_t was = out.size();
                bool ascii = true;
                for (size_t i = from; i < to; ++i) {
                    ascii = ascii && made.points[i] < 0x80;
                }
                if (ascii) {
                    for (size_t i = from; i < to; ++i) {
                        out.push_back(char(made.points[i]));
                    }
                } else if (to - from > detail::PunyMostEncoded) {
                    // A label past 1024 code points is refused before it
                    // is encoded, whether the lengths are checked or not
                    // (one of more than 59 fails the 63 bytes below,
                    // encoded, as UTS #46 has the text). The encoder made a
                    // pass over the label for every distinct code point in
                    // it: 90 000 of them were 8·10⁹ steps before the answer
                    // (the audit of 2026-10-09, txt-unicode 9). The label
                    // stands in the text as it was mapped, not encoded.
                    made.fail(error::label_too_long, k);
                    for (size_t i = from; i < to; ++i) {
                        char buf[utf8::max_width];
                        out.append(buf, utf8::encode(made.points[i], buf));
                    }
                } else {
                    label.clear();
                    for (size_t i = from; i < to; ++i) {
                        label.push_back(made.points[i]);
                    }
                    out += "xn--";
                    if (!detail::puny_encode(label, out)) {
                        made.fail(error::punycode, k);
                    }
                }
                if (o.verify_dns_length && out.size() - was > 63) {
                    made.fail(error::label_too_long, k);
                }
                if (o.verify_dns_length && out.size() == was) {
                    // the trailing dot of "example.com." is the root of
                    // the DNS, which a lookup does not carry either
                    made.fail(error::empty_label, k);
                }
            }
            if (o.verify_dns_length) {
                // the root label and the stop before it do not count
                size_t n = out.size() && out.back() == '.' ? out.size() - 1 : out.size();
                if (n < 1 || n > 253) {
                    made.fail_name(error::name_too_long, name.size());
                }
            }
            detail::idna_locate(made.reason, name.as_string_view(), o.transitional);
            return {string(out.data(), out.size()), made.reason};
        }
    }
}
