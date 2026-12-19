//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>
#include <sgcl/core/expected.h>
#include <sgcl/sim/failure.h>
#include <sgcl/sim/options.h>
#include <sgcl/sim/run.h>
#include <sgcl/sim/world.h>

#include <concepts>

namespace sgcl::inline v1::sim {
    namespace detail {
        SGCL_API expected<explore_summary, failure> explore_in_process(TestCall call, void* test, const explore_options& o, const char* scenario);
    }

    // The test run under many seeds, one after another in this process: the
    // first failure, shrunk to the faults it needs and replayed once more,
    // or what the seeds covered. SGCL_SIM_SEED=<n> in the environment runs
    // that seed alone with its trace written; SGCL_SIM_ALLOW=<ids> and
    // SGCL_SIM_TRACE=full override the options
    template<class F>
    requires std::invocable<F&, world>
    expected<explore_summary, failure> explore(F test, const explore_options& o = {}) {
        return detail::explore_in_process(&detail::call_test<F>, &test, o, nullptr);
    }

    // The same for a registered scenario, in worker processes too
    // (explore_options::workers, with sim::init in main)
    SGCL_API expected<explore_summary, failure> explore(const scenario& s, const explore_options& o = {});
}
