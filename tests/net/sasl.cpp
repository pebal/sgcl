//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::sasl: SCRAM's exchanges of RFC 5802 §5 (SHA-1) and RFC 7677 §3
// (SHA-256) byte for byte, both sides; our client against our server; the
// refusals of each step (a nonce not extended, a bad proof, a bad
// signature, a downgrade, a binding that does not match, steps out of their
// turn, malformed messages, an iteration count past the client's limit);
// the credentials against Python's hashlib and hmac (PBKDF2, HMAC, SHA),
// RFC 5803's text both ways; SASLprep; and the
// channel's binding over a real TLS connection (tls-exporter and
// tls-server-end-point, the -PLUS exchange end to end).
#include <tests/types.h>
#include <tests/net/capped_starts.h>
#include <tests/source_root.h>
#include <sgcl/async.h>
#include <sgcl/encoding.h>
#include <sgcl/net/net.h>
#include <sgcl/net/sasl.h>
#include <sgcl/net/tls.h>
#include <tests/net/scram_end_probe.h>
#include <tests/managed_scan.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>

using namespace sgcl;
namespace sasl = sgcl::net::sasl;

namespace {
    std::string text(const sgcl::string& s) {
        return std::string(s.as_string_view());
    }

    // scram_client::final's result, a crypto::secret_text (DESIGN 1006)
    std::string text(const crypto::secret_text& s) {
        return std::string(s.as_string_view());
    }

    std::string b64(const vector<byte>& v) {
        return text(encoding::base64::standard.encode(v));
    }

    std::string b64(const crypto::secret_bytes& v) {
        return text(encoding::base64::standard.encode(v.as_span()));
    }

    vector<byte> unb64(const char* s) {
        return encoding::base64::standard.decode(sgcl::string(s)).value();
    }

    bool have(const char* tool) {
        return test_helpers::have_tool(tool);
    }

    std::string run(const std::string& cmd) {
        std::string out = test_helpers::output_of(cmd);
        while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) {
            out.pop_back();
        }
        return out;
    }

    std::string slurp(const std::string& path) {
        std::ifstream in(path);
        std::stringstream s;
        s << in.rdbuf();
        return s.str();
    }

    sasl::scram_server server_of(sasl::scram_hash h, const sasl::scram_credentials& c, const sasl::scram_server::options& o = {}) {
        return sasl::scram_server(h, [c](const sgcl::string& user) {
            return user == "user" ? optional<sasl::scram_credentials>(c) : nullopt;
        }, o);
    }
}

// RFC 5802 §5: SCRAM-SHA-1, user "user", password "pencil"
TEST(NetSasl_Tests, Rfc5802Vectors) {
    sasl::scram_client::options o;
    o.nonce = "fyko+d2lbbFgONRv9qkxdawL";
    sasl::scram_client c(sasl::scram_hash::sha1, "user", "pencil", o);
    EXPECT_EQ(text(c.mechanism()), "SCRAM-SHA-1");
    EXPECT_EQ(text(c.first()), "n,,n=user,r=fyko+d2lbbFgONRv9qkxdawL");
    auto f = c.final("r=fyko+d2lbbFgONRv9qkxdawL3rfcNHYJY1ZVvWVs7j,s=QSXCR+Q6sek8bf92,i=4096");
    ASSERT_TRUE(f) << text(f.error().message());
    EXPECT_EQ(text(*f), "c=biws,r=fyko+d2lbbFgONRv9qkxdawL3rfcNHYJY1ZVvWVs7j,p=v0X8v3Bz2T0CJGbJQyF0X+HI4Ts=");
    EXPECT_FALSE(c.verified());
    EXPECT_TRUE(c.verify("v=rmF9pqV8S7suAoZWja4dJRkFsKQ="));
    EXPECT_TRUE(c.verified());
    // the server's side of the same exchange
    auto creds = sasl::scram_credentials::derive("pencil", sasl::scram_hash::sha1, unb64("QSXCR+Q6sek8bf92"), 4096);
    sasl::scram_server::options so;
    so.nonce = "3rfcNHYJY1ZVvWVs7j";
    auto s = server_of(sasl::scram_hash::sha1, creds, so);
    auto sf = s.first("n,,n=user,r=fyko+d2lbbFgONRv9qkxdawL");
    ASSERT_TRUE(sf);
    EXPECT_EQ(text(*sf), "r=fyko+d2lbbFgONRv9qkxdawL3rfcNHYJY1ZVvWVs7j,s=QSXCR+Q6sek8bf92,i=4096");
    auto v = s.final("c=biws,r=fyko+d2lbbFgONRv9qkxdawL3rfcNHYJY1ZVvWVs7j,p=v0X8v3Bz2T0CJGbJQyF0X+HI4Ts=");
    ASSERT_TRUE(v) << text(v.error().message());
    EXPECT_EQ(text(*v), "v=rmF9pqV8S7suAoZWja4dJRkFsKQ=");
    EXPECT_TRUE(s.authenticated());
    EXPECT_EQ(text(s.user()), "user");
}

// RFC 7677 §3: SCRAM-SHA-256
TEST(NetSasl_Tests, Rfc7677Vectors) {
    sasl::scram_client::options o;
    o.nonce = "rOprNGfwEbeRWgbNEkqO";
    sasl::scram_client c(sasl::scram_hash::sha256, "user", "pencil", o);
    EXPECT_EQ(text(c.first()), "n,,n=user,r=rOprNGfwEbeRWgbNEkqO");
    auto f = c.final("r=rOprNGfwEbeRWgbNEkqO%hvYDpWUa2RaTCAfuxFIlj)hNlF$k0,s=W22ZaJ0SNY7soEsUEjb6gQ==,i=4096");
    ASSERT_TRUE(f);
    EXPECT_EQ(text(*f), "c=biws,r=rOprNGfwEbeRWgbNEkqO%hvYDpWUa2RaTCAfuxFIlj)hNlF$k0,p=dHzbZapWIk4jUhN+Ute9ytag9zjfMHgsqmmiz7AndVQ=");
    EXPECT_TRUE(c.verify("v=6rriTRBi23WpRR/wtup+mMhUZUn/dB5nLTJRsjl95G4="));
    auto creds = sasl::scram_credentials::derive("pencil", sasl::scram_hash::sha256, unb64("W22ZaJ0SNY7soEsUEjb6gQ=="), 4096);
    sasl::scram_server::options so;
    so.nonce = "%hvYDpWUa2RaTCAfuxFIlj)hNlF$k0";
    auto s = server_of(sasl::scram_hash::sha256, creds, so);
    EXPECT_EQ(text(*s.first("n,,n=user,r=rOprNGfwEbeRWgbNEkqO")), "r=rOprNGfwEbeRWgbNEkqO%hvYDpWUa2RaTCAfuxFIlj)hNlF$k0,s=W22ZaJ0SNY7soEsUEjb6gQ==,i=4096");
    EXPECT_EQ(text(*s.final(f->as_string_view())), "v=6rriTRBi23WpRR/wtup+mMhUZUn/dB5nLTJRsjl95G4=");
}

