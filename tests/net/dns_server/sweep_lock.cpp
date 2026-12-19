//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The name server's list of exchanges in flight (NsState::exchanges_m) is
// locked by ~NsExchangeHold, which the sweep runs for an abandoned frame, so
// nothing under it makes a managed object (RULES 3.8, DESIGN 1233): an
// allocation at the memory ceiling waits for a collection whose sweep waits
// for the lock. The stop (ns_stop) cancelled every exchange under it, and a
// cancel closes the exchange's socket, whose close wakes the task waiting on
// it: from a thread that is no worker (close() of the program's), a push of
// a managed node onto the scheduler's global queue. Now each exchange is
// taken out under the lock and cancelled after it. The check of a build
// with assertions (src/async/sweep_lock.h) records the sections that
// allocated; a build without it records nothing, and the case checks the
// stop's work alone there. The stop comes once every task is parked in its
// receive (the reactor's look hook: each socket's waiter published and not
// taken back), so that each close has a waiter to wake.
#include <tests/types.h>
#include <tests/common/sweep_lock_record.h>
#include <sgcl/async/async.h>
#include <sgcl/async/reactor.h>   // poll_look_test_hook: a waiter parked
#include <sgcl/net/socket.h>
#include <src/net/dns_server/detail/server.h>

#include <atomic>
#include <array>
#include <chrono>
#include <mutex>
#include <thread>

using namespace sgcl;
using namespace std::chrono_literals;

namespace {
    namespace nd = sgcl::net::detail;

    // An upstream exchange in flight: its hold linked, its socket held by
    // the context, the task waiting on the socket's next datagram (which
    // never comes): what ns_ask_upstream is while it waits
    async::task<> waits_for_an_answer(tracked_ptr<nd::NsState> st, std::atomic<int>* reached, std::atomic<int>* ended) {
        tracked_ptr<nd::DnsContext> ctx = make_tracked<nd::DnsContext>(nd::DnsSettings(), st->stop.token());
        const nd::NsExchangeHold hold(*st, ctx);
        auto sock = net::udp::bind("127.0.0.1:0");
        if (sock && ctx->hold(*sock)) {
            ++*reached;
            vector<byte> buffer(64);
            (void)co_await sock->async_receive_from(buffer.as_slice());   // ends when the stop closes the socket
        } else {
            ++*reached;
        }
        ++*ended;
    }

    // The sockets whose reader is parked: a waiter published and left there
    // by its look (the reactor's look hook, called on the workers); plain
    // data, each slot once however often its reader waits
    struct ParkedReaders {
        std::mutex m;
        std::array<const void*, 64> slots{};
        int count = 0;
    };
    ParkedReaders parked_readers;

    void count_parked(async::detail::PollSlot& s, int dir, bool after, bool taken) {
        if (!after || taken || dir != 0) {
            return;
        }
        std::lock_guard g(parked_readers.m);
        for (int i = 0; i < parked_readers.count; ++i) {
            if (parked_readers.slots[i] == &s) {
                return;
            }
        }
        if (parked_readers.count < int(parked_readers.slots.size())) {
            parked_readers.slots[parked_readers.count++] = &s;
        }
    }

    int parked() {
        std::lock_guard g(parked_readers.m);
        return parked_readers.count;
    }

    // The record starts empty with each hook: a second run of the test in one
    // process (--gtest_repeat) found the first run's count and slots, every
    // reader "parked" before the tasks reached their receives (RULES §14,
    // pitfall 17)
    struct LookHook {
        LookHook() {
            {
                std::lock_guard g(parked_readers.m);
                parked_readers.slots.fill(nullptr);
                parked_readers.count = 0;
            }
            async::detail::poll_look_test_hook.store(&count_parked);
        }
        ~LookHook() {
            async::detail::poll_look_test_hook.store(nullptr);
        }
    };
}

TEST(DnsServerSweepLock_Tests, TheStopCancelsTheExchangesOutsideTheirLock) {
    constexpr int Exchanges = 32;
    tracked_ptr<nd::NsState> st = make_tracked<nd::NsState>();
    std::atomic<int> reached = 0;
    std::atomic<int> ended = 0;
    const LookHook hook;
    for (int i = 0; i < Exchanges; ++i) {
        async::go(waits_for_an_answer(st, &reached, &ended));
    }
    for (int i = 0; i < 30000 && reached.load() < Exchanges; ++i) {
        std::this_thread::sleep_for(1ms);
    }
    ASSERT_EQ(reached.load(), Exchanges) << "the tasks never got there";
    for (int i = 0; i < 30000 && parked() < Exchanges; ++i) {
        std::this_thread::sleep_for(1ms);
    }
    ASSERT_EQ(parked(), Exchanges) << "the tasks never parked in their receives";
    {
        SweepLockRecord record;
        nd::ns_stop(*st);   // on the test's thread, which is no worker
        EXPECT_EQ(record.count("the name server's exchanges"), 0u) << "sections that allocated:\n" << record.where("the name server's exchanges");
    }
    for (int i = 0; i < 30000 && ended.load() < Exchanges; ++i) {
        std::this_thread::sleep_for(1ms);
    }
    EXPECT_EQ(ended.load(), Exchanges) << "an exchange the stop did not end";
    {
        std::lock_guard g(st->exchanges_m);
        EXPECT_EQ(st->exchanges, nullptr) << "an exchange left in the list";
    }
    nd::ns_stop(*st);   // again: nothing left, nothing cancelled twice
}
