//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::arc: chains sealed by ours and verified by ours over one, two and
// three hops (RSA and Ed25519 sealers, both canonicalizations of the
// message signature), a verifier written apart in Python with OpenSSL's
// signatures accepting our seals, oldest_pass when a hop changed the
// message, every structural failure of RFC 8617 §5.2 (an instance missing,
// one of its fields twice, a gap, past 50, a cv of the wrong kind, a newest
// cv=fail), a tampered AAR, AMS or AS, the seal's refusals, and the A-R
// field of check_sender; an AMS that does not sign From (the audit's
// net-dns 12), each key asked once and the verification's timeout (7), a
// key under .local not asked of the link (9).
#include <tests/net/mail/common.h>
#include <tests/common/pkcs11_token.h>

#include <chrono>

using namespace mail_test;
using namespace std::chrono_literals;
namespace arc = sgcl::net::arc;
namespace dkim = sgcl::net::dkim;
namespace smtp = sgcl::net::smtp;

namespace {
    dkim::signer rsa_sealer(const char* domain = "lists.example.org", const char* selector = "arc1") {
        static crypto::secret_text pem = dkim::signer::generate("lists.example.org", "arc1").private_key_pem();
        return dkim::signer(domain, selector, pem.as_span());
    }

    dkim::signer ed_sealer(const char* domain = "forward.example.net", const char* selector = "arc2") {
        auto seed = encoding::base64::standard.decode(rfc8463_ed25519_seed);
        auto key = crypto::ed25519::private_key::from_seed(*seed);
        return dkim::signer(domain, selector, key->to_pem().as_span());
    }

    smtp::authentication_results results(const char* id, const char* spf = "pass") {
        return smtp::authentication_results(sgcl::string(std::string(id) + "; spf=" + spf + " smtp.mailfrom=example.com; dkim=pass header.d=example.com"));
    }

    struct Zone {
        Behaviour b;
        explicit Zone(std::initializer_list<dkim::signer> signers) {
            for (auto& s : signers) {
                b.zone.push_back(txt_rr(str(s.record_name()) + ".", str(s.record())));
            }
        }
    };

    arc::result verify_with(Behaviour& b, const std::string& message, arc::verify_options o = {}) {
        Server srv(b);
        EXPECT_TRUE(srv.ok());
        o.dns = srv.options();
        return arc::verify(sgcl::string(message), o);
    }

    std::string seal(const std::string& message, const dkim::signer& s, arc::status chain, const char* id = "mx.lists.example.org", arc::seal_options o = {}) {
        auto r = arc::seal(sgcl::string(message), s, results(id), chain, o);
        EXPECT_TRUE(r) << (r ? "" : str(r.error().message()));
        return r ? str(*r) : std::string();
    }

    std::string replace(std::string s, const std::string& from, const std::string& to) {
        size_t at = s.find(from);
        EXPECT_NE(at, std::string::npos) << from;
        if (at != std::string::npos) {
            s.replace(at, from.size(), to);
        }
        return s;
    }

    // The field of the message that starts with prefix (its whole text, the CRLF included)
    std::string field(const std::string& m, const std::string& prefix) {
        size_t at = m.find(prefix);
        if (at == std::string::npos) {
            return {};
        }
        size_t end = at;
        for (;;) {
            end = m.find("\r\n", end);
            if (end == std::string::npos || (m[end + 2] != ' ' && m[end + 2] != '\t')) {
                break;
            }
            end += 2;
        }
        return m.substr(at, end + 2 - at);
    }

    std::string without(std::string m, const std::string& f) {
        size_t at = m.find(f);
        if (at != std::string::npos) {
            m.erase(at, f.size());
        }
        return m;
    }
}

#if defined(SGCL_TEST_PKCS11_TOKEN)
// A seal by a signer of a key on a PKCS #11 token (DESIGN 663): both of its
// signatures (the AMS and the AS) made on the token and verified; the
// token's error as seal's, nothing sealed
TEST(MailArc, ASealOfAKeyOnAToken) {
    auto session = pkcs11_test::session();
    auto k = session.generate(sgcl::crypto::x509::key_kind::ed25519, {.label = "arc"});
    ASSERT_TRUE(k);
    auto s = dkim::signer::from_key("lists.example.org", "arc3", *k);
    ASSERT_TRUE(s) << str(s.error().message());
    Zone z{*s};
    std::string m = seal(plain_message, *s, arc::status::none);
    auto r = verify_with(z.b, m);
    EXPECT_EQ(r.status, arc::status::pass) << str(r.reason);
    pkcs11_test::control(1);
    auto gone = arc::seal(sgcl::string(plain_message), *s, results("mx.lists.example.org"), arc::status::none);
    ASSERT_FALSE(gone);
    EXPECT_EQ(gone.error().code(), sgcl::crypto::errc::unavailable) << str(gone.error().message());
    pkcs11_test::control(2);
}
#endif

