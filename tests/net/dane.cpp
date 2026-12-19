//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// DANE (RFC 6698, RFC 7671) of net::dns and net::tls: tlsa::of and
// matches for every selector and matching type against OpenSSL's digests
// of the same certificate (openssl x509 / pkey / dgst), the records read
// and written; a TLS client checking the server against TLSA records —
// DANE-EE (no roots, any name), DANE-TA (the CA as a full "2 0 0" record,
// the name checked), PKIX-EE (beside the roots), a mismatch refused also
// under insecure_skip_verify — over TLS 1.3 and 1.2; and openssl s_client
// -dane_tlsa_rrdata deciding the same records the same way.
#include <tests/types.h>
#include <tests/net/bind_named.h>
#include <tests/source_root.h>
#include <sgcl/crypto/crypto.h>
#include <sgcl/io/io.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net/net.h>
#include <sgcl/net/tls.h>

#include <string>

namespace {
    using sgcl::net::dns;

    std::string str(const sgcl::string& s) {
        return std::string(s.as_string_view());
    }

    std::string testdata(const char* name) {
        return (source_root() / "tests/net/tls_testdata" / name).string();
    }

    crypto::x509::certificate cert(const char* name) {
        return crypto::x509::certificate::from_pem(io::read_text(sgcl::string(testdata(name))).value()).value();
    }

    std::string hex(const vector<byte>& v) {
        static const char d[] = "0123456789abcdef";
        std::string s;
        for (auto b : v) {
            s += d[unsigned(b) >> 4];
            s += d[unsigned(b) & 15];
        }
        return s;
    }

    // A TLS server of the ECDSA test identity (leaf alone) on the loopback, answering one byte per connection
    struct Server {
        net::listener l;
        async::task<> serving;

        explicit Server(net::tls::version max = net::tls::version::tls13) {
            net::tls::config c;
            c.identities = {net::tls::identity(io::read_text(sgcl::string(testdata("ecdsa.pem"))).value(), sgcl::span<const sgcl::byte>(crypto::read_secret(sgcl::string(testdata("ecdsa.key"))).value()))};
            c.max_version = net::tls::version::tls13;
            (void)max;
            l = net::tls::listen(sgcl::string("127.0.0.1:0"), c).value();
            serving = async::spawn([](net::listener l) -> async::task<> {
                for (;;) {
                    auto c = co_await l.async_accept();
                    if (!c) {
                        co_return;
                    }
                    (void)co_await c->async_write(sgcl::string("x"));
                    (void)co_await c->async_close();
                }
            }(l));
        }

        ~Server() {
            (void)l.close();
            serving.wait();
        }

        sgcl::string address() const {
            return l.local_endpoint().to_string();
        }
    };

    expected<net::connection, io::error> connect(const Server& s, vector<dns::tlsa> records, const char* name, bool roots, net::tls::version v = net::tls::version::tls13) {
        net::tls::config c;
        c.server_name = sgcl::string(name);
        if (roots) {
            c.roots = crypto::x509::certificate_pool::from_pem(io::read_text(sgcl::string(testdata("ca.pem"))).value());
        } else {
            c.roots = crypto::x509::certificate_pool();   // none: only DANE can authenticate
        }
        c.min_version = v;
        c.max_version = v;
        c.dane = std::move(records);
        return net::tls::connect(s.address(), c);
    }
}

