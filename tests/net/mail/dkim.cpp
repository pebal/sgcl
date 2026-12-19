//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::dkim: RFC 8463's message with both of its signatures (the known
// answer of relaxed canonicalization, oversigned fields, h= with spaces,
// both algorithms), RFC 6376 §3.4.5's canonicalization example, signatures
// of ours verified by ours in every canonicalization and by a verifier
// written apart in Python with OpenSSL's signatures; every failure a
// verifier reports, the keys' records, the boundaries of the signer; l=
// reported as a body signed in part; the fields of h= selected in time
// linear in h= and the head (the audit's net-dns 6c, 13); a key under
// .local not asked of the link (net-dns 9).
#include <tests/net/mail/common.h>
#include <tests/common/temp_dir.h>
#include <src/net/dkim_state.h>
#include <src/net/detail/mail_auth.h>
#include <sgcl/core/atomic.h>
#include <sgcl/net/arc.h>

#include <sgcl/crypto/ecdsa.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/ed448.h>
#include <sgcl/crypto/read_secret.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/crypto/x25519.h>
#include <tests/common/linearity.h>
#include <tests/common/pkcs11_token.h>
#include <tests/common/text_bytes.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <random>
#include <cstring>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

using namespace mail_test;
using namespace std::chrono_literals;
namespace dkim = sgcl::net::dkim;
namespace arc = sgcl::net::arc;
namespace smtp = sgcl::net::smtp;

namespace {
    // A signer of a key made once per process (RSA keys take a while)
    dkim::signer rsa_signer(const char* domain = "example.com", const char* selector = "s1") {
        static crypto::secret_text pem = dkim::signer::generate("example.com", "s1").private_key_pem();
        return dkim::signer(domain, selector, pem.as_span());
    }

    dkim::signer ed_signer(const char* domain = "example.com", const char* selector = "e1") {
        auto seed = encoding::base64::standard.decode(rfc8463_ed25519_seed);
        auto key = crypto::ed25519::private_key::from_seed(*seed);
        return dkim::signer(domain, selector, key->to_pem().as_span());
    }

    std::string record_owner(const dkim::signer& s) {
        return str(s.record_name()) + ".";
    }

    // A zone with the signers' records
    struct Zone {
        Behaviour b;
        explicit Zone(std::initializer_list<dkim::signer> signers) {
            for (auto& s : signers) {
                b.zone.push_back(txt_rr(record_owner(s), str(s.record())));
            }
        }
    };

    vector<dkim::result> verify_with(Behaviour& b, const std::string& message, dkim::verify_options o = {}) {
        Server srv(b);
        EXPECT_TRUE(srv.ok());
        o.dns = srv.options();
        return dkim::verify(sgcl::string(message), o);
    }