TEST(MailArc, NoChainIsNone) {
    Zone z{rsa_sealer()};
    auto r = verify_with(z.b, plain_message);
    EXPECT_EQ(r.status, arc::status::none);
    EXPECT_TRUE(r.chain.empty());
    EXPECT_EQ(str(arc::to_string(arc::status::none)), "none");
    EXPECT_EQ(str(arc::to_string(arc::status::pass)), "pass");
    EXPECT_EQ(str(arc::to_string(arc::status::fail)), "fail");
}

TEST(MailArc, OneHopSealedAndVerified) {
    for (auto s : {rsa_sealer(), ed_sealer()}) {
        Zone z{s};
        std::string m = seal(plain_message, s, arc::status::none);
        EXPECT_EQ(m.rfind("ARC-Seal: i=1; ", 0), 0u) << m;
        EXPECT_NE(m.find("\r\nARC-Message-Signature: i=1; "), std::string::npos);
        EXPECT_NE(m.find("\r\nARC-Authentication-Results: i=1; mx.lists.example.org; spf=pass"), std::string::npos);
        EXPECT_NE(m.find("cv=none;"), std::string::npos);
        auto r = verify_with(z.b, m);
        EXPECT_EQ(r.status, arc::status::pass) << str(r.reason);
        EXPECT_EQ(r.oldest_pass, 0u);
        ASSERT_EQ(r.chain.size(), 1u);
        EXPECT_EQ(r.chain[0].instance, 1u);
        EXPECT_EQ(str(r.chain[0].domain), str(s.domain()));
        EXPECT_EQ(str(r.chain[0].selector), str(s.selector()));
        EXPECT_EQ(r.chain[0].seal, arc::status::none);
        EXPECT_TRUE(r.chain[0].signature_valid);
        ASSERT_TRUE(r.chain[0].results);
        EXPECT_EQ(str(r.chain[0].results->authserv_id), "mx.lists.example.org");
        ASSERT_EQ(r.chain[0].results->results.size(), 2u);
        EXPECT_EQ(str(r.chain[0].results->results[0].method), "spf");
    }
}

TEST(MailArc, ThreeHopsBothCanonicalizations) {
    auto a = rsa_sealer();
    auto b = ed_sealer();
    auto c = rsa_sealer("relay.example.com", "arc3");
    Zone z{a, b, c};
    for (auto h : {dkim::canonicalization::simple, dkim::canonicalization::relaxed}) {
        for (auto bd : {dkim::canonicalization::simple, dkim::canonicalization::relaxed}) {
            arc::seal_options o;
            o.header = h;
            o.body = bd;
            std::string m1 = seal(plain_message, a, arc::status::none, "mx.lists.example.org", o);
            auto r1 = verify_with(z.b, m1);
            ASSERT_EQ(r1.status, arc::status::pass) << str(r1.reason);
            std::string m2 = seal(m1, b, r1.status, "mx.forward.example.net", o);
            auto r2 = verify_with(z.b, m2);
            ASSERT_EQ(r2.status, arc::status::pass) << str(r2.reason);
            std::string m3 = seal(m2, c, r2.status, "mx.relay.example.com", o);
            auto r3 = verify_with(z.b, m3);
            EXPECT_EQ(r3.status, arc::status::pass) << str(r3.reason);
            ASSERT_EQ(r3.chain.size(), 3u);
            EXPECT_EQ(r3.chain[1].seal, arc::status::pass);
            EXPECT_EQ(r3.chain[2].seal, arc::status::pass);
            EXPECT_EQ(str(r3.chain[2].domain), "relay.example.com");
            EXPECT_EQ(r3.oldest_pass, 0u);
            for (auto& hop : r3.chain) {
                EXPECT_TRUE(hop.signature_valid);
            }
        }
    }
}

