//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/txt/diff.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/txt/diff.h>
#include <src/txt/detail/diff.h>
#include <sgcl/core/detail/hash_bytes.h>
#include <sgcl/core/utf8.h>
#include <src/core/detail/text_simd.h>
#include <src/txt/detail/diff_budget.h>
#include <src/txt/detail/string_out.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace sgcl::inline v1::txt {
    namespace detail::diff {
        std::vector<Unit> lines_of(std::string_view s) {
            std::vector<Unit> out;
            out.reserve(size_t(std::count(s.begin(), s.end(), '\n')) + 1);
            // the ends of the lines 64 bytes a step, one scanner for the text
            // (a search per line paid its setup every few bytes)
            namespace ts = sgcl::detail::text_simd;
            auto ends = ts::block_scanner(s.data(), s.data() + s.size(), ts::small_set('\n'));
            size_t b = 0;
            while (b < s.size()) {
                size_t e = size_t(ends.next() - s.data());
                e = e == s.size() ? e : e + 1;
                out.push_back(Unit{b, e});
                b = e;
            }
            return out;
        }

        std::vector<Unit> words_of(std::string_view s) {
            std::vector<Unit> out;
            size_t i = 0;
            while (i < s.size()) {
                size_t b = i;
                if (space_char(s[i])) {
                    while (i < s.size() && space_char(s[i])) {
                        ++i;
                    }
                } else if (word_char(s, i)) {
                    while (i < s.size() && word_char(s, i)) {
                        i += utf8_length((unsigned char)s[i]);
                    }
                } else {
                    ++i;
                }
                if (i > s.size()) {
                    i = s.size();
                }
                out.push_back(Unit{b, i});
            }
            return out;
        }

        std::vector<Unit> chars_of(std::string_view s) {
            std::vector<Unit> out;
            size_t n = 0;   // counted first: the vector of its size, not grown (16 bytes a unit)
            for (size_t i = 0; i < s.size(); ++n) {
                i = std::min(s.size(), i + utf8_length((unsigned char)s[i]));
            }
            out.reserve(n);
            size_t i = 0;
            while (i < s.size()) {
                size_t n = utf8_length((unsigned char)s[i]);
                size_t e = std::min(s.size(), i + n);
                out.push_back(Unit{i, e});
                i = e;
            }
            return out;
        }

        bool same_but_space(std::string_view x, std::string_view y) noexcept {
            size_t i = 0, j = 0;
            for (;;) {
                while (i < x.size() && space_char(x[i])) {
                    ++i;
                }
                while (j < y.size() && space_char(y[j])) {
                    ++j;
                }
                if (i == x.size() || j == y.size()) {
                    return i == x.size() && j == y.size();
                }
                if (x[i++] != y[j++]) {
                    return false;
                }
            }
        }

        Interned intern(std::string_view a, const std::vector<Unit>& ua, std::string_view b,
                               const std::vector<Unit>& ub, bool ignore_ws) {
            // A slot is the unit's hash (its low 32 bits) and which unit it
            // is (its place among a's and then b's, plus one; 0 empty): 8
            // bytes, the unit's text and number read through it. A slot of
            // the hash, a pointer, a size and the number was 32 bytes, 64
            // to 128 a unit at the table's load (close-txt, the diff
            // fuzzing of 2026-10-14: 16 MB for 200 000 units)
            struct Slot {
                uint32_t hash;
                uint32_t unit;   // 0: empty
            };
            const size_t na = ua.size();
            size_t cap = 16;
            while (cap < (ua.size() + ub.size()) * 2) {
                cap <<= 1;
            }
            std::vector<Slot> table(cap, Slot{0, 0});
            std::string key;   // a unit without its white space
            Interned r;
            r.a.reserve(ua.size());
            r.b.reserve(ub.size());
            int next = 0;
            auto text_of = [&](size_t k) {
                const Unit& u = k < na ? ua[k] : ub[k - na];
                return k < na ? a.substr(u.begin, u.end - u.begin) : b.substr(u.begin, u.end - u.begin);
            };
            auto id_of = [&](size_t k) {
                std::string_view u = text_of(k);
                uint64_t h;
                if (ignore_ws) {
                    key.clear();
                    for (char c : u) {
                        if (!space_char(c)) {
                            key.push_back(c);
                        }
                    }
                    h = sgcl::detail::hash_bytes(key.data(), key.size());
                } else {
                    h = sgcl::detail::hash_bytes(u.data(), u.size());
                }
                const uint32_t h32 = uint32_t(h);
                for (size_t i = size_t(h) & (cap - 1);; i = (i + 1) & (cap - 1)) {
                    Slot& sl = table[i];
                    if (!sl.unit) {
                        sl = Slot{h32, uint32_t(k + 1)};
                        return next++;
                    }
                    if (sl.hash == h32) {
                        const size_t first = sl.unit - 1;
                        std::string_view t = text_of(first);
                        if (ignore_ws ? same_but_space(t, u) : t == u) {
                            return first < na ? r.a[first] : r.b[first - na];
                        }
                    }
                }
            };
            for (size_t k = 0; k < ua.size(); ++k) {
                r.a.push_back(id_of(k));
            }
            for (size_t k = 0; k < ub.size(); ++k) {
                r.b.push_back(id_of(na + k));
            }
            return r;
        }

        void patience(const std::vector<int>& a, const std::vector<int>& b, std::vector<char>& ca,
                             std::vector<char>& cb, size_t max_cost, size_t bytes) {
            Myers myers(a, b, ca, cb, max_cost, bytes);
            std::vector<std::array<size_t, 4>> todo{{0, a.size(), 0, b.size()}};
            while (!todo.empty()) {
                auto [a0, a1, b0, b1] = todo.back();
                todo.pop_back();
                while (a0 < a1 && b0 < b1 && a[a0] == b[b0]) {
                    ++a0;
                    ++b0;
                }
                while (a0 < a1 && b0 < b1 && a[a1 - 1] == b[b1 - 1]) {
                    --a1;
                    --b1;
                }
                if (a0 == a1 || b0 == b1) {
                    myers.run(a0, a1, b0, b1);
                    continue;
                }
                // unique in both
                std::unordered_map<int, std::array<long, 4>> seen;   // count a, count b, pos a, pos b
                for (size_t i = a0; i < a1; ++i) {
                    auto& s = seen[a[i]];
                    ++s[0];
                    s[2] = long(i);
                }
                for (size_t j = b0; j < b1; ++j) {
                    auto it = seen.find(b[j]);
                    if (it != seen.end()) {
                        ++it->second[1];
                        it->second[3] = long(j);
                    }
                }
                std::vector<std::pair<long, long>> pairs;   // (pos a, pos b), in a's order
                for (size_t i = a0; i < a1; ++i) {
                    auto& s = seen[a[i]];
                    if (s[0] == 1 && s[1] == 1) {
                        pairs.emplace_back(long(i), s[3]);
                    }
                }
                if (pairs.empty()) {
                    myers.run(a0, a1, b0, b1);
                    continue;
                }
                // the longest run increasing in b (patience sorting)
                std::vector<size_t> tails, prev(pairs.size(), SIZE_MAX);
                for (size_t k = 0; k < pairs.size(); ++k) {
                    size_t lo = 0, hi = tails.size();
                    while (lo < hi) {
                        size_t mid = (lo + hi) / 2;
                        if (pairs[tails[mid]].second < pairs[k].second) {
                            lo = mid + 1;
                        } else {
                            hi = mid;
                        }
                    }
                    if (lo > 0) {
                        prev[k] = tails[lo - 1];
                    }
                    if (lo == tails.size()) {
                        tails.push_back(k);
                    } else {
                        tails[lo] = k;
                    }
                }
                std::vector<std::pair<long, long>> anchors;
                for (size_t k = tails.back(); k != SIZE_MAX; k = prev[k]) {
                    anchors.push_back(pairs[k]);
                }
                std::reverse(anchors.begin(), anchors.end());
                // the gaps between the anchors, last first (so the stack takes them in order)
                size_t pa = a0, pb = b0;
                std::vector<std::array<size_t, 4>> gaps;
                for (auto [i, j] : anchors) {
                    gaps.push_back({pa, size_t(i), pb, size_t(j)});
                    pa = size_t(i) + 1;
                    pb = size_t(j) + 1;
                }
                gaps.push_back({pa, a1, pb, b1});
                for (size_t g = gaps.size(); g-- > 0;) {
                    todo.push_back(gaps[g]);
                }
            }
        }

        // The script from the marks, a unit's start by pos_a / pos_b (the
        // text's size past the last)
        template<class PosA, class PosB>
        std::vector<diff_edit> edits_by(size_t na, size_t nb, PosA pos_a, PosB pos_b, const std::vector<char>& ca,
                                        const std::vector<char>& cb) {
            std::vector<diff_edit> out;
            size_t i = 0, j = 0;
            while (i < na || j < nb) {
                size_t si = i, sj = j;
                while (i < na && j < nb && !ca[i] && !cb[j]) {
                    ++i;
                    ++j;
                }
                if (i > si) {
                    out.push_back(diff_edit{diff_kind::equal, pos_a(si), pos_a(i), pos_b(sj), pos_b(j)});
                }
                si = i;
                sj = j;
                while (i < na && ca[i]) {
                    ++i;
                }
                if (i > si) {
                    out.push_back(diff_edit{diff_kind::remove, pos_a(si), pos_a(i), pos_b(j), pos_b(j)});
                }
                while (j < nb && cb[j]) {
                    ++j;
                }
                if (j > sj) {
                    out.push_back(diff_edit{diff_kind::insert, pos_a(i), pos_a(i), pos_b(sj), pos_b(j)});
                }
                if (i == si && j == sj && (i < na || j < nb)) {
                    // unchanged on one side only, which a script never leaves: guard the loop
                    break;
                }
            }
            return out;
        }

        std::vector<diff_edit> edits(const std::vector<Unit>& ua, const std::vector<Unit>& ub,
                                            const std::vector<char>& ca, const std::vector<char>& cb, size_t a_size,
                                            size_t b_size) {
            auto pos_a = [&](size_t k) { return k < ua.size() ? ua[k].begin : a_size; };
            auto pos_b = [&](size_t k) { return k < ub.size() ? ub[k].begin : b_size; };
            return edits_by(ua.size(), ub.size(), pos_a, pos_b, ca, cb);
        }

        // ---- diff_chars (close-txt T9) ----
        // A code point's unit as a number that two units share exactly when
        // their bytes are equal, with no table of them: a valid sequence is
        // its code point; any other (a unit as chars_of takes it: the
        // lead's length or the text's end) its bytes, numbered past U+10FFFF
        // by its lead's length and its own (under 2^29 numbers in all)
        uint32_t char_id(std::string_view s, size_t i, size_t len) noexcept {
            const unsigned char lead = (unsigned char)s[i];
            if (lead < 0x80) {
                return lead;
            }
            auto [c, w] = utf8::decode(s, i);
            if (w == len && !(c == utf8::replacement && w == 1)) {
                return uint32_t(c);
            }
            uint32_t bytes = 0;
            for (size_t k = 1; k < len; ++k) {
                bytes = bytes << 8 | (unsigned char)s[i + k];
            }
            const size_t full = utf8_length(lead);
            // the ranges one after another: for each length of a lead (4, 3,
            // 2, then a byte 0x80-0xBF alone), its units of each length from
            // the full one down, a lead's low bits and the bytes after it
            constexpr uint32_t Four = 0;
            constexpr uint32_t Three = Four + (1u << 28) + (1u << 20) + (1u << 12) + (1u << 4);
            constexpr uint32_t Two = Three + (1u << 20) + (1u << 12) + (1u << 4);
            constexpr uint32_t One = Two + (1u << 13) + (1u << 5);
            const uint32_t base = 0x110000;
            uint32_t at;
            if (full == 4) {
                const uint32_t b = lead & 0x0F;
                at = Four + (len == 4 ? (b << 24 | bytes)
                           : len == 3 ? (1u << 28) + (b << 16 | bytes)
                           : len == 2 ? (1u << 28) + (1u << 20) + (b << 8 | bytes)
                                      : (1u << 28) + (1u << 20) + (1u << 12) + b);
            } else if (full == 3) {
                const uint32_t b = lead & 0x0F;
                at = Three + (len == 3 ? (b << 16 | bytes) : len == 2 ? (1u << 20) + (b << 8 | bytes) : (1u << 20) + (1u << 12) + b);
            } else if (full == 2) {
                const uint32_t b = lead & 0x1F;
                at = Two + (len == 2 ? (b << 8 | bytes) : (1u << 13) + b);
            } else {
                at = One + (lead & 0x3F);   // a byte 0x80-0xBF alone
            }
            static_assert(uint64_t(0x110000) + One + 64 < (uint64_t(1) << 31), "the numbers fit an int");
            return base + at;
        }

        // the units' starts and numbers, sized exactly (a pass to count them)
        void char_units(std::string_view s, std::vector<uint32_t>& begin, std::vector<int>& id, bool ignore_ws) {
            size_t n = 0;
            for (size_t i = 0; i < s.size(); ++n) {
                i = std::min(s.size(), i + utf8_length((unsigned char)s[i]));
            }
            begin.reserve(n);
            id.reserve(n);
            for (size_t i = 0; i < s.size();) {
                size_t e = std::min(s.size(), i + utf8_length((unsigned char)s[i]));
                begin.push_back(uint32_t(i));
                id.push_back(ignore_ws && space_char(s[i]) ? int(' ') : int(char_id(s, i, e - i)));
                i = e;
            }
        }

        void slide(const std::vector<int>& a, std::vector<char>& ca, const std::vector<int>& b,
                          std::vector<char>& cb) {
            // the position in b of each unchanged unit of a's, walking both
            auto one = [](const std::vector<int>& x, std::vector<char>& cx, const std::vector<int>& y,
                          const std::vector<char>& cy) {
                size_t i = 0, j = 0;   // j: the next unit of y, kept level with i
                while (i < x.size()) {
                    if (!cx[i]) {
                        while (j < y.size() && cy[j]) {
                            ++j;
                        }
                        ++i;
                        ++j;
                        continue;
                    }
                    size_t start = i;
                    while (i < x.size() && cx[i]) {
                        ++i;
                    }
                    // the run [start, i) of x; y's changes waiting at j?
                    bool other = j < y.size() && cy[j];
                    while (!other && i < x.size() && !cx[i] && x[start] == x[i]) {
                        cx[start] = 0;
                        cx[i] = 1;
                        ++start;
                        ++i;
                        ++j;   // the unit that left the run is matched with the next of y's
                        other = j < y.size() && cy[j];
                        while (i < x.size() && cx[i]) {
                            ++i;   // joined the run after it
                        }
                    }
                }
            };
            one(a, ca, b, cb);
            one(b, cb, a, ca);
        }

        Script make_script(std::string_view a, std::string_view b, std::vector<Unit> ua, std::vector<Unit> ub,
                             const diff_options& o) {
            Script s;
            s.ua = std::move(ua);
            s.ub = std::move(ub);
            Interned in = intern(a, s.ua, b, s.ub, o.ignore_whitespace);
            s.ca.assign(in.a.size(), 0);
            s.cb.assign(in.b.size(), 0);
            run_script(in.a, in.b, s.ca, s.cb, o, a.size() + b.size());
            return s;
        }

        void run_script(const std::vector<int>& a, const std::vector<int>& b, std::vector<char>& ca, std::vector<char>& cb,
                        const diff_options& o, size_t bytes) {
            size_t cost = o.max_cost;
            if (!cost) {
                // xdiff's: the square root of the units and three, at least 256
                cost = size_t(std::sqrt(double(a.size() + b.size() + 3)));
                cost = cost < 256 ? 256 : cost;
            }
            if (o.algorithm == diff_algorithm::patience) {
                patience(a, b, ca, cb, cost, bytes);
            } else {
                Myers(a, b, ca, cb, cost, bytes).run(0, a.size(), 0, b.size());
            }
            slide(a, ca, b, cb);
        }

        vector<diff_edit> to_vector(const std::vector<diff_edit>& e) {
            vector<diff_edit> out;
            out.reserve(e.size());
            for (const diff_edit& x : e) {
                out.push_back(x);
            }
            return out;
        }

        void range(StringOut& out, size_t start, size_t count) {
            // a range of no lines names the line before it
            out += std::to_string(count == 0 ? start : start + 1);
            if (count != 1) {
                out += ',';
                out += std::to_string(count);
            }
        }

        string unified(std::string_view a, std::string_view b, const unified_options& o) {
            diff_options d{o.algorithm, o.ignore_whitespace, o.max_cost};
            Script s = make_script(a, b, lines_of(a), lines_of(b), d);
            size_t na = s.ua.size(), nb = s.ub.size();
            // the changes as runs of lines: (a0, a1, b0, b1)
            struct Change {
                size_t a0, a1, b0, b1;
            };
            std::vector<Change> changes;
            size_t i = 0, j = 0;
            while (i < na || j < nb) {
                if (i < na && j < nb && !s.ca[i] && !s.cb[j]) {
                    ++i;
                    ++j;
                    continue;
                }
                Change c{i, i, j, j};
                while (i < na && s.ca[i]) {
                    ++i;
                }
                while (j < nb && s.cb[j]) {
                    ++j;
                }
                c.a1 = i;
                c.b1 = j;
                if (c.a0 == c.a1 && c.b0 == c.b1) {
                    break;
                }
                changes.push_back(c);
            }
            if (changes.empty()) {
                return string();
            }
            // the patch straight into its string (DESIGN 1028)
            StringOut out;
            out += "--- ";
            out += o.old_name.as_string_view();
            out += "\n+++ ";
            out += o.new_name.as_string_view();
            out += '\n';
            size_t ctx = o.context;
            auto line_a = [&](size_t k) { return a.substr(s.ua[k].begin, s.ua[k].end - s.ua[k].begin); };
            auto line_b = [&](size_t k) { return b.substr(s.ub[k].begin, s.ub[k].end - s.ub[k].begin); };
            auto put = [&](char mark, std::string_view l) {
                out.push_back(mark);
                out.append(l);
                if (l.empty() || l.back() != '\n') {
                    out.append("\n\\ No newline at end of file\n");
                }
            };
            size_t k = 0;
            while (k < changes.size()) {
                // a hunk: changes whose gaps are at most twice the context
                size_t last = k;
                while (last + 1 < changes.size() && changes[last + 1].a0 - changes[last].a1 <= 2 * ctx) {
                    ++last;
                }
                size_t ha0 = changes[k].a0 >= ctx ? changes[k].a0 - ctx : 0;
                size_t hb0 = changes[k].b0 - (changes[k].a0 - ha0);
                size_t ha1 = std::min(na, changes[last].a1 + ctx);
                size_t hb1 = changes[last].b1 + (ha1 - changes[last].a1);
                out += "@@ -";
                range(out, ha0, ha1 - ha0);
                out += " +";
                range(out, hb0, hb1 - hb0);
                out += " @@\n";
                size_t pa = ha0;
                for (size_t c = k; c <= last; ++c) {
                    while (pa < changes[c].a0) {
                        put(' ', line_a(pa));
                        ++pa;
                    }
                    for (size_t x = changes[c].a0; x < changes[c].a1; ++x) {
                        put('-', line_a(x));
                    }
                    for (size_t y = changes[c].b0; y < changes[c].b1; ++y) {
                        put('+', line_b(y));
                    }
                    pa = changes[c].a1;
                }
                while (pa < ha1) {
                    put(' ', line_a(pa));
                    ++pa;
                }
                k = last + 1;
            }
            return out.finish();
        }

        bool parse_number(std::string_view s, size_t& i, size_t& v) noexcept {
            size_t b = i;
            v = 0;
            while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
                if (v > (MaxHunkNumber - 9) / 10) {
                    return false;
                }
                v = v * 10 + size_t(s[i] - '0');
                ++i;
            }
            return i > b;
        }

        bool parse_header(std::string_view h, Hunk& out) noexcept {
            size_t i = 0;
            if (h.substr(0, 4) != "@@ -") {
                return false;
            }
            i = 4;
            if (!parse_number(h, i, out.old_start)) {
                return false;
            }
            out.old_count = 1;
            if (i < h.size() && h[i] == ',') {
                ++i;
                if (!parse_number(h, i, out.old_count)) {
                    return false;
                }
            }
            if (h.substr(i, 2) != " +") {
                return false;
            }
            i += 2;
            if (!parse_number(h, i, out.new_start)) {
                return false;
            }
            out.new_count = 1;
            if (i < h.size() && h[i] == ',') {
                ++i;
                if (!parse_number(h, i, out.new_count)) {
                    return false;
                }
            }
            return h.substr(i, 3) == " @@";
        }

        optional<patch_error> parse_patch(std::string_view patch, std::vector<Hunk>& hunks) {
            std::vector<Line> lines = split_lines(patch);
            size_t k = 0;
            // the first file: a --- line and a +++ line (or straight to the hunks)
            while (k < lines.size() && lines[k].text.substr(0, 3) != "@@ ") {
                if (lines[k].text.substr(0, 4) == "--- " && k + 1 < lines.size() && lines[k + 1].text.substr(0, 4) == "+++ ") {
                    k += 2;
                    break;
                }
                ++k;
            }
            while (k < lines.size()) {
                std::string_view t = lines[k].text;
                if (t.substr(0, 4) == "--- " || t.substr(0, 5) == "diff ") {
                    break;   // the next file's
                }
                if (t.substr(0, 3) != "@@ ") {
                    ++k;
                    continue;
                }
                Hunk h;
                h.at = k + 1;
                if (!parse_header(t, h)) {
                    return patch_error(hunks.size() + 1, k + 1, "a hunk header that is not @@ -l,c +l,c @@");
                }
                ++k;
                size_t old_seen = 0, new_seen = 0;
                while (k < lines.size() && (old_seen < h.old_count || new_seen < h.new_count)) {
                    std::string_view l = lines[k].text;
                    char mark = l.empty() ? ' ' : l[0];
                    if (mark == '\\') {
                        // "\ No newline at end of file": the line before has none
                        if (!h.lines.empty()) {
                            h.lines.back().newline = false;
                        }
                        ++k;
                        continue;
                    }
                    if (mark != ' ' && mark != '-' && mark != '+') {
                        return patch_error(hunks.size() + 1, k + 1, "a hunk line that is not ' ', '-' or '+'");
                    }
                    h.kinds.push_back(mark);
                    h.lines.push_back(Line{l.empty() ? l : l.substr(1), true});
                    if (mark != '+') {
                        ++old_seen;
                    }
                    if (mark != '-') {
                        ++new_seen;
                    }
                    ++k;
                }
                if (old_seen != h.old_count || new_seen != h.new_count) {
                    return patch_error(hunks.size() + 1, h.at, "a hunk shorter than its header says");
                }
                // a marker right after the last line
                if (k < lines.size() && !lines[k].text.empty() && lines[k].text[0] == '\\') {
                    if (!h.lines.empty()) {
                        h.lines.back().newline = false;
                    }
                    ++k;
                }
                hunks.push_back(std::move(h));
            }
            if (hunks.empty()) {
                return patch_error(0, 0, "no hunk");
            }
            return nullopt;
        }

        std::vector<Region> regions(std::string_view base, const std::vector<Unit>& ubase, std::string_view side,
                                           const std::vector<Unit>& uside) {
            Script s = make_script(base, side, ubase, uside, diff_options{});
            std::vector<Region> out;
            size_t i = 0, j = 0;
            while (i < s.ua.size() || j < s.ub.size()) {
                if (i < s.ua.size() && j < s.ub.size() && !s.ca[i] && !s.cb[j]) {
                    ++i;
                    ++j;
                    continue;
                }
                Region r{i, i, j, j};
                while (i < s.ua.size() && s.ca[i]) {
                    ++i;
                }
                while (j < s.ub.size() && s.cb[j]) {
                    ++j;
                }
                r.b1 = i;
                r.s1 = j;
                if (r.b0 == r.b1 && r.s0 == r.s1) {
                    break;
                }
                out.push_back(r);
            }
            return out;
        }

        bool has_alnum(std::string_view t) noexcept {
            for (char c : t) {
                if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) {
                    return true;
                }
            }
            return false;
        }

        string merge(std::string_view base, std::string_view ours, std::string_view theirs,
                                 const merge_options& o, size_t& conflicts) {
            std::vector<Unit> ub = lines_of(base), uo = lines_of(ours), ut = lines_of(theirs);
            std::vector<Region> ro = regions(base, ub, ours, uo), rt = regions(base, ub, theirs, ut);
            auto text = [](std::string_view s, const std::vector<Unit>& u, size_t a, size_t b) {
                if (a >= b) {
                    return std::string_view();
                }
                return s.substr(u[a].begin, u[b - 1].end - u[a].begin);
            };
            // a side's lines for base lines [b0, b1), its regions inside applied
            auto side_text = [&](std::string_view s, const std::vector<Unit>& u, const std::vector<Region>& r,
                                 size_t first, size_t last, size_t b0, size_t b1) {
                std::string out;
                size_t pb = b0;
                for (size_t k = first; k < last; ++k) {
                    out.append(text(base, ub, pb, r[k].b0));
                    out.append(text(s, u, r[k].s0, r[k].s1));
                    pb = r[k].b1;
                }
                out.append(text(base, ub, pb, b1));
                return out;
            };
            // the merge as pieces: text both sides agree on, and conflicts
            using Piece = MergePiece;
            std::vector<Piece> pieces;
            auto plain = [&](std::string_view t) {
                if (t.empty()) {
                    return;
                }
                if (!pieces.empty() && !pieces.back().conflict) {
                    pieces.back().text.append(t);
                } else {
                    pieces.push_back(Piece{false, std::string(t), {}, {}, {}});
                }
            };
            size_t pb = 0, io = 0, it = 0;
            while (io < ro.size() || it < rt.size()) {
                // the next block: regions of both sides that meet, chained
                bool from_ours = it >= rt.size() || (io < ro.size() && ro[io].b0 <= rt[it].b0);
                size_t b0 = from_ours ? ro[io].b0 : rt[it].b0;
                size_t b1 = from_ours ? ro[io].b1 : rt[it].b1;
                size_t eo = io, et = it;
                if (from_ours) {
                    ++eo;
                } else {
                    ++et;
                }
                bool grew = true;
                while (grew) {
                    grew = false;
                    // regions of the two sides meet when their base ranges intersect or touch (no
                    // unchanged line between them), as git's merge has it
                    while (eo < ro.size() && ro[eo].b0 <= b1) {
                        b1 = std::max(b1, ro[eo].b1);
                        ++eo;
                        grew = true;
                    }
                    while (et < rt.size() && rt[et].b0 <= b1) {
                        b1 = std::max(b1, rt[et].b1);
                        ++et;
                        grew = true;
                    }
                }
                plain(text(base, ub, pb, b0));
                bool ours_changed = eo > io, theirs_changed = et > it;
                std::string so = side_text(ours, uo, ro, io, eo, b0, b1);
                std::string st = side_text(theirs, ut, rt, it, et, b0, b1);
                if (!theirs_changed) {
                    plain(so);
                } else if (!ours_changed || so == st) {
                    plain(st);
                } else {
                    pieces.push_back(Piece{true, {}, so, std::string(text(base, ub, b0, b1)), st});
                }
                pb = b1;
                io = eo;
                it = et;
            }
            plain(text(base, ub, pb, ub.size()));
            if (!o.diff3) {
                pieces = refine(pieces);
            }
            // the merge straight into its string (DESIGN 1028)
            StringOut out;
            conflicts = 0;
            auto ensure_newline = [&](StringOut& t) {
                if (!t.empty() && t.back() != '\n') {
                    t.push_back('\n');
                }
            };
            for (const Piece& p : pieces) {
                if (!p.conflict) {
                    out.append(p.text);
                    continue;
                }
                ++conflicts;
                ensure_newline(out);
                out += "<<<<<<< ";
                out += o.ours_label.as_string_view();
                out += '\n';
                out.append(p.ours);
                ensure_newline(out);
                if (o.diff3) {
                    out += "||||||| ";
                    out += o.base_label.as_string_view();
                    out += '\n';
                    out.append(p.base);
                    ensure_newline(out);
                }
                out += "=======\n";
                out.append(p.theirs);
                ensure_newline(out);
                out += ">>>>>>> ";
                out += o.theirs_label.as_string_view();
                out += '\n';
            }
            return out.finish();
        }
    }

    expected<string, patch_error> apply_patch(string_view text, string_view patch,
                                                     const patch_options& o) {
        std::vector<detail::diff::Hunk> hunks;
        if (auto e = detail::diff::parse_patch(patch, hunks)) {
            return unexpected<patch_error>(*e);
        }
        optional<patch_error> err;
        string out = detail::diff::apply(text, hunks, o, err);
        if (err) {
            return unexpected<patch_error>(*err);
        }
        return out;
    }

    string unified_diff(string_view a, string_view b, const unified_options& o) {
        return detail::diff::unified(a, b, o);
    }

    merge_result merge3(string_view base, string_view ours, string_view theirs,
                               const merge_options& o) {
        merge_result r;
        r.text = detail::diff::merge(base, ours, theirs, o, r.conflicts);
        return r;
    }
}