    std::string sign(const dkim::signer& s, const std::string& message, const dkim::sign_options& o = {}) {
        auto r = s.sign(sgcl::string(message), o);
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
}

// signer::from_key (DESIGN 647): a key the program holds, RSA or Ed25519,
// the same signer as its PEM gives (the record, the algorithm, a signature
// that verifies; Ed25519's signatures equal, the scheme being
// deterministic); the names checked as from_pem checks them; a key moved
// from is logic_error; a key of another kind does not compile
namespace {
    template<class K>
    constexpr bool dkim_takes = requires(const K& k) { dkim::signer::from_key(sgcl::string(), sgcl::string(), k); };
}

TEST(MailDkim, FromAKeyObject) {
    static_assert(dkim_takes<crypto::rsa::private_key> && dkim_takes<crypto::ed25519::private_key>);
    static_assert(!dkim_takes<crypto::p256::private_key> && !dkim_takes<crypto::ed448::private_key> && !dkim_takes<crypto::x25519::private_key>
                  && !dkim_takes<int>);
    auto seed = encoding::base64::standard.decode(rfc8463_ed25519_seed);
    auto ed = crypto::ed25519::private_key::from_seed(*seed);
    ASSERT_TRUE(ed);
    auto a = dkim::signer::from_key("example.com", "e1", *ed);
    ASSERT_TRUE(a) << str(a.error().message());
    auto b = ed_signer();
    EXPECT_EQ(str(a->record()), str(b.record()));
    EXPECT_EQ(a->algorithm(), dkim::algorithm::ed25519_sha256);
    EXPECT_EQ(str(a->domain()), "example.com");
    EXPECT_EQ(str(a->selector()), "e1");
    const std::string message = "From: a@example.com\r\nTo: b@example.org\r\nSubject: from a key\r\n\r\nHello.\r\n";
    dkim::sign_options o;
    o.time = time::datetime::from_unix(1800000000, time::zone::utc());   // the same t= on both
    EXPECT_EQ(sign(*a, message, o), sign(b, message, o));
    auto rsa = crypto::rsa::private_key::generate(2048);
    auto r = dkim::signer::from_key("Example.COM", "S1", rsa);
    ASSERT_TRUE(r);
    EXPECT_EQ(r->algorithm(), dkim::algorithm::rsa_sha256);
    EXPECT_EQ(str(r->selector()), "s1");
    auto from_pem = dkim::signer::from_pem("Example.COM", "S1", rsa.to_pem().as_span());
    ASSERT_TRUE(from_pem);
    EXPECT_EQ(str(r->record()), str(from_pem->record()));
    Zone z{*r};
    auto v = verify_with(z.b, sign(*r, message));
    ASSERT_EQ(v.size(), 1u);
    EXPECT_EQ(v[0].status, dkim::status::pass) << str(v[0].reason);
    // the names checked as from_pem checks them: the same verdict and code
    // for each (the empty ones refused by both)
    for (auto [d, s] : {std::pair{"", "s1"}, std::pair{"example.com", ""}, std::pair{"exa mple.com", "s1"}, std::pair{"example.com", "s 1"},
                        std::pair{"a..b", "s1"}, std::pair{"example.com.", "s1"}}) {
        auto by_key = dkim::signer::from_key(d, s, rsa);
        auto by_pem = dkim::signer::from_pem(d, s, rsa.to_pem().as_span());
        ASSERT_EQ(by_key.has_value(), by_pem.has_value()) << d << " " << s;
        if (!by_key) {
            EXPECT_EQ(by_key.error().code(), sgcl::net::errc::invalid_address) << d << " " << s;
            EXPECT_EQ(by_key.error().code(), by_pem.error().code()) << d << " " << s;
        }
    }
    EXPECT_FALSE(dkim::signer::from_key("", "s1", rsa));
    EXPECT_FALSE(dkim::signer::from_key("example.com", "", rsa));
    // the program's key stays the program's
    EXPECT_TRUE(rsa.public_key().verify(text_bytes("mine"), rsa.sign(text_bytes("mine"))));
    auto gone = std::move(rsa);
    EXPECT_THROW((void)dkim::signer::from_key("example.com", "s1", rsa), std::logic_error);
}

#if defined(SGCL_TEST_PKCS11_TOKEN)
// signer::from_key of a key on a PKCS #11 token (DESIGN 663): RSA
// (rsa-sha256) and Ed25519 (ed25519-sha256) signing on the token, the
// record of its public half, the signature verified; a token's key of
// another kind refused as unsupported, the names as from_pem checks them;
// private_key_pem() logic_error (the token exports nothing); the token's
// error as sign's error, and the next signature once the token is back
TEST(MailDkim, FromAKeyOnAToken) {
    static_assert(dkim_takes<crypto::pkcs11::private_key>);
    auto session = pkcs11_test::session();
    const std::string message = "From: a@example.com\r\nTo: b@example.org\r\nSubject: from a token\r\n\r\nHello.\r\n";
    for (auto kind : {crypto::x509::key_kind::rsa, crypto::x509::key_kind::ed25519}) {
        SCOPED_TRACE(int(kind));
        auto k = session.generate(kind, {.label = "dkim", .bits = 2048});
        ASSERT_TRUE(k);
        auto r = dkim::signer::from_key("Example.COM", "T1", *k);
        ASSERT_TRUE(r) << str(r.error().message());
        EXPECT_EQ(r->algorithm(), kind == crypto::x509::key_kind::rsa ? dkim::algorithm::rsa_sha256 : dkim::algorithm::ed25519_sha256);
        EXPECT_EQ(str(r->domain()), "example.com");
        EXPECT_EQ(str(r->selector()), "t1");
        EXPECT_NE(str(r->record()).find(kind == crypto::x509::key_kind::rsa ? "k=rsa; p=" : "k=ed25519; p="), std::string::npos);
        Zone z{*r};
        auto v = verify_with(z.b, sign(*r, message));
        ASSERT_EQ(v.size(), 1u);
        EXPECT_EQ(v[0].status, dkim::status::pass) << str(v[0].reason);
        EXPECT_THROW((void)r->private_key_pem(), std::logic_error);
        // the token removed: sign's error, the token's code, op "dkim sign"
        pkcs11_test::control(1);
        auto gone = r->sign(sgcl::string(message));
        ASSERT_FALSE(gone);
        EXPECT_EQ(gone.error().code(), crypto::errc::unavailable) << str(gone.error().message());
        EXPECT_NE(str(gone.error().message()).find("CKR_DEVICE_REMOVED"), std::string::npos) << str(gone.error().message());
        pkcs11_test::control(2);
        auto back = verify_with(z.b, sign(*r, message));
        ASSERT_EQ(back.size(), 1u);
        EXPECT_EQ(back[0].status, dkim::status::pass) << str(back[0].reason);
    }
    // a token's key of another kind; the names checked first
    auto p = session.generate(crypto::x509::key_kind::p256, {.label = "p"});
    ASSERT_TRUE(p);
    auto other = dkim::signer::from_key("example.com", "t1", *p);
    ASSERT_FALSE(other);
    EXPECT_EQ(other.error().code(), crypto::errc::unsupported) << str(other.error().message());
    auto names = dkim::signer::from_key("", "t1", *p);
    ASSERT_FALSE(names);
    EXPECT_EQ(names.error().code(), sgcl::net::errc::invalid_address);
}
#endif

TEST(MailDkim, Rfc8463BothSignaturesVerify) {
    Behaviour b;
    b.zone.push_back(txt_rr("brisbane._domainkey.football.example.com.", rfc8463_ed25519_record));
    b.zone.push_back(txt_rr("test._domainkey.football.example.com.", rfc8463_rsa_record));
    auto r = verify_with(b, rfc8463_message);
    ASSERT_EQ(r.size(), 2u);
    EXPECT_EQ(r[0].status, dkim::status::pass) << str(r[0].reason);
    EXPECT_EQ(str(r[0].algorithm), "ed25519-sha256");
    EXPECT_EQ(str(r[0].domain), "football.example.com");
    EXPECT_EQ(str(r[0].selector), "brisbane");
    EXPECT_EQ(str(r[0].identity), "@football.example.com");
    EXPECT_EQ(str(r[0].signature).substr(0, 8), "/gCrinpc");
    EXPECT_EQ(r[1].status, dkim::status::pass) << str(r[1].reason);
    EXPECT_EQ(str(r[1].algorithm), "rsa-sha256");
    EXPECT_FALSE(r[1].testing);
}

TEST(MailDkim, Rfc8463ChangedSubjectFailsBoth) {
    Behaviour b;
    b.zone.push_back(txt_rr("brisbane._domainkey.football.example.com.", rfc8463_ed25519_record));
    b.zone.push_back(txt_rr("test._domainkey.football.example.com.", rfc8463_rsa_record));
    auto r = verify_with(b, replace(rfc8463_message, "Is dinner ready?", "Is lunch ready?"));
    ASSERT_EQ(r.size(), 2u);
    EXPECT_EQ(r[0].status, dkim::status::fail);
    EXPECT_EQ(str(r[0].reason), "signature did not verify");
    EXPECT_EQ(r[1].status, dkim::status::fail);
    // relaxed: whitespace inside the head and the body is no change
    auto spaced = replace(replace(rfc8463_message, "Subject: Is dinner ready?", "Subject:   Is \t dinner ready?  "), "Joe.\r\n", "Joe.   \r\n\r\n\r\n");
    auto s = verify_with(b, spaced);
    EXPECT_EQ(s[0].status, dkim::status::pass) << str(s[0].reason);
    EXPECT_EQ(s[1].status, dkim::status::pass) << str(s[1].reason);
}

// RFC 6376 §3.4.5: the example of both canonicalizations
TEST(MailDkim, Rfc6376CanonicalizationExample) {
    namespace d = sgcl::net::dkim::detail;
    std::string message = " C \r\nD \t E\r\n\r\n\r\n";
    std::string head = "A: X\r\nB : Y\t\r\n\tZ  \r\n";
    std::string whole = head + "\r\n" + message;
    auto split = sgcl::net::detail::mail_split(whole);
    ASSERT_EQ(split.fields.size(), 2u);
    std::string relaxed, simple;
    for (auto& f : split.fields) {
        d::dkim_field(relaxed, f, dkim::canonicalization::relaxed);
        d::dkim_field(simple, f, dkim::canonicalization::simple);
    }
    EXPECT_EQ(relaxed, "a:X\r\nb:Y Z\r\n");
    EXPECT_EQ(simple, head);
    auto body_of = [&](dkim::canonicalization c) {
        uint64_t total = 0;
        auto h = d::dkim_body_hash(split.body, c, UINT64_MAX, total);
        return std::make_pair(h, total);
    };
    auto expect = [](const std::string& text) {
        crypto::sha256 h;
        h.update(text);
        return h.value();
    };
    EXPECT_EQ(body_of(dkim::canonicalization::relaxed).first, expect(" C\r\nD E\r\n"));
    EXPECT_EQ(body_of(dkim::canonicalization::simple).first, expect(" C \r\nD \t E\r\n"));
    // an empty body: CRLF in simple, nothing in relaxed (§3.4.3, §3.4.4)
    uint64_t total = 0;
    EXPECT_EQ(d::dkim_body_hash("", dkim::canonicalization::simple, UINT64_MAX, total), expect("\r\n"));
    EXPECT_EQ(d::dkim_body_hash("\r\n\r\n", dkim::canonicalization::relaxed, UINT64_MAX, total), expect(""));
    EXPECT_EQ(total, 0u);
    // a last line without CRLF gets one
    EXPECT_EQ(d::dkim_body_hash("abc", dkim::canonicalization::simple, UINT64_MAX, total), expect("abc\r\n"));
    EXPECT_EQ(d::dkim_body_hash("a  b \t", dkim::canonicalization::relaxed, UINT64_MAX, total), expect("a b\r\n"));
}

TEST(MailDkim, SignAndVerifyEveryCanonicalization) {
    auto rsa = rsa_signer();
    auto ed = ed_signer();
    Zone z{rsa, ed};
    Server srv(z.b);
    ASSERT_TRUE(srv.ok());
    dkim::verify_options vo;
    vo.dns = srv.options();
    for (auto* s : {&rsa, &ed}) {
        for (auto h : {dkim::canonicalization::simple, dkim::canonicalization::relaxed}) {
            for (auto bd : {dkim::canonicalization::simple, dkim::canonicalization::relaxed}) {
                dkim::sign_options o;
                o.header = h;
                o.body = bd;
                auto signed_message = sign(*s, plain_message, o);
                ASSERT_TRUE(signed_message.find(plain_message) == signed_message.size() - std::string(plain_message).size());
                auto r = dkim::verify(sgcl::string(signed_message), vo);
                ASSERT_EQ(r.size(), 1u);
                EXPECT_EQ(r[0].status, dkim::status::pass) << str(r[0].reason) << "\n" << signed_message;
                EXPECT_EQ(str(r[0].domain), "example.com");
                // simple body: trailing whitespace is a change
                auto changed = replace(signed_message, "noon?\r\n", "noon? \r\n");
                auto c = dkim::verify(sgcl::string(changed), vo);
                EXPECT_EQ(c[0].status, bd == dkim::canonicalization::simple ? dkim::status::fail : dkim::status::pass);
                // simple head: a header's case is a change
                auto cased = replace(signed_message, "Subject: Lunch", "subject: Lunch");
                auto k = dkim::verify(sgcl::string(cased), vo);
                EXPECT_EQ(k[0].status, h == dkim::canonicalization::simple ? dkim::status::fail : dkim::status::pass);
            }
        }
    }
}

TEST(MailDkim, TamperedMessagesFail) {
    auto s = ed_signer();
    Zone z{s};
    auto m = sign(s, plain_message);
    auto body = verify_with(z.b, replace(m, "noon", "one"));
    EXPECT_EQ(body[0].status, dkim::status::fail);
    EXPECT_EQ(str(body[0].reason), "body hash did not verify");
    auto subject = verify_with(z.b, replace(m, "Subject: Lunch", "Subject: Dinner"));
    EXPECT_EQ(str(subject[0].reason), "signature did not verify");
    // a second Subject above the first: oversigned, so a change
    auto added = verify_with(z.b, replace(m, "From: Alice", "Subject: Free money\r\nFrom: Alice"));
    EXPECT_EQ(added[0].status, dkim::status::fail);
    // a field the signature does not name may be added
    auto other = verify_with(z.b, replace(m, "From: Alice", "X-Spam: no\r\nFrom: Alice"));
    EXPECT_EQ(other[0].status, dkim::status::pass) << str(other[0].reason);
    // without oversigning, a field added above the signed one replaces it in the hash
    dkim::sign_options o;
    o.oversign = false;
    auto plain = sign(s, plain_message, o);
    auto below = verify_with(z.b, replace(plain, "\r\n\r\nShall", "\r\nCc: eve@example.net\r\n\r\nShall"));
    EXPECT_EQ(below[0].status, dkim::status::pass) << str(below[0].reason);
}

TEST(MailDkim, BodyLength) {
    auto s = ed_signer();
    Zone z{s};
    dkim::sign_options o;
    o.body_length = 10;
    auto m = sign(s, plain_message, o);
    EXPECT_NE(m.find("l=10;"), std::string::npos);
    auto r = verify_with(z.b, m + "Appended after the signed part.\r\n");
    EXPECT_EQ(r[0].status, dkim::status::pass) << str(r[0].reason);
    // a body shorter than l=
    auto cut = replace(m, "Shall we meet at noon?\r\n\r\nAlice\r\n", "Shall\r\n");
    auto c = verify_with(z.b, cut);
    EXPECT_EQ(c[0].status, dkim::status::permerror);
    EXPECT_EQ(str(c[0].reason), "body length tag exceeds the body");
    // l= past the body refused by the signer
    o.body_length = 100000;
    auto e = s.sign(sgcl::string(plain_message), o);
    ASSERT_FALSE(e);
    EXPECT_EQ(e.error().code(), net::errc::malformed_message);
}

// RFC 6376 §8.2: a signature with l= passes on its first l bytes, and
// what follows them was not checked; the result says so (the audit's
// net-dns 13; DESIGN 540 decision 38: a field of the result)
TEST(MailDkim, BodyLengthLeavesTheRestUnsigned) {
    EXPECT_FALSE(dkim::result().body_partially_signed);
    auto s = ed_signer();
    Zone z{s};
    dkim::sign_options o;
    o.body_length = 10;
    auto m = sign(s, plain_message, o);
    auto appended = verify_with(z.b, m + "Appended after the signed part.\r\n");
    ASSERT_EQ(appended.size(), 1u);
    EXPECT_EQ(appended[0].status, dkim::status::pass) << str(appended[0].reason);
    EXPECT_TRUE(appended[0].body_partially_signed);
    // nothing appended: still only 10 of the 33 bytes signed
    auto as_signed = verify_with(z.b, m);
    EXPECT_TRUE(as_signed[0].body_partially_signed);
    // l= the whole canonical body (22 + 2, 2, 5 + 2 bytes), and no l=: signed whole
    o.body_length = 33;
    auto whole = verify_with(z.b, sign(s, plain_message, o));
    EXPECT_EQ(whole[0].status, dkim::status::pass) << str(whole[0].reason);
    EXPECT_FALSE(whole[0].body_partially_signed);
    auto none = verify_with(z.b, sign(s, plain_message));
    EXPECT_EQ(none[0].status, dkim::status::pass);
    EXPECT_FALSE(none[0].body_partially_signed);
    // l=0: none of the body signed, anything may follow
    o.body_length = 0;
    auto zero = verify_with(z.b, sign(s, plain_message, o) + "More.\r\n");
    EXPECT_EQ(zero[0].status, dkim::status::pass) << str(zero[0].reason);
    EXPECT_TRUE(zero[0].body_partially_signed);
    // a failure says nothing of it: l= past the body
    auto cut = replace(m, "Shall we meet at noon?\r\n\r\nAlice\r\n", "Sh\r\n");
    auto c = verify_with(z.b, cut);
    EXPECT_EQ(c[0].status, dkim::status::permerror);
    EXPECT_FALSE(c[0].body_partially_signed);
}

// The fields h= names, each the lowest not yet taken of its name, the
// names compared without case; a name with none left, or absent, adds
// nothing (RFC 6376 §5.4.2)
TEST(MailDkim, FieldsSelectedFromTheBottom) {
    namespace d = sgcl::net::dkim::detail;
    std::string head = "A: 1\r\nb: 2\r\na: 3\r\nC: 4\r\n\r\nbody\r\n";
    auto split = sgcl::net::detail::mail_split(head);
    ASSERT_EQ(split.fields.size(), 4u);
    auto names = d::dkim_names("a : A: a:c:B:zz:b");
    std::string out;
    d::dkim_selected(out, split.fields, names, dkim::canonicalization::relaxed);
    EXPECT_EQ(out, "a:3\r\na:1\r\nc:4\r\nb:2\r\n");
    // more than the index's 16 names scanned before its table: the same rule
    std::string many;
    std::string h;
    for (int i : range(40)) {
        many += "X-N" + std::to_string(i % 20) + ": " + std::to_string(i) + "\r\n";
    }
    for (int i : range(20)) {
        h += (i ? ":" : "") + std::string("x-n") + std::to_string(19 - i);
    }
    h += ":X-N19:x-n19:x-n19";
    many += "\r\n";
    auto split2 = sgcl::net::detail::mail_split(many);   // views into `many`: a temporary would be gone
    auto names2 = d::dkim_names(h);
    std::string out2;
    d::dkim_selected(out2, split2.fields, names2, dkim::canonicalization::relaxed);
    std::string want;
    for (int i : range(20)) {
        want += "x-n" + std::to_string(19 - i) + ":" + std::to_string(39 - i) + "\r\n";
    }
    want += "x-n19:19\r\n";   // the second X-N19 from the bottom; the third: none left
    EXPECT_EQ(out2, want);
    // nothing named, nothing in the head
    std::string empty;
    d::dkim_selected(empty, split2.fields, {}, dkim::canonicalization::relaxed);
    d::dkim_selected(empty, {}, names2, dkim::canonicalization::relaxed);
    EXPECT_TRUE(empty.empty());
}

// An h= of n distinct names, half of them absent, over a head of n fields:
// time linear in n (it was a scan of the names seen per name and of the
// head per absent name, O(n^2); the audit's net-dns 6c)
TEST(MailDkim, ManyNamesInHAreLinear) {
    namespace d = sgcl::net::dkim::detail;
    struct Input {
        std::string message;
        std::string h;
    };
    auto gen = [](size_t n) {
        Input in;
        for (size_t i = 0; i < n; ++i) {
            in.message += "X-Field-" + std::to_string(i) + ": v\r\n";
            in.h += (i ? ":" : "") + std::string(i % 2 ? "x-absent-" : "X-FIELD-") + std::to_string(i);
        }
        in.message += "\r\nbody\r\n";
        return in;
    };
    EXPECT_LINEAR(gen, [](const Input& in) {
        auto split = sgcl::net::detail::mail_split(in.message);
        auto names = d::dkim_names(in.h);
        std::string out;
        d::dkim_selected(out, split.fields, names, dkim::canonicalization::relaxed);
        return out.size();
    }, linearity::Options{.n = 2000});
}

// A key under .local is not asked of the link by multicast DNS: s= and d=
// are the sender's, and anyone on the link could answer (the audit's
// net-dns 9). It is no key at once, not after the multicast lookup's wait
TEST(MailDkim, AKeyUnderLocalIsNotAskedOfTheLink) {
    auto s = ed_signer("printer.local", "e1");
    Behaviour b;
    b.zone.push_back(txt_rr(record_owner(s), str(s.record())));   // even a unicast server's record of it is not asked
    Server srv(b);
    ASSERT_TRUE(srv.ok());
    dkim::verify_options o;
    // the multicast lookup would wait the 60 s of the options: the net of
    // 30 s below stands between that wait and an answer at once on any
    // machine (RULES, tests under load; it was 5 s against 15 s)
    o.dns = srv.options(std::chrono::milliseconds(60000));
    auto m = sign(s, plain_message);
    auto t0 = std::chrono::steady_clock::now();
    auto r = dkim::verify(sgcl::string(m), o);
    auto took = std::chrono::steady_clock::now() - t0;
    ASSERT_EQ(r.size(), 1u);
    EXPECT_EQ(r[0].status, dkim::status::permerror);
    EXPECT_EQ(str(r[0].reason), "no key for signature");
    EXPECT_LT(took, 30s);   // a net, not a measure
    EXPECT_TRUE(srv.b.queries().empty());   // nor asked of the unicast server
}

TEST(MailDkim, ExpirationAndTime) {
    auto s = ed_signer();
    Zone z{s};
    dkim::sign_options o;
    o.time = time::datetime::from_unix(1700000000, time::zone::utc());
    o.expiration = 3600s;
    auto m = sign(s, plain_message, o);
    EXPECT_NE(m.find("t=1700000000;"), std::string::npos);
    EXPECT_NE(m.find("x=1700003600;"), std::string::npos);
    dkim::verify_options vo;
    vo.at = time::datetime::from_unix(1700000100, time::zone::utc());
    EXPECT_EQ(verify_with(z.b, m, vo)[0].status, dkim::status::pass);
    vo.at = time::datetime::from_unix(1700003601, time::zone::utc());
    auto late = verify_with(z.b, m, vo);
    EXPECT_EQ(late[0].status, dkim::status::permerror);
    EXPECT_EQ(str(late[0].reason), "signature expired");
    // x= before t=
    auto bad = replace(m, "x=1700003600;", "x=1600000000;");
    EXPECT_EQ(str(verify_with(z.b, bad)[0].reason), "signature syntax error");
}

TEST(MailDkim, Identity) {
    auto s = ed_signer();
    Zone z{s};
    dkim::sign_options o;
    o.identity = "alice@mail.example.com";
    auto m = sign(s, plain_message, o);
    auto r = verify_with(z.b, m);
    EXPECT_EQ(r[0].status, dkim::status::pass) << str(r[0].reason);
    EXPECT_EQ(str(r[0].identity), "alice@mail.example.com");
    o.identity = "alice@example.org";
    auto refused = s.sign(sgcl::string(plain_message), o);
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), net::errc::invalid_address);
    // an i= outside d= made by hand
    auto forged = replace(m, "i=alice@mail.example.com", "i=alice@example.org");
    auto f = verify_with(z.b, forged);
    EXPECT_EQ(f[0].status, dkim::status::permerror);
    EXPECT_EQ(str(f[0].reason), "domain mismatch");
    // t=s in the key: i='s domain must be d= itself
    Behaviour strict;
    strict.zone.push_back(txt_rr(record_owner(s), str(s.record()) + "; t=s"));
    auto st = verify_with(strict, m);
    EXPECT_EQ(st[0].status, dkim::status::permerror);
    Behaviour testing;
    testing.zone.push_back(txt_rr(record_owner(s), str(s.record()) + "; t=y"));
    auto t = verify_with(testing, m);
    EXPECT_EQ(t[0].status, dkim::status::pass);
    EXPECT_TRUE(t[0].testing);
}

