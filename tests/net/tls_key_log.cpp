//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// tls::config::key_log (the NSS key log, SSLKEYLOGFILE) and
// tls::export_keying_material: our client and our server write the same
// lines of one handshake; OpenSSL's s_server and s_client (-keylogfile)
// write the same lines as ours of the same handshake, TLS 1.3 and the
// client's TLS 1.2 (CLIENT_RANDOM); the exporter's bytes are the same at
// both ends and the same as s_client's -keymatexport and Go's
// ExportKeyingMaterial (go_exporter/main.go, TLS 1.3 and 1.2, whose key log
// lines are the same too); the refusals (no TLS, a label too long, a length
// too long). Skipped without OpenSSL at
// /opt/homebrew/opt/openssl@3/bin/openssl ($SGCL_OPENSSL) or without go.
#include <tests/types.h>
#include <tests/net/capped_starts.h>
#include <tests/common/temp_dir.h>
#include <tests/source_root.h>
#include <tests/managed_scan.h>

#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/io/exec.h>
#include <sgcl/net/tls.h>

#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <unistd.h>

using namespace sgcl;
namespace tls = sgcl::net::tls;

namespace {
    std::string testdata() {
        return (source_root() / "tests/net/tls_testdata/").string();
    }

    std::string slurp(const std::string& path) {
        std::ifstream in(path);
        std::stringstream s;
        s << in.rdbuf();
        return s.str();
    }

    std::string openssl_path() {
        if (const char* e = std::getenv("SGCL_OPENSSL")) {
            return e;
        }
        const char* p = "/opt/homebrew/opt/openssl@3/bin/openssl";
        return ::access(p, X_OK) == 0 ? p : "";
    }

    std::string scratch() {
        // removed with the process's directory when the program ends (tests/common/temp_dir.h)
        return sgcl_test::scratch_dir("sgcl_keylog").string();
    }

    uint16_t free_port() {
        auto l = net::tcp::listen("127.0.0.1:0");
        EXPECT_TRUE(l.has_value());
        uint16_t p = l->local_endpoint().port();
        (void)l->close();
        return p;
    }

    std::string text(const sgcl::string& s) {
        return std::string(s.as_string_view());
    }

    std::string hex(span<const byte> v) {   // the exporter's material is a secret_bytes (RULES 3.17)
        static const char* d = "0123456789abcdef";
        std::string out;
        for (byte b : v) {
            out += d[uint8_t(b) >> 4];
            out += d[uint8_t(b) & 15];
        }
        return out;
    }

    // The lines of a key log, without the comments OpenSSL may write
    std::set<std::string> lines_of(const std::string& log) {
        std::set<std::string> out;
        std::stringstream s(log);
        std::string line;
        while (std::getline(s, line)) {
            if (!line.empty() && line[0] != '#') {
                out.insert(line);
            }
        }
        return out;
    }

    std::set<std::string> labels_of(const std::set<std::string>& lines) {
        std::set<std::string> out;
        for (auto& l : lines) {
            out.insert(l.substr(0, l.find(' ')));
        }
        return out;
    }

    tls::config server_config() {
        tls::config c;
        c.identities = {tls::identity(sgcl::string(slurp(testdata() + "ecdsa.pem")), sgcl::string(slurp(testdata() + "ecdsa.key")).as_span())};
        return c;
    }

    tls::config client_config() {
        tls::config c;
        c.roots = crypto::x509::certificate_pool::from_pem(sgcl::string(slurp(testdata() + "ca.pem")));
        c.server_name = sgcl::string("localhost");
        return c;
    }

    // A child whose output goes to a file
    struct Child {
        io::command cmd;
        std::string log;
        bool started = false;

        Child(const std::string& program, sgcl::vector<sgcl::string> args)
        : cmd(test_helpers::capped(test_helpers::ServeCap, program, args)) {   // under the cap of a program that serves (tests/net/capped_starts.h)
        }

