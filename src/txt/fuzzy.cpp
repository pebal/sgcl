//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/txt/fuzzy.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/unicode.h>
#include <sgcl/core/utf8.h>
#include <sgcl/core/vector.h>
#include <sgcl/txt/detail/normalize_tables.h>
#include <sgcl/txt/fuzzy.h>
#include <sgcl/txt/detail/empty.h>   // detail::held: an empty handle's logic_error
#include <sgcl/txt/normalize.h>
#include <src/txt/fuzzy_state.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/txt/detail/tables.h>

#include <algorithm>
#include <cstddef>
#include <memory>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::txt {
    auto fuzzy_pattern::rank(span<const string> candidates) const -> vector<size_t> {
        detail::held(_data, "txt::fuzzy_pattern");
        struct Row {
            int score;
            size_t size;
            size_t index;
        };
        std::vector<Row> rows;
        detail::FuzzyText t;
        for (size_t i = 0; i < candidates.size(); ++i) {
            std::string_view c = candidates[i].as_string_view();
            detail::fuzzy_prepare(t, c, _data->with_case, _data->accents);
            if (!detail::fuzzy_subsequence(_data->keys, t, nullptr)) {
                continue;
            }
            rows.push_back(Row{detail::fuzzy_align(_data->keys, t, nullptr), c.size(), i});
        }
        std::stable_sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
            return a.score != b.score ? a.score > b.score : a.size < b.size;
        });
        vector<size_t> out;
        out.reserve(rows.size());
        for (const Row& r : rows) {
            out.push_back(r.index);
        }
        return out;
    }

    auto fuzzy_pattern::_built(std::string_view pattern, const string* kept, const fuzzy_options& o) noexcept
        -> tracked_ptr<const detail::FuzzyPatternData> {
        auto d = make_tracked<detail::FuzzyPatternData>();
        if (kept) {
            d->text = *kept;
        }
        d->accents = o.ignore_accents;
        std::string_view p = pattern;
        bool capital = false;
        for (size_t i = 0; i < p.size();) {
            auto [c, n] = utf8::decode(p, i);
            capital |= unicode::is_upper(c);
            i += n;
        }
        d->with_case = o.smart_case && capital;
        for (size_t i = 0; i < p.size();) {
            auto [c, n] = utf8::decode(p, i);
            d->keys.push_back(detail::fuzzy_key(c, d->with_case, d->accents));
            i += n;
        }
        return tracked_ptr<const detail::FuzzyPatternData>(std::move(d));
    }
}

namespace sgcl::inline v1::txt {
    namespace detail {
        char32_t fuzzy_key(char32_t c, bool with_case, bool accents) noexcept {
            if (c < 0x80) {
                return with_case || c < 'A' || c > 'Z' ? c : c + 32;
            }
            if (accents) {
                switch (c) {
                case U'ł': c = U'l'; break;
                case U'Ł': c = U'L'; break;
                case U'đ': c = U'd'; break;
                case U'Đ': c = U'D'; break;
                case U'ø': c = U'o'; break;
                case U'Ø': c = U'O'; break;
                case U'ħ': c = U'h'; break;
                case U'Ħ': c = U'H'; break;
                default:
                    if (in_set(c, normalize_tables::HasCanonical)) {
                        struct One {
                            char32_t first = 0;
                            bool any = false;
                            void push_back(char32_t x) noexcept {
                                if (!any) {
                                    first = x;
                                    any = true;
                                }
                            }
                        } base;
                        decompose_into<false>(base, c);
                        c = base.first;
                    }
                    break;
                }
            }
            return with_case ? c : unicode::to_lower(c);
        }

        void fuzzy_prepare(FuzzyText& t, std::string_view text, bool with_case, bool accents) noexcept {
            t.keys.clear();
            t.bonus.clear();
            t.at.clear();
            FuzzyClass before = FuzzyClass::separator;
            for (size_t i = 0; i < text.size();) {
                auto [c, n] = utf8::decode(text, i);
                FuzzyClass here = fuzzy_class(c);
                t.keys.push_back(fuzzy_key(c, with_case, accents));
                t.bonus.push_back(fuzzy_bonus(before, here, i == 0));
                t.at.push_back(i);
                before = here;
                i += n;
            }
        }

        bool fuzzy_subsequence(span<const char32_t> p, const FuzzyText& t, std::vector<size_t>* where) noexcept {
            size_t j = 0;
            for (size_t i = 0; i < p.size(); ++i) {
                while (j < t.keys.size() && t.keys[j] != p[i]) {
                    ++j;
                }
                if (j == t.keys.size()) {
                    return false;
                }
                if (where) {
                    where->push_back(j);
                }
                ++j;
            }
            return true;
        }

