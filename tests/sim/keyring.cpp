//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// crypto::keyring inside a run of sgcl::sim (DESIGN 1592; package 1585's
// sketch, finding F4): set, get and remove had no branch for a run, so a
// run's program stored, read and removed secrets in the keychain or the
// Secret Service of the account that started the test, and a run's answer
// depended on the host's store. On the run's thread each now answers
// errc::unsupported ("a simulated run has no keyring") after the refusal of
// a broken name and calls nothing of the system's store; a thread outside
// the run, while it goes on and after it, keeps the process's store.
//
// No test here reaches the host's store: the library's simulation variant
// has a hook in place of the system's keyring (src/crypto/keyring_test.h),
// which counts the calls that would have reached it and answers for the
// store (get: not_found; set, remove: done). Which calls reached the road
// of the system's store is read from that count, outside the run.
#include <tests/types.h>
#include <sgcl/async.h>
#include <sgcl/crypto/keyring.h>
#include <sgcl/sim.h>
#include <src/crypto/keyring_test.h>
#include <tests/sim/sim_test.h>

#include <atomic>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {
    using sim_test::with_dir;
    namespace kr = sgcl::crypto::keyring;
    using sgcl::crypto::errc;
    using kr::detail::PlatformCall;

    // A service made for this test; the hook answers for every name
    constexpr std::string_view service = "org.sgcl.test.sim-keyring";
    constexpr std::string_view account = "alice";

    // The calls that reached the road of the system's store, by kind
    std::atomic<size_t> reached_set{0};
    std::atomic<size_t> reached_get{0};
    std::atomic<size_t> reached_remove{0};

    errc store_hook(PlatformCall call, std::string_view, std::string_view) noexcept {
        switch (call) {
        case PlatformCall::Set:
            reached_set.fetch_add(1);
            return errc{};
        case PlatformCall::Get:
            reached_get.fetch_add(1);
            return errc::not_found;
        case PlatformCall::Remove:
            reached_remove.fetch_add(1);
            return errc{};
        }
        return errc::unavailable;
    }

    size_t reached() noexcept {
        return reached_set.load() + reached_get.load() + reached_remove.load();
    }

    // The hook in place for one test, the counts from zero
    struct StoreHook {
        StoreHook() {
            reached_set.store(0);
            reached_get.store(0);
            reached_remove.store(0);
            kr::detail::platform_test_hook.store(&store_hook, std::memory_order_release);
        }

        ~StoreHook() {
            kr::detail::platform_test_hook.store(nullptr, std::memory_order_release);
        }

        StoreHook(const StoreHook&) = delete;
        StoreHook& operator=(const StoreHook&) = delete;
    };

    span<const byte> bytes_of(std::string_view s) {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }

    // What the three calls answered: the code (errc{} for success) and the
    // message of an error. Plain data: a thread outside the run writes one
    // into the test's frame (pitfall 11)
    struct Answers {
        errc set = errc::closed, get = errc::closed, remove = errc::closed;
        size_t got_size = 0;
        std::string set_message, get_message, remove_message;
        size_t reached_before = 0, reached_after = 0;   // the count around the three calls
    };

    void three_calls(Answers& a) {
        a.reached_before = reached();
        auto s = kr::set(service, account, bytes_of("refresh-token"));
        a.set = s ? errc{} : s.error().code();
        a.set_message = s ? std::string() : std::string(s.error().message().as_string_view());
        auto g = kr::get(service, account);
        a.get = g ? errc{} : g.error().code();
        a.got_size = g ? g->size() : 0;
        a.get_message = g ? std::string() : std::string(g.error().message().as_string_view());
        auto r = kr::remove(service, account);
        a.remove = r ? errc{} : r.error().code();
        a.remove_message = r ? std::string() : std::string(r.error().message().as_string_view());
        a.reached_after = reached();
    }

    // What the run's program read (the run's thread alone writes it)
    struct InRun {
        Answers own;               // the run's thread
        Answers outside;           // a thread outside the run, while it goes on
    };

    async::task<> program(tracked_ptr<InRun> got) {
        three_calls(got->own);
        Answers outside;   // plain data in the frame, alive across the join
        std::thread t([&outside] { three_calls(outside); });
        t.join();
        got->outside = outside;
        co_return;
    }

    async::task<> on_a_machine(sim::world w, tracked_ptr<InRun> got) {
        auto m = w.add_machine("m", sim::machine_options{});
        co_await m.run(program(got));
    }

    void expect_refused_in_a_run(const Answers& a) {
        EXPECT_EQ(a.set, errc::unsupported);
        EXPECT_EQ(a.get, errc::unsupported);
        EXPECT_EQ(a.remove, errc::unsupported);
        EXPECT_EQ(a.set_message, "keyring set: a simulated run has no keyring");
        EXPECT_EQ(a.get_message, "keyring get: a simulated run has no keyring");
        EXPECT_EQ(a.remove_message, "keyring remove: a simulated run has no keyring");
        EXPECT_EQ(a.reached_after, a.reached_before);   // nothing reached the system's store
    }

    void expect_the_process_store(const Answers& a) {
        EXPECT_EQ(a.set, errc{}) << a.set_message;
        EXPECT_EQ(a.get, errc::not_found) << a.get_message;   // the hook's answer: the call reached the road
        EXPECT_EQ(a.remove, errc{}) << a.remove_message;
        EXPECT_EQ(a.reached_after - a.reached_before, 3u);
    }
}

