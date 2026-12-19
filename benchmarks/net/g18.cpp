//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The cases of stage 1c group g18 (AES-SIV, NTS, TSIG, SNMP, DTLS), each a
// fixed number of operations after a warm-up, one line "g18 <case> <side>
// ns/op=..." (peak memory: run under time -l):
//
//   aes_siv_seal  sgcl|openssl [n]   seal of n bytes (default 1024), the key set for each message (OpenSSL's
//                                    EVP AES-128-SIV is one-shot: keyed per message), 16 bytes of AAD
//   tsig_sign_verify sgcl            an answer (a header and 288 bytes of one TXT record) signed and checked (HMAC-SHA256)
//   ntp_query sgcl | nts_query sgcl  loopback queries to the module's server, plain and NTS (cookies held)
//   nts_ke sgcl                      a new NTS client's key exchange and first query (TLS 1.3 over loopback TCP)
//   snmp_get sgcl ADDR               v3 authPriv (SHA-1, AES-128) GETs of sysDescr.0 of the agent at ADDR, user
//                                    privuser/authpass123/privpass123; ADDR "self": the module's own agent
//   dtls12_handshake | dtls13_handshake sgcl [ADDR]   new associations over loopback, the module's both sides
//                                    (ADDR: the module's client to that server, e.g. openssl s_server -dtls1_2 -listen)
//   dtls12_echo | dtls13_echo sgcl   1 KB messages echoed over one association
//   dtls12_records | dtls13_records sgcl   the engines alone, no sockets: a 1 KiB message sealed by one and opened by the other
//   dtls12_engine_handshake | dtls13_engine_handshake sgcl   the engines alone: whole handshakes
//   dtls12_hello_flood | dtls13_hello_flood sgcl   a first ClientHello without a cookie sent to a listener and its
//                                    stateless answer (HelloVerifyRequest, HelloRetryRequest) read, one at a time: what
//                                    a hello of a spoofed source costs the listener (DESIGN 1085 E3; no Go side: Go's
//                                    standard library has no DTLS)
#include <benchmarks/common.h>
#include <benchmarks/gc_line.h>
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/crypto/siv.h>
#include <sgcl/net.h>
#include <sgcl/net/dtls.h>
#include <sgcl/net/ntp.h>
#include <sgcl/net/snmp.h>
#include <src/net/detail/tsig.h>
#include <src/net/tls/detail/dtls.h>
#include <src/net/tls_state.h>

#if defined(SGCL_BENCH_OPENSSL)
#include <openssl/evp.h>
#endif

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {
    using namespace sgcl;
    namespace nd = sgcl::net::detail;

    std::string slurp(const std::string& path) {
        std::ifstream in(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }

    std::string testdata() {
        const char* root = std::getenv("SGCL_SOURCE_ROOT");
        return std::string(root ? root : ".") + "/tests/net/tls_testdata/";
    }

    net::tls::config server_config() {
        net::tls::config c;
        c.identities = {net::tls::identity(string(slurp(testdata() + "ecdsa.pem")), string(slurp(testdata() + "ecdsa.key")).as_span())};
        return c;
    }

    net::tls::config client_config() {
        net::tls::config c;
        c.roots = crypto::x509::certificate_pool::from_pem(string(slurp(testdata() + "ca.pem")));
        c.server_name = string("localhost");
        return c;
    }

    template<class F>
    void measure(const char* what, const char* side, size_t ops, F f) {
        for (size_t i = 0; i < ops / 10 + 1; ++i) {
            f();   // warm-up
        }
        const bench::GcLine gc;   // the collector's line over the timed part (SGCL_BENCH_GC=1)
        const auto t0 = bench::Clock::now();
        for (size_t i = 0; i < ops; ++i) {
            f();
        }
        const double wall = bench::seconds_since(t0);
        std::printf("g18 %s %s ns/op=%.1f ops=%zu wall=%.2fs cpu=%.2fs\n", what, side, wall * 1e9 / double(ops), ops, wall, bench::cpu_seconds());
        gc.print(what, double(ops));
    }

    void fail(const char* what) {
        std::fprintf(stderr, "g18: %s\n", what);
        std::exit(1);
    }
}

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: g18 <case> <side> [arg]\n");
        return 2;
    }
    const std::string what = argv[1], side = argv[2];
    const size_t ops = std::getenv("G18_OPS") ? size_t(std::atoll(std::getenv("G18_OPS"))) : 0;
    if (what == "aes_siv_seal") {
        const size_t n = argc > 3 ? size_t(std::atoll(argv[3])) : 1024;
        std::vector<uint8_t> key(32, 7), aad(16, 3), in(n, 5), out(n + 16);
        if (side == "sgcl") {
            measure("aes_siv_seal", "sgcl", ops ? ops : 200000, [&] {
                crypto::aes_siv s(span<const byte>(reinterpret_cast<const byte*>(key.data()), 32));
                auto sealed = s.seal(slice<const byte>(), span<const byte>(reinterpret_cast<const byte*>(in.data()), n), span<const byte>(reinterpret_cast<const byte*>(aad.data()), 16));
                if (sealed.size() != n + 16) {
                    fail("seal");
                }
            });
            return 0;
        }
#if defined(SGCL_BENCH_OPENSSL)
        EVP_CIPHER* c = EVP_CIPHER_fetch(nullptr, "AES-128-SIV", nullptr);
        EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
        if (!c || !ctx) {
            fail("no AES-128-SIV in this OpenSSL");
        }
        measure("aes_siv_seal", "openssl", ops ? ops : 200000, [&] {
            int l = 0, f = 0;
            EVP_EncryptInit_ex(ctx, c, nullptr, key.data(), nullptr);
            EVP_EncryptUpdate(ctx, nullptr, &l, aad.data(), 16);
            EVP_EncryptUpdate(ctx, out.data() + 16, &l, in.data(), int(n));
            EVP_EncryptFinal_ex(ctx, out.data() + 16 + l, &f);
            EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_GET_TAG, 16, out.data());
        });
        EVP_CIPHER_CTX_free(ctx);
        EVP_CIPHER_free(c);
        return 0;