// The digests of the two selectors under the three matching types, as OpenSSL computes them
TEST(Dane, TlsaOfAgainstOpenSsl) {
    if (!bind_test::have("openssl")) {
        GTEST_SKIP() << "no openssl";
    }
    auto leaf = cert("ecdsa.pem");
    const std::string pem = testdata("ecdsa.pem");
    const std::string spki = "openssl x509 -in '" + pem + "' -noout -pubkey | openssl pkey -pubin -outform DER";
    const std::string full = "openssl x509 -in '" + pem + "' -outform DER";
    auto digest = [](const std::string& source, const char* alg) {
        std::string out = bind_test::run(source + " | openssl dgst -" + alg + " -r");
        return out.substr(0, out.find(' '));
    };
    auto der_hex = [](const std::string& source) {
        return bind_test::run(source + " | xxd -p | tr -d '\\n'");
    };
    struct Case {
        dns::tlsa_selector s;
        dns::tlsa_matching m;
        std::string want;
    } cases[] = {
        {dns::tlsa_selector::cert, dns::tlsa_matching::full, der_hex(full)},
        {dns::tlsa_selector::cert, dns::tlsa_matching::sha256, digest(full, "sha256")},
        {dns::tlsa_selector::cert, dns::tlsa_matching::sha512, digest(full, "sha512")},
        {dns::tlsa_selector::spki, dns::tlsa_matching::full, der_hex(spki)},
        {dns::tlsa_selector::spki, dns::tlsa_matching::sha256, digest(spki, "sha256")},
        {dns::tlsa_selector::spki, dns::tlsa_matching::sha512, digest(spki, "sha512")},
    };
    for (auto& c : cases) {
        auto t = dns::tlsa::of(leaf, dns::tlsa_usage::dane_ee, c.s, c.m);
        EXPECT_EQ(hex(t.data), c.want) << int(c.s) << " " << int(c.m);
        EXPECT_TRUE(t.matches(leaf));
        EXPECT_FALSE(t.matches(cert("ca.pem")));
        // the record and back
        auto r = t.to_record("_443._tcp.example.org.", 3600);
        EXPECT_EQ(r.type, dns::type::tlsa);
        EXPECT_EQ(dns::tlsa::of(r), t);
    }
    // the default: "3 1 1"
    auto d = dns::tlsa::of(leaf);
    EXPECT_EQ(d.usage, dns::tlsa_usage::dane_ee);
    EXPECT_EQ(d.selector, dns::tlsa_selector::spki);
    EXPECT_EQ(d.matching, dns::tlsa_matching::sha256);
    EXPECT_EQ(str(d.to_record("_25._tcp.mail.example.", 60).to_string()).substr(0, 25), "_25._tcp.mail.example.\t60");
    // records not usable (RFC 7671 §4.1): unknown usage, selector, matching, a digest of the wrong length
    for (const char* data : {"4 1 1 " "00", "3 2 1 00", "3 1 3 00", "3 1 1 0011"}) {
        EXPECT_FALSE(dns::tlsa::of(dns::record{"_443._tcp.x.", dns::type::tlsa, 60, data})) << data;
    }
    EXPECT_FALSE(dns::tlsa::of(dns::record{"_443._tcp.x.", dns::type::a, 60, "192.0.2.1"}));
    dns::tlsa empty;
    EXPECT_THROW((void)empty.to_record("x.", 1), std::invalid_argument);
}