// Our client against our server, both hashes, an authzid, random nonces
TEST(NetSasl_Tests, ClientAgainstServer) {
    for (auto h : {sasl::scram_hash::sha1, sasl::scram_hash::sha256}) {
        auto creds = sasl::scram_credentials::derive("s3cr=t,pw", h);
        sasl::scram_client::options o;
        o.authzid = "admin";
        sasl::scram_client c(h, "user", "s3cr=t,pw", o);
        auto s = server_of(h, creds);
        auto sf = s.first(c.first());
        ASSERT_TRUE(sf);
        auto cf = c.final(*sf);
        ASSERT_TRUE(cf);
        auto v = s.final(cf->as_string_view());
        ASSERT_TRUE(v) << text(v.error().path());
        EXPECT_TRUE(c.verify(*v));
        EXPECT_EQ(text(s.authzid()), "admin");
        // a wrong password: invalid-proof, nothing learnt
        sasl::scram_client wrong(h, "user", "eraser");
        auto s2 = server_of(h, creds);
        auto p = s2.final(wrong.final(*s2.first(wrong.first()))->as_string_view());
        ASSERT_FALSE(p);
        EXPECT_EQ(text(p.error().path()), "e=invalid-proof");
        EXPECT_EQ(p.error().code(), make_error_code(net::errc::sasl_failed));
        EXPECT_FALSE(s2.authenticated());
        // a user the lookup does not know: a salt all the same, the proof refused
        sasl::scram_client nobody(h, "nobody", "x");
        auto s3 = server_of(h, creds);
        auto sf3 = s3.first(nobody.first());
        ASSERT_TRUE(sf3);
        EXPECT_NE(text(*sf3).find(",s="), std::string::npos);
        EXPECT_EQ(text(s3.final(nobody.final(*sf3)->as_string_view()).error().path()), "e=invalid-proof");
        // the same salt and count at the next attempt: a name not known is not told apart by them
        sasl::scram_client again(h, "nobody", "y");
        auto s5 = server_of(h, creds);
        auto sf5 = s5.first(again.first());
        ASSERT_TRUE(sf5);
        auto salt_of = [](const std::string& m) {
            return m.substr(m.find(",s="));
        };
        EXPECT_EQ(salt_of(text(*sf5)), salt_of(text(*sf3)));
        // an empty user: no saslname (RFC 5802 §7); the client fails at final()
        auto s6 = server_of(h, creds);
        EXPECT_FALSE(s6.first(sgcl::string("n,,n=,r=abcdef")));
        sasl::scram_client empty(h, "", "x");
        EXPECT_FALSE(empty.final(sgcl::string("r=" + text(empty.first()).substr(text(empty.first()).find("r=") + 2) + "xyz,s=QUJD,i=4096")));
        // credentials of the other hash count as none
        auto other = sasl::scram_credentials::derive("s3cr=t,pw", h == sasl::scram_hash::sha1 ? sasl::scram_hash::sha256 : sasl::scram_hash::sha1);
        sasl::scram_client c4(h, "user", "s3cr=t,pw");
        auto s4 = server_of(h, other);
        EXPECT_FALSE(s4.final(c4.final(*s4.first(c4.first()))->as_string_view()));
    }
}

// options::max_iterations: 1 000 000 by default; a count at the limit
// taken, one past it refused before any PBKDF2 (the message names both), a
// limit of the program's above the default taken
TEST(NetSasl_Tests, MaxIterations) {
    EXPECT_EQ(sasl::scram_client::options().max_iterations, 1000000u);
    auto make = [](uint32_t limit) {
        sasl::scram_client::options o;
        o.nonce = "cn";
        o.max_iterations = limit;
        sasl::scram_client c(sasl::scram_hash::sha256, "user", "pencil", o);
        (void)c.first();
        return c;
    };
    auto at = [](uint64_t i) {
        return sgcl::string("r=cnSRV,s=QUJDRA==,i=" + std::to_string(i));
    };
    // the limit itself: taken
    EXPECT_TRUE(make(4096).final(at(4096)));
    // one past: refused, at once, naming the count and the limit
    auto past = make(4096).final(at(4097));
    ASSERT_FALSE(past);
    EXPECT_EQ(past.error().code(), make_error_code(net::errc::sasl_failed));
    EXPECT_NE(text(past.error().message()).find("4097"), std::string::npos) << text(past.error().message());
    EXPECT_NE(text(past.error().message()).find("4096"), std::string::npos);
    // the default against a hostile count: refused before hashing (2^32-1
    // rounds take over an hour at a microsecond each: the bound of 30 s
    // stands between a loaded machine's or a sanitizer's refusal and that,
    // RULES tests under load; it was 1 s)
    auto t0 = std::chrono::steady_clock::now();
    auto hostile = make(sasl::scram_client::options().max_iterations).final(at(4294967295u));
    EXPECT_LT(std::chrono::steady_clock::now() - t0, std::chrono::seconds(30));
    ASSERT_FALSE(hostile);
    EXPECT_NE(text(hostile.error().message()).find("4294967295"), std::string::npos);
    EXPECT_NE(text(hostile.error().message()).find("1000000"), std::string::npos);
    EXPECT_FALSE(make(1000000).final(at(1000001)));
    // a higher limit of the program's: a count past the default taken
    EXPECT_TRUE(make(1000001).final(at(1000001)));
    // and the whole exchange with a server of that count
    auto creds = sasl::scram_credentials::derive("pencil", sasl::scram_hash::sha256, vector<byte>(16, byte(3)), 5000);
    sasl::scram_client::options o;
    o.max_iterations = 4999;
    sasl::scram_client low(sasl::scram_hash::sha256, "user", "pencil", o);
    auto srv = server_of(sasl::scram_hash::sha256, creds);
    auto sf = srv.first(low.first());
    ASSERT_TRUE(sf);
    EXPECT_FALSE(low.final(*sf));
    o.max_iterations = 5000;
    sasl::scram_client ok(sasl::scram_hash::sha256, "user", "pencil", o);
    auto srv2 = server_of(sasl::scram_hash::sha256, creds);
    auto m2 = ok.final(*srv2.first(ok.first()));
    ASSERT_TRUE(m2);
    auto m3 = srv2.final(m2->as_string_view());
    ASSERT_TRUE(m3);
    EXPECT_TRUE(ok.verify(*m3));
}