// A mailing list changes the subject and adds a footer after the first hop
// sealed: the chain still passes (the newest AMS covers what it sent), the
// first hop's AMS no longer verifies, oldest_pass names the second
TEST(MailArc, ModifiedByALaterHop) {
    auto a = rsa_sealer();
    auto b = ed_sealer();
    Zone z{a, b};
    std::string m1 = seal(plain_message, a, arc::status::none);
    std::string changed = replace(m1, "Subject: Lunch", "Subject: [list] Lunch") + "-- \r\nThe list\r\n";
    std::string m2 = seal(changed, b, arc::status::pass, "mx.forward.example.net");
    auto r = verify_with(z.b, m2);
    EXPECT_EQ(r.status, arc::status::pass) << str(r.reason);
    EXPECT_EQ(r.oldest_pass, 2u);
    ASSERT_EQ(r.chain.size(), 2u);
    EXPECT_FALSE(r.chain[0].signature_valid);
    EXPECT_TRUE(r.chain[1].signature_valid);
}

TEST(MailArc, TamperingFails) {
    auto a = rsa_sealer();
    auto b = ed_sealer();
    Zone z{a, b};
    std::string m1 = seal(plain_message, a, arc::status::none);
    std::string m2 = seal(m1, b, arc::status::pass, "mx.forward.example.net");
    ASSERT_EQ(verify_with(z.b, m2).status, arc::status::pass);
    // the body changed after the newest seal: its AMS fails
    auto body = verify_with(z.b, replace(m2, "noon", "one"));
    EXPECT_EQ(body.status, arc::status::fail);
    EXPECT_EQ(str(body.reason), "body hash did not verify");
    // a field the newest AMS signs
    auto subject = verify_with(z.b, replace(m2, "Subject: Lunch", "Subject: Dinner"));
    EXPECT_EQ(subject.status, arc::status::fail);
    EXPECT_EQ(str(subject.reason), "message signature did not verify");
    // the first hop's results changed: its seal and the newest one fail
    auto aar = verify_with(z.b, replace(m2, "i=1; mx.lists.example.org; spf=pass", "i=1; mx.lists.example.org; spf=fail"));
    EXPECT_EQ(aar.status, arc::status::fail);
    EXPECT_NE(str(aar.reason).find("seal"), std::string::npos) << str(aar.reason);
    // a seal's cv changed
    auto cv = verify_with(z.b, replace(m2, "cv=pass;", "cv=none;"));
    EXPECT_EQ(cv.status, arc::status::fail);
    // the newest cv=fail ends the chain at once
    std::string failed = seal(m1, b, arc::status::fail, "mx.forward.example.net");
    auto f = verify_with(z.b, failed);
    EXPECT_EQ(f.status, arc::status::fail);
    EXPECT_EQ(str(f.reason), "the newest seal says cv=fail");
    // a key that is not there
    Zone only_a{a};
    auto nokey = verify_with(only_a.b, m2);
    EXPECT_EQ(nokey.status, arc::status::fail);
}

TEST(MailArc, StructuralFailures) {
    auto a = rsa_sealer();
    auto b = ed_sealer();
    Zone z{a, b};
    std::string m1 = seal(plain_message, a, arc::status::none);
    std::string m2 = seal(m1, b, arc::status::pass, "mx.forward.example.net");
    // an instance's field missing
    for (const char* prefix : {"ARC-Seal: i=1", "ARC-Message-Signature: i=1", "ARC-Authentication-Results: i=1"}) {
        std::string f = field(m2, prefix);
        ASSERT_FALSE(f.empty()) << prefix;
        auto r = verify_with(z.b, without(m2, f));
        EXPECT_EQ(r.status, arc::status::fail) << prefix;
        EXPECT_EQ(str(r.reason), "an instance without its three ARC fields") << prefix;
    }
    // a field given twice in one instance
    std::string aar = field(m2, "ARC-Authentication-Results: i=2");
    auto twice = verify_with(z.b, aar + m2);
    EXPECT_EQ(twice.status, arc::status::fail);
    EXPECT_EQ(str(twice.reason), "an ARC field given twice in one instance");
    // an instance past 50, one without a valid i=
    auto past = verify_with(z.b, "ARC-Authentication-Results: i=51; x; none\r\n" + m2);
    EXPECT_EQ(past.status, arc::status::fail);
    auto zero = verify_with(z.b, "ARC-Authentication-Results: i=0; x; none\r\n" + m2);
    EXPECT_EQ(zero.status, arc::status::fail);
    // a gap: instance 3 alone over 1 and 2 missing a set
    std::string gap = replace(replace(replace(m2, "ARC-Seal: i=2", "ARC-Seal: i=3"), "ARC-Message-Signature: i=2", "ARC-Message-Signature: i=3"),
                              "ARC-Authentication-Results: i=2", "ARC-Authentication-Results: i=3");
    auto g = verify_with(z.b, gap);
    EXPECT_EQ(g.status, arc::status::fail);
    // a seal with an h= tag
    auto h = verify_with(z.b, replace(m2, "ARC-Seal: i=2;", "ARC-Seal: i=2; h=from;"));
    EXPECT_EQ(h.status, arc::status::fail);
}

