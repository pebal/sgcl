//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io::glob_pattern on any bytes: the input split at NUL into two patterns
// and a path, nothing touching the file system. What must hold:
//   - a pattern compiles or is refused (parse and the constructor, which
//     throws parse's error, agree),
//     without a crash, whatever its braces and classes;
//   - without `**`, braces or a hidden name in the path, match() is
//     path::match (Go's filepath.Match, element by element), which the
//     components of a glob are made of;
//   - braces are the union of their alternatives: {p1,p2} matches a path
//     when p1 or p2 does (p1 and p2 without braces, commas, classes or
//     escapes of their own);
//   - `**/` in front lets one more component in front of the path:
//     p matching q makes **/p match x/q;
//   - a pattern without wildcards or braces matches itself, written as a
//     path the way it was written;
//   - the search over `**` (each run between two `**` at the first place it
//     can begin, since fuzz-caps; a run of literal parts searched in the
//     path's bytes, since fix-glob-dos) answers as the recursion of before
//     DESIGN 545, kept here as its model, on the inputs the model holds
//     (model_fits).
// Python's glob is the oracle of tests/io/glob.cpp; this is the matcher's
// consistency on any bytes. Built with libFuzzer (tests/fuzz/run.sh
// tests/io/fuzz/glob_fuzz.cpp) or replayed by the library's own driver
// (tests/fuzz/driver.cpp).
#include <sgcl/io/glob.h>
#include <sgcl/io/path.h>
#include <tests/fuzz/memory.h>

#include <cstdint>
#include <string>
#include <vector>
#include <string_view>

namespace {
    using namespace sgcl;
    namespace io = sgcl::io;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    bool has_any(std::string_view s, std::string_view chars) {
        return s.find_first_of(chars) != std::string_view::npos;
    }

    // A path a Go pattern and a glob read alike: no empty component, no
    // trailing "/", no component that begins with "."
    bool plain_path(std::string_view q) {
        if (q.empty() || q.back() == '/' || q.find("//") != std::string_view::npos) {
            return false;
        }
        for (size_t at = 0; at < q.size();) {
            if (q[at] == '/') {
                ++at;
                continue;
            }
            if (q[at] == '.') {
                return false;
            }
            size_t end = q.find('/', at);
            at = end == std::string_view::npos ? q.size() : end;
        }
        return true;
    }
}

namespace {
    // What a pattern's compile makes, which its memory follows (the memory
    // mode's unit, tests/fuzz/memory_bounds.txt): the alternatives the
    // braces expand to, each a string, then their components. Braces
    // multiply: {a,b}{c,d} is four, and n nested ones under a long prefix
    // are n copies of it (bounded by GlobMaxAlternatives and
    // GlobMaxExpandedBytes, 16 MiB). Reported before the parse from the
    // expansion itself (the harness's, unmetered): a pattern refused after
    // its expansion (a component found invalid in it) made it too
    void report(std::string_view text) {
        size_t produced = 0;
        {
            sgcl_fuzz::unmetered off;
            std::vector<std::string> expanded;
            if (io::detail::glob_expand(text, expanded)) {
                for (const auto& a : expanded) {
                    produced += a.size() + sizeof(std::string);
                }
            }
        }
        sgcl_fuzz::output(produced);
    }
}

namespace {
    // The search over `**` as it was before DESIGN 545: a call a `**`, the
    // pairs found not to match in `seen` (sgcl/io/glob.h at 08171aa91)
    bool recursive_match_from(const vector<string>& parts, const std::vector<std::string_view>& names, size_t p, size_t n, bool hidden, bool trailing, std::vector<uint8_t>& seen) {
        const size_t width = names.size() + 1;
        while (p < parts.size()) {
            std::string_view part = parts[p].as_string_view();
            if (part == "**") {
                if (seen[p * width + n]) {
                    return false;
                }
                for (size_t k = n;; ++k) {
                    if ((k > n || trailing || p + 1 < parts.size()) && recursive_match_from(parts, names, p + 1, k, hidden, trailing, seen)) {
                        return true;
                    }
                    if (k == names.size() || !io::detail::glob_visible("", names[k], hidden)) {
                        break;
                    }
                }
                seen[p * width + n] = 1;
                return false;
            }
            if (n == names.size() || !io::detail::glob_component(part, names[n], hidden)) {
                return false;
            }
            ++p;
            ++n;
        }
        return n == names.size();
    }

    // glob_match with the recursion for `**` (the rest as it is)
    bool model_match(const io::detail::GlobState& s, std::string_view path) {
        const bool rooted = !path.empty() && path[0] == '/';
        const bool trailing = path.size() > 1 && path.back() == '/';
        const size_t start = rooted ? 1 : 0;
        std::vector<std::string_view> names;
        for (size_t at = start; at < path.size();) {
            size_t end = path.find('/', at);
            if (end == std::string_view::npos) {
                end = path.size();
            }
            if (end > at) {
                names.push_back(path.substr(at, end - at));
            }
            at = end + 1;
        }
        for (const io::detail::GlobAlternative& a : s.alternatives) {
            if (a.rooted != rooted || (a.dir_only && !trailing)
                || (trailing && !a.dir_only && (a.parts.empty() || a.parts.back().as_string_view() != "**"))) {
                continue;
            }
            if (!a.star) {
                if (io::detail::glob_match_plain(a, path, start, s.hidden)) {
                    return true;
                }
                continue;
            }
            std::vector<uint8_t> seen((a.parts.size() + 1) * (names.size() + 1), 0);
            if (recursive_match_from(a.parts, names, 0, 0, s.hidden, trailing, seen)) {
                return true;
            }
        }
        return false;
    }
}

