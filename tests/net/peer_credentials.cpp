//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::connection::peer_credentials: both ends of a unix-domain connection
// of this process see this process (its uid, gid and pid); a child process
// (Python's socket) connecting to our listener is seen with its own pid; the
// refusals (TCP, the pair in memory, a closed connection), and TLS over a
// unix socket giving its socket's. Linux's SO_PEERCRED path is built there,
// not here (macOS: getpeereid and LOCAL_PEERPID).
#include <tests/types.h>
#include <tests/net/capped_starts.h>
#include <tests/common/temp_dir.h>
#include <tests/source_root.h>
#include <sgcl/io.h>
#include <sgcl/io/exec.h>
#include <sgcl/net/net.h>
#include <sgcl/net/tls.h>

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <unistd.h>

using namespace sgcl;

namespace {
    struct NetPeerCredentials_Tests : testing::Test {
        std::string dir;

        void SetUp() override {
            dir = io::make_temp_dir(sgcl_test::temp_root_str(), "pc-").value().str();   // short: a socket's path is at most 103 bytes (the process's directory: 68 on macOS)
        }

        void TearDown() override {
            io::remove_all(sgcl::string(dir));
        }

        sgcl::string at(const char* name) const {
            return sgcl::string(dir + "/" + name);
        }
    };

    bool have(const char* tool) {
        return test_helpers::have_tool(tool);
    }

    std::string slurp(const std::string& path) {
        std::ifstream in(path);
        std::stringstream s;
        s << in.rdbuf();
        return s.str();
    }
}

TEST_F(NetPeerCredentials_Tests, BothEndsSeeThisProcess) {
    auto l = net::unix_domain::listen(at("s")).value();
    auto client = net::unix_domain::connect(at("s")).value();
    auto server = l.accept().value();
    for (auto* c : {&client, &server}) {
        auto who = c->peer_credentials();
        ASSERT_TRUE(who) << std::string(who.error().message().as_string_view());
        EXPECT_EQ(who->uid, uint32_t(::geteuid()));
        EXPECT_EQ(who->gid, uint32_t(::getegid()));
        EXPECT_EQ(who->pid, int(::getpid()));
    }
    // a task's form is the same call: nothing waits
    (void)client.close();
    auto gone = client.peer_credentials();
    ASSERT_FALSE(gone);
    EXPECT_EQ(gone.error().code(), make_error_code(io::errc::closed));
    (void)server.close();
    (void)l.close();
}

TEST_F(NetPeerCredentials_Tests, TheOthersRefuse) {
    auto l = net::tcp::listen("127.0.0.1:0").value();
    auto c = net::tcp::connect(l.local_endpoint()).value();
    auto r = c.peer_credentials();
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), std::errc::operation_not_supported);
    auto [a, b] = net::connection::in_memory();
    EXPECT_EQ(a.peer_credentials().error().code(), std::errc::operation_not_supported);
    net::peer_credentials none;
    EXPECT_EQ(none.uid, 0u);
    EXPECT_EQ(none.pid, 0);
    (void)a.close();
    (void)b.close();
    (void)c.close();
    (void)l.close();
}

// Another process at the other end: its pid, not ours
TEST_F(NetPeerCredentials_Tests, AChildProcess) {
    if (!have("python3")) {
        GTEST_SKIP() << "no python3";
    }
    auto l = net::unix_domain::listen(at("s")).value();
    const std::string script = dir + "/c.py";
    std::ofstream(script) << "import socket, os, sys\n"
                             "s = socket.socket(socket.AF_UNIX)\n"
                             "s.connect(sys.argv[1])\n"
                             "s.sendall(str(os.getpid()).encode() + b'\\n')\n"
                             "s.recv(1)\n";
    io::command py = test_helpers::capped(test_helpers::QueryCap, "python3", {sgcl::string(script), at("s")});   // its pid is python's own, printed
    ASSERT_TRUE(py.start());
    auto s = l.accept().value();
    auto line = s.read_line();
    ASSERT_TRUE(line && *line);
    auto who = s.peer_credentials();
    ASSERT_TRUE(who);
    EXPECT_EQ(std::to_string(who->pid), std::string((*line)->as_string_view()));
    EXPECT_NE(who->pid, int(::getpid()));
    EXPECT_EQ(who->uid, uint32_t(::geteuid()));
    ASSERT_TRUE(s.write(sgcl::string("x")));
    (void)py.wait();
    test_helpers::dropped(py);
    (void)s.close();
    (void)l.close();
}

// TLS over a unix socket: the socket's credentials
TEST_F(NetPeerCredentials_Tests, TlsOverAUnixSocket) {
    auto pem = [](const char* name) {
        return sgcl::string(slurp((source_root() / "tests/net/tls_testdata" / name).string()));
    };
    net::tls::config sc;
    sc.identities = {net::tls::identity(pem("ecdsa.pem"), pem("ecdsa.key").as_span())};
    auto inner = net::unix_domain::listen(at("t")).value();
    auto l = net::tls::listen(inner, sc).value();
    net::tls::config cc;
    cc.roots = crypto::x509::certificate_pool::from_pem(pem("ca.pem"));
    cc.server_name = sgcl::string("localhost");
    auto raw = net::unix_domain::connect(at("t")).value();
    auto client = async::spawn(net::tls::async_client(raw, cc));
    auto s = l.accept().value();
    auto c = client.wait().value();
    EXPECT_EQ(s.peer_credentials()->pid, int(::getpid()));
    EXPECT_EQ(c.peer_credentials()->uid, uint32_t(::geteuid()));
    (void)c.close();
    (void)l.close();
}