TEST(MailArc, SealRefusals) {
    auto a = rsa_sealer();
    // no From, no head
    auto nofrom = arc::seal(sgcl::string("Subject: x\r\n\r\nbody\r\n"), a, results("mx"), arc::status::none);
    ASSERT_FALSE(nofrom);
    EXPECT_EQ(nofrom.error().code(), net::errc::malformed_message);
    auto nohead = arc::seal(sgcl::string(""), a, results("mx"), arc::status::none);
    ASSERT_FALSE(nohead);
    // a chain sealed with cv=none over sets there are
    std::string m1 = seal(plain_message, a, arc::status::none);
    auto none = arc::seal(sgcl::string(m1), a, results("mx"), arc::status::none);
    ASSERT_FALSE(none);
    EXPECT_EQ(none.error().code(), net::errc::malformed_message);
    // a message without sets is sealed cv=none whatever the chain says
    std::string first = seal(plain_message, a, arc::status::pass);
    EXPECT_NE(first.find("cv=none;"), std::string::npos);
    // fifty sets: no fifty-first
    std::string m = plain_message;
    for (int i = 0; i < 50; ++i) {
        m = seal(m, a, i == 0 ? arc::status::none : arc::status::pass);
        if (m.empty()) {
            break;
        }
    }
    auto past = arc::seal(sgcl::string(m), a, results("mx"), arc::status::pass);
    ASSERT_FALSE(past);
    EXPECT_EQ(past.error().code(), net::errc::malformed_message);
    // ARC fields in h= are never signed; From always is
    arc::seal_options o;
    o.headers = {sgcl::string("subject"), sgcl::string("ARC-Seal"), sgcl::string("arc-authentication-results")};
    std::string signed_fields = seal(plain_message, a, arc::status::none, "mx", o);
    std::string ams = field(signed_fields, "ARC-Message-Signature:");
    std::string unfolded;
    for (char ch : ams) {
        if (ch != '\r' && ch != '\n' && ch != '\t') {
            unfolded += ch;
        }
    }
    EXPECT_NE(unfolded.find("h=from:from:subject:subject;"), std::string::npos) << unfolded;
    EXPECT_EQ(unfolded.find("arc-"), std::string::npos);
    // a bare LF message is taken as CRLF
    std::string lf = plain_message;
    for (size_t at = lf.find("\r\n"); at != std::string::npos; at = lf.find("\r\n", at)) {
        lf.erase(at, 1);
    }
    Zone z{a};
    auto r = verify_with(z.b, seal(lf, a, arc::status::none));
    EXPECT_EQ(r.status, arc::status::pass) << str(r.reason);
}

TEST(MailArc, ExpiredMessageSignature) {
    auto a = rsa_sealer();
    Zone z{a};
    std::string m = seal(plain_message, a, arc::status::none);
    // an x= added to the AMS: past it the AMS is expired (and its signature broken by the edit anyway)
    std::string x = replace(m, "ARC-Message-Signature: i=1;", "ARC-Message-Signature: i=1; x=1;");
    auto r = verify_with(z.b, x);
    EXPECT_EQ(r.status, arc::status::fail);
    EXPECT_EQ(str(r.reason), "message signature expired");
}

