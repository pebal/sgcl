//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The closes of the listeners where the workers cannot start (DESIGN 1130):
// a TLS listener's and a PROXY protocol listener's close() are noexcept and
// close the channel their accepts wait on; where the workers are stopped and
// their start refused (rule 5 of async: std::system_error to a waker that is
// not quiet), the wake threw through the noexcept and ended the program
// (std::terminate). Now the wakes are quiet: the close returns, the accept's
// task is queued for the workers' next start and ends there with closed
#include <tests/types.h>
#include <tests/source_root.h>
#include <tests/common/eventually.h>
#include <tests/common/refused_start.h>

#include <sgcl/net/net.h>
#include <sgcl/net/proxy_protocol.h>
#include <sgcl/net/tls.h>

#include <atomic>
#include <fstream>
#include <sstream>
#include <string>

namespace {
    namespace net = sgcl::net;
    namespace tls = sgcl::net::tls;

    std::string slurp(const std::string& name) {
        std::ifstream in((source_root() / "tests/net/tls_testdata" / name).string());
        std::stringstream s;
        s << in.rdbuf();
        return s.str();
    }

    sgcl::async::task<bool> accept_ends_closed(net::listener l, std::atomic<bool>& awaiting) {
        awaiting = true;
        auto c = co_await l.async_accept();
        co_return !c && c.error().is_closed();
    }

    // An accept waiting on the listener, the workers stopped after its step
    // and their start refused, then the close on this thread: it returns
    // (on the old library the program ends here), and the accept ends closed
    // at the workers' next start
    void close_where_the_workers_cannot_start(net::listener l) {
        std::atomic<bool> awaiting = {false};
        auto accepting = sgcl::async::spawn(accept_ends_closed(l, awaiting));
        ASSERT_TRUE(test_wait::eventually([&] { return awaiting.load(); }));
        {
            sgcl_test::RefusedStart refused;
            auto closed = l.close();
            EXPECT_TRUE(closed) << closed.error().message();
            EXPECT_GE(sgcl_test::refused_starts.load(), 1) << "the close woke nobody: the case was not reached";
            EXPECT_FALSE(accepting.done());
        }
        (void)sgcl::async::scheduler::workers();   // the next start: the queued accept runs
        EXPECT_TRUE(accepting.wait());
        sgcl::async::scheduler::stop();
    }
}

TEST(NetRefusedWakes_Tests, ATlsListenersCloseWhereTheWorkersCannotStartQueuesTheAccept) {
    tls::config c;
    c.identities = {tls::identity(sgcl::string(slurp("ecdsa.pem")), sgcl::string(slurp("ecdsa.key")).as_span())};
    auto l = tls::listen("127.0.0.1:0", c);
    ASSERT_TRUE(l) << l.error().message();
    close_where_the_workers_cannot_start(*l);
}

TEST(NetRefusedWakes_Tests, AProxyListenersCloseWhereTheWorkersCannotStartQueuesTheAccept) {
    net::proxy_protocol::options o;
    o.trusted = {net::ip_network("127.0.0.0/8")};
    auto l = net::proxy_protocol::listen("127.0.0.1:0", o);
    ASSERT_TRUE(l) << l.error().message();
    close_where_the_workers_cannot_start(*l);
}
