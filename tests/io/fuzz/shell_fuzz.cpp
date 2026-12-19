//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io::shell_split and io::shell_quote (io/shell.h) on any bytes, from a
// buffer of exactly the input's size. What must hold: shell_split answers
// or refuses without a crash, a refusal's offset inside the text and at a
// quote or a backslash; the words it gives, quoted and split again, are
// the same words (a round trip); the input's parts between NULs, taken as
// arguments, quoted and split, come back as they were.
// Built with libFuzzer (tests/fuzz/run.sh tests/io/fuzz/shell_fuzz.cpp) or
// replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/io/shell.h>
#include <tests/fuzz/input.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace {
    using namespace sgcl;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    void round_trip(const vector<string>& words) {
        auto back = io::shell_split(io::shell_quote(words));
        check(back.has_value());
        check(back->size() == words.size());
        for (size_t i = 0; i < words.size(); ++i) {
            check((*back)[i] == words[i]);
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size > (size_t(1) << 20)) {   // inputs up to 1 MiB (DESIGN 566 point 3: SGCL_FUZZ_MAX_LEN reaches them)
        return 0;
    }
    std::string_view in(reinterpret_cast<const char*>(data), size);
    // a string of the library holds the text: its bytes copied from one of exactly the size
    sgcl_fuzz::exact whole(in);
    auto split = io::shell_split(string(whole.view()));
    if (split) {
        round_trip(*split);
    } else {
        check(split.error().count() < size);
        const char at = in[split.error().count()];
        check(at == '\'' || at == '"' || at == '\\');
    }
    vector<string> parts;
    size_t from = 0;
    for (;;) {
        size_t nul = in.find('\0', from);
        sgcl_fuzz::exact part(in.substr(from, nul == std::string_view::npos ? std::string_view::npos : nul - from));
        parts.push_back(string(part.view()));
        if (nul == std::string_view::npos) {
            break;
        }
        from = nul + 1;
    }
    round_trip(parts);
    return 0;
}