// Our seals are what an ARC verifier written apart (Python, OpenSSL's
// signatures) accepts: every seal over its sets, the newest AMS
TEST(MailArc, IndependentVerifierAcceptsOurSeals) {
    const char* openssl = "/opt/homebrew/opt/openssl@3/bin/openssl";
    if (!have("python3") || !std::filesystem::exists(openssl)) {
        GTEST_SKIP() << "no python3 or OpenSSL 3";
    }
    auto dir = temp_dir("arc");
    std::string script = (source_root() / "tests/net/mail/python/arc_verify.py").string();
    auto a = rsa_sealer();
    auto b = ed_sealer();
    auto keys = dir / "keys.txt";
    write_file(keys, str(a.record_name()) + "\t" + str(a.record()) + "\n" + str(b.record_name()) + "\t" + str(b.record()) + "\n");
    int n = 0;
    for (auto h : {dkim::canonicalization::simple, dkim::canonicalization::relaxed}) {
        for (auto bd : {dkim::canonicalization::simple, dkim::canonicalization::relaxed}) {
            arc::seal_options o;
            o.header = h;
            o.body = bd;
            std::string m = seal(seal(std::string(plain_message) + "Trailing  spaces \t \r\n\r\n", a, arc::status::none, "mx.a", o), b, arc::status::pass, "mx.b", o);
            auto msg = dir / ("m" + std::to_string(n++) + ".eml");
            write_file(msg, m);
            int status = 0;
            EXPECT_EQ(run_command("python3 " + script + " " + openssl + " " + msg.string() + " " + keys.string() + " 2>&1", &status), "pass\n") << m;
            write_file(msg, replace(m, "Lunch", "Brunch"));
            EXPECT_NE(run_command("python3 " + script + " " + openssl + " " + msg.string() + " " + keys.string() + " 2>&1", &status), "pass\n");
        }
    }
    std::filesystem::remove_all(dir);
}

TEST(MailArc, CheckSenderReportsTheChain) {
    auto a = rsa_sealer();
    Zone z{a};
    Server srv(z.b);
    ASSERT_TRUE(srv.ok());
    std::string m = seal(plain_message, a, arc::status::none);
    smtp::envelope e;
    e.from = "alice@example.com";
    e.helo = "mx.lists.example.org";
    e.client = net::endpoint(*net::ip_address::parse("192.0.2.1"), 25);
    smtp::sender_checks o;
    o.dns = srv.options();
    o.spf = false;
    o.dmarc = false;
    auto v = smtp::check_sender(sgcl::string(m), e, o);
    ASSERT_TRUE(v.arc);
    EXPECT_EQ(v.arc->status, arc::status::pass) << str(v.arc->reason);
    std::string ar = str(v.results("mx.example.net").to_string());
    EXPECT_NE(ar.find("arc=pass"), std::string::npos) << ar;
    // a message without a chain says nothing of ARC
    auto plain = smtp::check_sender(sgcl::string(plain_message), e, o);
    ASSERT_TRUE(plain.arc);
    EXPECT_EQ(plain.arc->status, arc::status::none);
    EXPECT_EQ(str(plain.results("mx.example.net").to_string()).find("arc="), std::string::npos);
    // turned off
    o.arc = false;
    EXPECT_FALSE(smtp::check_sender(sgcl::string(m), e, o).arc);
}

TEST(MailArc, AsyncVerify) {
    auto a = rsa_sealer();
    Zone z{a};
    Server srv(z.b);
    ASSERT_TRUE(srv.ok());
    std::string m = seal(plain_message, a, arc::status::none);
    arc::verify_options o;
    o.dns = srv.options();
    auto r = arc::async_verify(sgcl::string(m), o).wait();
    EXPECT_EQ(r.status, arc::status::pass) << str(r.reason);
}

// The message signature has DKIM's semantics: From among the fields it
// signs (RFC 8617 §4.1.2, RFC 6376 §5.4), refused before its key is asked
// (the audit's net-dns 12)
TEST(MailArc, AMessageSignatureMustSignFrom) {
    auto a = rsa_sealer();
    Zone z{a};
    std::string m = seal(plain_message, a, arc::status::none);
    std::string ams = field(m, "ARC-Message-Signature: i=1");
    ASSERT_FALSE(ams.empty());
    size_t h = ams.find("h=");
    ASSERT_NE(h, std::string::npos);
    std::string changed = ams;
    changed.replace(h, ams.find(';', h) - h, "h=subject:to");
    Server srv(z.b);
    ASSERT_TRUE(srv.ok());
    arc::verify_options o;
    o.dns = srv.options();
    auto r = arc::verify(sgcl::string(replace(m, ams, changed)), o);
    EXPECT_EQ(r.status, arc::status::fail);
    EXPECT_EQ(str(r.reason), "From field not signed");
    EXPECT_TRUE(srv.b.queries().empty());   // refused before any key was asked
    // From named in another case: signed
    std::string upper = ams;
    size_t f = upper.find("from", h);
    ASSERT_NE(f, std::string::npos);
    upper.replace(f, 4, "FROM");
    auto u = verify_with(z.b, replace(m, ams, upper));
    EXPECT_EQ(u.status, arc::status::fail);   // the signature covers h= as written: changed, it no longer verifies
    EXPECT_NE(str(u.reason), "From field not signed");
}

