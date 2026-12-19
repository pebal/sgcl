//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/txt/search.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/req.h>
#include <sgcl/core/string.h>
#include <sgcl/txt/detail/skip_table.h>
#include <sgcl/txt/normalize.h>
#include <sgcl/txt/search.h>
#include <sgcl/txt/detail/empty.h>   // detail::held: an empty handle's logic_error
#include <src/txt/search_state.h>

#include <src/core/detail/text_simd.h>

#include <sgcl/txt/detail/lent.h>

#include <cstddef>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::txt {
    searcher::searcher(const string& pattern) noexcept {
        auto s = make_tracked<detail::SearcherState>();
        s->pattern = pattern;
        s->table.prepare(s->pattern.as_string_view());
        _s = std::move(s);
    }
}

namespace sgcl::inline v1::txt::detail {
    namespace {
        // The first occurrence of p at or after from: the shared block filter
        // (sixteen starting positions a step, src/core/detail/text_simd.h) for
        // patterns of 2 to 64 bytes, the skip table for the tail and for
        // longer patterns, whose steps pass the sixteen positions of a block
        // (regression reg-txt2: the skip table's chain of dependent loads)
        SGCL_ALWAYS_INLINE size_t block_find(const SkipTable& table, std::string_view text, std::string_view p,
                                             size_t from) noexcept {
            size_t at = sgcl::detail::text_simd::block_find(text, p, from);
            return at != std::string_view::npos ? at : table.find(text, p, from);
        }
    }
}

namespace sgcl::inline v1::txt {
    // The state is read once per call, before the loop (regression analysis M1: the handle was
    // re-read after every match). Make a searcher once and reuse it: each construction allocates
    // its state (the pattern and the 512-byte skip table).
    size_t searcher::find(string_view text, size_t from) const {
        detail::held(_s, "txt::searcher");
        const auto& s = *_s;
        return detail::block_find(s.table, text, s.pattern.as_string_view(), from);
    }

    auto searcher::pattern() const -> const string& {
        detail::held(_s, "txt::searcher");
        return _s->pattern;
    }

    size_t searcher::_count(std::string_view text) const {
        detail::held(_s, "txt::searcher");
        const auto& s = *_s;
        const std::string_view p = s.pattern.as_string_view();
        if (p.empty()) {
            return 0;
        }
        const auto& table = s.table;
        size_t n = 0;
        for (size_t at = detail::block_find(table, text, p, 0); at != npos;
             at = detail::block_find(table, text, p, at + p.size())) {
            ++n;
        }
        return n;
    }
}

namespace sgcl::inline v1::txt::detail {
    // The failure function of the pattern: border[q] the length of the
    // longest proper prefix of pattern[0..q] that is also its suffix. The
    // text is then read once: on a mismatch the pattern slides by what the
    // border says and no place of the text is read again; on a whole
    // occurrence the two ends are asked whole_here's question, and the
    // search goes on from the border of the whole pattern (an occurrence
    // that cut a character may overlap one that does not)
    size_t match_linear(const char32_t* t, const size_t* at, size_t n, const char32_t* p, size_t m,
                        size_t i) noexcept {
        if (m == 0 || m > n || i > n - m) {
            return npos;
        }
        Lent<ScratchVector<size_t>> lent;
        auto& border = *lent;
        border.resize(m);
        border[0] = 0;
        for (size_t q = 1, b = 0; q < m; ++q) {
            while (b > 0 && p[q] != p[b]) {
                b = border[b - 1];
            }
            if (p[q] == p[b]) {
                ++b;
            }
            border[q] = b;
        }
        auto whole = [&](size_t k) noexcept {
            return k == 0 || k == n || (at[k] != at[k - 1] && opens_sequence(t[k]));
        };
        size_t q = 0;
        for (size_t j = i; j < n; ++j) {
            while (q > 0 && t[j] != p[q]) {
                q = border[q - 1];
            }
            if (t[j] == p[q]) {
                ++q;
            }
            if (q == m) {
                const size_t start = j + 1 - m;
                if (whole(start) && whole(j + 1)) {
                    return start;
                }
                q = border[m - 1];
            }
        }
        return npos;
    }
}
