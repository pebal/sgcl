//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// ssh::client: what run()'s frame holds of a command's output while the
// command goes on (DESIGN 1433; the loop of tests/net/client_frames.h). run
// gathers the output as the server sends it, to the session's close, in
// locals across its waits (client.cpp, _co_run); on 6578f7a08 they were
// std::strings the collector's count does not see. The server is the
// module's own in this process: its session writes 120 000 bytes of output
// for the command "big" (1 byte for the control's "small"), then waits for
// the test's end; the call and the client let go of by the program, the
// client's transport the test's own connection, closed at the loop's end
// (the call then ends with the connection).
#include <tests/net/ssh/helpers.h>
#include <tests/net/client_frames.h>

#include <chrono>
#include <string>

using namespace sgcl;
using namespace sgcl_ssh_test;

namespace {
    constexpr size_t Sent = 120000;   // the command's output

    net::ssh::server output_server(const async::event& done) {
        net::ssh::server srv;
        srv.host_keys = {key("ed25519")};
        srv.check_public_key = [](const sgcl::string&, const net::ssh::public_key&) { return true; };
        srv.handle([done](net::ssh::server_session s) -> async::task<> {
            const bool big = text(s.command()) == "big";
            co_await s.output().async_write(sgcl::string(std::string(big ? Sent : 1, 'o')));
            co_await done;   // the session goes on until the test's end
            co_await s.async_exit(0);
        });
        return srv;
    }

    void one(const LocalServer& srv, sgcl_test::HeldEnds& held, bool input) {
        auto t = net::tcp::connect(srv.address());
        ASSERT_TRUE(t.has_value());
        held.keep(*t);
        auto c = net::ssh::client::async_connect(*t, client_options()).wait();
        ASSERT_TRUE(c.has_value()) << c.error().message();
        held.let_go(c->async_run(string(input ? "big" : "small")));   // let go of: it runs to its end, at the end of the connection, which the loop waits for
    }
}

// The bounds, a client: the count's rise at least half the output's bytes
// (the count lags the truth by up to 64 KB a thread, tests/common/
// plain_bytes.h) and under 262 144 B (120 000 bytes appended as the
// channel's data comes into a string that grows by doubling: at most twice
// what came); everything given back once the connections close. At k 8 and
// 32. On 6578f7a08 the output was a std::string: the rise is about 0
TEST(SshClientFrames, ARunWhoseCommandGoesOnHoldsItsOutputCounted) {
    async::event done;
    {
        LocalServer srv(output_server(done));
        for (size_t k : {size_t(8), size_t(32)}) {
            auto f = sgcl_test::held_frames("ssh run output", k, Sent * 3 / 4, [&](bool input, sgcl_test::HeldEnds& held) { one(srv, held, input); });
            EXPECT_GE(f.per_client(k), double(Sent) / 2) << "k " << k << ": control " << f.control << " B, input " << f.input << " B";
            EXPECT_LT(f.per_client(k), 262144.0) << "k " << k;
            EXPECT_TRUE(f.given_back) << "k " << k;
        }
        done.set();
    }
}
