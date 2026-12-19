//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// txt::regex_set and regex::replace with a function over patterns and a
// text from outside. The input is up to eight patterns and then the text,
// split at NULs; each pattern is read from a buffer of exactly its size,
// and the text is searched where it lies, in a buffer of exactly its size.
// What must hold:
//   - the set compiles when every pattern does, and refuses otherwise;
//   - matches() is the indices of the patterns whose regex alone contains
//     a match, ascending, and contains() whether there is any;
//   - replace with a function that gives the whole match back is the text,
//     and one that wraps it is replace with "<$0>"; replace_first likewise.
// Built with libFuzzer (tests/fuzz/run.sh tests/txt/fuzz/regex_set_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/txt/txt.h>
#include <tests/fuzz/input.h>

#include <algorithm>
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
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size > (size_t(1) << 20)) {
        return 0;
    }
    std::string_view in(reinterpret_cast<const char*>(data), size);
    std::vector<std::string_view> parts;
    size_t at = 0;
    while (parts.size() < 8) {
        size_t nul = in.find('\0', at);
        if (nul == std::string_view::npos) {
            break;
        }
        parts.push_back(in.substr(at, nul - at));
        at = nul + 1;
    }
    std::string_view rest = in.substr(at);
    vector<string> patterns;
    vector<txt::regex> alone;
    bool all_ok = true;
    for (auto p : parts) {
        if (p.size() > 256) {
            return 0;
        }
        sgcl_fuzz::exact exact(p);
        txt::detail::RegexTree tree;
        auto fault = txt::detail::RegexParser(std::string_view(exact.data(), p.size())).parse(tree);
        string pattern(std::string_view(exact.data(), p.size()));
        auto re = txt::regex::compile(pattern);
        check(!fault || !re);
        patterns.push_back(pattern);
        if (re) {
            alone.push_back(*re);
        } else {
            all_ok = false;
        }
    }
    // linear, and kept well inside the clock (inputs up to 1 MB): the text
    // held to a budget of instructions times bytes, as regex_fuzz holds it
    size_t program = 0;
    for (const auto& re : alone) {
        program += re.program_size();
    }
    rest = rest.substr(0, std::min(rest.size(), size_t(400000) / (program + 1)));
    sgcl_fuzz::exact text(rest);
    string_slice subject = text.chars();
    auto set = txt::regex_set::compile(patterns);
    if (!all_ok) {
        check(!set);
        return 0;
    }
    if (!set) {
        return 0;   // past the limit of the programs together
    }
    check(set->size() == patterns.size());
    vector<size_t> got = set->matches(subject);
    std::vector<size_t> want;
    for (size_t k = 0; k < alone.size(); ++k) {
        if (alone[k].contains(subject)) {
            want.push_back(k);
        }
    }
    check(got.size() == want.size());
    for (size_t k = 0; k < want.size(); ++k) {
        check(got[k] == want[k]);
    }
    check(set->contains(subject) == !want.empty());
    if (!alone.empty()) {
        const txt::regex& re = alone[0];
        check(re.replace(subject, [](const txt::match& m) { return m.text(); }).as_string_view() == std::string_view(text.data(), rest.size()));
        auto wrap = [](const txt::match& m) {
            std::string s = "<";
            s.append(m.text().data(), m.text().size());
            return s + ">";
        };
        check(re.replace(subject, wrap) == re.replace(subject, std::string_view("<$0>", 4)));
        check(re.replace_first(subject, wrap) == re.replace_first(subject, std::string_view("<$0>", 4)));
    }
    return 0;
}