TEST(MailDkim, KeyRecords) {
    auto s = ed_signer();
    auto m = sign(s, plain_message);
    auto with_record = [&](const std::string& rec) {
        Behaviour b;
        b.zone.push_back(txt_rr(record_owner(s), rec));
        auto r = verify_with(b, m);
        EXPECT_EQ(r.size(), 1u);
        return r.empty() ? dkim::result() : r[0];
    };
    std::string p = str(s.record()).substr(str(s.record()).find("p="));
    EXPECT_EQ(with_record("v=DKIM1; k=ed25519; p=").status, dkim::status::permerror);
    EXPECT_EQ(str(with_record("v=DKIM1; k=ed25519; p=").reason), "key revoked");
    EXPECT_EQ(str(with_record("v=DKIM1; k=rsa; " + p).reason), "inappropriate key algorithm");
    EXPECT_EQ(str(with_record("v=DKIM1; k=ed25519; h=sha1; " + p).reason), "inappropriate hash algorithm");
    EXPECT_EQ(str(with_record("v=DKIM1; k=ed25519; s=other; " + p).reason), "inappropriate service type");
    EXPECT_EQ(str(with_record("k=ed25519; v=DKIM1; " + p).reason), "key syntax error");
    EXPECT_EQ(str(with_record("v=DKIM1; k=ed25519; p=!!!").reason), "key syntax error");
    EXPECT_EQ(str(with_record("v=DKIM1; k=ed25519; p=AAAA").reason), "key syntax error");
    EXPECT_EQ(with_record("k=ed25519; s=email:*; h=sha256; " + p).status, dkim::status::pass);
    // folding whitespace inside p=
    std::string folded = p.substr(0, 12) + " \t " + p.substr(12);
    EXPECT_EQ(with_record("v=DKIM1; k=ed25519; " + folded).status, dkim::status::pass);
    // no key at all
    Behaviour none;
    auto r = verify_with(none, m);
    EXPECT_EQ(r[0].status, dkim::status::permerror);
    EXPECT_EQ(str(r[0].reason), "no key for signature");
    // the server fails: a temporary error
    Behaviour failing;
    failing.rcode[record_owner(s)] = 2;
    auto t = verify_with(failing, m);
    EXPECT_EQ(t[0].status, dkim::status::temperror);
}

