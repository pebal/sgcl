//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A client's close() where the workers cannot start (DESIGN 1130): the close
// ends the session through one walk of wakes (ldap_end: every operation
// waiting for its answer, every one held behind a bind), which stopped at the
// first wake that threw (rule 5 of async: the workers stopped and their start
// refused) and left the operations after it waiting for good. Now the walk
// finishes and the first error is thrown after it, the close done all the
// same
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <tests/common/refused_start.h>
#include <sgcl/core/thread.h>
#include <sgcl/net/ldap/client.h>

#include <array>
#include <atomic>
#include <system_error>

namespace {
    namespace ldap = sgcl::net::ldap;

    // An extended request of RFC 4532 (who am I), by RFC 4511's encoding:
    // the LDAPMessage's tag and length (2), the message id (3 with a one-byte
    // id), the ExtendedRequest's tag and length (2), requestName's tag and
    // length (2) and the OID 1.3.6.1.4.1.4203.1.11.3 as text (23): 32 bytes
    // at least
    constexpr size_t WhoAmIBytes = 32;

    // The far end read on a thread of its own until the test closes it: the
    // in-memory pipe hands a write over to a read, so the client's writes
    // (its CONNECT, its requests) go through while nobody answers them
    struct Drain {
        net::connection far;
        std::atomic<size_t> received = {0};   // the bytes the client wrote
        sgcl::thread reader;

        explicit Drain(const net::connection& c)
        : far(c), reader([c, this] {
            std::array<byte, 512> buf;
            while (auto n = c.read(span<byte>(buf))) {
                received += *n;
            }
        }) {
        }

        Drain(const Drain&) = delete;
        Drain& operator=(const Drain&) = delete;

        ~Drain() {
            (void)far.close();
            reader.join();
        }
    };

    async::task<bool> who_am_i_fails(ldap::client c, std::atomic<int>* waiting) {
        ++*waiting;
        auto r = co_await c.async_who_am_i();
        co_return !r;
    }
}

TEST(LdapRefusedWakes, ACloseWhereTheWorkersCannotStartEndsEveryOperation) {
    auto [near, far] = net::connection::in_memory();   // nobody answers: the three operations wait for their answers
    Drain drain(far);   // the requests taken, so that each waits for its answer
    ldap::client::options o;
    o.security = ldap::security::none;
    o.timeout = duration::zero();   // no operation's timeout: only the close ends one
    auto c = ldap::client::connect(near, o);
    ASSERT_TRUE(c) << c.error().message();
    std::atomic<int> waiting = {0};
    auto b1 = async::spawn(who_am_i_fails(*c, &waiting));
    auto b2 = async::spawn(who_am_i_fails(*c, &waiting));
    auto b3 = async::spawn(who_am_i_fails(*c, &waiting));   // one of the three reads the socket; the other two wait for their answers, so that a wake follows the first that throws
    ASSERT_TRUE(test_wait::eventually([&] { return waiting.load() == 3 && drain.received.load() >= 3 * WhoAmIBytes; }));   // the three requests written: each waits for its answer
    int threw = 0;
    {
        sgcl_test::RefusedStart refused;
        try {
            (void)c->close();
        } catch (const std::system_error&) {
            ++threw;   // rule 5 of async: the close done all the same, its first refused wake thrown after it
        }
        EXPECT_GE(sgcl_test::refused_starts.load(), 1) << "the close woke nobody: the case was not reached";
    }
    EXPECT_EQ(threw, 1);
    (void)async::scheduler::workers();
    EXPECT_TRUE(test_wait::eventually([&] { return b1.done() && b2.done() && b3.done(); })) << "an operation the close's walk skipped was never woken";
    if (b1.done() && b2.done() && b3.done()) {
        EXPECT_TRUE(b1.wait());
        EXPECT_TRUE(b2.wait());
        EXPECT_TRUE(b3.wait());
    }
    async::scheduler::stop();
}
