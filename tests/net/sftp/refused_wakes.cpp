//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A client's close() where the workers cannot start (DESIGN 1130): the close
// ends the session through one walk of wakes (fail_with: every request
// waiting for its answer), which stopped at the first wake that threw (rule
// 5 of async: the workers stopped and their start refused), left the
// requests after it waiting for good and skipped the session's close. Now
// the walk finishes, the session and the connection are closed, and the
// first error is thrown after them, the close done all the same. The
// session's close stood outside the walk: its post of the channel's CLOSE
// threw where the workers cannot start, and the ssh connection the sftp
// client had made for itself was never closed; now it is a step of the walk
#include <tests/net/ssh/helpers.h>
#include <tests/common/refused_start.h>
#include <sgcl/net/sftp.h>

#include <atomic>
#include <string_view>
#include <system_error>

using namespace sgcl_ssh_test;

namespace {
    // A server whose sftp answers the version and nothing after: every
    // request of the client waits for its answer
    net::ssh::server silent_sftp_server() {
        net::ssh::server srv;
        srv.host_keys = {key("ed25519")};
        srv.check_public_key = [](const sgcl::string&, const net::ssh::public_key&) { return true; };
        srv.handle([](net::ssh::server_session s) -> async::task<> {
            static constexpr char version[] = {0, 0, 0, 5, 2, 0, 0, 0, 3};   // SSH_FXP_VERSION 3 (draft-ietf-secsh-filexfer-02 §4)
            co_await s.output().async_write(sgcl::string(std::string_view(version, sizeof version)));
            (void)co_await s.input().async_read_all();   // the requests read and never answered
        });
        return srv;
    }

    async::task<bool> stat_fails(net::sftp::client fs, std::atomic<int>* waiting) {
        ++*waiting;
        auto r = co_await fs.async_stat(sgcl::string("a"));
        co_return !r;
    }
}

TEST(SftpRefusedWakes, ACloseWhereTheWorkersCannotStartEndsEveryRequest) {
    LocalServer s(silent_sftp_server());
    auto c = *net::ssh::client::connect(s.address(), client_options());
    auto fs = net::sftp::client::connect(c);
    ASSERT_TRUE(fs) << text(fs.error().message());
    std::atomic<int> waiting = {0};
    auto r1 = async::spawn(stat_fails(*fs, &waiting));
    auto r2 = async::spawn(stat_fails(*fs, &waiting));
    ASSERT_TRUE(test_wait::eventually([&] { return waiting.load() == 2; }));
    int threw = 0;
    {
        sgcl_test::RefusedStart refused;
        try {
            (void)fs->close();
        } catch (const std::system_error&) {
            ++threw;   // rule 5 of async: the close done all the same, its first refused wake thrown after it
        }
    }
    EXPECT_EQ(threw, 1);
    (void)async::scheduler::workers();
    EXPECT_TRUE(test_wait::eventually([&] { return r1.done() && r2.done(); })) << "a request the close's walk skipped was never woken";
    if (r1.done() && r2.done()) {
        EXPECT_TRUE(r1.wait());
        EXPECT_TRUE(r2.wait());
    }
    (void)c.close();
    async::scheduler::stop();
}

TEST(SftpRefusedWakes, ACloseWhereTheWorkersCannotStartClosesTheConnectionTheClientMade) {
    net::ssh::server srv = silent_sftp_server();
    srv.max_connections_per_user = 1;   // a second connection of the user refused while the first stays open
    LocalServer s(srv);
    auto fs = net::sftp::client::connect(s.address(), client_options());   // its own ssh connection
    ASSERT_TRUE(fs) << text(fs.error().message());
    std::atomic<int> waiting = {0};
    auto r1 = async::spawn(stat_fails(*fs, &waiting));
    ASSERT_TRUE(test_wait::eventually([&] { return waiting.load() == 1; }));
    int threw = 0;
    {
        sgcl_test::RefusedStart refused;
        try {
            (void)fs->close();
        } catch (const std::system_error&) {
            ++threw;   // rule 5 of async: the close done all the same, its first refused wake thrown after it
        }
        EXPECT_GE(sgcl_test::refused_starts.load(), 1) << "the close woke nobody: the case was not reached";
    }
    EXPECT_EQ(threw, 1);
    (void)async::scheduler::workers();
    EXPECT_TRUE(test_wait::eventually([&] { return r1.done(); })) << "the request the close's walk skipped was never woken";
    // the closed connection's end reaches the server, which then takes the
    // user's next one; one the close skipped holds the user's only place
    EXPECT_TRUE(test_wait::eventually([&] {
        auto d = net::ssh::client::connect(s.address(), client_options());
        if (!d) {
            return false;
        }
        (void)d->close();
        return true;
    })) << "the ssh connection the close skipped stayed open: the user's next one refused";
    if (r1.done()) {
        EXPECT_TRUE(r1.wait());
    }
    async::scheduler::stop();
}