namespace {
    // The model takes a byte for each pair of a part and a component of the
    // path, and for each pair at a `**` it tries every component after it:
    // up to (parts + 1) x (names + 1)^2 steps an alternative. It runs on
    // what holds 4 MiB of pairs and 4096 calls an alternative, and 2^23
    // steps over all the alternatives with `**` (the braces make thousands
    // of them: a 186 KB pattern ran the model past the fuzzer's 5 s with
    // each alternative within the bounds; the library's search takes
    // neither)
    bool model_fits(const io::detail::GlobState& s, std::string_view path) {
        size_t names = 1;
        for (char c : path) {
            names += c == '/';
        }
        size_t steps = 0;
        for (const io::detail::GlobAlternative& a : s.alternatives) {
            if (!a.star) {
                continue;
            }
            const size_t pairs = (a.parts.size() + 1) * (names + 1);
            if (a.parts.size() > 4096 || pairs > (size_t(1) << 22)) {
                return false;
            }
            steps += pairs * (names + 1);
            if (steps > (size_t(1) << 23)) {
                return false;
            }
        }
        return true;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size > (size_t(1) << 20)) {   // inputs up to 1 MiB (DESIGN 566 point 3: SGCL_FUZZ_MAX_LEN reaches them)
        return 0;
    }
    std::string_view in(reinterpret_cast<const char*>(data), size);
    std::string_view part[3];
    size_t at = 0;
    for (int k = 0; k < 3; ++k) {
        size_t end = k < 2 ? in.find('\0', at) : std::string_view::npos;
        if (end == std::string_view::npos) {
            part[k] = in.substr(std::min(at, in.size()));
            at = in.size();
        } else {
            part[k] = in.substr(at, end - at);
            at = end + 1;
        }
    }
    string p1(part[0]), p2(part[1]), q(part[2]);
    report(p1.as_string_view());
    auto g1 = io::glob_pattern::parse(p1);
    bool threw = false;
    try {
        report(p1.as_string_view());
        io::glob_pattern again(p1);
        check(g1.has_value());
        check(again.text() == p1);
    } catch (const bad_expected_access<io::error>&) {
        threw = true;
    }
    check(threw == !g1.has_value());
    if (!g1) {
        check(g1.error().code() == io::errc::invalid_pattern);
        return 0;
    }
    const bool m1 = g1->match(q);
    // a path past 64 KiB is not a path: it matches nothing (DESIGN 603)
    constexpr size_t most = io::path::detail::MaxMatchSubject;
    const bool long_q = q.size() > most;
    check(!long_q || !m1);
    if (!long_q && model_fits(io::detail::GlobAccess::state(*g1), q.as_string_view())) {
        sgcl_fuzz::unmetered off;   // the model's own table, not the library's
        check(m1 == model_match(io::detail::GlobAccess::state(*g1), q.as_string_view()));
    }
    // Go's matcher, where the two read the pattern alike
    // (both rooted or neither: Go's '*' matches the empty element before a
    // leading '/', "*/x" matching "/x", where a glob's pattern and path are
    // rooted or not)
    if (!has_any(p1.as_string_view(), "{}") && p1.as_string_view().find("**") == std::string_view::npos && plain_path(q.as_string_view())
        && !p1.empty() && p1.as_string_view().back() != '/' && p1.as_string_view().find("//") == std::string_view::npos
        && (p1.as_string_view()[0] == '/') == (q.as_string_view()[0] == '/')) {
        auto go = io::path::match(p1, q);
        if (go) {
            check(*go == m1);
        }
    }
    // a literal pattern matches itself
    if (g1->is_literal() && p1.size() <= most && !has_any(p1.as_string_view(), "\\") && !p1.empty() && p1.as_string_view().find("//") == std::string_view::npos
        && !(p1.as_string_view().size() > 1 && p1.as_string_view().back() == '/')) {
        check(g1->match(p1));
    }
    // **/ in front: one more component may come first
    if (m1 && q.size() + 2 <= most && !p1.empty() && p1.as_string_view()[0] != '/' && !q.empty() && q.as_string_view()[0] != '/') {
        report((string("**/") + p1).as_string_view());
        auto g = io::glob_pattern::parse(string("**/") + p1);
        check(g.has_value());
        check(g->match(string("x/") + q));
    }
    // braces: the union of the alternatives
    if (!has_any(p1.as_string_view(), "{},[\\") && !has_any(p2.as_string_view(), "{},[\\")) {
        report(p2.as_string_view());
        auto g2 = io::glob_pattern::parse(p2);
        report((string("{") + p1 + "," + p2 + "}").as_string_view());
        auto both = io::glob_pattern::parse(string("{") + p1 + "," + p2 + "}");
        if (g2 && both) {
            check(both->match(q) == (m1 || g2->match(q)));
        }
    }
    return 0;
}
