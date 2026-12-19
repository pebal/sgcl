//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The same project's test of its async code in the simulation
// (../subproject_check.cmake, SGCL_BUILD_SIMULATION): an hour's sleep passes
// in the world's time
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/sim.h>

using namespace std::chrono_literals;

int main() {
    auto run = sgcl::sim::run(1, [](sgcl::sim::world) -> sgcl::async::task<> {
        co_await sgcl::async::sleep(1h);
    });
    sgcl::println("simulated an hour: {}, workers {}", run && run->elapsed >= 1h, sgcl::config::workers);
}