// The client's refusals
TEST(NetSasl_Tests, ClientRefusals) {
    auto client = [] {
        sasl::scram_client::options o;
        o.nonce = "abc";
        return sasl::scram_client(sasl::scram_hash::sha256, "user", "pencil", o);
    };
    for (const char* bad : {"r=xyz123,s=QSXCR+Q6sek8bf92,i=4096",   // not our nonce
                            "r=abc,s=QSXCR+Q6sek8bf92,i=4096",      // not extended
                            "r=abcd,s=***,i=4096",                   // a salt that is not base64
                            "r=abcd,s=,i=4096",
                            "r=abcd,s=QSXCR+Q6sek8bf92,i=0",
                            "r=abcd,s=QSXCR+Q6sek8bf92,i=x",
                            "r=abcd,s=QSXCR+Q6sek8bf92,i=99999999999",
                            "r=abcd,s=QSXCR+Q6sek8bf92",
                            "m=ext,r=abcd,s=QSXCR+Q6sek8bf92,i=1",
                            "e=other-error",
                            "",
                            "r=ab,cd,s=x,i=1"}) {
        auto c = client();
        auto f = c.final(bad);
        ASSERT_FALSE(f) << bad;
        EXPECT_EQ(f.error().code(), make_error_code(net::errc::sasl_failed)) << bad;
        EXPECT_FALSE(c.final(bad)) << "a second final";
    }
    auto c = client();
    EXPECT_FALSE(c.verify("v=AAAA"));   // out of its turn
    ASSERT_TRUE(c.final("r=abcd,s=QSXCR+Q6sek8bf92,i=1"));
    EXPECT_FALSE(c.verify("e=invalid-proof"));
    auto c2 = client();
    ASSERT_TRUE(c2.final("r=abcd,s=QSXCR+Q6sek8bf92,i=1"));
    EXPECT_FALSE(c2.verify("v=not base64"));
    auto c3 = client();
    ASSERT_TRUE(c3.final("r=abcd,s=QSXCR+Q6sek8bf92,i=1"));
    EXPECT_FALSE(c3.verify("x=1"));
    EXPECT_FALSE(c3.verified());
    // a password SASLprep refuses: refused at final
    sasl::scram_client::options co;
    co.nonce = "abc";
    sasl::scram_client ctl(sasl::scram_hash::sha256, "user", "pass\x01word", co);
    auto refused = ctl.final("r=abcd,s=QSXCR+Q6sek8bf92,i=1");
    ASSERT_FALSE(refused);
    EXPECT_NE(text(refused.error().message()).find("SASLprep"), std::string::npos);
}

// RULES 3.17 (the review of DESIGN 770, F2): an exchange the client ends
// before final() derives the salted password (cut after the client-first, or
// a server-first final() refuses) has its prepared password zeroed by
// scram_end, which the mail clients call however their SCRAM path ends;
// after a final() that derived it, scram_end finds it zeroed already
TEST(NetSasl_Tests, AnExchangeEndedBeforeFinalLeavesNoPassword) {
    scram_end_probe::Watch w;
    sasl::scram_client::options o;
    o.nonce = "abc";
    sasl::scram_client cut(sasl::scram_hash::sha256, "user", "pencil", o);
    EXPECT_EQ(text(cut.first()), "n,,n=user,r=abc");
    sasl::detail::scram_end(cut);
    EXPECT_EQ(w.cut(), 1);
    EXPECT_EQ(w.ended(), 1);
    sasl::scram_client refused(sasl::scram_hash::sha256, "user", "pencil", o);
    ASSERT_FALSE(refused.final("e=other-error"));
    sasl::detail::scram_end(refused);
    EXPECT_EQ(w.cut(), 1);   // past the client-first: final() ran and failed
    EXPECT_EQ(w.ended(), 2);
    sasl::scram_client done(sasl::scram_hash::sha256, "user", "pencil", o);
    ASSERT_TRUE(done.final("r=abcd,s=QSXCR+Q6sek8bf92,i=1"));
    sasl::detail::scram_end(done);
    sasl::detail::scram_end(done);   // twice: nothing left either time
    EXPECT_EQ(w.ended(), 4);
    sasl::scram_client copy = cut;   // a copy shares the state: zeroed already
    sasl::detail::scram_end(copy);
    EXPECT_EQ(w.cut(), 2);
}