        bool start(const io::reader& in = io::reader()) {
            log = scratch() + "/out.log";
            auto f = io::create(sgcl::string(log));
            if (!f) {
                return false;
            }
            cmd.out = *f;
            cmd.err = *f;
            if (in) {
                cmd.in = in;
            }
            started = (bool)cmd.start();
            (void)f->close();
            return started;
        }

        // The output once it holds `what`, or "" after ms: a net
        // for a peer that never writes it (RULES, tests under load), not a measure
        std::string wait_for(const std::string& what, int ms = 30000) {
            for (int i = 0; i < ms / 10; ++i) {
                std::string s = slurp(log);
                if (s.find(what) != std::string::npos) {
                    return s;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            return "";
        }

        void finish() {
            if (started) {
                (void)cmd.process.signal(SIGTERM);   // to the cap's wrapper, which kills the program's group
                (void)cmd.wait();
                started = false;
            }
        }

        ~Child() {
            finish();
        }
    };

    // A pair of our ends of one handshake, each with its key log; the
    // client's config changed by `adjust` (a version, the suites)
    struct Pair {
        io::buffer client_log;
        io::buffer server_log;
        net::listener l;
        net::connection c;
        net::connection s;

        explicit Pair(void (*adjust)(tls::config&) = nullptr) {
            auto sc = server_config();
            sc.key_log = io::writer(server_log);
            l = tls::listen("127.0.0.1:0", sc).value();
            auto cc = client_config();
            cc.key_log = io::writer(client_log);
            if (adjust) {
                adjust(cc);
            }
            auto t = async::spawn(tls::async_connect(l.local_endpoint().to_string(), cc));
            s = l.accept().value();
            c = t.wait().value();
        }

        ~Pair() {
            (void)c.close();
            (void)s.close();
            (void)l.close();
        }
    };
}

// Both ends write the five lines of TLS 1.3, the same ones, each the label,
// the client's random and the secret in lowercase hex
TEST(NetTlsKeyLog_Tests, BothEndsWriteTheSameLines) {
    Pair p;
    // the server's last lines come with its Finished: wait for the client's first record to be read
    ASSERT_TRUE(p.c.write(sgcl::string("x")));
    byte b[1];
    ASSERT_TRUE(p.s.read(b));
    auto client = lines_of(text(p.client_log.text()));
    auto server = lines_of(text(p.server_log.text()));
    EXPECT_EQ(client.size(), 5u);
    EXPECT_EQ(client, server);
    EXPECT_EQ(labels_of(client), (std::set<std::string>{"CLIENT_HANDSHAKE_TRAFFIC_SECRET", "SERVER_HANDSHAKE_TRAFFIC_SECRET", "CLIENT_TRAFFIC_SECRET_0",
                                                        "SERVER_TRAFFIC_SECRET_0", "EXPORTER_SECRET"}));
    std::string random;
    for (auto& l : client) {
        std::stringstream s(l);
        std::string label, r, secret;
        s >> label >> r >> secret;
        EXPECT_EQ(r.size(), 64u) << l;
        EXPECT_TRUE(secret.size() == 64 || secret.size() == 96) << l;
        EXPECT_EQ(std::count_if(l.begin(), l.end(), [](char c) { return c >= 'A' && c <= 'F'; }), std::count_if(label.begin(), label.end(), [](char c) {
                      return c >= 'A' && c <= 'F';
                  })) << "lowercase hex";
        if (random.empty()) {
            random = r;
        }
        EXPECT_EQ(r, random);   // one handshake, one client random
    }
}

// No writer: nothing written, the handshake as before; a writer that fails
// does not fail the handshake
TEST(NetTlsKeyLog_Tests, NoneAndAFailingWriter) {
    auto sc = server_config();
    auto l = tls::listen("127.0.0.1:0", sc).value();
    auto dir = scratch();
    auto f = io::create(sgcl::string(dir + "/closed.log")).value();
    (void)f.close();
    auto cc = client_config();
    cc.key_log = io::writer(f);   // closed: every write fails
    auto t = async::spawn(tls::async_connect(l.local_endpoint().to_string(), cc));
    auto s = l.accept();
    auto c = t.wait();
    ASSERT_TRUE(c) << text(c.error().message());
    ASSERT_TRUE(s);
    (void)c->close();
    (void)l.close();
}

// OpenSSL's s_server writes the same lines as our client of the handshake
// they made, TLS 1.3 and 1.2 (its -keymatexport prints nothing in -rev mode:
// the exporter's oracle there is Go's, below)
TEST(NetTlsKeyLog_Tests, OurClientAgainstSServer) {
    if (openssl_path().empty()) {
        GTEST_SKIP() << "no OpenSSL at /opt/homebrew/opt/openssl@3/bin/openssl ($SGCL_OPENSSL)";
    }
    for (const char* version : {"-tls1_3", "-tls1_2"}) {
        SCOPED_TRACE(version);
        const uint16_t port = free_port();
        const std::string keys = scratch() + "/server.keys";
        Child srv(openssl_path(), {sgcl::string("s_server"), sgcl::string("-accept"), sgcl::string("127.0.0.1:" + std::to_string(port)),
                                   sgcl::string("-cert"), sgcl::string(testdata() + "ecdsa.pem"), sgcl::string("-key"), sgcl::string(testdata() + "ecdsa.key"),
                                   sgcl::string(version), sgcl::string("-naccept"), sgcl::string("1"), sgcl::string("-keylogfile"), sgcl::string(keys),
                                   sgcl::string("-rev")});
        ASSERT_TRUE(srv.start());
        ASSERT_FALSE(srv.wait_for("ACCEPT").empty());
        io::buffer mine;
        auto cc = client_config();
        cc.key_log = io::writer(mine);
        auto c = tls::connect(sgcl::string("127.0.0.1:" + std::to_string(port)), cc);
        ASSERT_TRUE(c) << text(c.error().message());
        ASSERT_TRUE(c->write(sgcl::string("abc\n")));
        auto back = c->read_line();
        ASSERT_TRUE(back && *back);
        EXPECT_EQ(text(**back), "cba");
        auto theirs = lines_of(slurp(keys));
        auto ours = lines_of(text(mine.text()));
        EXPECT_FALSE(ours.empty());
        EXPECT_EQ(ours, theirs);
        if (std::string(version) == "-tls1_2") {
            EXPECT_EQ(labels_of(ours), (std::set<std::string>{"CLIENT_RANDOM"}));
        } else {
            EXPECT_EQ(ours.size(), 5u);
        }
        (void)c->close();
    }
}

// Go's crypto/tls server (go_exporter/main.go): the same key log lines as
// our client's and the same exporter bytes (RFC 8446 7.5; RFC 5705 over
// TLS 1.2 with the extended master secret), both versions
TEST(NetTlsKeyLog_Tests, OurClientAgainstGo) {
    static const std::string bin = [] {
        if (!test_helpers::have_tool("go")) {
            return std::string();
        }
        auto out = sgcl_test::temp_root() / "sgcl_go_exporter";
        std::string cmd = "go build -o '" + out.string() + "' '" + (source_root() / "tests/net/go_exporter/main.go").string() + "' 2>&1";
        return test_helpers::status_of(cmd, test_helpers::BuildCap) == 0 ? out.string() : std::string();
    }();
    if (bin.empty()) {
        GTEST_SKIP() << "no go";
    }
    for (const char* version : {"1.3", "1.2"}) {
        SCOPED_TRACE(version);
        const std::string keys = scratch() + "/go.keys";
        Child srv(bin, {sgcl::string(testdata() + "ecdsa.pem"), sgcl::string(testdata() + "ecdsa.key"), sgcl::string(version), sgcl::string(keys)});
        ASSERT_TRUE(srv.start());
        auto out = srv.wait_for("port ");
        ASSERT_FALSE(out.empty());
        const int port = std::atoi(out.c_str() + out.find("port ") + 5);
        io::buffer mine;
        auto cc = client_config();
        cc.key_log = io::writer(mine);
        auto c = tls::connect(sgcl::string("127.0.0.1:" + std::to_string(port)), cc);
        ASSERT_TRUE(c) << text(c.error().message());
        auto e = tls::export_keying_material(*c, sgcl::string("EXPORTER-Channel-Binding"), slice<const byte>(), 32);
        ASSERT_TRUE(e);
        ASSERT_TRUE(c->write(sgcl::string("EXPORTER-Channel-Binding\n")));
        auto back = c->read_line();
        ASSERT_TRUE(back && *back);
        EXPECT_EQ(text(**back), hex(*e));
        auto ours = lines_of(text(mine.text()));
        std::erase_if(ours, [](const std::string& l) { return l.starts_with("EXPORTER_SECRET "); });   // a line Go does not write
        EXPECT_EQ(ours, lines_of(slurp(keys)));
        (void)c->close();
    }
}

// OpenSSL's s_client writes the same lines as our server, and exports the
// same bytes
TEST(NetTlsKeyLog_Tests, SClientAgainstOurServer) {
    if (openssl_path().empty()) {
        GTEST_SKIP() << "no OpenSSL at /opt/homebrew/opt/openssl@3/bin/openssl ($SGCL_OPENSSL)";
    }
    io::buffer mine;
    auto sc = server_config();
    sc.key_log = io::writer(mine);
    auto l = tls::listen("127.0.0.1:0", sc).value();
    const std::string keys = scratch() + "/client.keys";
    Child cli(openssl_path(), {sgcl::string("s_client"), sgcl::string("-connect"), sgcl::string("127.0.0.1:" + std::to_string(l.local_endpoint().port())),
                               sgcl::string("-servername"), sgcl::string("localhost"), sgcl::string("-CAfile"), sgcl::string(testdata() + "ca.pem"),
                               sgcl::string("-keylogfile"), sgcl::string(keys), sgcl::string("-keymatexport"), sgcl::string("EXPERIMENTAL-sgcl"),
                               sgcl::string("-keymatexportlen"), sgcl::string("20"), sgcl::string("-ign_eof")});
    ASSERT_TRUE(cli.start());
    auto s = l.accept();
    ASSERT_TRUE(s) << text(s.error().message());
    ASSERT_TRUE(s->write(sgcl::string("hello\n")));
    auto out = cli.wait_for("hello");
    ASSERT_FALSE(out.empty());
    auto e = tls::export_keying_material(*s, sgcl::string("EXPERIMENTAL-sgcl"), slice<const byte>(), 20);
    ASSERT_TRUE(e);
    auto at = out.find("Keying material: ");
    ASSERT_NE(at, std::string::npos);
    std::string km = out.substr(at + 17, 40);
    std::transform(km.begin(), km.end(), km.begin(), [](char ch) { return char(std::tolower(uint8_t(ch))); });
    EXPECT_EQ(hex(*e), km);
    cli.finish();
    EXPECT_EQ(lines_of(text(mine.text())), lines_of(slurp(keys)));
    (void)s->close();
    (void)l.close();
}

// The exporter's material is a secret (RULES 3.17, DESIGN 975): handed out
// in plain storage zeroed when it goes, never a managed buffer. Its bytes,
// copied by the test into plain memory, are looked for on the managed pages
// while both results live: a short export (in the result itself) and a long
// one (a block of its own)
TEST(NetTlsKeyLog_Tests, ExportedMaterialNeverLiesInManagedMemory) {
    Pair p;
    auto a = tls::export_keying_material(p.c, "EXPERIMENTAL scan", span<const byte>(), 48);
    auto b = tls::export_keying_material(p.s, "EXPERIMENTAL scan long", span<const byte>(), 4096);
    ASSERT_TRUE(a);
    ASSERT_TRUE(b);
    auto plain = [](span<const byte> v) {
        return managed_scan::bytes_t(reinterpret_cast<const uint8_t*>(v.data()), reinterpret_cast<const uint8_t*>(v.data()) + v.size());
    };
    const std::vector<managed_scan::bytes_t> patterns = {plain(a->as_span()), plain(b->as_span())};
    EXPECT_EQ(managed_scan::patterns_found(patterns), 0u);
}

// The one rule of both exporters, tls's and dtls's (RFC 5705 §4, RFC 8446
// §7.5; DESIGN 999), on each kind of suite: a label of at most 249 bytes
// (HkdfLabel's 255 with "tls13 ") holding no NUL (RFC 5705: an ASCII
// string; a NUL inside exported the material of the label before it), a
// length of 1 to 255 times the suite's hash length (HKDF-Expand's limit,
// RFC 5869 §2.3: 8160 for SHA-256, 12240 for SHA-384; the same rule for
// 1.2's PRF), a context of at most 0xFFFF bytes (RFC 5705's uint16 length).
// Each refusal is EINVAL before anything is derived, and the connection is
// intact after: an export agrees with the peer's and the stream still goes
// both ways. On the old code length 0 gave an empty result, a NUL the
// shorter label's material, and SHA-384 suites were cut at 8160
TEST(NetTlsKeyLog_Tests, ExporterBoundaries) {
    struct Suite {
        const char* what;
        void (*adjust)(tls::config&);
        tls::version version;
        size_t most;
    };
    const Suite suites[] = {
        {"1.3, SHA-256", nullptr, tls::version::tls13, 255 * 32},
        {"1.3, SHA-384", [](tls::config& c) { c.ciphers = {tls::cipher::aes_256_gcm_sha384}; }, tls::version::tls13, 255 * 48},
        {"1.2, SHA-256", [](tls::config& c) { c.max_version = tls::version::tls12; }, tls::version::tls12, 255 * 32},
    };
    for (const Suite& s : suites) {
        SCOPED_TRACE(s.what);
        Pair p(s.adjust);
        ASSERT_EQ(tls::state_of(p.c)->version, s.version);
        auto refused = [&](std::string_view label, span<const byte> context, size_t length) {
            auto r = tls::export_keying_material(p.c, label, context, length);
            return !r && r.error().code() == std::errc::invalid_argument;
        };
        EXPECT_TRUE(refused(std::string(2000, 'L'), span<const byte>(), 32));
        EXPECT_TRUE(refused(std::string(300, 'L'), span<const byte>(), 32));
        EXPECT_TRUE(refused(std::string(250, 'L'), span<const byte>(), 32));
        EXPECT_TRUE(tls::export_keying_material(p.c, std::string(249, 'L'), span<const byte>(), 32));
        EXPECT_TRUE(refused("x", span<const byte>(), 0));
        EXPECT_TRUE(refused("x", span<const byte>(), s.most + 1));
        EXPECT_EQ(refused("x", span<const byte>(), 9000), s.most < 9000);
        auto most = tls::export_keying_material(p.c, "x", span<const byte>(), s.most);
        auto most_s = tls::export_keying_material(p.s, "x", span<const byte>(), s.most);
        ASSERT_TRUE(most);
        ASSERT_TRUE(most_s);
        EXPECT_EQ(most->size(), s.most);
        EXPECT_EQ(*most, *most_s);
        const std::vector<uint8_t> context(65541, 7);
        const span<const byte> whole(reinterpret_cast<const byte*>(context.data()), context.size());
        EXPECT_TRUE(refused("x", whole, 32));
        EXPECT_TRUE(refused("x", whole.first(0x10000), 32));
        auto widest = tls::export_keying_material(p.c, "x", whole.first(0xFFFF), 32);
        auto widest_s = tls::export_keying_material(p.s, "x", whole.first(0xFFFF), 32);
        ASSERT_TRUE(widest);
        ASSERT_TRUE(widest_s);
        EXPECT_EQ(*widest, *widest_s);
        EXPECT_TRUE(refused(std::string_view("EXPERIMENTAL\0x", 14), span<const byte>(), 32));
        EXPECT_TRUE(refused(std::string_view("\0", 1), span<const byte>(), 32));
        // intact: the exporter answers both ends alike, the stream goes both ways
        auto a = tls::export_keying_material(p.c, "EXPERIMENTAL", span<const byte>(), 32);
        auto b = tls::export_keying_material(p.s, "EXPERIMENTAL", span<const byte>(), 32);
        ASSERT_TRUE(a);
        ASSERT_TRUE(b);
        EXPECT_EQ(*a, *b);
        ASSERT_TRUE(p.c.write(sgcl::string("to the server\n")));
        auto got = p.s.read_line();
        ASSERT_TRUE(got && *got);
        EXPECT_EQ(text(**got), "to the server");
        ASSERT_TRUE(p.s.write(sgcl::string("to the client\n")));
        auto back = p.c.read_line();
        ASSERT_TRUE(back && *back);
        EXPECT_EQ(text(**back), "to the client");
    }
}

// The exporter: the same at both ends, another label or length other bytes,
// a context counted; the refusals
TEST(NetTlsKeyLog_Tests, Exporter) {
    Pair p;
    auto a = tls::export_keying_material(p.c, sgcl::string("EXPORTER-Channel-Binding"), slice<const byte>(), 32);
    auto b = tls::export_keying_material(p.s, sgcl::string("EXPORTER-Channel-Binding"), slice<const byte>(), 32);
    ASSERT_TRUE(a);
    ASSERT_TRUE(b);
    EXPECT_EQ(*a, *b);
    auto other = tls::export_keying_material(p.c, sgcl::string("EXPORTER-other"), slice<const byte>(), 32);
    EXPECT_NE(*other, *a);
    auto longer = tls::export_keying_material(p.c, sgcl::string("EXPORTER-Channel-Binding"), slice<const byte>(), 64);
    ASSERT_TRUE(longer);
    EXPECT_FALSE(std::ranges::equal(longer->as_span().first(32), a->as_span()));   // the length is in the label's context (HKDF-Expand-Label)
    const char ctx[] = "context";
    auto with = tls::export_keying_material(p.c, sgcl::string("EXPORTER-Channel-Binding"), span<const byte>(reinterpret_cast<const byte*>(ctx), 7), 32);
    auto with_s = tls::export_keying_material(p.s, sgcl::string("EXPORTER-Channel-Binding"), span<const byte>(reinterpret_cast<const byte*>(ctx), 7), 32);
    EXPECT_EQ(*with, *with_s);
    EXPECT_NE(*with, *a);
    auto zero = tls::export_keying_material(p.c, sgcl::string("x"), slice<const byte>(), 0);   // refused since DESIGN 999
    ASSERT_FALSE(zero);
    EXPECT_EQ(zero.error().code(), std::errc::invalid_argument);
    EXPECT_TRUE(tls::export_keying_material(p.c, sgcl::string(std::string(249, 'l')), slice<const byte>(), 8));
    EXPECT_FALSE(tls::export_keying_material(p.c, sgcl::string(std::string(250, 'l')), slice<const byte>(), 8));
    EXPECT_TRUE(tls::export_keying_material(p.c, sgcl::string("x"), slice<const byte>(), 255 * 32));
    EXPECT_FALSE(tls::export_keying_material(p.c, sgcl::string("x"), slice<const byte>(), 255 * 32 + 1));
    auto plain_l = net::tcp::listen("127.0.0.1:0").value();
    auto plain = net::tcp::connect(plain_l.local_endpoint()).value();
    auto r = tls::export_keying_material(plain, sgcl::string("x"), slice<const byte>(), 8);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), std::errc::invalid_argument);
    EXPECT_FALSE(tls::export_keying_material(net::connection(), sgcl::string("x"), slice<const byte>(), 8));
    (void)plain_l.close();
}
