//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A call of async::singleflight joined from another image of the program
// (ctest shared_singleflight, DESIGN 881): a caller tells a call of its own
// result type from one of another by the type's identity, typeid compared by
// same_type, never by the address of a constant in a header, of which every
// image has its own in a shared build (RULES §5). The program runs a call of
// "k" whose f waits for the program; its image (singleflight_image.cpp,
// hidden visibility) asks for "k" with the same result type on a thread and
// must join that call and get its result, 5, not run f alone (7; on the old
// tag of a header constant, a debug build asserts there). Linked with the
// shared library in both configurations, as shared_exceptions; prints `ok`
// or `FAILED`, the program fails when the case fails.
#include <tests/shared/singleflight_answer.h>
#include <sgcl/core.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>

namespace {
    using namespace sgcl;

    async::task<FlightAnswer> wait_for(async::channel<int> release) {
        auto v = co_await release.receive();
        co_return FlightAnswer{v.value_or(0)};
    }

    async::task<FlightAnswer> runner(async::singleflight flights, async::channel<int> release) {
        co_return co_await flights.run("k", [release] { return wait_for(release); });
    }

    // what holds until `done` or a minute: the waits are on conditions, the
    // minute a net for a defect that leaves one unmet
    template<class F>
    bool eventually(F done) {
        const auto until = std::chrono::steady_clock::now() + std::chrono::minutes(1);
        while (!done()) {
            if (std::chrono::steady_clock::now() > until) {
                return false;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return true;
    }
}

int main() {
    async::singleflight flights;
    async::channel<int> release(1);   // room for the release whether f's task waits on it yet or not
    auto r = async::spawn(runner(flights, release));
    if (!eventually([&] { return bool(async::detail::FlightAccess::call(flights, "k")); })) {
        std::printf("FAILED the program's call is not in flight\n");
        return 1;
    }
    std::atomic<int> got{0};
    std::thread other([&] {
        got = singleflight_image_run(&flights, "k");
    });
    // the image's caller joined the call (a waiter of it), or ran f alone
    // (its answer there before the call ends)
    const bool waited = eventually([&] { return async::detail::FlightAccess::waiters<FlightAnswer>(flights, "k") == 1 || got.load() != 0; });
    (void)release.try_send(5);
    other.join();
    const int mine = r.wait().v;
    const bool ok = waited && mine == 5 && got.load() == 5;
    std::printf("%s a caller in another image joins the call of its result type (program %d, image %d)\n", ok ? "ok    " : "FAILED", mine, got.load());
    async::scheduler::stop();
    return ok ? 0 : 1;
}