namespace sgcl::inline v1::txt {
    namespace detail::diff {
        constinit std::atomic<size_t> diff_work_floor{DiffWorkFloor};
        constinit std::atomic<size_t> diff_work_per_byte{DiffWorkPerByte};

        void Myers::run(size_t a0, size_t a1, size_t b0, size_t b1) {
            // an explicit stack of ranges: the recursion of the halves
            std::vector<std::array<size_t, 4>> todo{{a0, a1, b0, b1}};
            while (!todo.empty()) {
                auto [x0, x1, y0, y1] = todo.back();
                todo.pop_back();
                while (x0 < x1 && y0 < y1 && _a[x0] == _b[y0]) {
                    ++x0;
                    ++y0;
                }
                while (x0 < x1 && y0 < y1 && _a[x1 - 1] == _b[y1 - 1]) {
                    --x1;
                    --y1;
                }
                if (x0 == x1) {
                    for (size_t j = y0; j < y1; ++j) {
                        _cb[j] = 1;
                    }
                    continue;
                }
                if (y0 == y1) {
                    for (size_t i = x0; i < x1; ++i) {
                        _ca[i] = 1;
                    }
                    continue;
                }
                size_t sx, sy, ex, ey;
                middle_snake(x0, x1, y0, y1, sx, sy, ex, ey);
                todo.push_back({ex, x1, ey, y1});
                todo.push_back({x0, sx, y0, sy});
            }
        }