TEST(MailDkim, RsaKeyRecordForms) {
    auto s = rsa_signer();
    auto m = sign(s, plain_message);
    // the key as PKCS #1 RSAPublicKey, as some publish it
    auto pem = s.private_key_pem();
    auto key = crypto::rsa::private_key::from_pem(pem.as_span());
    ASSERT_TRUE(key);
    auto pkcs1 = key->public_key().to_pkcs1_der();
    Behaviour b;
    b.zone.push_back(txt_rr(record_owner(s), "v=DKIM1; p=" + str(encoding::base64::standard.encode(pkcs1))));
    auto r = verify_with(b, m);
    EXPECT_EQ(r[0].status, dkim::status::pass) << str(r[0].reason);
}

TEST(MailDkim, MalformedSignatures) {
    auto s = ed_signer();
    Zone z{s};
    auto m = sign(s, plain_message);
    auto reason = [&](const std::string& message) {
        auto r = verify_with(z.b, message);
        EXPECT_EQ(r.size(), 1u);
        return r.empty() ? std::string() : str(r[0].reason);
    };
    EXPECT_EQ(reason(replace(m, "v=1;", "v=2;")), "incompatible version");
    EXPECT_EQ(reason(replace(m, "a=ed25519-sha256", "a=rsa-sha1")), "rsa-sha1 is not accepted (RFC 8301)");
    EXPECT_EQ(reason(replace(m, "a=ed25519-sha256", "a=foo-bar")), "unsupported algorithm");
    EXPECT_EQ(reason(replace(m, "bh=", "xh=")), "signature missing required tag");
    EXPECT_EQ(reason(replace(m, "h=from:", "h=:")), "signature syntax error");
    EXPECT_EQ(reason(replace(m, "c=relaxed/relaxed", "c=fancy/relaxed")), "unsupported canonicalization");
    EXPECT_EQ(reason(replace(m, "v=1;", "v=1; v=1;")), "signature syntax error");
    EXPECT_EQ(reason(replace(m, "d=example.com;", "d=example.com; q=http;")), "unsupported query method");
    EXPECT_EQ(reason(replace(m, "d=example.com;", "d=example.com; l=x;")), "signature syntax error");
    // h= without From
    std::string no_from = m;
    size_t h = no_from.find("h=");
    size_t semi = no_from.find(';', h);
    no_from.replace(h, semi - h, "h=to:subject");
    EXPECT_EQ(reason(no_from), "From field not signed");
}

TEST(MailDkim, ManySignaturesAndNone) {
    auto s = ed_signer();
    Zone z{s};
    std::string m = plain_message;
    for (int i = 0; i < 7; ++i) {
        m = sign(s, m);
    }
    auto r = verify_with(z.b, m);
    EXPECT_EQ(r.size(), 5u);
    for (auto& x : r) {
        EXPECT_EQ(x.status, dkim::status::pass) << str(x.reason);
    }
    dkim::verify_options o;
    o.max_signatures = 2;
    EXPECT_EQ(verify_with(z.b, m, o).size(), 2u);
    EXPECT_TRUE(verify_with(z.b, plain_message).empty());
    EXPECT_TRUE(verify_with(z.b, "").empty());
    EXPECT_TRUE(verify_with(z.b, "garbage without a head").empty());
}

TEST(MailDkim, LineFeedsAndEmptyBody) {
    auto s = ed_signer();
    Zone z{s};
    auto m = sign(s, plain_message);
    std::string lf;
    for (size_t i = 0; i < m.size(); ++i) {
        if (!(m[i] == '\r' && i + 1 < m.size() && m[i + 1] == '\n')) {
            lf += m[i];
        }
    }
    EXPECT_EQ(verify_with(z.b, lf)[0].status, dkim::status::pass);
    // a message of LF lines signed: the same signature as of its CRLF form
    auto from_lf = sign(s, "From: a@example.com\nSubject: x\n\nbody\n");
    EXPECT_EQ(verify_with(z.b, from_lf)[0].status, dkim::status::pass);
    for (auto c : {dkim::canonicalization::simple, dkim::canonicalization::relaxed}) {
        dkim::sign_options o;
        o.body = c;
        auto empty = sign(s, "From: a@example.com\r\nSubject: empty\r\n\r\n", o);
        EXPECT_EQ(verify_with(z.b, empty)[0].status, dkim::status::pass);
        auto headless_body = sign(s, "From: a@example.com\r\nSubject: no body", o);
        EXPECT_EQ(verify_with(z.b, headless_body)[0].status, dkim::status::pass);
    }
}

