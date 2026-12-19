//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/txt/diff.h>          // diff_edit, the options
#include <src/txt/detail/string_out.h>   // StringOut: a script straight into its string

#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

// The machinery of sgcl/txt/diff.h, the library's alone (RULES §5 "The
// compiled library", DESIGN 1028): the units of a text, Myers' search and
// patience diff, the scripts, the unified format, patches and the three-way
// merge. No inline code of the public header uses it.
namespace sgcl::inline v1::txt {
    namespace detail::diff {
        struct Unit {
            size_t begin, end;   // bytes
        };

        // the lines of a text, each with its line feed
        SGCL_API std::vector<Unit> lines_of(std::string_view s);

        inline size_t utf8_length(unsigned char c) noexcept {
            return c < 0x80 ? 1 : c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
        }

        SGCL_API bool word_char(std::string_view s, size_t i) noexcept;

        inline bool space_char(char c) noexcept {
            return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
        }

        // words: runs of letters and digits (and of what is not ASCII), runs
        // of white space, each other character alone
        SGCL_API std::vector<Unit> words_of(std::string_view s);

        SGCL_API std::vector<Unit> chars_of(std::string_view s);

        // the units as numbers, equal units one number
        struct Interned {
            std::vector<int> a, b;
        };

        // equal but for white space
        SGCL_API bool same_but_space(std::string_view x, std::string_view y) noexcept;

        // an open-addressing table of the distinct units, each its first
        // occurrence (no copy of the texts)
        SGCL_API Interned intern(std::string_view a, const std::vector<Unit>& ua, std::string_view b,
                               const std::vector<Unit>& ub, bool ignore_ws);

        // Myers' algorithm in linear space (Myers 1986, 4b): the units of a and
        // b changed, marked
        class Myers {
        public:
            // `bytes`: the two texts' length in bytes, what the work budget
            // is counted by
            SGCL_API Myers(const std::vector<int>& a, const std::vector<int>& b, std::vector<char>& ca, std::vector<char>& cb,
                  size_t max_cost, size_t bytes);

            SGCL_API void run(size_t a0, size_t a1, size_t b0, size_t b1);

            // the work done so far, every part together (the budget's measure)
            size_t work() const noexcept {
                return _work;
            }

        private:
            const std::vector<int>& _a;
            const std::vector<int>& _b;
            std::vector<char>& _ca;
            std::vector<char>& _cb;
            size_t _max_cost;
            std::vector<long> _vf, _vb;
            // The work of the whole call (DESIGN 1013): the diagonals the
            // searches step on and the units their snakes pass, every part
            // together, within diff_work_per_byte a byte of the two texts and
            // diff_work_floor (a diff of lines or words gets the room its
            // bytes pay for; by code points of one byte, a unit a byte). Past it every part left is cut at its first
            // step, as the cost cuts one (a script still right, not the
            // shortest): each cut takes what its furthest path reached, so
            // the rest is linear. The cost per part alone was O(N^1.5) in
            // all (two random texts of a megabyte by code points: 9.3 s).
            // max_cost SIZE_MAX, the search to the end, has none
            size_t _work = 0;
            size_t _budget = 0;

            // Past the cost: the point of the grid the forward or the
            // backward paths of cost d have reached furthest, the part cut
            // there (xdiff's heuristic). Only a point strictly inside, so
            // that both parts are smaller than the whole; false when there
            // is none, and the part is cut in the middle once the steps
            // run out.
            SGCL_API bool cut(long d, long n, long m, long off, long& cx, long& cy) const noexcept;

            // the middle snake of a[a0,a1) against b[b0,b1): from (sx,sy) to
            // (ex,ey), in absolute positions. The search goes no further
            // than the cost (a part is cut there), so the paths are kept
            // for that many steps only, and of them only the one entry the
            // first step reads is cleared: every other is written at the
            // step that reads it or the one before, in this call.
            // Clearing both whole for every part, of the size of the part,
            // was the square of the texts over the cost when a small cost
            // cut many parts (the review of 2026-10-10).
            SGCL_API void middle_snake(size_t a0, size_t a1, size_t b0, size_t b1, size_t& sx, size_t& sy, size_t& ex,
                              size_t& ey);
        };

        // patience diff: the units unique to both ranges, their longest
        // increasing run as anchors, the gaps between them again; Myers where
        // nothing is unique
        SGCL_API void patience(const std::vector<int>& a, const std::vector<int>& b, std::vector<char>& ca,
                             std::vector<char>& cb, size_t max_cost, size_t bytes);

        SGCL_API std::vector<diff_edit> edits(const std::vector<Unit>& ua, const std::vector<Unit>& ub,
                                            const std::vector<char>& ca, const std::vector<char>& cb, size_t a_size,
                                            size_t b_size);

        // Each run of changed units slid as far down as it goes, as diff and
        // git leave them: a run whose first unit equals the unit after it
        // moves past it, which changes nothing of the script's length — and
        // only where the other side has no change at that point, so the
        // units both sides keep stay matched in order
        SGCL_API void slide(const std::vector<int>& a, std::vector<char>& ca, const std::vector<int>& b,
                          std::vector<char>& cb);

        // The changed marks of two texts' units
        struct Script {
            std::vector<Unit> ua, ub;
            std::vector<char> ca, cb;
        };

