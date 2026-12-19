//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// ssh::server's penalty table at the end of a serve that ends without close()
// or shutdown() (DESIGN 1485): the program closes its own listener, the accept
// loop ends and empties the table, and a connection accepted before that end
// and ending after it adds no row. The server's rows hook gives the table's
// rows at each connection's end, after its penalty was decided; the table
// unit's form, which also ran on the code before the fix, is
// SshServerPenalty.TheTableTakesNoRowOnceTheServeHasEnded
// (tests/net/ssh/server_penalty.cpp)
#include <tests/net/ssh/helpers.h>
#include <tests/net/late_link.h>
#include <src/net/ssh/server_state.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <string>
#include <thread>

using namespace sgcl;
using namespace sgcl_ssh_test;

namespace {
    std::atomic<int> ends{0};
    std::atomic<size_t> rows_at_end{0};   // the table's rows at the last end

    void on_end(size_t rows) {
        rows_at_end = rows;
        ++ends;
    }

    // Until n ends were decided (30 s a net, not a measure)
    bool wait_ends(int n) {
        const auto net = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (ends.load() < n && std::chrono::steady_clock::now() < net) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return ends.load() >= n;
    }
}

// A connection accepted before the serve's end, held at its link (the
// server's link hook) until the serve has returned, then passing its grace
// (grace_exceeded, 60 s, over the threshold of 45): its end leaves the table
// empty. On 0d87652a3 the end added a row to the table emptied before it
TEST(SshServerPenaltyEnd, NoRowIsAddedOnceTheServeHasEnded) {
    namespace late = sgcl_test::late_link;
    late::reset();
    ends = 0;
    rows_at_end = 0;
    net::ssh::server srv = echo_server();
    srv.check_public_key = {};
    srv.check_password = [](const sgcl::string&, sgcl::string_view) { return false; };
    srv.penalties = net::ssh::penalties{.auth_failure = 30 * second, .grace_exceeded = 60 * second, .threshold = 45 * second, .max = 600 * second};
    srv.login_grace_time = 200 * millisecond;
    auto l = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(l.has_value());
    const uint16_t port = l->local_endpoint().port();
    net::ssh::detail::server_end_rows_test_hook.store(&on_end);
    net::ssh::detail::server_link_test_hook.store(&late::hold);
    auto served = async::spawn(srv.async_serve(*l));
    auto c = net::tcp::connect(sgcl::string("127.0.0.1:" + std::to_string(port)));
    const bool held = c.has_value() && late::wait_held();   // accepted, its task at the link
    (void)l->close();                                       // the program ends the serve
    const auto r = served.wait();
    late::release();
    net::ssh::detail::server_link_test_hook.store(nullptr);
    ASSERT_TRUE(held);
    EXPECT_FALSE(r.has_value());   // the accept failed: the serve's end
    EXPECT_EQ(ends.load(), 0);     // the connection still runs
    c->set_read_deadline(sgcl::clock::now() + 30 * second);
    vector<byte> buf(256);
    auto n = c->read(buf.as_slice());
    EXPECT_TRUE(n && *n > 0);   // the version line, then silence until the grace
    const bool ended = wait_ends(1);
    net::ssh::detail::server_end_rows_test_hook.store(nullptr);
    ASSERT_TRUE(ended);
    EXPECT_EQ(rows_at_end.load(), 0u);
    (void)c->close();
    srv.close();
}