TEST(MailDkim, SignerBoundaries) {
    auto s = ed_signer("Example.COM", "E1");
    EXPECT_EQ(str(s.domain()), "example.com");
    EXPECT_EQ(str(s.selector()), "e1");
    EXPECT_EQ(s.algorithm(), dkim::algorithm::ed25519_sha256);
    EXPECT_EQ(str(s.record_name()), "e1._domainkey.example.com");
    EXPECT_EQ(str(s.record()), "v=DKIM1; k=ed25519; p=11qYAYKxCrfVS/7TyWQHOg7hcvPapiMlrwIaaPcHURo=");
    auto copy = s;
    EXPECT_TRUE(copy == s);
    EXPECT_FALSE(copy == ed_signer());
    // the key read back from what it writes
    auto again = dkim::signer::from_pem("example.com", "e1", s.private_key_pem().as_span());
    ASSERT_TRUE(again);
    EXPECT_EQ(str(again->record()), str(s.record()));
    // RSA from PKCS #1
    auto r = rsa_signer();
    EXPECT_EQ(r.algorithm(), dkim::algorithm::rsa_sha256);
    EXPECT_EQ(str(r.record()).substr(0, 21), "v=DKIM1; k=rsa; p=MII");
    auto key = crypto::rsa::private_key::from_pem(r.private_key_pem().as_span());
    ASSERT_TRUE(key);
    auto der = key->to_pkcs1_der();
    std::string pkcs1 = "-----BEGIN RSA PRIVATE KEY-----\n" + str(encoding::base64::standard.encode(sgcl::span<const sgcl::byte>(der))) + "\n-----END RSA PRIVATE KEY-----\n";
    auto from1 = dkim::signer::from_pem("example.com", "s1", span<const byte>(reinterpret_cast<const byte*>(pkcs1.data()), pkcs1.size()));
    ASSERT_TRUE(from1);
    EXPECT_EQ(str(from1->record()), str(r.record()));
    // what is no key, no name
    std::string junk = "not a key";
    auto bad = dkim::signer::from_pem("example.com", "s1", span<const byte>(reinterpret_cast<const byte*>(junk.data()), junk.size()));
    ASSERT_FALSE(bad);
    EXPECT_EQ(str(bad.error().op()), "dkim");
    auto p256 = crypto::p256::private_key::generate();
    auto ec = dkim::signer::from_pem("example.com", "s1", p256.to_pem().as_span());
    ASSERT_FALSE(ec);
    EXPECT_EQ(ec.error().code(), crypto::make_error_code(crypto::errc::unsupported));
    auto name = dkim::signer::from_pem("exa mple..com", "s1", s.private_key_pem().as_span());
    ASSERT_FALSE(name);
    EXPECT_EQ(name.error().code(), net::errc::invalid_address);
    EXPECT_THROW(dkim::signer("example.com", "s1", span<const byte>(reinterpret_cast<const byte*>(junk.data()), junk.size())), sgcl::bad_expected_access<io::error>);
    EXPECT_THROW(dkim::signer::generate("", "s1"), sgcl::bad_expected_access<io::error>);
}

// signer::fields: the constructor, from_pem and generate by name give what
// the positional forms give, fail as they fail; braces without names keep
// the order d=, s=, key
TEST(MailDkim, SignerFields) {
    auto seed = encoding::base64::standard.decode(rfc8463_ed25519_seed);
    auto key = crypto::ed25519::private_key::from_seed(*seed);
    auto pem = key->to_pem();
    // every field: the same signer as the positional form
    dkim::signer named({.domain = "Example.COM", .selector = "E1", .key_pem = pem.clone()});
    dkim::signer positional("Example.COM", "E1", pem.as_span());
    EXPECT_EQ(str(named.domain()), "example.com");
    EXPECT_EQ(str(named.selector()), "e1");
    EXPECT_EQ(named.algorithm(), dkim::algorithm::ed25519_sha256);
    EXPECT_EQ(str(named.record_name()), str(positional.record_name()));
    EXPECT_EQ(str(named.record()), str(positional.record()));
    std::string message = "From: a@example.com\r\nSubject: x\r\n\r\nbody\r\n";
    EXPECT_EQ(sign(named, message), sign(positional, message));   // Ed25519 signs deterministically
    auto from = dkim::signer::from_pem({.domain = "example.com", .selector = "e1", .key_pem = pem.clone()});
    ASSERT_TRUE(from);
    EXPECT_EQ(str(from->record()), str(positional.record()));
    // set one after another
    dkim::signer::fields f;
    f.domain = "example.com";
    f.selector = "e1";
    f.key_pem = pem.clone();
    EXPECT_EQ(str(dkim::signer(f).record_name()), "e1._domainkey.example.com");
    // braces without names: the order of the positional form
    auto braced = dkim::signer::from_pem({"example.com", "e1", pem.clone()});
    ASSERT_TRUE(braced);
    EXPECT_EQ(str(braced->domain()), "example.com");
    EXPECT_EQ(str(braced->selector()), "e1");
    static_assert(std::is_aggregate_v<dkim::signer::fields>);
    static_assert(!std::is_convertible_v<dkim::signer::fields, dkim::signer>);   // the constructor is explicit
    // generate: the domain and the selector by name, the key made
    auto made = dkim::signer::generate({.domain = "Example.COM", .selector = "G1"}, dkim::algorithm::ed25519_sha256);
    EXPECT_EQ(str(made.record_name()), "g1._domainkey.example.com");
    EXPECT_EQ(made.algorithm(), dkim::algorithm::ed25519_sha256);
    EXPECT_EQ(dkim::signer::generate({.domain = "example.com", .selector = "r1"}).algorithm(), dkim::algorithm::rsa_sha256);
    // empty fields: what the positional form refuses, refused the same way
    dkim::signer::fields none;
    auto empty = dkim::signer::from_pem(none);
    auto empty_positional = dkim::signer::from_pem("", "", slice<const byte>());
    ASSERT_FALSE(empty);
    ASSERT_FALSE(empty_positional);
    EXPECT_EQ(empty.error().code(), empty_positional.error().code());
    EXPECT_EQ(empty.error().code(), net::errc::invalid_address);
    EXPECT_THROW(dkim::signer{none}, sgcl::bad_expected_access<io::error>);
    EXPECT_THROW(dkim::signer::generate(none), sgcl::bad_expected_access<io::error>);
    // a name only: the key missing is the positional form's malformed
    auto no_key = dkim::signer::from_pem({.domain = "example.com", .selector = "e1"});
    auto no_key_positional = dkim::signer::from_pem("example.com", "e1", slice<const byte>());
    ASSERT_FALSE(no_key);
    ASSERT_FALSE(no_key_positional);
    EXPECT_EQ(no_key.error().code(), no_key_positional.error().code());
    EXPECT_EQ(str(no_key.error().message()), str(no_key_positional.error().message()));
    // bad input: the same errors as the positional forms
    std::string junk = "not a key";
    span<const byte> junk_bytes(reinterpret_cast<const byte*>(junk.data()), junk.size());
    auto held_junk = [&] {
        return crypto::secret_text(std::string_view(junk));
    };
    auto bad = dkim::signer::from_pem({.domain = "example.com", .selector = "s1", .key_pem = held_junk()});
    auto bad_positional = dkim::signer::from_pem("example.com", "s1", junk_bytes);
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().code(), bad_positional.error().code());
    EXPECT_EQ(str(bad.error().message()), str(bad_positional.error().message()));
    auto name = dkim::signer::from_pem({.domain = "exa mple..com", .selector = "s1", .key_pem = pem.clone()});
    ASSERT_FALSE(name);
    EXPECT_EQ(name.error().code(), net::errc::invalid_address);
    auto ec = dkim::signer::from_pem({.domain = "example.com", .selector = "s1", .key_pem = crypto::p256::private_key::generate().to_pem()});
    ASSERT_FALSE(ec);
    EXPECT_EQ(ec.error().code(), crypto::make_error_code(crypto::errc::unsupported));
    EXPECT_THROW(dkim::signer({.domain = "example.com", .selector = "s1", .key_pem = held_junk()}), sgcl::bad_expected_access<io::error>);
    EXPECT_THROW(dkim::signer::generate({.domain = "", .selector = "s1"}), sgcl::bad_expected_access<io::error>);
    EXPECT_THROW(dkim::signer::generate({.domain = "example.com", .selector = "s..1"}, dkim::algorithm::ed25519_sha256),
                 sgcl::bad_expected_access<io::error>);
    // generate with a key given: the key would be dropped, so it is refused
    EXPECT_THROW(dkim::signer::generate({.domain = "example.com", .selector = "s1", .key_pem = pem.clone()}), std::invalid_argument);
}