        bool Myers::cut(long d, long n, long m, long off, long& cx, long& cy) const noexcept {
            long best = 0;
            for (long k = -d; k <= d; k += 2) {
                long x = _vf[size_t(off + k)], y = x - k;
                if (x <= n && y >= 0 && y <= m && x + y > best && x + y < n + m) {
                    best = x + y;
                    cx = x;
                    cy = y;
                }
            }
            for (long kr = -d; kr <= d; kr += 2) {
                long x = _vb[size_t(off + kr)], y = x - kr;
                if (x <= n && y >= 0 && y <= m && x + y > best && x + y < n + m) {
                    best = x + y;
                    cx = n - x;
                    cy = m - y;
                }
            }
            return best > 0;
        }

        void Myers::middle_snake(size_t a0, size_t a1, size_t b0, size_t b1, size_t& sx, size_t& sy, size_t& ex,
                          size_t& ey) {
            long n = long(a1 - a0), m = long(b1 - b0);
            long delta = n - m;
            bool odd = delta & 1;
            long max = (n + m + 1) / 2 + 1;
            long limit = max;
            const size_t cost = _work > _budget ? 0 : _max_cost;   // past the call's work: cut at once
            if (cost < size_t(max)) {
                limit = cost ? long(cost) : 1;
            }
            long off = limit + 1;
            if (_vf.size() < size_t(2 * off + 2)) {
                _vf.resize(size_t(2 * off + 2));
                _vb.resize(size_t(2 * off + 2));
            }
            _vf[size_t(off + 1)] = 0;
            _vb[size_t(off + 1)] = 0;
            for (long d = 0; d <= limit; ++d) {
                for (long k = -d; k <= d; k += 2) {
                    long x;
                    if (k == -d || (k != d && _vf[size_t(off + k - 1)] < _vf[size_t(off + k + 1)])) {
                        x = _vf[size_t(off + k + 1)];
                    } else {
                        x = _vf[size_t(off + k - 1)] + 1;
                    }
                    long y = x - k;
                    long x_start = x, y_start = y;
                    while (x < n && y < m && _a[a0 + size_t(x)] == _b[b0 + size_t(y)]) {
                        ++x;
                        ++y;
                    }
                    _work += size_t(x - x_start) + 1;
                    _vf[size_t(off + k)] = x;
                    long kr = delta - k;
                    if (odd && kr >= -(d - 1) && kr <= d - 1 && x + _vb[size_t(off + kr)] >= n) {
                        sx = a0 + size_t(x_start);
                        sy = b0 + size_t(y_start);
                        ex = a0 + size_t(x);
                        ey = b0 + size_t(y);
                        return;
                    }
                }
                for (long kr = -d; kr <= d; kr += 2) {
                    long x;
                    if (kr == -d || (kr != d && _vb[size_t(off + kr - 1)] < _vb[size_t(off + kr + 1)])) {
                        x = _vb[size_t(off + kr + 1)];
                    } else {
                        x = _vb[size_t(off + kr - 1)] + 1;
                    }
                    long y = x - kr;
                    long x_start = x, y_start = y;
                    while (x < n && y < m && _a[a1 - 1 - size_t(x)] == _b[b1 - 1 - size_t(y)]) {
                        ++x;
                        ++y;
                    }
                    _work += size_t(x - x_start) + 1;
                    _vb[size_t(off + kr)] = x;
                    long k = delta - kr;
                    if (!odd && k >= -d && k <= d && x + _vf[size_t(off + k)] >= n) {
                        sx = a0 + size_t(n - x);
                        sy = b0 + size_t(m - y);
                        ex = a0 + size_t(n - x_start);
                        ey = b0 + size_t(m - y_start);
                        return;
                    }
                }
                long cx = 0, cy = 0;
                if ((size_t(d) >= _max_cost || _work > _budget) && cut(d, n, m, off, cx, cy)) {
                    sx = ex = a0 + size_t(cx);
                    sy = ey = b0 + size_t(cy);
                    return;
                }
            }
            // A snake always meets within (n+m+1)/2 steps, so this is
            // reached only at the cost with no point strictly inside to
            // cut at: the part is cut in the middle, both halves smaller
            // and the script still right
            sx = ex = a0 + size_t((n + 1) / 2);
            sy = ey = b0 + size_t(m / 2);
        }
    }
}