        int fuzzy_align(span<const char32_t> p, const FuzzyText& t, std::vector<size_t>* trace) noexcept {
            size_t m = p.size(), n = t.keys.size();
            if (m == 0) {
                if (trace) {
                    trace->clear();   // the thread's trace holds the call before's
                }
                return 0;
            }
            bool keep = trace && m * n <= FuzzyTraceLimit;
            // the thread's own rows, plain memory kept between calls
            thread_local std::vector<int> all, prev, row;   // all: every row, for the trace
            FuzzyTrimmed trimmed(all, prev, row);
            prev.assign(n, FuzzyNone);
            row.assign(n, FuzzyNone);
            if (keep) {
                all.assign(m * n, FuzzyNone);
            }
            // the first character: anywhere, its place counted twice
            for (size_t j = 0; j < n; ++j) {
                prev[j] = t.keys[j] == p[0] ? FuzzyMatch + 2 * t.bonus[j] : FuzzyNone;
            }
            if (keep) {
                std::copy(prev.begin(), prev.end(), all.begin());
            }
            for (size_t i = 1; i < m; ++i) {
                int gap = FuzzyNone;   // the best H[i - 1][k] - cost of the gap from k to the j being walked
                for (size_t j = 0; j < n; ++j) {
                    int best = FuzzyNone;
                    if (t.keys[j] == p[i] && j > 0) {
                        int here = FuzzyMatch + t.bonus[j];
                        if (prev[j - 1] > FuzzyNone) {
                            best = prev[j - 1] + here + FuzzyTogether;
                        }
                        if (gap > FuzzyNone && gap + here > best) {
                            best = gap + here;
                        }
                    }
                    row[j] = best;
                    // the gap into j + 1: from H[i - 1][j - 1] (one skipped,
                    // character j) or carried one character longer
                    int open = j > 0 && prev[j - 1] > FuzzyNone ? prev[j - 1] - FuzzyGapOpen : FuzzyNone;
                    int extend = gap > FuzzyNone ? gap - FuzzyGapExtend : FuzzyNone;
                    gap = std::max(open, extend);
                }
                std::swap(prev, row);
                if (keep) {
                    std::copy(prev.begin(), prev.end(), all.begin() + ptrdiff_t(i * n));
                }
            }
            int score = FuzzyNone;
            size_t end = 0;
            for (size_t j = 0; j < n; ++j) {
                if (prev[j] > score) {
                    score = prev[j];
                    end = j;
                }
            }
            if (score == FuzzyNone) {
                return FuzzyNone;
            }
            if (trace) {
                trace->clear();
                if (!keep) {
                    fuzzy_subsequence(p, t, trace);
                    return score;
                }
                // back from the end: together where that gives the value,
                // else the latest k whose gap does
                trace->assign(m, 0);
                size_t j = end;
                int value = score;
                for (size_t i = m - 1;; --i) {
                    (*trace)[i] = j;
                    if (i == 0) {
                        break;
                    }
                    int here = FuzzyMatch + t.bonus[j];
                    const int* up = all.data() + (i - 1) * n;
                    size_t from = n;
                    if (j > 0 && up[j - 1] > FuzzyNone && up[j - 1] + here + FuzzyTogether == value) {
                        from = j - 1;
                    } else {
                        for (size_t k = j - 1; k-- > 0;) {
                            if (up[k] > FuzzyNone) {
                                int cost = FuzzyGapOpen + int(j - 2 - k) * FuzzyGapExtend;
                                if (up[k] - cost + here == value) {
                                    from = k;
                                    break;
                                }
                            }
                        }
                    }
                    j = from;
                    value = up[j];
                }
            }
            return score;
        }
    }

    auto fuzzy_pattern::pattern() const -> const string& {
        detail::held(_data, "txt::fuzzy_pattern");
        return _data->text;
    }

    auto fuzzy_pattern::score(string_view text) const -> optional<int> {
        detail::held(_data, "txt::fuzzy_pattern");
        thread_local detail::FuzzyText t;   // the thread's own buffers, plain memory kept between calls
        detail::FuzzyTrimmed trimmed(t);
        detail::fuzzy_prepare(t, text, _data->with_case, _data->accents);
        if (!detail::fuzzy_subsequence(_data->keys, t, nullptr)) {
            return nullopt;
        }
        return detail::fuzzy_align(_data->keys, t, nullptr);
    }

    auto fuzzy_pattern::match(string_view text) const -> optional<fuzzy_match> {
        detail::held(_data, "txt::fuzzy_pattern");
        thread_local detail::FuzzyText t;
        thread_local std::vector<size_t> trace;
        detail::FuzzyTrimmed trimmed(t, trace);
        detail::fuzzy_prepare(t, text, _data->with_case, _data->accents);
        if (!detail::fuzzy_subsequence(_data->keys, t, nullptr)) {
            return nullopt;
        }
        fuzzy_match out;
        out.score = detail::fuzzy_align(_data->keys, t, &trace);
        out.positions.reserve(trace.size());
        for (size_t j : trace) {
            out.positions.push_back(t.at[j]);
        }
        return out;
    }
}

namespace sgcl::inline v1::txt {
    namespace detail {
        void fuzzy_trim(FuzzyText& t) noexcept {
            fuzzy_trim(t.keys);
            fuzzy_trim(t.bonus);
            fuzzy_trim(t.at);
        }
    }
}

namespace sgcl::inline v1::txt {
    namespace detail {
        struct FuzzyAccess {
            static fuzzy_pattern once(std::string_view pattern, const fuzzy_options& o) noexcept {
                return fuzzy_pattern(fuzzy_pattern::_built(pattern, nullptr, o));
            }
        };
    }

    optional<int> fuzzy_score(string_view pattern, string_view text, const fuzzy_options& o) noexcept {
        return detail::FuzzyAccess::once(pattern, o).score(text);
    }

    optional<fuzzy_match> fuzzy_find(string_view pattern, string_view text, const fuzzy_options& o) noexcept {
        return detail::FuzzyAccess::once(pattern, o).match(text);
    }
}