        // the marks of a script over the units' numbers (Myers or patience,
        // then slide); `bytes` the two texts' length, the work budget's measure
        SGCL_API void run_script(const std::vector<int>& a, const std::vector<int>& b, std::vector<char>& ca,
                                 std::vector<char>& cb, const diff_options& o, size_t bytes);

        SGCL_API Script make_script(std::string_view a, std::string_view b, std::vector<Unit> ua, std::vector<Unit> ub,
                             const diff_options& o);

        SGCL_API vector<diff_edit> to_vector(const std::vector<diff_edit>& e);
    }

    namespace detail::diff {
        // ---- the unified format ----
        SGCL_API void range(StringOut& out, size_t start, size_t count);

        SGCL_API string unified(std::string_view a, std::string_view b, const unified_options& o);

        // ---- patches ----
        struct Line {
            std::string_view text;   // without its line feed
            bool newline;
        };

        SGCL_API std::vector<Line> split_lines(std::string_view s);

        struct Hunk {
            size_t old_start = 0, old_count = 1, new_start = 0, new_count = 1;
            std::vector<char> kinds;      // ' ' '-' '+'
            std::vector<Line> lines;
            size_t at = 0;                // its line in the patch, from 1
        };

        // A line number or count of a hunk, below 2^62: the search for a
        // hunk's place works in long, and 2^63 read into it was a signed
        // overflow (the audit of 2026-10-09, txt-unicode 5)
        inline constexpr size_t MaxHunkNumber = size_t(1) << 62;

        SGCL_API bool parse_number(std::string_view s, size_t& i, size_t& v) noexcept;

        // "@@ -l[,c] +l[,c] @@"
        SGCL_API bool parse_header(std::string_view h, Hunk& out) noexcept;

        SGCL_API optional<patch_error> parse_patch(std::string_view patch, std::vector<Hunk>& hunks);

        inline bool same(const Line& x, const Line& y) noexcept {
            return x.text == y.text && x.newline == y.newline;
        }

        SGCL_API string apply(std::string_view text, const std::vector<Hunk>& hunks, const patch_options& o,
                                 optional<patch_error>& err);

        // ---- three-way merge ----
        struct Region {
            size_t b0, b1;   // base lines replaced
            size_t s0, s1;   // by these of the side
        };

        SGCL_API std::vector<Region> regions(std::string_view base, const std::vector<Unit>& ubase, std::string_view side,
                                           const std::vector<Unit>& uside);

        struct MergePiece {
            bool conflict;
            std::string text, ours, base, theirs;
        };

        SGCL_API bool has_alnum(std::string_view t) noexcept;

        SGCL_API size_t line_count(std::string_view t) noexcept;

        // git's refinement of conflicts (its default, zealous merge): the two
        // sides of a conflict diffed against each other, the lines they share
        // taken out of it; then conflicts with at most three lines between
        // them, or only lines without a letter or a digit, joined into one
        template<class P>
        std::vector<P> refine(const std::vector<P>& in) {
            std::vector<P> split;
            auto push_plain = [&](std::vector<P>& v, const std::string& t) {
                if (t.empty()) {
                    return;
                }
                if (!v.empty() && !v.back().conflict) {
                    v.back().text += t;
                } else {
                    v.push_back(P{false, t, {}, {}, {}});
                }
            };
            for (const P& p : in) {
                if (!p.conflict) {
                    push_plain(split, p.text);
                    continue;
                }
                std::vector<Unit> ua = lines_of(p.ours), ut = lines_of(p.theirs);
                Script sc = make_script(p.ours, p.theirs, ua, ut, diff_options{});
                size_t i = 0, j = 0;
                while (i < ua.size() || j < ut.size()) {
                    size_t si = i, sj = j;
                    while (i < ua.size() && j < ut.size() && !sc.ca[i] && !sc.cb[j]) {
                        ++i;
                        ++j;
                    }
                    if (i > si) {
                        push_plain(split, p.ours.substr(ua[si].begin, ua[i - 1].end - ua[si].begin));
                    }
                    si = i;
                    sj = j;
                    while (i < ua.size() && sc.ca[i]) {
                        ++i;
                    }
                    while (j < ut.size() && sc.cb[j]) {
                        ++j;
                    }
                    if (i == si && j == sj) {
                        break;
                    }
                    P c{true, {}, {}, {}, {}};
                    if (i > si) {
                        c.ours = p.ours.substr(ua[si].begin, ua[i - 1].end - ua[si].begin);
                    }
                    if (j > sj) {
                        c.theirs = p.theirs.substr(ut[sj].begin, ut[j - 1].end - ut[sj].begin);
                    }
                    split.push_back(c);
                }
            }
            std::vector<P> out;
            for (size_t k = 0; k < split.size(); ++k) {
                const P& p = split[k];
                if (p.conflict && out.size() >= 2 && out.back().conflict == false && out[out.size() - 2].conflict
                    && (line_count(out.back().text) <= 3 || !has_alnum(out.back().text))) {
                    // the plain lines between two conflicts go into both sides of one
                    std::string gap = out.back().text;
                    out.pop_back();
                    P& prev = out.back();
                    prev.ours += gap + p.ours;
                    prev.theirs += gap + p.theirs;
                    continue;
                }
                out.push_back(p);
            }
            return out;
        }

        SGCL_API string merge(std::string_view base, std::string_view ours, std::string_view theirs,
                                 const merge_options& o, size_t& conflicts);
    }
}
