//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The searches blind to case, to the way a text is written and by collation
// (txt/search.h, txt/collate.h) over a pattern and a text from outside,
// split at the first NUL, the text in a buffer of exactly its size; the
// first byte picks the search and, for the collation, its strength. A
// pattern past eight code points goes by a failure function once the walk
// that compares it whole at every place has passed its room, one past eight
// elements of the collation by that function (DESIGN 1013); a shorter one
// by the walk alone. What must hold:
//   - fold and normalized: every place's answer of the table
//     (detail::match_linear) and of the public gate (detail::match_from) is
//     the harness's own walk's, from every place, where the text is short
//     (the walk from every place is cubic); otherwise the table and the
//     gate agree from the start and from the middle;
//   - collation: where the text is short, the library's
//     walk (detail::short_wanted SIZE_MAX) and its table (short_wanted 0)
//     give the same finds from every byte, the same count, the same pieces,
//     the same one-shot contains; otherwise the default path's count and
//     pieces agree;
//   - the occurrences' range over a slice of the text gives pieces of that
//     slice (its owner, inside its bounds), as many as the count.
// The harness counts the inputs whose scan ran out of its room and handed
// over to the failure function (detail::match_linear), where its walk from
// every place checks the answer and past that length, and the collated
// inputs whose pattern takes the table; a run of ten inputs or more (any
// replay of the seeds) where none was handed over and checked fails.
// Built with libFuzzer (tests/fuzz/run.sh tests/txt/fuzz/search_fuzz.cpp) or
// replayed by the library's own driver (tests/fuzz/driver.cpp).
// fuzz timeout: 20
// (the timeout: a mebibyte weighed for the collation, then searched, its
// count and its pieces each a pass, some 20 times slower under the
// sanitizers than in Release)
#include <sgcl/txt/txt.h>
#include <src/txt/collate_state.h>
#include <tests/fuzz/input.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string_view>
#include <vector>

namespace {
    using namespace sgcl;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    // the walk the gate replaced: the pattern compared whole at every place
    // from `i` on, then both ends asked whether a character and a combining
    // sequence begin there (search.h's whole_here)
    size_t walk(const txt::mapped_text& t, const vector<char32_t>& p, size_t i) {
        const size_t n = t.points.size(), m = p.size();
        auto whole = [&](size_t k) {
            return k == 0 || k == n || (t.at[k] != t.at[k - 1] && txt::detail::opens_sequence(t.points[k]));
        };
        if (m == 0 || m > n) {
            return npos;
        }
        for (; i + m <= n; ++i) {
            bool equal = true;
            for (size_t k = 0; k < m && equal; ++k) {
                equal = t.points[i + k] == p[k];
            }
            if (equal && whole(i) && whole(i + m)) {
                return i;
            }
        }
        return npos;
    }

    // the most code points or bytes of a text walked from every place
    constexpr size_t WalkEveryPlace = 1024;

    // How many inputs reached the hand-over (review of DESIGN 1013, D6)
    struct Reach {
        size_t inputs = 0;
        size_t handed_over_walked = 0;   // the scan handed over, the text walked from every place
        size_t handed_over_long = 0;     // the scan handed over, a longer text
        size_t collated_table = 0;       // a collated pattern past eight elements: nine ASCII letters or digits
    };
    Reach reach;
    constexpr size_t ReachInputs = 10;

    void report_reach() {
        std::fprintf(stderr,
                     "search: %zu inputs; the scan handed over to the failure function in %zu walked from every place "
                     "and %zu longer; a collated pattern past eight elements in %zu\n",
                     reach.inputs, reach.handed_over_walked, reach.handed_over_long, reach.collated_table);
        check(reach.inputs < ReachInputs || (reach.handed_over_walked > 0 && reach.collated_table > 0));
    }

    // whether match_from's scan from `i` runs out of its room and hands the
    // rest to match_linear before it finds a match: its accounting, as
    // search.h has it (detail::ShortPattern, ScanRoom, ScanFloor)
    bool hands_over(const txt::mapped_text& t, const vector<char32_t>& p, size_t i) {
        const size_t n = t.points.size(), m = p.size();
        if (m <= txt::detail::ShortPattern || m > n) {
            return false;
        }
        const size_t from = i;
        size_t compared = 0;
        for (; i + m <= n; ++i) {
            if (t.points[i] != p[0]) {
                continue;
            }
            size_t k = 1;
            while (k < m && t.points[i + k] == p[k]) {
                ++k;
            }
            if (k == m && txt::detail::whole_here(t, i) && (i + m >= n || txt::detail::whole_here(t, i + m))) {
                return false;
            }
            if ((compared += k) > txt::detail::ScanRoom * (i - from) + txt::detail::ScanFloor * m) {
                return true;
            }
        }
        return false;
    }