namespace sgcl::inline v1::txt {
    namespace detail::diff {
        bool word_char(std::string_view s, size_t i) noexcept {
            unsigned char c = (unsigned char)s[i];
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c >= 0x80;
        }

        Myers::Myers(const std::vector<int>& a, const std::vector<int>& b, std::vector<char>& ca, std::vector<char>& cb,
              size_t max_cost, size_t bytes)
        : _a(a)
        , _b(b)
        , _ca(ca)
        , _cb(cb)
        , _max_cost(max_cost)
        , _budget(max_cost == SIZE_MAX ? SIZE_MAX
                                       : diff_work_floor.load(std::memory_order_relaxed)
                                             + diff_work_per_byte.load(std::memory_order_relaxed) * bytes) {
        }
    }

    vector<diff_edit> diff_lines(string_view a, string_view b, const diff_options& o) {
        using namespace detail::diff;
        Script s = make_script(a, b, lines_of(a), lines_of(b), o);
        return to_vector(edits(s.ua, s.ub, s.ca, s.cb, a.size(), b.size()));
    }

    vector<diff_edit> diff_words(string_view a, string_view b, const diff_options& o) {
        using namespace detail::diff;
        Script s = make_script(a, b, words_of(a), words_of(b), o);
        return to_vector(edits(s.ua, s.ub, s.ca, s.cb, a.size(), b.size()));
    }

