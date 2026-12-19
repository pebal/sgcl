//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// txt::multi_searcher and txt::replacer over patterns and a text from
// outside: up to sixteen patterns and then the text, split at NULs (in a
// pattern 0x01 0x01 stands for a NUL and 0x01 0x02 for 0x01, so patterns may
// hold every byte value: the 256th distinct byte wrapped a class counter of
// uint8_t, close-txt); the first
// byte says whether the longest wins. The text is searched in a buffer of
// exactly its size. What must hold:
//   - every occurrence all() gives is the definition's: at each place from
//     the left the patterns in order (or the longest), the next search from
//     the end of the last (after one of no bytes, the others at the same
//     place, and the empty one a code point on);
//   - count() is all()'s size, contains() whether it is empty, find(from)
//     the definition's from any place;
//   - a replacer of the patterns to themselves gives the text back, and one
//     to "<k>" is all()'s occurrences put together.
// Built with libFuzzer (tests/fuzz/run.sh tests/txt/fuzz/multi_search_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/txt/txt.h>
#include <tests/fuzz/input.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace {
    using namespace sgcl;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    bool reference_find(const std::vector<std::string>& patterns, std::string_view t, size_t from, bool longest,
                        txt::literal_match& out, bool empty_here = true) {
        // an empty pattern counts at one place: `from`, or after an empty
        // match there the start of the next code point
        size_t empty_at = from;
        if (!empty_here) {
            if (from >= t.size()) {
                return false;
            }
            empty_at = from + utf8::decode(t, from).second;
        }
        for (size_t at = from; at <= t.size(); ++at) {
            bool found = false;
            for (size_t k = 0; k < patterns.size(); ++k) {
                const auto& p = patterns[k];
                if (p.empty() && at != empty_at) {
                    continue;
                }
                if (t.substr(at, p.size()) == p && (!found || (longest && at + p.size() > out.end))) {
                    out = txt::literal_match{k, at, at + p.size()};
                    found = true;
                    if (!longest) {
                        break;
                    }
                }
            }
            if (found) {
                return true;
            }
        }
        return false;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size == 0 || size > (size_t(1) << 20)) {
        return 0;
    }
    bool longest = data[0] & 1;
    std::string_view in(reinterpret_cast<const char*>(data) + 1, size - 1);
    std::vector<std::string> patterns;
    size_t at = 0;
    while (patterns.size() < 16) {
        size_t nul = in.find('\0', at);
        if (nul == std::string_view::npos) {
            break;
        }
        std::string p;
        for (size_t i = at; i < nul; ++i) {
            char c = in[i];
            if (c == '\x01' && i + 1 < nul && (in[i + 1] == '\x01' || in[i + 1] == '\x02')) {
                c = char(in[++i] - 1);
            }
            p.push_back(c);
        }
        patterns.push_back(p);
        at = nul + 1;
    }
    std::string_view rest = in.substr(at);
    sgcl_fuzz::exact exact(rest);
    string_slice text = exact.chars();
    std::string_view t(exact.data(), rest.size());
    vector<string> ps;
    for (auto& p : patterns) {
        ps.push_back(string(p));
    }
    // the searcher given back before the replacers below are built: one
    // automaton alive at a time, as a program of one would have it
    vector<txt::literal_match> all;
    {
        txt::multi_searcher s(ps, longest);
        all = s.all(text);
        // the definition walks every pattern at every place: on inputs up to
        // 1 MB only while that is small; past it, what any answer must be (the
        // matches in order, apart, each its pattern's bytes where it says)
        size_t pattern_bytes = patterns.size();
        for (const auto& p : patterns) {
            pattern_bytes += p.size();
        }
        if (t.size() * pattern_bytes > (size_t(1) << 24)) {
            size_t end = 0;
            for (const auto& o : all) {
                check(o.pattern < patterns.size() && o.begin >= end && o.end <= t.size());
                check(t.substr(o.begin, o.end - o.begin) == patterns[o.pattern]);
                end = o.end;
            }
            check(s.count(text) == all.size());
            check(s.contains(text) == !all.empty());
            return 0;
        }
        size_t from = 0, k = 0;
        bool empty_here = true;
        txt::literal_match m;
        while (from <= t.size() && reference_find(patterns, t, from, longest, m, empty_here)) {
            check(k < all.size() && all[k] == m);
            ++k;
            from = m.end;
            empty_here = m.begin != m.end;
        }
        check(k == all.size());
        check(s.count(text) == all.size());
        check(s.contains(text) == !all.empty());
        for (size_t f : {size_t(0), t.size() / 3, t.size() / 2, t.size(), t.size() + 1}) {
            auto got = s.find(text, f);
            bool any = reference_find(patterns, t, f, longest, m);
            check(got.has_value() == any);
            if (any) {
                check(*got == m);
            }
        }
    }
    if (!longest) {
        vector<pair<string, string>> same, marked;
        for (size_t i = 0; i < ps.size(); ++i) {
            same.push_back({ps[i], ps[i]});
            marked.push_back({ps[i], string("<" + std::to_string(i) + ">")});
        }
        check(txt::replacer(same).replace(text).as_string_view() == t);
        std::string want;
        size_t done = 0;
        for (const auto& o : all) {
            want.append(t.substr(done, o.begin - done));
            want += "<" + std::to_string(o.pattern) + ">";
            done = o.end;
        }
        if (done < t.size()) {
            want.append(t.substr(done));
        }
        check(txt::replacer(marked).replace(text).as_string_view() == want);
    }
    return 0;
}