// The server's refusals
TEST(NetSasl_Tests, ServerRefusals) {
    auto creds = sasl::scram_credentials::derive("pencil");
    for (const char* bad : {"", "n", "n,", "x,,n=user,r=a", "p=tls-unique,,n=user,r=a", "p=tls-exporter,,n=user,r=a", "n,b=x,n=user,r=a",
                            "n,a=bad=escape,n=user,r=a", "n,,m=ext,n=user,r=a", "n,,r=a", "n,,n=user", "n,,n=user,r=a b",
                            "n,,n=u=4Ar,r=a"}) {
        auto s = server_of(sasl::scram_hash::sha256, creds);
        auto f = s.first(bad);
        EXPECT_FALSE(f) << bad;
        EXPECT_FALSE(s.final("c=biws,r=a,p=AAAA")) << "final after a failed first";
    }
    sasl::scram_server::options plus;
    plus.plus_offered = true;
    auto down = server_of(sasl::scram_hash::sha256, creds, plus);
    EXPECT_FALSE(down.first("y,,n=user,r=abc"));   // a downgrade
    auto fine = server_of(sasl::scram_hash::sha256, creds);
    EXPECT_TRUE(fine.first("y,,n=user,r=abc"));    // no -PLUS offered: y taken
    EXPECT_FALSE(fine.first("n,,n=user,r=abc"));   // out of its turn
    // client-finals that are not this exchange's
    sasl::scram_client c(sasl::scram_hash::sha256, "user", "pencil");
    auto s = server_of(sasl::scram_hash::sha256, creds);
    auto sf = s.first(c.first());
    auto cf = c.final(*sf);
    std::string good(cf->as_string_view());
    auto try_final = [&](const std::string& m) {
        sasl::scram_client c2(sasl::scram_hash::sha256, "user", "pencil");
        auto s2 = server_of(sasl::scram_hash::sha256, creds);
        auto sf2 = s2.first(c2.first());
        (void)c2.final(*sf2);
        return s2.final(sgcl::string(m));
    };
    EXPECT_EQ(text(try_final("c=biws,r=other,p=AAAA").error().path()), "e=other-error");
    EXPECT_EQ(text(try_final("r=x").error().path()), "e=other-error");
    EXPECT_EQ(text(s.final(sgcl::string("c=eSws" + good.substr(good.find(",r=")))).error().path()), "e=channel-bindings-dont-match");
}

// The credentials against Python's hashlib and hmac, and RFC 5803's text
TEST(NetSasl_Tests, CredentialsAgainstPython) {
    if (!have("python3")) {
        GTEST_SKIP() << "no python3";
    }
    for (auto [h, name] : {std::pair{sasl::scram_hash::sha1, "sha1"}, std::pair{sasl::scram_hash::sha256, "sha256"}}) {
        auto c = sasl::scram_credentials::derive("Pässwörd", h, unb64("AAECAwQFBgcICQoLDA0ODw=="), 1000);
        std::string py = "python3 -c \"import hashlib,hmac,base64; h='" + std::string(name) +
                         "'; sp=hashlib.pbkdf2_hmac(h,'Pässwörd'.encode(),bytes(range(16)),1000); ck=hmac.new(sp,b'Client Key',h).digest();"
                         " print(base64.b64encode(hashlib.new(h,ck).digest()).decode(), base64.b64encode(hmac.new(sp,b'Server Key',h).digest()).decode())\"";
        std::string want = run(py);
        EXPECT_EQ(b64(c.stored_key) + " " + b64(c.server_key), want);
        const crypto::secret_text text5803 = c.to_string();
        auto back = sasl::scram_credentials::parse(text5803.as_string_view());
        ASSERT_TRUE(back);
        EXPECT_EQ(back->hash, h);
        EXPECT_EQ(back->iterations, 1000u);
        EXPECT_EQ(back->salt, c.salt);
        EXPECT_EQ(back->stored_key, c.stored_key);
        EXPECT_EQ(back->server_key, c.server_key);
    }
    for (const char* bad : {"", "SCRAM-SHA-512$1:AA==$AA==:AA==", "SCRAM-SHA-256$0:AAAA$AA==:AA==", "SCRAM-SHA-256$x:AAAA$AA==:AA==",
                            "SCRAM-SHA-256$1:$AA==:AA==", "SCRAM-SHA-256$1:AAAA$AA==:AA==", "SCRAM-SHA-256$4096:AAAA", "SCRAM-SHA-256$4294967296:AAAA$A:A"}) {
        EXPECT_FALSE(sasl::scram_credentials::parse(bad)) << bad;
    }
    EXPECT_THROW(sasl::scram_credentials::derive("pw", sasl::scram_hash::sha256, vector<byte>(16), 0), invalid_argument);
    EXPECT_THROW(sasl::scram_credentials::derive("p\x7fw"), invalid_argument);
    auto fresh = sasl::scram_credentials::derive("pw");
    EXPECT_EQ(fresh.salt.size(), 16u);
    EXPECT_NE(sasl::scram_credentials::derive("pw").salt, fresh.salt);
}

// SASLprep (RFC 4013 §3's examples): a soft hyphen mapped to nothing, a
// non-ASCII space to a space, ª to a by NFKC, a control refused
TEST(NetSasl_Tests, Saslprep) {
    using sasl::detail::saslprep;
    EXPECT_EQ(*saslprep("I\xC2\xAD" "X"), "IX");
    EXPECT_EQ(*saslprep("user"), "user");
    EXPECT_EQ(*saslprep("USER"), "USER");
    EXPECT_EQ(*saslprep("\xC2\xAA"), "a");
    EXPECT_EQ(*saslprep("\xE2\x85\xA8"), "IX");
    EXPECT_EQ(*saslprep("a\xC2\xA0" "b"), "a b");
    EXPECT_FALSE(saslprep("\x07"));
    EXPECT_TRUE(saslprep("\xD8\xA7" "1"));    // a bidi failure in the RFC: the check is not made here
    EXPECT_FALSE(saslprep("\xC0\x80"));        // not UTF-8
    EXPECT_FALSE(saslprep("\xEE\x80\x80"));    // private use
    EXPECT_EQ(*saslprep(""), "");
    // the same password in two forms derives the same keys
    auto a = sasl::scram_credentials::derive("\xE2\x85\xA8", sasl::scram_hash::sha256, vector<byte>(16), 1);
    auto b = sasl::scram_credentials::derive("IX", sasl::scram_hash::sha256, vector<byte>(16), 1);
    EXPECT_EQ(a.stored_key, b.stored_key);
}

