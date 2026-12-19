//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::dtls against OpenSSL's s_server and s_client (DTLS 1.2: OpenSSL has
// no DTLS 1.3): our client to `s_server -dtls1_2 -listen` (its cookie
// exchange) and `s_client -dtls1_2` to our listener, each suite of 1.2 we
// offer, ECDSA and RSA identities, a small MTU (fragmented flights), a
// client certificate, use_srtp's profile and the exported SRTP keys
// compared with -keymatexport.
#include <tests/types.h>
#include <tests/common/capped_run.h>
#include <tests/net/bind_named.h>
#include <tests/net/dtls/dtls_test.h>
#include <tests/net/helper_process.h>
#include <sgcl/async/async.h>
#include <tests/common/text_bytes.h>

#include <chrono>
#include <string>
#include <thread>

namespace {
    namespace dtls = sgcl::net::dtls;
    namespace tls = sgcl::net::tls;
    using namespace dtls_test;

    int free_udp_port() {
        auto u = sgcl::net::udp::bind(sgcl::string("127.0.0.1:0"));
        const int p = u->local_endpoint().port();
        (void)u->close();
        return p;
    }

    bool have_openssl() {
        return bind_test::run("openssl s_client -help").find("dtls1_2") != std::string::npos;
    }

    // s_server -dtls1_2 on a port of its own: its output in a file; what it
    // writes to the client comes from `reply` after a second. The shell, its
    // feed and the server under one time cap of 20 s (RULES §7;
    // tests/net/capped_starts.h), whose group the wrapper kills at the cap
    // and at the test's end: a server the cap ends shows in its log, which
    // the test reads
    struct OpensslServer {
        sgcl_test::TempDir dir{"openssl"};
        int port = free_udp_port();
        std::unique_ptr<test_helpers::helper_process> p;

        OpensslServer(const std::string& args, const std::string& reply) {
            const std::string log = (dir.path() / "out.log").string();
            const std::string cmd = "sh -c \"(sleep 1; printf '" + reply + "\\n'; sleep 4) | openssl s_server -dtls1_2 -listen -naccept 1 -accept 127.0.0.1:" + std::to_string(port) + " " + args +
                                    " > '" + log + "' 2>&1\"";
            p = std::make_unique<test_helpers::helper_process>(cmd, 20);
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
        }

        std::string log() const {
            return slurp((dir.path() / "out.log").string());
        }

