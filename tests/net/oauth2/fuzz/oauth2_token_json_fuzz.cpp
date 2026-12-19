//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// oauth2::detail::cut_secret_members (src/net/oauth2/token_json.h, DESIGN
// 1608) against json::parse, the reference, on any text: the members
// access_token, refresh_token and device_code cut out of libFuzzer's own
// buffer of exactly the input's size (ASan sees a read past it). What must
// hold, the parse of the whole text W and of the cut's rest R:
//   - a cut that answers: R parses exactly when W does; when both do, R's
//     tree is W's without the three members, and each value cut is W's
//     string of that name (empty for null or absent);
//   - a cut refused for its syntax or a duplicate: W does not parse, or is
//     no object (json::parse refuses a key given twice by default);
//   - a cut refused for a value that is no string: W does not parse, or one
//     of the names holds neither a string nor null.
// Seeds: RFC 6749 §5.1's and RFC 8628 §3.2's examples, escapes and nesting,
// a duplicate, a token that is no string, an error answer.
// How many inputs reached a secret member (a cut that answered with a value
// of one of the three names) is printed at the end, and a run of 10 000
// inputs or more reaching none fails (RULES 7: the deep path reached).
// Built with libFuzzer (tests/fuzz/run.sh tests/net/oauth2/fuzz/oauth2_token_json_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/core/string.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/encoding/json.h>
#include <src/net/oauth2/token_json.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string_view>

namespace {
    using namespace sgcl;
    namespace oauth2 = sgcl::net::oauth2;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    constexpr std::string_view Names[] = {"access_token", "refresh_token", "device_code"};

    // The inputs of the run, and those whose cut answered with a value of
    // a secret member (the scanner's deep path: the member found, its
    // string decoded into the secret)
    struct Reach {
        size_t inputs = 0;
        size_t secret_member = 0;
    };
    Reach reach;
    constexpr size_t ReachInputs = 10000;

    void report_reach() {
        std::fprintf(stderr, "oauth2_token_json_fuzz: %zu inputs, %zu reached a secret member\n", reach.inputs, reach.secret_member);
        if (reach.inputs >= ReachInputs && reach.secret_member == 0) {
            __builtin_trap();
        }
    }

    encoding::json without(encoding::json v) {
        for (std::string_view n : Names) {
            v = v.erase(string(n));
        }
        return v;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    static const bool reported = std::atexit(report_reach) == 0;
    (void)reported;
    ++reach.inputs;
    const std::string_view text(reinterpret_cast<const char*>(data), size);
    auto whole = encoding::json::parse(text);
    auto cut = oauth2::detail::cut_secret_members(text, Names);
    if (cut) {
        if (!cut->values[0].empty() || !cut->values[1].empty() || !cut->values[2].empty()) {
            ++reach.secret_member;
        }
        auto rest = encoding::json::parse(cut->rest.as_string_view());
        check(bool(rest) == bool(whole));
        if (rest && whole) {
            check(whole->is_object());
            check(*rest == without(*whole));
            for (size_t k = 0; k < 3; ++k) {
                const encoding::json& v = (*whole)[string(Names[k])];
                if (v.is_string()) {
                    check(cut->values[k].as_string_view() == v.as_string().as_string_view());
                } else {
                    check(cut->values[k].empty());
                }
            }
        }
        return 0;
    }
    if (cut.error() == oauth2::detail::CutFault::not_string) {
        if (whole) {
            bool other = false;
            for (std::string_view n : Names) {
                const encoding::json& v = (*whole)[string(n)];
                other = other || (!v.is_string() && !v.is_null() && whole->contains(string(n)));
            }
            check(other);
        }
        return 0;
    }
    check(!whole || !whole->is_object());
    return 0;
}