// The -PLUS exchange over a real TLS connection: the channel's data the same
// at both ends, both bindings; a binding of another channel refused
TEST(NetSasl_Tests, ChannelBindingOverTls) {
    auto pem = [](const char* name) {
        return sgcl::string(slurp((source_root() / "tests/net/tls_testdata" / name).string()));
    };
    net::tls::config sc;
    sc.identities = {net::tls::identity(pem("ecdsa.pem"), pem("ecdsa.key").as_span())};
    auto l = net::tls::listen("127.0.0.1:0", sc).value();
    net::tls::config cc;
    cc.roots = crypto::x509::certificate_pool::from_pem(pem("ca.pem"));
    cc.server_name = sgcl::string("localhost");
    auto t = async::spawn(net::tls::async_connect(l.local_endpoint().to_string(), cc));
    auto server_end = l.accept().value();
    auto client_end = t.wait().value();
    for (auto kind : {sasl::channel_binding::tls_exporter, sasl::channel_binding::tls_server_end_point}) {
        auto a = sasl::channel_binding_data(client_end, kind);
        auto b = sasl::channel_binding_data(server_end, kind);
        ASSERT_TRUE(a);
        ASSERT_TRUE(b);
        EXPECT_EQ(a->size(), 32u);
        EXPECT_EQ(*a, *b);
    }
    // tls-server-end-point is the certificate's SHA-256 (an ECDSA-with-SHA-256 certificate)
    auto der = net::tls::state_of(client_end)->peer_certificates[0].raw();
    crypto::sha256 hsh;
    hsh.update(der);
    auto d = hsh.digest();
    EXPECT_EQ(*sasl::channel_binding_data(client_end, sasl::channel_binding::tls_server_end_point), vector<byte>(d.begin(), d.end()));
    auto creds = sasl::scram_credentials::derive("pencil");
    for (auto kind : {sasl::channel_binding::tls_exporter, sasl::channel_binding::tls_server_end_point}) {
        auto c = sasl::detail::client_for(client_end, sasl::detail::ScramPick{sasl::scram_hash::sha256, true, true}, "user", "pencil");
        ASSERT_TRUE(c);
        sasl::scram_client::options co;
        co.binding = kind;
        co.binding_data = *sasl::channel_binding_data(client_end, kind);
        sasl::scram_client bound(sasl::scram_hash::sha256, "user", "pencil", co);
        EXPECT_EQ(text(bound.mechanism()), "SCRAM-SHA-256-PLUS");
        auto lookup = [creds](const sgcl::string& u) {
            return u == "user" ? optional<sasl::scram_credentials>(creds) : nullopt;
        };
        auto s = sasl::detail::server_for(server_end, sasl::scram_hash::sha256, true, lookup);
        auto v = s.final(bound.final(*s.first(bound.first()))->as_string_view());
        ASSERT_TRUE(v) << text(v.error().path());
        EXPECT_TRUE(bound.verify(*v));
        // the data of another channel
        sasl::scram_client::options wrong = co;
        wrong.binding_data = vector<byte>(32);
        sasl::scram_client mitm(sasl::scram_hash::sha256, "user", "pencil", wrong);
        auto s2 = sasl::detail::server_for(server_end, sasl::scram_hash::sha256, true, lookup);
        auto r = s2.final(mitm.final(*s2.first(mitm.first()))->as_string_view());
        ASSERT_FALSE(r);
        EXPECT_EQ(text(r.error().path()), "e=channel-bindings-dont-match");
    }
    // a server without TLS refuses a binding asked for
    auto bare = sasl::scram_server(sasl::scram_hash::sha256, {});
    EXPECT_FALSE(bare.first("p=tls-exporter,,n=user,r=abc"));
    // no TLS: no data
    auto plain_l = net::tcp::listen("127.0.0.1:0").value();
    auto plain = net::tcp::connect(plain_l.local_endpoint()).value();
    EXPECT_FALSE(sasl::channel_binding_data(plain, sasl::channel_binding::tls_exporter));
    EXPECT_FALSE(sasl::channel_binding_data(plain, sasl::channel_binding::tls_server_end_point));
    EXPECT_TRUE(sasl::channel_binding_data(plain, sasl::channel_binding::none)->empty());
    EXPECT_EQ(text(sasl::scram_mechanism(sasl::scram_hash::sha1, false)), "SCRAM-SHA-1");
    (void)plain_l.close();
    (void)client_end.close();
    (void)l.close();
}

// The audit's findings (DESIGN 540, net-mail-cloud 11, 12)

// net-mail-cloud 12: credentials lookup gives that a program built field by
// field without the hash's sizes (a SHA-1 key under SHA-256, an empty row),
// an empty salt or no iteration: the user answered as unknown — the salt of
// an unknown user, 4096 iterations, the proof refused. Before, the first
// message carried their salt and count and final() read 32 bytes of a key
// of 20
TEST(NetSaslAudit, CredentialsOfTheWrongShapeAreUnknown) {
    const auto h = sasl::scram_hash::sha256;
    const auto good = sasl::scram_credentials::derive("pencil", h);
    auto salt_of = [](const std::string& m) {
        size_t s = m.find(",s=");
        return m.substr(s, m.find(",i=") - s);
    };
    // the salt and count an unknown "user" gets
    sasl::scram_client probe(h, "user", "pencil");
    sasl::scram_server none(h, [](const sgcl::string&) { return optional<sasl::scram_credentials>(); });
    const std::string unknown = text(*none.first(probe.first()));
    struct Case {
        const char* name;
        void (*change)(sasl::scram_credentials&);
    } cases[] = {
        {"stored_key of 20 bytes", [](sasl::scram_credentials& c) { c.stored_key.resize(20); }},
        {"server_key of 20 bytes", [](sasl::scram_credentials& c) { c.server_key.resize(20); }},
        {"stored_key empty", [](sasl::scram_credentials& c) { c.stored_key = crypto::secret_bytes(); }},
        {"both of 64 bytes", [](sasl::scram_credentials& c) { c.stored_key.resize(64); c.server_key.resize(64); }},
        {"salt empty", [](sasl::scram_credentials& c) { c.salt.clear(); }},
        {"no iteration", [](sasl::scram_credentials& c) { c.iterations = 0; }},
    };
    for (auto& k : cases) {
        auto bad = good;
        k.change(bad);
        sasl::scram_client c(h, "user", "pencil");
        auto s = server_of(h, bad);
        auto sf = s.first(c.first());
        ASSERT_TRUE(sf) << k.name;
        EXPECT_EQ(salt_of(text(*sf)), salt_of(unknown)) << k.name;
        EXPECT_NE(text(*sf).find(",i=4096"), std::string::npos) << k.name;
        auto cf = c.final(*sf);
        ASSERT_TRUE(cf) << k.name;
        auto v = s.final(cf->as_string_view());
        ASSERT_FALSE(v) << k.name;
        EXPECT_EQ(text(v.error().path()), "e=invalid-proof") << k.name;
        EXPECT_FALSE(s.authenticated());
    }
    // the credentials as derived: taken
    sasl::scram_client c(h, "user", "pencil");
    auto s = server_of(h, good);
    auto v = s.final(c.final(*s.first(c.first()))->as_string_view());
    ASSERT_TRUE(v) << text(v.error().path());
    EXPECT_TRUE(s.authenticated());
}

