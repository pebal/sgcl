//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io::path on any bytes, without an oracle: the lexical functions (clean,
// join, base, dir, ext, stem, split, split_list, rel, match), the parts
// split at NUL bytes. Nothing touches the file system (abs and glob stay
// out). What must hold:
//   - clean is idempotent, its result never empty, without "//", a "."
//     element or a trailing separator (but for "/"), and ".." only at its
//     front; join of the parts is clean of their text joined;
//   - dir(p) + base(p) name p again: join(dir(p), base(p)) is clean(p)
//     for a p without a trailing separator (Go's Dir and Base drop it);
//     split's two halves are p; stem + ext is base (but for "." and "/",
//     and a p with a trailing separator, which ext reads and base drops);
//   - rel(a, b), where it answers, joined to a is clean(b);
//   - split_list gives the non-empty elements between the separators;
//   - match answers or refuses a pattern without a crash, and a name
//     matches itself when its bytes are no pattern's characters; its
//     answer is that of the elements matched in place
//     (match_element_linear), the backtracking's share passed or not.
// Built with libFuzzer (tests/fuzz/run.sh tests/io/fuzz/path_fuzz.cpp) or
// replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/io/path.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace {
    using namespace sgcl;
    namespace path = sgcl::io::path;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    void cleaned(const string& p) {
        string c = path::clean(p);
        check(!c.empty());
        check(path::clean(c) == c);
        auto v = c.as_string_view();
        check(v.find("//") == std::string_view::npos);
        check(v == "/" || v.back() != '/');
        // elements: no ".", and ".." only before every other
        bool other = false;
        size_t at = v.front() == '/' ? 1 : 0;
        while (at < v.size()) {
            size_t end = v.find('/', at);
            if (end == std::string_view::npos) {
                end = v.size();
            }
            auto e = v.substr(at, end - at);
            check(e != "." || v == ".");
            if (e == "..") {
                check(!other && v.front() != '/');
            } else {
                other = true;
            }
            at = end + 1;
        }
    }

    void parts_of(const string& p) {
        string c = path::clean(p);
        string d = path::dir(p);
        string b = path::base(p);
        if (!p.empty() && p.as_string_view().back() != '/' && b.as_string_view() != "/" && b.as_string_view() != ".") {
            check(path::join(d, b) == c);
        }
        auto [head, tail] = path::split(p);
        check(std::string(head.as_string_view()) + std::string(tail.as_string_view()) == std::string(p.as_string_view()));
        string e = path::ext(p);
        string s = path::stem(p);
        // ext reads the path as written and base drops a trailing
        // separator (Go's Ext and Base): the two meet where there is none
        if (!p.empty() && p.as_string_view().back() != '/' && b.as_string_view() != "." && b.as_string_view() != "/" && b.as_string_view() != "..") {
            check(std::string(s.as_string_view()) + std::string(e.as_string_view()) == std::string(b.as_string_view()));
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size > (size_t(1) << 20)) {   // inputs up to 1 MiB (DESIGN 566 point 3: SGCL_FUZZ_MAX_LEN reaches them)
        return 0;
    }
    std::string_view in(reinterpret_cast<const char*>(data), size);
    vector<string> parts;   // the library's: a string holds a tracked pointer
    size_t at = 0;
    for (;;) {
        size_t nul = in.find('\0', at);
        if (nul == std::string_view::npos || parts.size() == 7) {
            break;
        }
        parts.push_back(string(in.substr(at, nul - at)));
        at = nul + 1;
    }
    parts.push_back(string(in.substr(at)));

    for (auto& p : parts) {
        cleaned(p);
        parts_of(p);
    }
    // join: the text of the non-empty parts joined, cleaned
    std::string joined;
    for (auto& p : parts) {
        if (p.empty()) {
            continue;
        }
        if (!joined.empty()) {
            joined += '/';
        }
        joined += p.as_string_view();
    }
    string j = path::join(parts);
    check(joined.empty() ? j.empty() : j == path::clean(string(joined)));
    if (parts.size() >= 2) {
        auto r = path::rel(parts[0], parts[1]);
        if (r) {
            check(path::join(parts[0], *r) == path::clean(parts[1]));
        }
        auto m = path::match(parts[0], parts[1]);
        // the same answer element by element from the matching in place
        // (match_element_linear), whether the backtracking answered or
        // passed its share (fix-glob-dos), where every element of the
        // pattern is well formed by itself: valid_pattern reads the pattern
        // whole, so a class or an escape across a separator ("b[/]", "a\\/b")
        // passes it and splits into a malformed element, which the
        // backtracking may answer before it reaches the bad byte and the
        // matching in place refuses (review B2)
        bool elements_valid = true;
        for (std::string_view pv = parts[0].as_string_view();;) {
            const size_t pe = pv.find('/');
            elements_valid = elements_valid && path::detail::valid_pattern(pv.substr(0, pe));
            if (pe == std::string_view::npos) {
                break;
            }
            pv.remove_prefix(pe + 1);
        }
        if (m && parts[1].size() > path::detail::MaxMatchSubject) {
            check(!*m);   // a name past 64 KiB is not a path: it matches nothing (DESIGN 603)
        } else if (m && elements_valid) {
            std::string_view pv = parts[0].as_string_view(), nv = parts[1].as_string_view();
            bool linear = true;
            for (;;) {
                const size_t pe = pv.find('/'), ne = nv.find('/');
                auto e = path::detail::match_element_linear(pv.substr(0, pe), nv.substr(0, ne));
                check(e.has_value());
                if (!*e || pe == std::string_view::npos || ne == std::string_view::npos) {
                    linear = *e && pe == ne;
                    break;
                }
                pv.remove_prefix(pe + 1);
                nv.remove_prefix(ne + 1);
            }
            check(linear == *m);
        }
        bool plain = true;
        for (char c : parts[1].as_string_view()) {
            plain = plain && c != '*' && c != '?' && c != '[' && c != '\\' && c != '/';
        }
        if (plain && !parts[1].empty() && parts[1].size() <= path::detail::MaxMatchSubject) {
            auto self = path::match(parts[1], parts[1]);
            check(self.has_value() && *self);
        }
    }
    // split_list: the elements between the separators, none empty
    auto list = path::split_list(string(in));
    size_t total = 0;
    for (auto& e : list) {
        check(!e.empty() && e.as_string_view().find(':') == std::string_view::npos);
        total += e.size();
    }
    check(total <= in.size());
    return 0;
}
