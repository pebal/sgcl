// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), a unit of src/net: the started bodies of G3's join
// across units (package 1481) that src/net/later_net.cxx starts without them; this unit prints its answer for each
// ({"g3_start":...}), the driver decides later_net.cxx's rows by it. The models are later_net.cxx's, spelled alike.
// A line with an "expect:" comment says what the lint must find on it; a line without one must give nothing.
#include <cstddef>

namespace sgcl::fixture::later_net {
    struct ip_address {
        int v = 0;
        ip_address unmap() const { return *this; }
        bool is_v4() const { return true; }
    };
    struct connection {
        ip_address remote_address() const { return {}; }
        int read() { return 0; }
    };

    int serve_joined_first(connection c, size_t& live, size_t max_connections) {
        if (++live > max_connections) return 1;   // the check, first: before any read
        return c.read();
    }
    int serve_joined_late(connection c, size_t& live, size_t max_connections) {
        (void)c.read();   // a read before the check
        if (++live > max_connections) return 1;
        return 0;
    }
}