// net-mail-cloud 11: a text of credentials that does not parse is reported
// without the text: its StoredKey and ServerKey are secrets
TEST(NetSaslAudit, ParseErrorHoldsNoSecret) {
    const std::string secret = "c2VjcmV0LWtleS1ieXRlcw==";
    for (std::string t : {"SCRAM-SHA-512$4096:QUJD$" + secret + ":" + secret, "SCRAM-SHA-256$x:QUJD$" + secret + ":" + secret,
                          "SCRAM-SHA-256$4096:QUJD$" + secret + ":" + secret, "SCRAM-SHA-256$4096:$" + secret + ":" + secret, secret}) {
        auto p = sasl::scram_credentials::parse(sgcl::string(t));
        ASSERT_FALSE(p) << t;
        EXPECT_EQ(p.error().code(), make_error_code(net::errc::sasl_failed));
        EXPECT_EQ(text(p.error().message()).find(secret), std::string::npos) << text(p.error().message());
    }
}

// scram_client and scram_credentials::derive take the password as a
// string_view (DESIGN 770): a literal as before, a secret_text's
// as_string_view(), a view of the program's string, read once on entry. The
// client keeps the prepared password in a crypto::secret_text of its state
// and zeroes it in final(), once the salted password is derived; derive
// keeps the prepared password and the salted password in wiping storage of
// the call. The program's string may change once the call is made
TEST(NetSasl_Tests, PasswordAsAViewReadOnEntry) {
    std::string pw = "p:\xC3\xA4$s";
    const auto creds = sasl::scram_credentials::derive(std::string_view(pw), sasl::scram_hash::sha256, vector<byte>(16, byte(5)), 1000);
    const auto again = sasl::scram_credentials::derive(crypto::secret_text(std::string_view(pw)).as_string_view(), sasl::scram_hash::sha256, vector<byte>(16, byte(5)), 1000);
    EXPECT_EQ(creds.stored_key, again.stored_key);
    EXPECT_EQ(creds.server_key, again.server_key);
    sasl::scram_client::options o;
    o.nonce = "fyko+d2lbbFgONRv9qkxdawL";
    sasl::scram_client c(sasl::scram_hash::sha256, "carol", std::string_view(pw), o);
    std::fill(pw.begin(), pw.end(), 'x');   // the client's copy is its own
    sasl::scram_server::options so;
    so.nonce = "3rfcNHYJY1ZVvWVs7j";
    sasl::scram_server srv(sasl::scram_hash::sha256, [&](const string& user) -> optional<sasl::scram_credentials> {
        if (user.as_string_view() != "carol") {
            return nullopt;
        }
        return creds;
    }, so);
    auto sf = srv.first(c.first());
    ASSERT_TRUE(sf) << text(sf.error().message());
    auto cf = c.final(*sf);
    ASSERT_TRUE(cf) << text(cf.error().message());
    auto done = srv.final(cf->as_string_view());
    ASSERT_TRUE(done) << text(done.error().message());
    ASSERT_TRUE(c.verify(*done));
    EXPECT_TRUE(c.verified());
    // the forms: both derive overloads take a string_view (the casts pick the
    // exact overloads, which the old const string& forms were not), and both
    // constructors take one without a string made of it
    [[maybe_unused]] constexpr auto d1 = static_cast<sasl::scram_credentials (*)(std::string_view, sasl::scram_hash, uint32_t)>(&sasl::scram_credentials::derive);
    [[maybe_unused]] constexpr auto d2 = static_cast<sasl::scram_credentials (*)(std::string_view, sasl::scram_hash, const vector<byte>&, uint32_t)>(&sasl::scram_credentials::derive);
    static_assert(std::is_constructible_v<sasl::scram_client, sasl::scram_hash, const string&, std::string_view>);
    static_assert(std::is_constructible_v<sasl::scram_client, sasl::scram_hash, const string&, std::string_view, const sasl::scram_client::options&>);
}

namespace {
    // What the server's state held after each of its steps: whether its
    // keys were there, seen through its test hook (plain counters; the
    // hook runs on the test's thread)
    struct ServerKeysSeen {
        int held = 0;
        int dropped = 0;
    };
    ServerKeysSeen server_keys_seen;

    void server_seen(const sasl::detail::ScramServerState* s) {
        (s->keys ? server_keys_seen.held : server_keys_seen.dropped) += 1;
    }

    struct ServerWatch {
        ServerWatch() {
            server_keys_seen = ServerKeysSeen();
            sasl::detail::scram_server_test_hook.store(&server_seen);
        }

        ~ServerWatch() {
            sasl::detail::scram_server_test_hook.store(nullptr);
        }
    };
}