        // the log holding `what`, waited for (5 s at most)
        bool logged(const std::string& what) const {
            for (int i = 0; i < 50; ++i) {
                if (log().find(what) != std::string::npos) {
                    return true;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            return false;
        }

        std::string address() const {
            return "127.0.0.1:" + std::to_string(port);
        }
    };

    std::string files(const std::string& leaf) {
        return "-cert '" + testdata() + leaf + ".pem' -key '" + testdata() + leaf + ".key'";
    }

    void exchange(const dtls::connection& c, OpensslServer& s, const std::string& marker) {
        std::string msg = "from-sgcl-" + marker;
        ASSERT_TRUE(c.send(span<const byte>(reinterpret_cast<const byte*>(msg.data()), msg.size())));
        EXPECT_TRUE(s.logged(msg)) << s.log();
        sgcl::vector<byte> buf(16384);
        c.set_read_deadline(sgcl::clock::now() + 5 * second);
        auto n = c.receive(buf.as_slice());
        ASSERT_TRUE(n) << str(n.error().message()) << s.log();
        EXPECT_EQ(std::string(reinterpret_cast<const char*>(buf.data()), *n), "from-openssl\n");
    }
}

// Our client to s_server: each 1.2 suite of ECDSA and of RSA, and a small MTU
TEST(DtlsInterop, ClientToOpensslServer) {
    if (!have_openssl()) {
        GTEST_SKIP() << "openssl without DTLS";
    }
    struct Case {
        std::string leaf;
        tls::cipher cipher;
        size_t mtu;
    };
    for (const Case& k : {Case{"ecdsa", tls::cipher::ecdhe_ecdsa_aes_128_gcm_sha256, 1200}, Case{"ecdsa", tls::cipher::ecdhe_ecdsa_aes_256_gcm_sha384, 1200},
                          Case{"ecdsa", tls::cipher::ecdhe_ecdsa_chacha20_poly1305_sha256, 1200}, Case{"rsa", tls::cipher::ecdhe_rsa_aes_128_gcm_sha256, 1200},
                          Case{"rsa", tls::cipher::ecdhe_rsa_aes_256_gcm_sha384, 300}, Case{"rsa", tls::cipher::ecdhe_rsa_chacha20_poly1305_sha256, 1200}}) {
        OpensslServer s(files(k.leaf), "from-openssl");
        auto cc = client();
        cc.max_version = tls::version::tls12;
        cc.ciphers = {k.cipher};
        dtls::options o;
        o.mtu = k.mtu;
        o.handshake_timeout = 10 * second;
        auto c = dtls::connect(sgcl::string(s.address()), cc, o);
        ASSERT_TRUE(c) << str(c.error().message()) << "\n" << s.log();
        EXPECT_EQ(c->state().version, tls::version::tls12);
        EXPECT_EQ(c->state().cipher, k.cipher);
        exchange(*c, s, k.leaf + std::to_string(int(k.cipher)));
        (void)c->close();
    }
}

// s_client to our listener: the message echoed back
TEST(DtlsInterop, OpensslClientToListener) {
    if (!have_openssl()) {
        GTEST_SKIP() << "openssl without DTLS";
    }
    for (const std::string leaf : {"ecdsa", "rsa"}) {
        auto sc = server(leaf);
        auto l = dtls::listen("127.0.0.1:0", sc);
        ASSERT_TRUE(l);
        auto served = async::spawn([](dtls::listener l) -> async::task<std::string> {
            auto c = co_await l.async_accept();
            if (!c) {
                co_return "accept: " + str(c.error().message());
            }
            sgcl::vector<byte> buf(16384);
            auto n = co_await c->async_receive(buf.as_slice());
            if (!n) {
                co_return "receive: " + str(n.error().message());
            }
            std::string got(reinterpret_cast<const char*>(buf.data()), *n);
            std::string reply = "echo:" + got;
            (void)co_await c->async_send(kept_bytes(span<const byte>(reinterpret_cast<const byte*>(reply.data()), reply.size())));
            co_await async::sleep(500 * millisecond);
            (void)c->close();
            co_return got;
        }(*l));
        // s_client fed through a pipe, under a time cap of 15 s (RULES §7)
        const sgcl_test::capped_run r = sgcl_test::run_capped("openssl s_client -dtls1_2 -no_ign_eof -connect " + str(l->local_endpoint().to_string()) + " -CAfile '" + testdata() +
                                                                  "ca.pem' -servername localhost -verify_return_error",
                                                              15, {.input = "printf 'hello-from-openssl\\n'; sleep 2", .merge_err = true});
        EXPECT_FALSE(r.capped) << "a dropped query: s_client past its cap of 15 s";
        const std::string& out = r.out;
        (void)l->close();   // a server task still waiting ends too
        EXPECT_EQ(served.wait(), "hello-from-openssl\n") << out;
        EXPECT_NE(out.find("echo:hello-from-openssl"), std::string::npos) << out;
    }
}

// use_srtp (RFC 5764) both ways, the profile and the keys of "EXTRACTOR-dtls_srtp" as OpenSSL exports them
TEST(DtlsInterop, SrtpProfileAndKeys) {
    if (!have_openssl()) {
        GTEST_SKIP() << "openssl without DTLS";
    }
    OpensslServer s(files("ecdsa") + " -use_srtp SRTP_AES128_CM_SHA1_80 -keymatexport EXTRACTOR-dtls_srtp -keymatexportlen 60", "from-openssl");
    auto cc = client();
    cc.max_version = tls::version::tls12;
    dtls::options o;
    o.srtp_profiles = {0x0007, 0x0001};   // SRTP_AEAD_AES_128_GCM, SRTP_AES128_CM_HMAC_SHA1_80
    auto c = dtls::connect(sgcl::string(s.address()), cc, o);
    ASSERT_TRUE(c) << str(c.error().message()) << s.log();
    EXPECT_EQ(c->srtp_profile(), 0x0001);
    auto keys = c->export_keying_material("EXTRACTOR-dtls_srtp", {}, 60);
    ASSERT_TRUE(keys);
    std::string hex;
    for (auto b : keys->as_span()) {
        static const char* d = "0123456789ABCDEF";
        hex += d[uint8_t(b) >> 4];
        hex += d[uint8_t(b) & 15];
    }
    EXPECT_TRUE(s.logged("Keying material: " + hex)) << s.log();
    exchange(*c, s, "srtp");
}

// Client certificates both ways: our client's to `s_server -Verify 1` (it requires one), s_client's (and its
// fragmenting MTU of 500) to our listener requiring one
TEST(DtlsInterop, ClientCertificates) {
    if (!have_openssl()) {
        GTEST_SKIP() << "openssl without DTLS";
    }
    {
        OpensslServer s(files("ecdsa") + " -Verify 1 -CAfile '" + testdata() + "ca.pem'", "from-openssl");
        auto cc = client();
        cc.max_version = tls::version::tls12;
        cc.identities = {identity("client_ecdsa")};
        auto c = dtls::connect(sgcl::string(s.address()), cc);
        ASSERT_TRUE(c) << str(c.error().message()) << s.log();
        exchange(*c, s, "mtls");
        EXPECT_NE(s.log().find("sgcl test client ecdsa"), std::string::npos) << s.log();
        (void)c->close();
    }
    auto sc = server();
    sc.client_auth = tls::client_auth::require;
    sc.client_roots = sgcl::crypto::x509::certificate_pool::from_pem(sgcl::string(slurp(testdata() + "ca.pem")));
    auto l = dtls::listen("127.0.0.1:0", sc);
    ASSERT_TRUE(l);
    auto served = async::spawn([](dtls::listener l) -> async::task<size_t> {
        auto c = co_await l.async_accept();
        if (!c) {
            co_return 0;
        }
        const size_t n = c->state().peer_certificates.size();
        sgcl::vector<byte> buf(16384);
        auto got = co_await c->async_receive(buf.as_slice());
        if (got) {
            (void)co_await c->async_send(kept_bytes(span<const byte>(buf.data(), *got)));
        }
        co_await async::sleep(500 * millisecond);
        (void)c->close();
        co_return n;
    }(*l));
    // s_client fed through a pipe, under a time cap of 15 s (RULES §7)
    const sgcl_test::capped_run r = sgcl_test::run_capped("openssl s_client -dtls1_2 -no_ign_eof -mtu 500 -connect " + str(l->local_endpoint().to_string()) + " -CAfile '" + testdata() +
                                                              "ca.pem' -servername localhost -verify_return_error -cert '" + testdata() + "client_ecdsa.pem' -key '" + testdata() +
                                                              "client_ecdsa.key'",
                                                          15, {.input = "printf 'with-cert\\n'; sleep 2", .merge_err = true});
    EXPECT_FALSE(r.capped) << "a dropped query: s_client past its cap of 15 s";
    const std::string& out = r.out;
    (void)l->close();
    EXPECT_GE(served.wait(), 1u) << out;
    EXPECT_NE(out.find("with-cert"), std::string::npos) << out;
}
