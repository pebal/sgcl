//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// os-release(5) (io/system.h: detail::os_release_value, what
// operating_system reads on Linux) on any bytes, from a buffer of exactly
// the input's size. What must hold: no crash and no read past the text; a
// value never holds a new line; the text with a quoted line of the key
// appended gives that line's value unquoted (a later line wins), its
// escapes undone.
// Built with libFuzzer (tests/fuzz/run.sh tests/io/fuzz/os_release_fuzz.cpp) or
// replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/io/system.h>
#include <tests/fuzz/input.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace {
    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size > (size_t(1) << 20)) {   // inputs up to 1 MiB (DESIGN 566 point 3: SGCL_FUZZ_MAX_LEN reaches them)
        return 0;
    }
    std::string_view text(reinterpret_cast<const char*>(data), size);
    for (std::string_view key : {"NAME", "VERSION_ID", "ID", "N", ""}) {
        if (auto v = sgcl::io::detail::os_release_value(text, key)) {
            check(v->as_string_view().find('\n') == std::string_view::npos);
        }
    }
    std::string more(text);
    more += "\nNAME=\"a \\\"b\\\" \\\\ \\$c\"\n";
    sgcl_fuzz::exact again(more);
    auto last = sgcl::io::detail::os_release_value(again.view(), "NAME");
    check(last && last->as_string_view() == "a \"b\" \\ $c");
    return 0;
}