// StoredKey and ServerKey are derived keys (RULES 3.17): crypto::secret_bytes,
// zeroed when they go; a copy of the credentials is a copy of each key in
// its own storage, a move leaves the source's keys empty; RFC 5803's text
// carries the keys and is a secret_text (DESIGN 975)
TEST(NetSasl_Tests, CredentialsKeepTheirKeysAsSecrets) {
    using C = sasl::scram_credentials;
    static_assert(std::is_same_v<decltype(C::stored_key), crypto::secret_bytes> && std::is_same_v<decltype(C::server_key), crypto::secret_bytes>);
    static_assert(std::is_same_v<decltype(std::declval<const C&>().to_string()), crypto::secret_text>);
    static_assert(std::is_copy_constructible_v<C> && std::is_copy_assignable_v<C> && std::is_nothrow_move_constructible_v<C> && std::is_nothrow_move_assignable_v<C>);
    static_assert(std::is_nothrow_copy_constructible_v<C> == std::is_nothrow_copy_constructible_v<vector<byte>>);
    const C c = C::derive("pencil", sasl::scram_hash::sha256, unb64("W22ZaJ0SNY7soEsUEjb6gQ=="), 4096);
    ASSERT_EQ(c.stored_key.size(), 32u);
    ASSERT_EQ(c.server_key.size(), 32u);
    C copy = c;
    EXPECT_EQ(copy.hash, c.hash);
    EXPECT_EQ(copy.salt, c.salt);
    EXPECT_EQ(copy.iterations, c.iterations);
    EXPECT_EQ(copy.stored_key, c.stored_key);
    EXPECT_EQ(copy.server_key, c.server_key);
    EXPECT_NE(copy.stored_key.as_span().data(), c.stored_key.as_span().data());   // its own storage
    EXPECT_NE(copy.server_key.as_span().data(), c.server_key.as_span().data());
    C other = C::derive("other", sasl::scram_hash::sha1, vector<byte>(16, byte(1)), 1);
    other = c;
    EXPECT_EQ(other.hash, sasl::scram_hash::sha256);
    EXPECT_EQ(other.stored_key, c.stored_key);
    EXPECT_NE(other.stored_key.as_span().data(), c.stored_key.as_span().data());
    C& same = other;
    other = same;   // the object assigned to itself keeps its keys
    EXPECT_EQ(other.stored_key, c.stored_key);
    EXPECT_EQ(other.server_key, c.server_key);
    C moved = std::move(copy);
    EXPECT_EQ(moved.stored_key, c.stored_key);
    EXPECT_TRUE(copy.stored_key.empty());   // NOLINT: the moved-from secret is empty, its bytes zeroed (secret_bytes' page)
    EXPECT_TRUE(copy.server_key.empty());   // NOLINT
    // a default one: no keys, a copy of it the same
    const C empty;
    const C empty_copy = empty;
    EXPECT_TRUE(empty_copy.stored_key.empty() && empty_copy.server_key.empty() && empty_copy.salt.empty());
    // RFC 5803's text: the keys in it, read back
    const crypto::secret_text t = c.to_string();
    // (the keys' values are Python's, CredentialsAgainstPython)
    EXPECT_EQ(std::string(t.as_string_view()), "SCRAM-SHA-256$4096:W22ZaJ0SNY7soEsUEjb6gQ==$" + b64(c.stored_key) + ":" + b64(c.server_key));
    auto back = C::parse(t.as_string_view());
    ASSERT_TRUE(back);
    EXPECT_EQ(back->stored_key, c.stored_key);
    EXPECT_EQ(back->server_key, c.server_key);
}

// The keys of an exchange leave the server's state when its work ends
// (RULES 3.17), not at the collector's sweep: when final() answers, taken
// or refused; when first() refuses; and through scram_end when the
// protocol's exchange stops between the two (a client's "*", the
// connection's end)
TEST(NetSasl_Tests, TheServerDropsItsKeysWhenItsWorkEnds) {
    const auto h = sasl::scram_hash::sha256;
    const auto creds = sasl::scram_credentials::derive("pencil", h, vector<byte>(16, byte(4)), 4096);
    {
        ServerWatch w;
        sasl::scram_client c(h, "user", "pencil");
        auto s = server_of(h, creds);
        auto sf = s.first(c.first());
        ASSERT_TRUE(sf);
        EXPECT_EQ(server_keys_seen.held, 1);   // first() keeps them for final()
        auto v = s.final(c.final(*sf)->as_string_view());
        ASSERT_TRUE(v);
        EXPECT_EQ(server_keys_seen.dropped, 1) << "taken: the keys still in the state";
    }
    {
        ServerWatch w;
        sasl::scram_client c(h, "user", "wrong");
        auto s = server_of(h, creds);
        auto sf = s.first(c.first());
        ASSERT_TRUE(sf);
        EXPECT_FALSE(s.final(c.final(*sf)->as_string_view()));
        EXPECT_EQ(server_keys_seen.held, 1);
        EXPECT_EQ(server_keys_seen.dropped, 1) << "refused: the keys still in the state";
    }
    {
        ServerWatch w;
        auto s = server_of(h, creds);
        EXPECT_FALSE(s.first(sgcl::string("n,,n=user")));   // no r=: refused before any lookup
        EXPECT_FALSE(s.first(sgcl::string("n,,n=user,r=abc")));   // out of its turn
        EXPECT_EQ(server_keys_seen.held, 0);
    }
    {
        ServerWatch w;
        sasl::scram_client c(h, "user", "pencil");
        auto s = server_of(h, creds);
        ASSERT_TRUE(s.first(c.first()));
        EXPECT_EQ(server_keys_seen.held, 1);
        sasl::detail::scram_end(s);   // the exchange cut short
        EXPECT_EQ(server_keys_seen.dropped, 1) << "cut short: the keys still in the state";
        EXPECT_FALSE(s.final(sgcl::string("c=biws,r=x,p=AAAA")));   // and the exchange is over
    }
}

// The keys of a user's credentials are secrets (RULES 3.17, DESIGN 975):
// derive and parse write them into zeroing plain storage, to_string writes
// the RFC 5803 text the same way, and a server between first() and final()
// keeps them in plain memory; none of them on a managed page. The keys and
// their base64, copied by the test into plain memory, are looked for on the
// managed pages while every holder lives
TEST(NetSasl_Tests, TheKeysNeverLieInManagedMemory) {
    const auto h = sasl::scram_hash::sha256;
    const auto c = sasl::scram_credentials::derive("scan-pencil-Kq3", h, vector<byte>(16, byte(0x33)), 64);
    auto plain = [](span<const byte> b) {
        return managed_scan::bytes_t(reinterpret_cast<const uint8_t*>(b.data()), reinterpret_cast<const uint8_t*>(b.data()) + b.size());
    };
    auto b64 = [](span<const byte> b) {
        std::string t(encoding::base64::standard.encoded_size(b.size()), '\0');   // plain memory: encode_to writes into it
        encoding::base64::standard.encode_to(span<char>(t.data(), t.size()), b);
        return managed_scan::bytes_t(t.begin(), t.end());
    };
    const span<const byte> sk = c.stored_key.as_span(), vk = c.server_key.as_span();
    const std::vector<managed_scan::bytes_t> patterns = {plain(sk), plain(vk), b64(sk), b64(vk)};
    EXPECT_EQ(managed_scan::patterns_found(patterns), 0u) << "derive";
    const auto text = c.to_string();
    const auto back = sasl::scram_credentials::parse(text.as_string_view());
    ASSERT_TRUE(back);
    EXPECT_EQ(managed_scan::patterns_found(patterns), 0u) << "to_string and parse";
    sasl::scram_client cli(h, "user", "scan-pencil-Kq3");
    const sasl::scram_credentials* held = &*back;   // the lookup reads the credentials on this stack: a closure holding a copy would put its keys on a managed page
    sasl::scram_server srv(h, [held](const sgcl::string&) {
        return optional<sasl::scram_credentials>(*held);
    });
    auto sf = srv.first(cli.first());
    ASSERT_TRUE(sf);
    EXPECT_EQ(managed_scan::patterns_found(patterns), 0u) << "the server between first() and final()";
    EXPECT_TRUE(srv.final(cli.final(*sf)->as_string_view()));
}