// A chain of one sealer: its key asked once, whatever the number of seals
// and message signatures naming it (it was asked for each, twice per set)
TEST(MailArc, EachKeyIsAskedOnce) {
    auto a = rsa_sealer();
    Zone z{a};
    std::string m = plain_message;
    for (int i = 0; i < 3; ++i) {
        m = seal(m, a, i == 0 ? arc::status::none : arc::status::pass, "mx.lists.example.org");
    }
    Server srv(z.b);
    ASSERT_TRUE(srv.ok());
    arc::verify_options o;
    o.dns = srv.options();
    auto r = arc::verify(sgcl::string(m), o);
    EXPECT_EQ(r.status, arc::status::pass) << str(r.reason);
    EXPECT_EQ(r.oldest_pass, 0u);
    ASSERT_EQ(r.chain.size(), 3u);
    for (auto& hop : r.chain) {
        EXPECT_TRUE(hop.signature_valid);
    }
    EXPECT_EQ(srv.b.queries().size(), 1u);
}

// The verification's time bounds its key lookups together (the audit's
// net-dns 7): a chain of five sealers whose keys come slowly fails once the
// timeout passes, instead of waiting for every one of them
TEST(MailArc, TheTimeoutBoundsTheVerification) {
    Behaviour b;
    std::string m = plain_message;
    for (int i = 0; i < 5; ++i) {
        std::string selector = "arc-slow" + std::to_string(i);
        auto s = rsa_sealer("lists.example.org", selector.c_str());
        b.zone.push_back(txt_rr(str(s.record_name()) + ".", str(s.record())));
        m = seal(m, s, i == 0 ? arc::status::none : arc::status::pass);
    }
    b.delay = std::chrono::milliseconds(600);   // each key answered 0.6 s late: five of them 3 s
    Server srv(b);
    ASSERT_TRUE(srv.ok());
    arc::verify_options o;
    o.dns = srv.options(std::chrono::milliseconds(1500));
    o.timeout = 1s;
    auto t0 = std::chrono::steady_clock::now();
    auto r = arc::verify(sgcl::string(m), o);
    auto took = std::chrono::steady_clock::now() - t0;
    EXPECT_EQ(r.status, arc::status::fail);
    EXPECT_NE(str(r.reason).find("timeout"), std::string::npos) << str(r.reason);
    // the timeout ends the walk, not the five keys: the keys are asked one
    // after another and each answer comes 0.6 s after its query, so within
    // the 1 s at most two are asked, however slow the machine; a walk that
    // waits for every key asks all five (counted, not timed: RULES,
    // tests under load)
    EXPECT_LE(srv.b.queries().size(), 2u);
    EXPECT_LT(took, 30s);   // a net, not a measure
    // no timeout: every key, each once
    o.timeout = {};
    size_t before = srv.b.queries().size();
    auto all = arc::verify(sgcl::string(m), o);
    EXPECT_EQ(all.status, arc::status::pass) << str(all.reason);
    EXPECT_EQ(srv.b.queries().size() - before, 5u);
}

// A key under .local is not asked of the link by multicast DNS (the
// sealers' names are theirs, and anyone on the link could answer), nor of
// a unicast server: the chain fails at once (the audit's net-dns 9)
TEST(MailArc, AKeyUnderLocalIsNotAskedOfTheLink) {
    auto a = rsa_sealer("lists.local", "arc1");
    Zone z{a};
    std::string m = seal(plain_message, a, arc::status::none, "mx.lists.local");
    Server srv(z.b);
    ASSERT_TRUE(srv.ok());
    arc::verify_options o;
    // a multicast lookup would wait the options' 60 s (the verification's
    // time longer still): the net of 30 s below stands between that wait and
    // an answer at once on any machine (RULES, tests under load)
    o.dns = srv.options(60000ms);
    o.timeout = 120s;
    auto t0 = std::chrono::steady_clock::now();
    auto r = arc::verify(sgcl::string(m), o);
    EXPECT_EQ(r.status, arc::status::fail);
    EXPECT_FALSE(str(r.reason).empty());
    EXPECT_LT(std::chrono::steady_clock::now() - t0, 30s);   // a net, not a measure
    EXPECT_TRUE(srv.b.queries().empty());
}