    vector<diff_edit> diff_chars(string_view a, string_view b, const diff_options& o) {
        // the code points numbered as they are (char_id) and placed by a
        // start of 4 bytes: 9 bytes a code point with the marks, where the
        // units of 16 bytes and an open-addressing table of them for the
        // numbers were 84-101 bytes an input byte (close-txt T9). Equal
        // code points are equal bytes, so the numbers are what intern gives
        // but for their values; under ignore_whitespace a white space
        // character is empty without its white space, so all of them are
        // one number (same_but_space)
        using namespace detail::diff;
        std::vector<uint32_t> ba, bb;
        std::vector<int> ia, ib;
        char_units(a, ba, ia, o.ignore_whitespace);
        char_units(b, bb, ib, o.ignore_whitespace);
        std::vector<char> ca(ia.size(), 0), cb(ib.size(), 0);
        run_script(ia, ib, ca, cb, o, a.size() + b.size());
        auto pos_a = [&](size_t k) { return k < ba.size() ? size_t(ba[k]) : a.size(); };
        auto pos_b = [&](size_t k) { return k < bb.size() ? size_t(bb[k]) : b.size(); };
        return to_vector(edits_by(ia.size(), ib.size(), pos_a, pos_b, ca, cb));
    }

    namespace detail::diff {
        std::vector<Line> split_lines(std::string_view s) {
            std::vector<Line> out;
            out.reserve(size_t(std::count(s.begin(), s.end(), '\n')) + 1);
            namespace ts = sgcl::detail::text_simd;
            auto ends = ts::block_scanner(s.data(), s.data() + s.size(), ts::small_set('\n'));
            size_t b = 0;
            while (b < s.size()) {
                size_t e = size_t(ends.next() - s.data());
                if (e == s.size()) {
                    out.push_back(Line{s.substr(b), false});
                    break;
                }
                out.push_back(Line{s.substr(b, e - b), true});
                b = e + 1;
            }
            return out;
        }