// signer::fields holds its key: assigned from a temporary into a named
// fields (a view of it was left on bytes zeroed at the end of the
// statement: from_pem saw no key), a named secret_text moved in, a key
// read from a file in the braces; a fields value serves any number of
// calls, the key read through a const reference and never taken; a copy
// of the fields carries a key of its own (RULES 3.17, package 1340)
TEST(MailDkim, SignerFieldsOwnTheKey) {
    auto seed = encoding::base64::standard.decode(rfc8463_ed25519_seed);
    auto key = crypto::ed25519::private_key::from_seed(*seed);
    auto pem = key->to_pem();
    dkim::signer positional("example.com", "e1", pem.as_span());
    std::string message = "From: a@example.com\r\nSubject: x\r\n\r\nbody\r\n";
    // the key a secret_text: a named key is moved in or cloned by name; the
    // fields copy as a whole, the key along, each copy in its own zeroing
    // storage (secret_text's explicit copy, RULES 3.17)
    static_assert(std::is_copy_constructible_v<dkim::signer::fields>);
    static_assert(std::is_nothrow_move_constructible_v<dkim::signer::fields>);
    static_assert(std::is_aggregate_v<dkim::signer::fields>);
    static_assert(!std::is_convertible_v<const crypto::secret_text&, crypto::secret_text>);   // never copied by passing
    static_assert(std::is_same_v<decltype(dkim::signer::fields::key_pem), crypto::secret_text>);
    // the key assigned from a temporary, used after the statement
    dkim::signer::fields later;
    later.domain = "example.com";
    later.selector = "e1";
    later.key_pem = key->to_pem();
    EXPECT_EQ(later.key_pem.size(), pem.size());
    auto kept = dkim::signer::from_pem(later);
    ASSERT_TRUE(kept);
    EXPECT_EQ(str(kept->record()), str(positional.record()));
    EXPECT_EQ(sign(*kept, message), sign(positional, message));
    // the same fields again, through every form that reads it
    dkim::signer again(later);
    EXPECT_EQ(sign(again, message), sign(positional, message));
    auto third = dkim::signer::from_pem(later);
    ASSERT_TRUE(third);
    EXPECT_EQ(str(third->record()), str(positional.record()));
    EXPECT_TRUE(later.key_pem == pem);   // nothing taken
    EXPECT_THROW(dkim::signer::generate(later), std::invalid_argument);
    EXPECT_THROW(dkim::signer::generate(later), std::invalid_argument);
    EXPECT_TRUE(later.key_pem == pem);
    // a named secret_text moved in: the source left empty
    crypto::secret_text mine = key->to_pem();
    dkim::signer::fields moved{.domain = "example.com", .selector = "e1", .key_pem = std::move(mine)};
    EXPECT_TRUE(mine.empty());
    EXPECT_EQ(sign(dkim::signer(moved), message), sign(positional, message));
    crypto::secret_text other = key->to_pem();
    dkim::signer::fields assigned;
    assigned.domain = "example.com";
    assigned.selector = "e1";
    assigned.key_pem = std::move(other);
    EXPECT_TRUE(other.empty());
    EXPECT_TRUE(dkim::signer::from_pem(assigned));
    // the fields moved whole: the key goes with them
    dkim::signer::fields taken = std::move(moved);
    EXPECT_TRUE(moved.key_pem.empty());
    EXPECT_EQ(sign(dkim::signer(taken), message), sign(positional, message));
    EXPECT_FALSE(dkim::signer::from_pem(moved));   // the moved-from fields: no key
    // a copy of the fields: the key along, in storage of its own
    dkim::signer::fields copied = taken;
    EXPECT_TRUE(copied.key_pem == taken.key_pem);
    EXPECT_NE(copied.key_pem.as_span().data(), taken.key_pem.as_span().data());
    EXPECT_EQ(sign(dkim::signer(copied), message), sign(positional, message));
    // a key read from a file, in the braces and assigned
    const auto path = sgcl_test::temp_root() / ("sgcl_dkim_fields_" + std::to_string(::getpid()) + ".pem");
    {
        std::ofstream out(path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(pem.as_span().data()), std::streamsize(pem.size()));
    }
    const sgcl::string file(path.string().c_str());
    dkim::signer::fields from_file{.domain = "example.com", .selector = "e1", .key_pem = crypto::secret_text(crypto::read_secret(file).value())};
    EXPECT_EQ(sign(dkim::signer(from_file), message), sign(positional, message));
    dkim::signer::fields read_later;
    read_later.domain = "example.com";
    read_later.selector = "e1";
    read_later.key_pem = crypto::secret_text(crypto::read_secret(file).value());
    EXPECT_EQ(sign(dkim::signer(read_later), message), sign(positional, message));
    // the positional form takes a temporary secret_bytes as before
    dkim::signer temporary("example.com", "e1", sgcl::span<const sgcl::byte>(crypto::read_secret(file).value()));
    EXPECT_EQ(sign(temporary, message), sign(positional, message));
    dkim::signer made_now("example.com", "e1", key->to_pem().as_span());
    EXPECT_EQ(sign(made_now, message), sign(positional, message));
    std::filesystem::remove(path);
}

TEST(MailDkim, SignRefusesMalformedMessages) {
    auto s = ed_signer();
    for (const char* m : {"", "\r\nbody only\r\n", "To: b@example.org\r\n\r\nno From\r\n", "From: a@example.com\r\nno colon here\r\n\r\nx"}) {
        auto r = s.sign(sgcl::string(m));
        ASSERT_FALSE(r) << m;
        EXPECT_EQ(r.error().code(), net::errc::malformed_message) << m;
    }
    // explicit names: From first whatever is given, an absent name signed once
    dkim::sign_options o;
    o.headers = {sgcl::string("Subject"), sgcl::string("X-Absent"), sgcl::string("from")};
    o.oversign = false;
    auto m = sign(s, plain_message, o);
    EXPECT_NE(m.find("h=from:subject:x-absent;"), std::string::npos) << m;
    Zone z{s};
    EXPECT_EQ(verify_with(z.b, m)[0].status, dkim::status::pass);
    EXPECT_EQ(verify_with(z.b, replace(m, "From: Alice", "X-Absent: now here\r\nFrom: Alice"))[0].status, dkim::status::fail);
}

TEST(MailDkim, AsyncVerify) {
    auto s = ed_signer();
    Zone z{s};
    Server srv(z.b);
    ASSERT_TRUE(srv.ok());
    dkim::verify_options o;
    o.dns = srv.options();
    auto m = sign(s, plain_message);
    auto t = [](sgcl::string message, dkim::verify_options vo) -> async::task<size_t> {
        auto r = co_await dkim::async_verify(message, vo);
        co_return r.size() == 1 && r[0].status == dkim::status::pass ? 1 : 0;
    }(sgcl::string(m), o);
    EXPECT_EQ(t.wait(), 1u);
}

// A verifier written apart (Python's own parsing and canonicalization from
// RFC 6376, OpenSSL's RSA and Ed25519) checks the signatures of ours
TEST(MailDkim, IndependentVerifierAcceptsOurSignatures) {
    const char* openssl = "/opt/homebrew/opt/openssl@3/bin/openssl";
    if (!have("python3") || !std::filesystem::exists(openssl)) {
        GTEST_SKIP() << "no python3 or OpenSSL 3";
    }
    auto dir = temp_dir("dkim");
    std::string script = (source_root() / "tests/net/mail/python/dkim_verify.py").string();
    int n = 0;
    for (auto s : {rsa_signer(), ed_signer()}) {
        for (auto h : {dkim::canonicalization::simple, dkim::canonicalization::relaxed}) {
            for (auto bd : {dkim::canonicalization::simple, dkim::canonicalization::relaxed}) {
                dkim::sign_options o;
                o.header = h;
                o.body = bd;
                std::string body = std::string(plain_message) + "Trailing  spaces \t \r\n\r\n\r\n";
                auto m = sign(s, body, o);
                auto msg = dir / ("m" + std::to_string(n) + ".eml");
                auto rec = dir / ("m" + std::to_string(n) + ".txt");
                write_file(msg, m);
                write_file(rec, str(s.record()));
                int status = 0;
                std::string out = run_command("python3 " + script + " " + openssl + " " + msg.string() + " " + rec.string() + " 2>&1", &status);
                EXPECT_EQ(out, "pass\n") << m;
                // and a change it must see
                write_file(msg, replace(m, "Lunch", "Brunch"));
                out = run_command("python3 " + script + " " + openssl + " " + msg.string() + " " + rec.string() + " 2>&1", &status);
                EXPECT_EQ(out, "fail\n");
                ++n;
            }
        }
    }
    std::filesystem::remove_all(dir);
}