// The proof of a client-final, with the server's StoredKey, gives the
// ClientKey: a secret (RULES 3.17; DESIGN 1006 item 1). The client builds
// its message in a crypto::secret_text, the server decodes the proof into
// wiping storage; once the exchange is over, neither the proof's bytes nor
// its base64 lie on a managed page. RFC 7677 §3's exchange, its nonces
// fixed, so that the proof is known before. The old client returned the
// message as a managed string and the server decoded the proof into a
// managed vector
TEST(NetSasl_Tests, TheProofNeverLiesInManagedMemory) {
    const std::string proof64 = "dHzbZapWIk4jUhN+Ute9ytag9zjfMHgsqmmiz7AndVQ=";   // RFC 7677 §3
    std::vector<uint8_t> proof(encoding::base64::standard.max_decoded_size(proof64.size()));   // plain memory
    auto n = encoding::base64::standard.decode_to(span<byte>(reinterpret_cast<byte*>(proof.data()), proof.size()), std::string_view(proof64));
    ASSERT_TRUE(n && *n == 32);
    proof.resize(32);
    std::vector<managed_scan::bytes_t> patterns = {managed_scan::bytes_t(proof.begin(), proof.end()), managed_scan::bytes_t(proof64.begin(), proof64.end())};
    const auto creds = sasl::scram_credentials::derive("pencil", sasl::scram_hash::sha256, unb64("W22ZaJ0SNY7soEsUEjb6gQ=="), 4096);
    bool exchanged = false;
    std::vector<size_t> which;
    const size_t found = managed_scan::found_after(patterns, [&] {
        sasl::scram_client::options o;
        o.nonce = "rOprNGfwEbeRWgbNEkqO";
        sasl::scram_client c(sasl::scram_hash::sha256, "user", "pencil", o);
        sasl::scram_server::options so;
        so.nonce = "%hvYDpWUa2RaTCAfuxFIlj)hNlF$k0";
        auto s = server_of(sasl::scram_hash::sha256, creds, so);
        auto sf = s.first(c.first());
        if (!sf) {
            return;
        }
        auto f = c.final(*sf);
        exchanged = f && f->as_string_view().ends_with(proof64) && s.final(f->as_string_view()).has_value();
    }, &which);
    EXPECT_TRUE(exchanged);
    EXPECT_EQ(found, 0u) << "patterns found (0 the proof, 1 its base64): " << (which.empty() ? -1 : int(which[0]));
}

// close() (DESIGN 1608): the end of an exchange the program knows. A
// client's close() drops the prepared password now, for every copy (one
// state): final() and verify() then answer io::errc::closed, first() its
// message as before (it holds no secret), a second close() nothing more. A
// final() refused drops the password too, so the exchange cannot be tried
// again with it. The server's close() drops StoredKey and ServerKey held
// from first(): first() and final() then answer io::errc::closed
TEST(NetSasl_Tests, CloseEndsTheExchange) {
    const auto h = sasl::scram_hash::sha256;
    const auto creds = sasl::scram_credentials::derive("pencil", h, vector<byte>(16, byte(4)), 4096);
    {
        sasl::scram_client c(h, "user", "pencil");
        sasl::scram_client copy = c;
        auto s = server_of(h, creds);
        auto sf = s.first(c.first());
        ASSERT_TRUE(sf);
        c.close();
        EXPECT_TRUE(copy.first().as_string_view().starts_with("n,,n=user,r="));
        auto f = copy.final(*sf);
        ASSERT_FALSE(f);
        EXPECT_EQ(f.error().code(), io::errc::closed);
        auto v = c.verify("v=AAAA");
        ASSERT_FALSE(v);
        EXPECT_EQ(v.error().code(), io::errc::closed);
        c.close();   // a second: nothing more
        EXPECT_FALSE(c.verified());
    }
    {
        // a final() refused (a server-first whose nonce is not ours): the
        // password dropped, a final() of the server's real answer refused
        sasl::scram_client c(h, "user", "pencil");
        auto s = server_of(h, creds);
        auto sf = s.first(c.first());
        ASSERT_TRUE(sf);
        EXPECT_FALSE(c.final("r=not-ours,s=QSXCR+Q6sek8bf92,i=4096"));
        EXPECT_FALSE(c.final(*sf)) << "a second final() after a refused one";
    }
    {
        // the client closed before first(): first() still answers, final() closed
        sasl::scram_client c(h, "user", "pencil");
        c.close();
        EXPECT_FALSE(c.first().empty());
        auto f = c.final("r=x,s=QSXCR+Q6sek8bf92,i=4096");
        ASSERT_FALSE(f);
        EXPECT_EQ(f.error().code(), io::errc::closed);
    }
    {
        ServerWatch w;
        sasl::scram_client c(h, "user", "pencil");
        auto s = server_of(h, creds);
        auto sf = s.first(c.first());
        ASSERT_TRUE(sf);
        EXPECT_EQ(server_keys_seen.held, 1);
        s.close();
        auto cf = c.final(*sf);
        ASSERT_TRUE(cf);
        auto done = s.final(cf->as_string_view());
        ASSERT_FALSE(done);
        EXPECT_EQ(done.error().code(), io::errc::closed);
        EXPECT_EQ(server_keys_seen.dropped, 1) << "the keys still in the closed state";
        auto again = s.first(c.first());
        ASSERT_FALSE(again);
        EXPECT_EQ(again.error().code(), io::errc::closed);
        s.close();
    }
}