    // the pieces of a range lie in the slice it was given
    template<class Range>
    size_t pieces_in(const Range& range, const string_slice& text) {
        size_t n = 0;
        const char* first = text.data();
        const char* last = text.data() + text.size();
        for (auto piece : range) {
            check(piece.data() >= first && piece.data() + piece.size() <= last);
            ++n;
        }
        return n;
    }

    // one kind's mapped text only: the harness holds the text mapped once
    // and the range's own mapping of it, no more (tests/fuzz/memory_bounds.txt)
    template<class Text, class Searcher, class Matches>
    void mapped(const string_slice& text, const string& pattern) {
        const Searcher searcher{pattern};
        const vector<char32_t>& p = searcher.points();
        if (p.empty()) {
            return;
        }
        const Text mapped_text(text);
        const txt::mapped_text& t = mapped_text.points();
        const size_t n = t.points.size();
        if (hands_over(t, p, 0)) {
            ++(n <= WalkEveryPlace ? reach.handed_over_walked : reach.handed_over_long);
        }
        if (n <= WalkEveryPlace) {
            for (size_t i = 0; i <= n; ++i) {
                const size_t want = walk(t, p, i);
                check(txt::detail::match_linear(t.points.data(), t.at.data(), n, p.data(), p.size(), i) == want);
                check(txt::detail::match_from(t, p, i) == want);
            }
        } else {
            for (size_t i : {size_t(0), n / 2}) {
                check(txt::detail::match_linear(t.points.data(), t.at.data(), n, p.data(), p.size(), i)
                      == txt::detail::match_from(t, p, i));
            }
        }
        // the range over the slice: its pieces, as many as the count
        const size_t count = mapped_text.count(searcher);
        check(pieces_in(Matches(text, searcher), text) == count);
    }

    struct Answers {
        vector<size_t> finds;
        size_t count = 0;
        vector<size_t> pieces;
        bool one_shot = false;
    };

    Answers collated(const txt::collator& c, const string_slice& text, const string& pattern, bool every) {
        Answers a;
        const string whole(text);
        txt::collated_text t(c, whole);
        const std::string_view p = pattern.as_string_view();
        for (size_t from = 0; from <= whole.size(); from = every ? from + 1 : whole.size() + 1) {
            auto m = t.find(p, from);
            a.finds.push_back(m ? m->at : npos);
            a.finds.push_back(m ? m->size : npos);
        }
        a.count = t.count(p);
        const char* first = text.data();
        for (auto piece : txt::collated_matches(c, text, pattern)) {
            check(piece.data() >= first && piece.data() + piece.size() <= first + text.size());
            a.pieces.push_back(size_t(piece.data() - first));
            a.pieces.push_back(piece.size());
        }
        a.one_shot = c.contains(whole.as_string_view(), p);
        return a;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    static const bool reported = std::atexit(report_reach) == 0;
    (void)reported;
    ++reach.inputs;
    if (size == 0 || size > (size_t(1) << 20)) {
        return 0;
    }
    const uint8_t mode = data[0];
    std::string_view in(reinterpret_cast<const char*>(data) + 1, size - 1);
    const size_t nul = in.find('\0');
    if (nul == std::string_view::npos || nul > 256) {
        return 0;
    }
    sgcl_fuzz::exact text_bytes(in.substr(nul + 1));
    const string_slice text = text_bytes.chars();
    const string pattern{std::string_view(in.substr(0, nul))};
    switch (mode % 3) {
    case 0:
        mapped<txt::folded_text, txt::fold_searcher, txt::fold_matches>(text, pattern);
        break;
    case 1:
        mapped<txt::normalized_text, txt::normalized_searcher, txt::normalized_matches>(text, pattern);
        break;
    default: {
        static constexpr txt::strength Strengths[] = {txt::strength::primary, txt::strength::secondary,
                                                      txt::strength::tertiary, txt::strength::quaternary};
        const txt::collator c(txt::collator::options{
            .strength = Strengths[(mode >> 2) % 4],
            .punctuation = (mode & 0x40) ? txt::punctuation::shifted : txt::punctuation::counted});
        size_t letters = 0;   // each an element of its own at every strength
        for (char ch : pattern.as_string_view()) {
            letters += (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9');
        }
        reach.collated_table += letters > txt::detail::CollatorState::ShortWanted;
        const bool every = text.size() <= WalkEveryPlace;
        if (!every) {
            const Answers once = collated(c, text, pattern, false);
            check(once.pieces.size() == 2 * once.count);
            break;
        }
        txt::detail::short_wanted.store(SIZE_MAX);
        const Answers walked = collated(c, text, pattern, every);
        txt::detail::short_wanted.store(0);
        const Answers tabled = collated(c, text, pattern, every);
        txt::detail::short_wanted.store(txt::detail::CollatorState::ShortWanted);
        check(walked.finds == tabled.finds);
        check(walked.count == tabled.count);
        check(walked.pieces == tabled.pieces);
        check(walked.one_shot == tabled.one_shot);
        check(walked.pieces.size() == 2 * walked.count);
        break;
    }
    }
    return 0;
}