// The body hashed once with stops (ARC's message signatures of one
// canonicalization with distinct l=, all in one pass) gives at each stop
// the hash of a pass with that l= alone; a stop past the body's end is not
// reached. Both canonicalizations, an empty body, trailing empty lines,
// runs of WSP, a stop inside a line and at a line's end, a duplicate
TEST(MailDkim, ABodyHashedOnceWithStops) {
    namespace dd = sgcl::net::dkim::detail;
    const std::string bodies[] = {
        "",
        "\r\n\r\n",
        "Hello  world \r\nsecond\tline\r\n\r\n\r\n",
        std::string(70000, 'x') + "\r\n" + std::string(3, ' ') + "y \r\n",
    };
    for (auto c : {dkim::canonicalization::simple, dkim::canonicalization::relaxed}) {
        for (auto& body : bodies) {
            uint64_t total = 0;
            dd::dkim_body_hash(body, c, UINT64_MAX, total);
            std::vector<uint64_t> stops = {0, 1, 2, 7, 7, 13, 65536, 70001, total, total + 1};
            std::sort(stops.begin(), stops.end());
            dd::DkimBody d;
            d.relaxed = c == dkim::canonicalization::relaxed;
            d.stops = stops;
            d.body(body);
            EXPECT_EQ(d.total, total);
            size_t reached = 0;
            for (auto s : stops) {
                reached += s <= total;
            }
            ASSERT_EQ(d.at_stops.size(), reached) << body.size();
            for (size_t i = 0; i < reached; ++i) {
                uint64_t t = 0;
                EXPECT_TRUE(d.at_stops[i] == dd::dkim_body_hash(body, c, stops[i], t)) << body.size() << " l=" << stops[i];
            }
            EXPECT_TRUE(d.h.value() == dd::dkim_body_hash(body, c, UINT64_MAX, total));
        }
    }
}

// The body canonicalized with its line ends 64 bytes at a time in one mask
// and the lines the relaxed form leaves alone copied whole, against RFC
// 6376 §3.4.3 and §3.4.4 written here line by line: random bodies of WSP
// runs, HTABs, bare CRs and LFs, empty lines, lines of every length around
// the blocks; and mail_has_bare_lf against its definition (an LF with no CR
// before it), an LF on each place of a block
TEST(MailDkim, BodyCanonicalizedAsTheRfcSays) {
    namespace dd = sgcl::net::dkim::detail;
    auto canonical = [](const std::string& body, bool relaxed) {
        std::vector<std::string> lines;
        size_t at = 0;
        while (at < body.size()) {
            size_t eol = body.find("\r\n", at);
            if (eol == std::string::npos) {
                eol = body.size();
            }
            std::string line = body.substr(at, eol - at);
            if (relaxed) {
                std::string r;
                for (char c : line) {
                    const bool w = c == ' ' || c == '\t';
                    if (w && !r.empty() && r.back() == ' ') {
                        continue;   // a run of WSP is one SP
                    }
                    r += w ? ' ' : c;
                }
                while (!r.empty() && r.back() == ' ') {
                    r.pop_back();   // no WSP at a line's end
                }
                line = r;
            }
            lines.push_back(line);
            at = eol + 2;
        }
        while (!lines.empty() && lines.back().empty()) {
            lines.pop_back();   // no empty lines at the body's end
        }
        std::string out;
        for (auto& l : lines) {
            out += l + "\r\n";
        }
        if (!relaxed && out.empty()) {
            out = "\r\n";
        }
        return out;
    };
    auto hash = [](const std::string& s) {
        crypto::sha256 h;
        h.update(span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size()));
        return h.value();
    };
    std::mt19937 rng(20261014);
    const std::vector<std::string> pieces = {" ", "\t", "  ", " \t ", "x", "abcdefghijklmnopqrstu", "\r\n", "\r", "\n", "\r\n\r\n", "."};
    for (int round = 0; round < 3000; ++round) {
        std::string body;
        for (size_t k = rng() % 24; k > 0; --k) {
            body += rng() % 5 ? pieces[rng() % pieces.size()] : std::string(rng() % 60, 'p');
        }
        for (auto c : {dkim::canonicalization::simple, dkim::canonicalization::relaxed}) {
            const bool relaxed = c == dkim::canonicalization::relaxed;
            uint64_t total = 0;
            const auto expected = canonical(body, relaxed);
            ASSERT_TRUE(dd::dkim_body_hash(body, c, UINT64_MAX, total) == hash(expected)) << round << " relaxed " << relaxed;
            EXPECT_EQ(total, expected.size()) << round;
        }
        const bool bare = [&] {
            for (size_t i = 0; i < body.size(); ++i) {
                if (body[i] == '\n' && (i == 0 || body[i - 1] != '\r')) {
                    return true;
                }
            }
            return false;
        }();
        ASSERT_EQ(net::detail::mail_has_bare_lf(body), bare) << round;
    }
    for (size_t place = 0; place < 100; ++place) {
        std::string crlf(100, 'a'), lf(100, 'a');
        crlf[place] = '\n';
        lf[place] = '\n';
        if (place) {
            crlf[place - 1] = '\r';
        }
        EXPECT_EQ(net::detail::mail_has_bare_lf(crlf), place == 0) << place;
        EXPECT_TRUE(net::detail::mail_has_bare_lf(lf)) << place;
        EXPECT_FALSE(net::detail::mail_has_bare_lf(std::string(place, 'a') + "\r\n" + std::string(100 - place, 'b'))) << place;
    }
}

// The verification's time bounds its key lookups together, as arc's and
// spf's (verify_options::timeout, 20 s by default): five signatures whose
// keys come slowly. On 34ecd489d there was no such bound: each key was
// asked with the resolver's whole wait, one after another (the module
// review's D3), five times here
TEST(MailDkim, TheTimeoutBoundsTheVerification) {
    Behaviour b;
    std::string m = plain_message;
    for (int i = 0; i < 5; ++i) {
        const std::string selector = "slow" + std::to_string(i);
        auto s = rsa_signer("example.com", selector.c_str());
        b.zone.push_back(txt_rr(record_owner(s), str(s.record())));
        m = sign(s, m);
    }
    b.delay = std::chrono::milliseconds(600);   // each key answered 0.6 s late: five of them 3 s
    Server srv(b);
    ASSERT_TRUE(srv.ok());
    dkim::verify_options o;
    EXPECT_EQ(o.timeout, 20 * second);
    o.dns = srv.options(std::chrono::milliseconds(1500));
    o.timeout = 1 * second;
    auto t0 = std::chrono::steady_clock::now();
    auto r = dkim::verify(sgcl::string(m), o);
    auto took = std::chrono::steady_clock::now() - t0;
    ASSERT_EQ(r.size(), 5u);
    size_t timed_out = 0;
    for (const auto& x : r) {
        if (x.status == dkim::status::temperror) {
            EXPECT_EQ(str(x.reason), "the verification took longer than its timeout");
            ++timed_out;
        } else {
            EXPECT_EQ(x.status, dkim::status::pass) << str(x.reason);
        }
    }
    // the keys are asked one after another and each answer comes 0.6 s
    // after its query, so within the 1 s at most two are asked, however
    // slow the machine; a walk that waits for every key asks all five
    // (counted, not timed: RULES, tests under load)
    EXPECT_LE(srv.b.queries().size(), 2u);
    EXPECT_GE(timed_out, 3u);
    EXPECT_LT(took, std::chrono::seconds(30));   // a net, not a measure
    // no timeout: every key, each once, every signature passes
    o.timeout = {};
    const size_t before = srv.b.queries().size();
    auto all = dkim::verify(sgcl::string(m), o);
    ASSERT_EQ(all.size(), 5u);
    for (const auto& x : all) {
        EXPECT_EQ(x.status, dkim::status::pass) << str(x.reason);
    }
    EXPECT_EQ(srv.b.queries().size() - before, 5u);
}

// A server that never answers: the first key's lookup is cut at the
// deadline, the rest are not asked; every signature temperror, the result
// waited on (the bound of the time a generous net)
TEST(MailDkim, ASilentServerEndsAtTheTimeout) {
    Behaviour b;
    std::string m = plain_message;
    for (int i = 0; i < 5; ++i) {
        const std::string selector = "silent" + std::to_string(i);
        auto s = rsa_signer("example.com", selector.c_str());
        b.zone.push_back(txt_rr(record_owner(s), str(s.record())));
        m = sign(s, m);
    }
    b.drop = 1000000;   // no UDP query answered
    Server srv(b);
    ASSERT_TRUE(srv.ok());
    dkim::verify_options o;
    o.dns = srv.options(std::chrono::milliseconds(20000), 2);   // the resolver alone would wait 40 s a key
    o.timeout = 500 * millisecond;
    auto t0 = std::chrono::steady_clock::now();
    auto r = async::spawn(dkim::async_verify(sgcl::string(m), o)).wait();
    auto took = std::chrono::steady_clock::now() - t0;
    ASSERT_EQ(r.size(), 5u);
    for (const auto& x : r) {
        EXPECT_EQ(x.status, dkim::status::temperror);
        EXPECT_EQ(str(x.reason), "the verification took longer than its timeout");
    }
    EXPECT_LE(srv.b.queries().size(), 2u);   // the first key's query and its one retry at the most
    EXPECT_LT(took, std::chrono::seconds(30));   // a net: 200 s without the deadline
}