// The defect: a run's program reached the host's keyring with each of the
// three calls (on the old code the hook counts three calls of the run's
// thread). Now the run's thread reaches none and is answered
// errc::unsupported; a thread outside the run, during it and after it,
// reaches the process's store with each
TEST(SimKeyring_Tests, ARunsThreadReachesNoKeyringAThreadOutsideItTheProcesss) {
    StoreHook hook;
    tracked_ptr<InRun> got = make_tracked<InRun>();
    auto r = sim::run(1, [got](sim::world w) { return on_a_machine(w, got); }, with_dir(sim::options{.faults = fault::none}));
    ASSERT_TRUE(r) << r.error().message();
    expect_refused_in_a_run(got->own);
    expect_the_process_store(got->outside);
    EXPECT_EQ(reached_set.load(), 1u);
    EXPECT_EQ(reached_get.load(), 1u);
    EXPECT_EQ(reached_remove.load(), 1u);

    // after the run, the test's own thread: the process's store
    Answers after;
    three_calls(after);
    expect_the_process_store(after);
    EXPECT_EQ(reached(), 6u);
}

namespace {
    struct Lengths {
        errc empty = errc::closed, large = errc::closed;
        size_t reached_before = 0, reached_after = 0;
    };

    void two_lengths(Lengths& l) {
        const std::vector<byte> big(65536, byte(0x5a));
        l.reached_before = reached();
        auto e = kr::set(service, account, span<const byte>());
        l.empty = e ? errc{} : e.error().code();
        auto b = kr::set(service, account, span<const byte>(big.data(), big.size()));
        l.large = b ? errc{} : b.error().code();
        l.reached_after = reached();
    }

    struct LengthsInRun {
        Lengths own, outside;
    };

    async::task<> lengths_program(tracked_ptr<LengthsInRun> got) {
        two_lengths(got->own);
        Lengths outside;
        std::thread t([&outside] { two_lengths(outside); });
        t.join();
        got->outside = outside;
        co_return;
    }

    async::task<> lengths_run(sim::world, tracked_ptr<LengthsInRun> got) {
        co_await lengths_program(got);
    }
}

// A secret of length 0 and one of 64 KiB: in a run refused as the rest,
// before anything of the secret is read; on a thread outside the run each
// goes to the process's store
TEST(SimKeyring_Tests, ASecretOfLengthZeroOr64KiBInARunIsRefused) {
    StoreHook hook;
    tracked_ptr<LengthsInRun> got = make_tracked<LengthsInRun>();
    auto r = sim::run(2, [got](sim::world w) { return lengths_run(w, got); },
                      with_dir(sim::options{.faults = fault::none}));
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(got->own.empty, errc::unsupported);
    EXPECT_EQ(got->own.large, errc::unsupported);
    EXPECT_EQ(got->own.reached_after, got->own.reached_before);
    EXPECT_EQ(got->outside.empty, errc{});
    EXPECT_EQ(got->outside.large, errc{});
    EXPECT_EQ(got->outside.reached_after - got->outside.reached_before, 2u);
}

namespace {
    // The broken names of each of the three calls: a NUL in the service, a
    // NUL in the account, an empty service, an empty account
    struct Names {
        size_t refused = 0;   // invalid_argument thrown
        size_t answered = 0;  // returned instead
        size_t reached_before = 0, reached_after = 0;
    };

    template<class F>
    void expect_throw(Names& n, F f) {
        try {
            f();
            ++n.answered;
        } catch (const std::invalid_argument&) {
            ++n.refused;
        }
    }

    void broken_names(Names& n) {
        using namespace std::string_view_literals;
        const std::string_view names[4][2] = {
            {"org.sgcl\0test"sv, account},
            {service, "al\0ice"sv},
            {""sv, account},
            {service, ""sv},
        };
        n.reached_before = reached();
        for (const auto& p : names) {
            expect_throw(n, [&] { (void)kr::set(p[0], p[1], bytes_of("x")); });
            expect_throw(n, [&] { (void)kr::get(p[0], p[1]); });
            expect_throw(n, [&] { (void)kr::remove(p[0], p[1]); });
        }
        n.reached_after = reached();
    }

    struct NamesInRun {
        Names own, outside;
    };

    async::task<> names_program(tracked_ptr<NamesInRun> got) {
        broken_names(got->own);
        Names outside;
        std::thread t([&outside] { broken_names(outside); });
        t.join();
        got->outside = outside;
        co_return;
    }

    async::task<> names_run(sim::world, tracked_ptr<NamesInRun> got) {
        co_await names_program(got);
    }
}

// A name with a NUL, or empty, is the broken contract it is outside a run:
// invalid_argument before the run's answer, in a run and on a thread
// outside it alike, and nothing reaches the system's store
TEST(SimKeyring_Tests, ABrokenNameIsRefusedBeforeTheRunsAnswer) {
    StoreHook hook;
    tracked_ptr<NamesInRun> got = make_tracked<NamesInRun>();
    auto r = sim::run(3, [got](sim::world w) { return names_run(w, got); },
                      with_dir(sim::options{.faults = fault::none}));
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(got->own.refused, 12u);
    EXPECT_EQ(got->own.answered, 0u);
    EXPECT_EQ(got->own.reached_after, got->own.reached_before);
    EXPECT_EQ(got->outside.refused, 12u);
    EXPECT_EQ(got->outside.answered, 0u);
    EXPECT_EQ(got->outside.reached_after, got->outside.reached_before);
}
