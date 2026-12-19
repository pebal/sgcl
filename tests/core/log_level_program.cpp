//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A program built at another SGCL_LOG_PRINT_LEVEL than the library it links
// (log_level_program: 2, the library at its default 0; tests/CMakeLists.txt).
// The level is the library's setting (docs/sgcl/core/config.md) and part of
// the link-time tag (sgcl/core/detail/settings.h: SGCL_ABI_SYMBOL), so the
// program compiles and does not link: the test passes when the linker names
// the program's tag (sgcl_abi_v7_..._l2) undefined. Before the level joined
// the tag the program linked and ran with the library's level: the lines of
// its own inline code at 2, the library's at 0, silently. Compiled, it still
// shows that no layout the two share depends on the level (DESIGN 571 point
// 4: the layouts' static_asserts, sgcl/core/detail/settings.h:
// SGCL_ABI_LAYOUT): Collector once held a field at level 2 alone (the
// cycles' total time), so a program at level 2 read the collector's mutex
// one field off the library's ("mutex lock failed: Invalid argument").
#include <sgcl/core.h>

#include <cstdio>

using namespace sgcl;

struct Item {
    int value = 0;
};

int main() {
    for (int i = 0; i < 1000; ++i) {
        auto p = make_tracked<Item>();
        p->value = i;
    }
    if (!collector::force_collect(true)) {
        std::fprintf(stderr, "force_collect(true) reported no cycle\n");
        return 1;
    }
    auto stats = collector::get_statistics();
    if (stats.cycles == 0) {
        std::fprintf(stderr, "no cycle counted\n");
        return 1;
    }
    std::fprintf(stderr, "ok: %zu cycles\n", size_t(stats.cycles));
    return 0;
}