        string apply(std::string_view text, const std::vector<Hunk>& hunks, const patch_options& o,
                                 optional<patch_error>& err) {
            std::vector<Line> lines = split_lines(text);
            // the text straight into its string (DESIGN 1028); the room a
            // hint of an eighth more than the text, as before
            StringOut out;
            out.reserve(text.size() + text.size() / 8);
            auto put = [&out](const Line& l) {
                out.append(l.text);
                if (l.newline) {
                    out.push_back('\n');
                }
            };
            long offset = 0;
            size_t floor = 0;        // a hunk applies after the one before: the text's lines from here are not out yet
            size_t hunk_no = 0;
            for (const Hunk& h : hunks) {
                ++hunk_no;
                std::vector<Line> old_lines, new_lines;
                std::vector<char> old_kind, new_kind;
                for (size_t k = 0; k < h.lines.size(); ++k) {
                    char mark = h.kinds[k];
                    if (o.reverse) {
                        mark = mark == '-' ? '+' : mark == '+' ? '-' : ' ';
                    }
                    if (mark != '+') {
                        old_lines.push_back(h.lines[k]);
                        old_kind.push_back(mark);
                    }
                    if (mark != '-') {
                        new_lines.push_back(h.lines[k]);
                        new_kind.push_back(mark);
                    }
                }
                size_t start = o.reverse ? h.new_start : h.old_start;
                size_t count = o.reverse ? h.new_count : h.old_count;
                long expected = long(count == 0 ? start : start - (start > 0 ? 1 : 0)) + offset;
                bool done = false;
                // as patch(1): the context at the hunk's ends bounds the fuzz (lines dropped at both ends), and a
                // hunk with context at one end only was made at the other end of the text
                size_t prefix = 0, suffix = 0;
                while (prefix < h.kinds.size() && h.kinds[prefix] == ' ') {
                    ++prefix;
                }
                while (suffix < h.kinds.size() - prefix && h.kinds[h.kinds.size() - 1 - suffix] == ' ') {
                    ++suffix;
                }
                size_t blocks = 0;
                for (size_t k = 0; k < h.kinds.size(); ++k) {
                    blocks += h.kinds[k] != ' ' && (k == 0 || h.kinds[k - 1] == ' ');
                }
                // (patch(1) anchors a hunk without leading context only when it changes one run of lines)
                bool at_start = blocks == 1 && prefix == 0 && suffix > 0;
                bool at_end = blocks > 0 && suffix == 0 && prefix > 0;
                size_t old_suffix = 0;   // patch(1) bounds the fuzz by the old side's trailing context
                while (old_suffix < old_kind.size() && old_kind[old_kind.size() - 1 - old_suffix] == ' ') {
                    ++old_suffix;
                }
                size_t max_fuzz = std::min(o.fuzz, std::min(prefix, old_suffix));
                size_t size = old_lines.size();
                for (size_t fuzz = 0; fuzz <= max_fuzz && !done; ++fuzz) {
                    // the hunk stands at s, its first and last fuzz lines (context) not compared
                    if (size > lines.size() || (fuzz > 0 && size <= 2 * fuzz)) {
                        break;
                    }
                    long limit = long(lines.size() - size);
                    // The places from the one the numbers say outwards. A
                    // place past the text's ends is brought to just past
                    // them, which keeps the order of the places tried and
                    // the steps to the text's lines: from a start of 10^15
                    // over a few lines the search stepped 10^15 times
                    // before the first place it could try (the audit of
                    // 2026-10-09, txt-unicode 5; the diff fuzz run of
                    // 2026-10-11)
                    const long near = std::min(std::max(expected, long(floor) - 1), limit + 1);
                    const long farthest = std::max(near - long(floor), limit - near);
                    for (long step = 0; step <= farthest && !done; ++step) {
                        for (int side = 0; side < 2 && !done; ++side) {
                            long p = side == 0 ? near + step : near - step;
                            if ((side == 1 && step == 0) || p < long(floor) || p > limit || (size == 0 && p != expected)) {
                                continue;   // (a hunk of no old lines goes where its numbers say)
                            }
                            bool match = true;
                            for (size_t q = fuzz; q < size - fuzz && match; ++q) {
                                match = same(lines[size_t(p) + q], old_lines[q]);
                            }
                            // a new side whose last line has no line feed ends the text: the hunk must too
                            bool ends = size_t(p) + size == lines.size();
                            if (match && !new_lines.empty() && !new_lines.back().newline && !ends) {
                                match = false;
                            }
                            if (match && ((at_start && (p != long(floor) || !out.empty())) || (at_end && !ends))) {
                                match = false;
                            }
                            if (!match) {
                                continue;
                            }
                            // context lines are the text's (the fuzzed ones too), the rest the patch's
                            for (size_t k = floor; k < size_t(p); ++k) {
                                put(lines[k]);
                            }
                            size_t at = size_t(p);
                            for (size_t k = 0; k < h.lines.size(); ++k) {
                                char mark = h.kinds[k];
                                if (o.reverse) {
                                    mark = mark == '-' ? '+' : mark == '+' ? '-' : ' ';
                                }
                                if (mark == ' ') {
                                    Line l = lines[at++];
                                    if (at == size_t(p) + size && !new_lines.back().newline && new_kind.back() == ' ') {
                                        l.newline = false;
                                    }
                                    put(l);
                                } else if (mark == '-') {
                                    ++at;
                                } else {
                                    put(h.lines[k]);
                                }
                            }
                            offset = p - long(count == 0 ? start : start - (start > 0 ? 1 : 0));
                            floor = size_t(p) + size;
                            done = true;
                        }
                    }
                }
                if (!done) {
                    err = patch_error(hunk_no, h.at, "a hunk whose lines are not in the text");
                    return string();
                }
            }
            for (size_t k = floor; k < lines.size(); ++k) {
                put(lines[k]);
            }
            return out.finish();
        }

        size_t line_count(std::string_view t) noexcept {
            size_t n = size_t(std::count(t.begin(), t.end(), '\n'));
            return n + (!t.empty() && t.back() != '\n' ? 1 : 0);
        }
    }
}
