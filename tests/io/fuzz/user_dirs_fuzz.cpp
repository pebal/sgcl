//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The file of xdg-user-dirs (io/os.h: detail::xdg_user_dir, what Linux's
// documents_dir and the others read) on any bytes, from a buffer of exactly
// the input's size. What must hold: no crash and no read past the text; a
// value found is the home or under it ($HOME/...) or an absolute path, and
// never holds a new line (a value ends with its line); the same text with
// the key's line appended again gives that last line's value (a later
// assignment wins, as the shell's).
// Built with libFuzzer (tests/fuzz/run.sh tests/io/fuzz/user_dirs_fuzz.cpp) or
// replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/io/os.h>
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
    constexpr std::string_view home = "/home/fuzz";
    for (std::string_view key : {"XDG_DESKTOP_DIR", "XDG_DOWNLOAD_DIR", "XDG_DOCUMENTS_DIR", "XDG_PICTURES_DIR", "X", ""}) {
        auto d = sgcl::io::detail::xdg_user_dir(text, key, home);
        if (d) {
            std::string_view v = d->as_string_view();
            check(!v.empty() && v[0] == '/');
            check(v.find('\n') == std::string_view::npos);
        }
    }
    std::string more(text);
    more += "\nXDG_DESKTOP_DIR=\"$HOME/last\"\n";
    sgcl_fuzz::exact again(more);
    auto last = sgcl::io::detail::xdg_user_dir(again.view(), "XDG_DESKTOP_DIR", home);
    check(last && last->as_string_view() == "/home/fuzz/last");
    return 0;
}