TEST(Dane, TlsClient) {
    for (auto v : {net::tls::version::tls13, net::tls::version::tls12}) {
        Server s;
        auto leaf = cert("ecdsa.pem");
        auto ca = cert("ca.pem");
        // DANE-EE: no roots, a name the certificate does not hold
        auto ee = dns::tlsa::of(leaf);
        auto c = connect(s, {ee}, "not-the-name.example", false, v);
        ASSERT_TRUE(c) << str(c.error().message());
        auto st = net::tls::state_of(*c);
        ASSERT_TRUE(st && st->dane);
        EXPECT_EQ(*st->dane, ee);
        (void)c->close();
        // DANE-TA by the CA's full certificate ("2 0 0"): the name checked
        auto ta = dns::tlsa::of(ca, dns::tlsa_usage::dane_ta, dns::tlsa_selector::cert, dns::tlsa_matching::full);
        c = connect(s, {ta}, "localhost", false, v);
        ASSERT_TRUE(c) << str(c.error().message());
        EXPECT_EQ(*net::tls::state_of(*c)->dane, ta);
        (void)c->close();
        auto wrong_name = connect(s, {ta}, "other.example", false, v);
        EXPECT_FALSE(wrong_name);
        // a DANE-TA digest of the CA, which the server does not send: no anchor
        auto ta_digest = dns::tlsa::of(ca, dns::tlsa_usage::dane_ta, dns::tlsa_selector::spki, dns::tlsa_matching::sha256);
        EXPECT_FALSE(connect(s, {ta_digest}, "localhost", false, v));
        // PKIX-EE: beside the roots
        auto pkix = dns::tlsa::of(leaf, dns::tlsa_usage::pkix_ee);
        EXPECT_TRUE(connect(s, {pkix}, "localhost", true, v));
        EXPECT_FALSE(connect(s, {pkix}, "localhost", false, v));   // matched, but no root verifies
        // nothing matching: refused, also under insecure_skip_verify
        auto other = dns::tlsa::of(ca);
        auto bad = connect(s, {other}, "localhost", true, v);
        ASSERT_FALSE(bad);
        EXPECT_NE(str(bad.error().path()).find("DANE: the chain matches none of the TLSA records"), std::string::npos) << str(bad.error().message()) << " / " << str(bad.error().path());
        net::tls::config skip;
        skip.insecure_skip_verify = true;
        skip.dane = {other};
        skip.min_version = v;
        skip.max_version = v;
        EXPECT_FALSE(net::tls::connect(s.address(), skip));
        // several records, one matching: taken
        EXPECT_TRUE(connect(s, {other, ee}, "x", false, v));
    }
}

// openssl s_client's DANE (-dane_tlsa_domain, -dane_tlsa_rrdata, and
// -dane_ee_no_namechecks for RFC 7671 §5.1) decides the same records the
// same way against the same server
TEST(Dane, OpenSslAgrees) {
    if (!bind_test::have("openssl")) {
        GTEST_SKIP() << "no openssl";
    }
    Server s;
    auto leaf = cert("ecdsa.pem");
    auto ca = cert("ca.pem");
    struct Case {
        dns::tlsa t;
        const char* name;
    } cases[] = {
        {dns::tlsa::of(leaf), "localhost"},
        {dns::tlsa::of(leaf), "other.example"},
        {dns::tlsa::of(ca), "localhost"},
        {dns::tlsa::of(ca, dns::tlsa_usage::dane_ta, dns::tlsa_selector::cert, dns::tlsa_matching::full), "localhost"},
        {dns::tlsa::of(ca, dns::tlsa_usage::dane_ta, dns::tlsa_selector::cert, dns::tlsa_matching::full), "other.example"},
        {dns::tlsa::of(leaf, dns::tlsa_usage::dane_ee, dns::tlsa_selector::cert, dns::tlsa_matching::sha512), "localhost"},
    };
    for (auto& c : cases) {
        const std::string rr = std::to_string(int(c.t.usage)) + " " + std::to_string(int(c.t.selector)) + " " + std::to_string(int(c.t.matching)) + " " + hex(c.t.data);
        const std::string out = bind_test::run("echo | openssl s_client -connect " + str(s.address()) + " -servername " + c.name + " -dane_tlsa_domain " + c.name +
                                               " -dane_tlsa_rrdata '" + rr + "' -dane_ee_no_namechecks -verify_return_error -brief");   // RFC 7671 §5.1: DANE-EE without name checks
        const bool theirs = out.find("Verification: OK") != std::string::npos;
        net::tls::config cfg;
        cfg.server_name = sgcl::string(c.name);
        cfg.roots = crypto::x509::certificate_pool();
        cfg.dane = {c.t};
        auto ours = net::tls::connect(s.address(), cfg);
        EXPECT_EQ(bool(ours), theirs) << rr.substr(0, 20) << " " << c.name << "\n" << out;
    }
}