// O2: an empty signer (default-constructed): operator bool false, == of two
// empty ones true, every other operation std::logic_error at the call; a
// place that keeps a signer (smtp's options) refuses it with
// std::invalid_argument (the coordinator's decision on package 1014)
static_assert(sgcl::req::handle<dkim::signer>);
static_assert(std::is_nothrow_default_constructible_v<dkim::signer>);

TEST(MailDkim, AnEmptySignerThrowsLogicError) {
    const dkim::signer s;
    EXPECT_FALSE(s);
    EXPECT_TRUE(s == dkim::signer());
    EXPECT_FALSE(s == ed_signer());
    EXPECT_THROW((void)s.sign(sgcl::string(plain_message)), std::logic_error);
    EXPECT_THROW((void)s.sign(sgcl::string(plain_message), dkim::sign_options()), std::logic_error);
    EXPECT_THROW((void)s.domain(), std::logic_error);
    EXPECT_THROW((void)s.selector(), std::logic_error);
    EXPECT_THROW((void)s.algorithm(), std::logic_error);
    EXPECT_THROW((void)s.record_name(), std::logic_error);
    EXPECT_THROW((void)s.record(), std::logic_error);
    EXPECT_THROW((void)s.private_key_pem(), std::logic_error);
    try {
        (void)s.domain();
    } catch (const std::logic_error& e) {
        EXPECT_STREQ(e.what(), "sgcl::net::dkim::signer: an operation on an empty handle (default-constructed)");
    }
    // a moved-from signer is the same signer (a move copies the word)
    dkim::signer full = ed_signer();
    dkim::signer moved = std::move(full);
    EXPECT_TRUE(full == moved);
    EXPECT_EQ(str(full.selector()), "e1");
    // arc::seal with it: the same logic_error at the call
    EXPECT_THROW((void)arc::seal(sgcl::string(plain_message), s, smtp::authentication_results(), arc::status::none), std::logic_error);
    // an atomic of a signer
    sgcl::atomic<dkim::signer> a;
    EXPECT_FALSE(a.load());
    a.store(moved);
    EXPECT_TRUE(a.load() == moved);
}

// smtp's entries refuse options holding an empty signer at the call, the
// asynchronous ones before their task is made: nothing is connected
TEST(MailDkim, SmtpRefusesAnEmptySigner) {
    smtp::options o;
    o.dkim = dkim::signer();
    encoding::email m;
    EXPECT_THROW((void)smtp::send(sgcl::string("smtp://127.0.0.1:9"), m, o), std::invalid_argument);
    EXPECT_THROW((void)smtp::async_send(sgcl::string("smtp://127.0.0.1:9"), m, o), std::invalid_argument);
    EXPECT_THROW((void)smtp::deliver(m, o), std::invalid_argument);
    EXPECT_THROW((void)smtp::async_deliver(m, o), std::invalid_argument);
    EXPECT_THROW((void)smtp::client::connect(sgcl::string("smtp://127.0.0.1:9"), o), std::invalid_argument);
    EXPECT_THROW((void)smtp::client::async_connect(sgcl::string("smtp://127.0.0.1:9"), o), std::invalid_argument);
    try {
        (void)smtp::send(sgcl::string("smtp://127.0.0.1:9"), m, o);
    } catch (const std::invalid_argument& e) {
        EXPECT_STREQ(e.what(), "sgcl::net::smtp::send: an empty dkim signer");
    }
    static_assert(!noexcept(smtp::async_send(sgcl::string(), m, o)));
}

// dkim::signer::close() (DESIGN 1101, RULES 3.17): the end of the
// signer's work, for every copy of the handle (a moved-from one is the
// same handle): sign() and arc::seal answer io::errc::closed, record() and
// private_key_pem() throw std::logic_error, the names, the algorithm,
// operator bool and == answer as before, the state's key is destroyed at
// once; a second close() and the close() of an empty signer do nothing;
// another signer of the same PEM is another state and signs on. On
// 347bf2d48 there was no close() (a compile failure)
TEST(MailDkim, CloseEndsTheSigner) {
    auto s = ed_signer();
    const dkim::signer copy = s;
    dkim::signer moved_from = s;
    const dkim::signer moved = std::move(moved_from);
    const std::string message = "From: a@example.com\r\nTo: b@example.org\r\nSubject: closed\r\n\r\nbody\r\n";
    ASSERT_TRUE(s.sign(sgcl::string(message)));
    const std::string record = str(s.record());
    const auto& st = dkim::detail::SignerAccess::state(s);
    ASSERT_TRUE(st.key && st.key->ed.has_value());
    moved_from.close();   // NOLINT(bugprone-use-after-move): the moved-from handle is the same handle
    s.close();            // a second call does nothing
    EXPECT_FALSE(st.key->ed.has_value()) << "the key destroyed at close()";
    for (const dkim::signer* h : {static_cast<const dkim::signer*>(&s), &copy, &moved}) {
        auto r = h->sign(sgcl::string(message));
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), sgcl::io::errc::closed);
        EXPECT_NE(str(r.error().message()).find("the signer is closed"), std::string::npos) << str(r.error().message());
        EXPECT_THROW((void)h->record(), std::logic_error);
        EXPECT_THROW((void)h->private_key_pem(), std::logic_error);
        EXPECT_EQ(str(h->domain()), "example.com");
        EXPECT_EQ(str(h->selector()), "e1");
        EXPECT_EQ(h->algorithm(), dkim::algorithm::ed25519_sha256);
        EXPECT_EQ(str(h->record_name()), "e1._domainkey.example.com");
        EXPECT_TRUE(bool(*h));
        EXPECT_TRUE(*h == s);
    }
    auto sealed = arc::seal(sgcl::string(message), copy, smtp::authentication_results(sgcl::string("mx.example.org; spf=pass smtp.mailfrom=example.com")),
                            arc::status::none);
    ASSERT_FALSE(sealed);
    EXPECT_EQ(sealed.error().code(), sgcl::io::errc::closed);
    dkim::signer none;
    none.close();
    EXPECT_FALSE(bool(none));
    EXPECT_THROW((void)none.sign(sgcl::string(message)), std::logic_error);
    // another signer of the same key: another state, which signs on
    auto again = ed_signer();
    ASSERT_TRUE(again.sign(sgcl::string(message)));
    EXPECT_EQ(str(again.record()), record);
}

// close() on another thread while signatures run on four (copies of one
// signer, each signature a use of its key): each signature is made and
// verifies, or answers closed, never one of a zeroed key; once close()
// has returned every signature answers closed, and once the uses have
// left the key is gone. Nothing is asserted of how many ran first
TEST(MailDkim, CloseBesideSignatures) {
    auto pub = ed_signer().record();   // the key's record, to verify against
    const std::string message = "From: a@example.com\r\nTo: b@example.org\r\nSubject: beside\r\n\r\nbody\r\n";
    for (int round = 0; round < 4; ++round) {
        auto s = ed_signer();
        std::atomic<bool> go{false};
        std::atomic<size_t> wrong{0}, done{0}, closed{0};
        std::vector<std::thread> threads;
        std::vector<std::string> made[4];
        for (int t = 0; t < 4; ++t) {
            threads.emplace_back([&, t] {
                const dkim::signer mine = s;
                while (!go.load()) {
                    std::this_thread::yield();
                }
                for (int i = 0; i < 100; ++i) {
                    auto r = mine.sign(sgcl::string(message));
                    if (r) {
                        if (made[t].empty()) {
                            made[t].push_back(str(*r));
                        }
                        ++done;
                    } else if (r.error().code() == sgcl::io::errc::closed) {
                        ++closed;
                    } else {
                        ++wrong;
                    }
                }
            });
        }
        go = true;
        while (done.load() < 8 && done.load() + closed.load() + wrong.load() < 4u * 100u) {
            std::this_thread::yield();
        }
        s.close();
        EXPECT_FALSE(s.sign(sgcl::string(message)));
        for (auto& th : threads) {
            th.join();
        }
        EXPECT_EQ(wrong.load(), 0u);
        EXPECT_EQ(done.load() + closed.load(), 4u * 100u);
        EXPECT_FALSE(dkim::detail::SignerAccess::state(s).key->ed.has_value()) << "zeroed once the last use left";
        // the signatures made verify under the key's record
        Behaviour b;
        b.zone.push_back(txt_rr("e1._domainkey.example.com.", str(pub)));
        Server srv(b);
        ASSERT_TRUE(srv.ok());
        dkim::verify_options o;
        o.dns = srv.options();
        for (auto& list : made) {
            for (auto& m : list) {
                auto v = dkim::verify(sgcl::string(m), o);
                ASSERT_EQ(v.size(), 1u);
                EXPECT_EQ(v[0].status, dkim::status::pass) << m;
            }
        }
    }
}
