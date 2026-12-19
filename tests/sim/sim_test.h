//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The tests of sgcl::sim: their runs' options with the traces of failures
// written below the program's own temporary directory (removed at its end)
#include <sgcl/sim.h>
#include <tests/common/temp_dir.h>

namespace sim_test {
    inline sgcl::sim::options with_dir(sgcl::sim::options o) {
        if (o.trace_dir.empty()) {
            o.trace_dir = sgcl::string(sgcl_test::temp_root_str());
        }
        return o;
    }

    inline sgcl::sim::options quiet() {
        return with_dir(sgcl::sim::options{.faults = sgcl::fault::none});
    }

    inline sgcl::sim::options plain() {
        return with_dir(sgcl::sim::options{});
    }

    inline sgcl::sim::explore_options explore(sgcl::sim::explore_options e) {
        e.run = with_dir(e.run);
        return e;
    }
}