#else
        fail("built without OpenSSL");
#endif
    }
    if (what == "tsig_sign_verify") {
        tracked_ptr<nd::TsigKeyState> k = make_tracked<nd::TsigKeyState>();
        nd::dns_name_from_text("bench-key.", k->name);
        k->name_text = "bench-key.";
        k->algorithm = net::dns::tsig_algorithm::hmac_sha256;
        k->secret.assign(32, 0x42);
        // a header (id 0x1234, QR, one answer) and a TXT record of the root of 277 bytes of text
        std::vector<uint8_t> m(1024, 0);
        m[0] = 0x12;
        m[1] = 0x34;
        m[2] = 0x80;
        m[7] = 1;
        const size_t base = 12 + 1 + 10 + 278;
        m[12] = 0;   // the root
        m[14] = 16;  // TXT
        m[16] = 1;   // IN
        m[21] = uint8_t(278 >> 8);
        m[22] = uint8_t(278 & 0xFF);
        m[23] = 255;
        m[23 + 256] = 21;
        const int64_t now = time::detail::now_nanos() / 1000000000;
        uint8_t request_mac[32] = {};
        measure("tsig_sign_verify", "sgcl", ops ? ops : 200000, [&] {
            size_t size = base;
            m[10] = 0;
            m[11] = 0;
            nd::TsigVariables v;
            v.time_signed = uint64_t(now);
            if (!nd::tsig_sign(m.data(), size, m.size(), *k, 0x1234, v, request_mac, 32, false, nullptr)) {
                fail("sign");
            }
            nd::TsigRecord t;
            if (nd::tsig_check(m.data(), size, *k, request_mac, 32, now, t) != nd::TsigCheck::ok) {
                fail("check");
            }
        });
        return 0;
    }
    if (what == "ntp_query" || what == "nts_query" || what == "nts_ke") {
        net::ntp::server s;
        auto u = net::udp::bind(string("127.0.0.1:0")).value();
        auto l = net::tcp::listen(string("127.0.0.1:0")).value();
        s.nts_tls = server_config();
        s.nts_server = string("127.0.0.1");
        s.nts_port = u.local_endpoint().port();
        auto serving = async::spawn(s.async_serve(u));
        auto keying = async::spawn(s.async_serve_key_exchange(l));
        const string ntp_address = string("127.0.0.1:") + string(std::to_string(u.local_endpoint().port()));
        const string ke_address = string("127.0.0.1:") + string(std::to_string(l.local_endpoint().port()));
        net::ntp::options o;
        o.timeout = 2 * second;
        if (what == "ntp_query") {
            measure("ntp_query", "sgcl", ops ? ops : 20000, [&] {
                if (!net::ntp::query(ntp_address, o)) {
                    fail("query");
                }
            });
        } else {
            o.nts = true;
            o.tls = client_config();
            if (what == "nts_query") {
                net::ntp::client c(ke_address, o);
                measure("nts_query", "sgcl", ops ? ops : 20000, [&] {
                    if (!c.query()) {
                        fail("nts query");
                    }
                });
            } else {
                measure("nts_ke", "sgcl", ops ? ops : 500, [&] {
                    net::ntp::client c(ke_address, o);
                    if (!c.query()) {
                        fail("nts ke");
                    }
                });
            }
        }
        s.close();
        (void)serving.wait();
        (void)keying.wait();
        return 0;
    }
    if (what == "snmp_get") {
        const std::string address = argc > 3 ? argv[3] : "self";
        net::snmp::user user{.name = "privuser", .auth = net::snmp::auth::sha1, .auth_password = "authpass123", .privacy = net::snmp::privacy::aes128,
                             .privacy_password = "privpass123"};
        optional<net::snmp::agent> agent;
        async::task<expected<void, io::error>> serving;
        string at = string(address);
        if (address == "self") {
            agent.emplace();
            agent->users = {user};
            auto u = net::udp::bind(string("127.0.0.1:0")).value();
            at = string("127.0.0.1:") + string(std::to_string(u.local_endpoint().port()));
            serving = async::spawn(agent->async_serve(u));
        }
        net::snmp::options o;
        o.user = user;
        auto c = net::snmp::client::connect(at, o);
        if (!c) {
            fail("snmp connect");
        }
        const net::snmp::oid descr("1.3.6.1.2.1.1.1.0");
        measure("snmp_get", address == "self" ? "sgcl-agent" : "snmpd", ops ? ops : 20000, [&] {
            if (!c->get(descr)) {
                fail("snmp get");
            }
        });
        if (agent) {
            agent->close();
            (void)serving.wait();
        }
        return 0;
    }
    if (what.ends_with("_records") || what.ends_with("_engine_handshake")) {
        // The engines alone (src/net/tls/detail/dtls.h), no sockets: a 1 KiB message sealed by the client and
        // opened by the server, per record (the receive path's cost without the network's)
        namespace td = net::tls::detail;
        struct Jar {
            static size_t make(void*, const uint8_t* info, size_t n, uint8_t* out) {
                out[0] = 0xC0;
                sgcl::detail::copy_bytes(out + 1, info, n);
                return n + 1;
            }
            static td::CookieCheck check(void*, const uint8_t* c, size_t n, uint8_t* info, size_t& size) {
                if (n < 1 || c[0] != 0xC0 || n - 1 > 64) {
                    return td::CookieCheck::invalid;
                }
                size = n - 1;
                sgcl::detail::copy_bytes(info, c + 1, size);
                return td::CookieCheck::taken;
            }
        };
        auto cc = client_config();
        cc.min_version = cc.max_version = what.starts_with("dtls12") ? net::tls::version::tls12 : net::tls::version::tls13;
        td::ClientSettings cs = td::client_settings(cc);
        cs.dtls = true;
        cs.compatibility_mode = false;
        td::ServerSetup setup = td::server_setup(server_config());
        td::ServerSettings ss = setup.settings;
        ss.dtls = true;
        ss.cookies.make = &Jar::make;
        ss.cookies.check = &Jar::check;
        optional<td::DtlsEngine> client, server;
        // a handshake of two new engines: the first hello's stateless answer, then the association
        auto handshake = [&] {
            client.reset();
            server.reset();
            client.emplace(cs, td::DtlsParams());
            client->start(1);
            for (int round = 0; round < 50; ++round) {
                auto from_client = std::move(client->out);
                client->out.clear();
                for (auto& d : from_client) {
                    if (!server) {
                        server.emplace(ss, td::DtlsParams());
                        if (!server->first_datagram(d.data(), d.size(), 1)) {
                            fail("first datagram");
                        }
                        if (server->stateless()) {
                            for (auto& r : server->out) {
                                client->datagram(r.data(), r.size(), 1);
                            }
                            server.reset();
                        }
                        continue;
                    }
                    server->datagram(d.data(), d.size(), 1);
                }
                if (server) {
                    auto from_server = std::move(server->out);
                    server->out.clear();
                    for (auto& d : from_server) {
                        client->datagram(d.data(), d.size(), 1);
                    }
                }
                if (server && client->status() == td::DtlsStatus::established && server->status() == td::DtlsStatus::established
                    && client->out.empty() && server->out.empty()) {
                    break;
                }
            }
            if (!server || server->status() != td::DtlsStatus::established) {
                fail("dtls engines' handshake");
            }
        };
        if (what.ends_with("_engine_handshake")) {
            measure(what.c_str(), "sgcl", ops ? ops : 1000, handshake);
            return 0;
        }
        handshake();
        std::vector<uint8_t> msg(1024, 0x5A);
        measure(what.c_str(), "sgcl", ops ? ops : 200000, [&] {
            if (client->seal(msg.data(), msg.size()) != td::DtlsEngine::Seal::ok) {
                fail("seal");
            }
            server->datagram(client->out.back().data(), client->out.back().size(), 1);
            client->out.clear();
            server->app.clear();
        });
        return 0;
    }
    if (what == "dtls12_hello_flood" || what == "dtls13_hello_flood") {
        // a client's first hello caught by a socket of the case's, then sent again and again to the listener
        auto cc = client_config();
        cc.min_version = cc.max_version = what.starts_with("dtls12") ? net::tls::version::tls12 : net::tls::version::tls13;
        auto trap = net::udp::bind(string("127.0.0.1:0")).value();
        auto client_socket = net::udp::connect(trap.local_endpoint().to_string()).value();
        net::dtls::options o;
        o.handshake_timeout = 2 * second;
        auto attempt = async::spawn(net::dtls::async_client(client_socket, cc, o));
        vector<byte> buf(65536);
        trap.set_read_deadline(sgcl::clock::now() + 30 * second);
        auto first = trap.receive_from(span<byte>(buf.data(), buf.size()));
        if (!first) {
            fail("the client's first hello");
        }
        vector<byte> hello(first->size);
        detail::copy_bytes(hello.data(), buf.data(), first->size);
        (void)client_socket.close();
        (void)attempt.wait();
        auto l = net::dtls::listen(string("127.0.0.1:0"), server_config()).value();
        auto s = net::udp::connect(l.local_endpoint().to_string()).value();
        measure(what.c_str(), "sgcl", ops ? ops : 20000, [&] {
            s.set_read_deadline(sgcl::clock::now() + 10 * second);   // a datagram lost on the loopback fails the case, never hangs it
            auto n = s.send(span<const byte>(hello.data(), hello.size()));
            auto got = n ? s.receive(span<byte>(buf.data(), buf.size())) : expected<size_t, io::error>(unexpected(n.error()));
            if (!got || *got < 13 + 12 || buf[0] != byte(22) || buf[13] != byte(what.starts_with("dtls12") ? 3 : 2)) {
                fail("no stateless answer to the hello");
            }
        });
        (void)s.close();
        (void)l.close();
        return 0;
    }
    if (what.starts_with("dtls")) {
        const bool v12 = what.starts_with("dtls12");
        auto l = net::dtls::listen(string("127.0.0.1:0"), server_config()).value();
        const string address = argc > 3 ? string(argv[3]) : l.local_endpoint().to_string();   // another server (OpenSSL's s_server) when given
        auto cc = client_config();
        cc.min_version = cc.max_version = v12 ? net::tls::version::tls12 : net::tls::version::tls13;
        auto acceptor = async::spawn([](net::dtls::listener l) -> async::task<> {
            for (;;) {
                auto c = co_await l.async_accept();
                if (!c) {
                    co_return;
                }
                async::go([](net::dtls::connection c) -> async::task<> {
                    vector<byte> buf(16384);
                    for (;;) {
                        auto n = co_await c.async_receive(buf.as_slice());
                        if (!n) {
                            break;
                        }
                        (void)co_await c.async_send(buf.as_slice().first(*n));
                    }
                    (void)c.close();
                }(*c));
            }
        }(l));
        if (what.ends_with("handshake")) {
            measure(what.c_str(), "sgcl", ops ? ops : 1000, [&] {
                auto c = net::dtls::connect(address, cc);
                if (!c) {
                    fail("dtls connect");
                }
                (void)c->close();
            });
        } else {
            auto c = net::dtls::connect(address, cc).value();
            vector<byte> msg(1024), buf(16384);
            measure(what.c_str(), "sgcl", ops ? ops : 20000, [&] {
                if (!c.send(msg.as_slice()) || !c.receive(buf.as_slice())) {
                    fail("dtls echo");
                }
            });
            (void)c.close();
        }
        (void)l.close();
        acceptor.wait();
        return 0;
    }
    fail("an unknown case");
}
