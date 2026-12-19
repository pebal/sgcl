//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// txt::fuzzy_pattern over a pattern and a text from outside, split at the
// first NUL, the text in a buffer of exactly its size; the first byte sets
// the options. What must hold:
//   - score() has a value exactly when match() has, and the two scores are
//     one; the positions are as many as the pattern's code points, ascending,
//     each the start of a code point of the text whose key is the pattern's;
//   - the positions score what the match says, by the header's rules;
//   - over a short text and pattern, the score is the best of every
//     placement, enumerated.
// Built with libFuzzer (tests/fuzz/run.sh tests/txt/fuzz/fuzzy_fuzz.cpp) or
// replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/txt/fuzzy.h>
#include <sgcl/txt/txt.h>
#include <tests/fuzz/input.h>

#include <algorithm>
#include <cstdint>
#include <string_view>
#include <vector>

namespace {
    using namespace sgcl;
    namespace d = txt::detail;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    int placement_score(const d::FuzzyText& t, const std::vector<size_t>& at) {
        int s = 0;
        for (size_t i = 0; i < at.size(); ++i) {
            s += d::FuzzyMatch + t.bonus[at[i]] * (i == 0 ? 2 : 1);
            if (i > 0) {
                size_t gap = at[i] - at[i - 1] - 1;
                s += gap == 0 ? d::FuzzyTogether : -(d::FuzzyGapOpen + int(gap - 1) * d::FuzzyGapExtend);
            }
        }
        return s;
    }

    bool brute(const std::vector<char32_t>& p, const d::FuzzyText& t, int& best) {
        bool any = false;
        std::vector<size_t> at;
        auto walk = [&](auto&& self, size_t i, size_t from) -> void {
            if (i == p.size()) {
                int s = placement_score(t, at);
                if (!any || s > best) {
                    best = s;
                    any = true;
                }
                return;
            }
            for (size_t j = from; j < t.keys.size(); ++j) {
                if (t.keys[j] == p[i]) {
                    at.push_back(j);
                    self(self, i + 1, j + 1);
                    at.pop_back();
                }
            }
        };
        walk(walk, 0, 0);
        return any;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size == 0 || size > (size_t(1) << 20)) {
        return 0;
    }
    txt::fuzzy_options o{.smart_case = bool(data[0] & 1), .ignore_accents = bool(data[0] & 2)};
    std::string_view in(reinterpret_cast<const char*>(data) + 1, size - 1);
    size_t nul = in.find('\0');
    if (nul == std::string_view::npos || nul > 64) {
        return 0;
    }
    sgcl_fuzz::exact pattern_bytes(in.substr(0, nul));
    std::string_view rest = in.substr(nul + 1);
    sgcl_fuzz::exact text_bytes(rest);
    std::string_view pv(pattern_bytes.data(), nul), tv(text_bytes.data(), rest.size());
    txt::fuzzy_pattern p(string(pv), o);
    string_slice text = text_bytes.chars();
    auto s = p.score(text);
    auto m = p.match(text);
    check(s.has_value() == m.has_value());
    // the keys of the pattern as the pattern computes them
    bool capital = false;
    for (size_t i = 0; i < pv.size();) {
        auto [c, n] = utf8::decode(pv, i);
        capital |= unicode::is_upper(c);
        i += n;
    }
    bool with_case = o.smart_case && capital;
    std::vector<char32_t> keys;
    for (size_t i = 0; i < pv.size();) {
        auto [c, n] = utf8::decode(pv, i);
        keys.push_back(d::fuzzy_key(c, with_case, o.ignore_accents));
        i += n;
    }
    d::FuzzyText t;
    d::fuzzy_prepare(t, tv, with_case, o.ignore_accents);
    if (!m) {
        check(!d::fuzzy_subsequence(keys, t, nullptr));
        return 0;
    }
    check(m->score == *s);
    check(m->positions.size() == keys.size());
    std::vector<size_t> at;
    for (size_t i = 0; i < m->positions.size(); ++i) {
        size_t b = m->positions[i];
        auto it = std::find(t.at.begin(), t.at.end(), b);
        check(it != t.at.end());
        size_t j = size_t(it - t.at.begin());
        check(t.keys[j] == keys[i]);
        check(at.empty() || at.back() < j);
        at.push_back(j);
    }
    if (keys.size() * t.keys.size() <= d::FuzzyTraceLimit) {
        check(placement_score(t, at) == m->score);
    }
    if (keys.size() <= 4 && t.keys.size() <= 14) {
        int best = 0;
        check(brute(keys, t, best));
        check(best == m->score);
    }
    return 0;
}
