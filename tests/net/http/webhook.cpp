//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Standard Webhooks: v1 signatures against Python's hmac (an oracle run, the
// values in the comments printed by it), v1a round trips, rotation, the
// tolerance's edges on the manual clock, malformed headers, the verifier
// middleware and send() to a receiving server.
#include <tests/types.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/net/http/http.h>
#include <sgcl/net/http/webhook.h>
#include <sgcl/async/timer.h>
#include <sgcl/time/datetime.h>

#include <string>

using namespace sgcl;
using namespace std::chrono_literals;

namespace {
    namespace http = sgcl::net::http;
    namespace webhook = sgcl::net::http::webhook;

    // python3 -c 'import hmac,hashlib,base64; k=base64.b64decode("MfKQ9r8GKYqrTwjUPD8ILPZIo2LaLaSw");
    //   print(base64.b64encode(hmac.new(k, b"msg_p5jXN8AQM9LWM0D4loKWxJek.1614265330.{\"test\": 2432232314}", hashlib.sha256).digest()))'
    // arrays, not pointers: a crypto::secret_text is made of a literal or
    // an array of char implicitly, never of a const char*
    const char Secret[] = "whsec_MfKQ9r8GKYqrTwjUPD8ILPZIo2LaLaSw";
    const char Secret2[] = "whsec_C2FVsBQIhrscChlQIMV+b5sSYspob7oD";
    const char* Id = "msg_p5jXN8AQM9LWM0D4loKWxJek";
    const int64_t Stamp = 1614265330;
    const char* Body = "{\"test\": 2432232314}";
    const char* Sig1 = "v1,g0hM9SsE+OTPJTGt/tmIKtSyZlE3uFJELVlNIOLJ1OE=";
    const char* Sig2 = "v1,78nXHjpFP0tVJQW5D0SBwmVyyW87BV/rL6MgfM/Bw44=";

    span<const byte> bytes(const char* s) {
        return span<const byte>(reinterpret_cast<const byte*>(s), std::strlen(s));
    }

    http::headers fields(const char* id, const char* ts, const char* sig) {
        http::headers h;
        if (id) {
            h.add("webhook-id", id);
        }
        if (ts) {
            h.add("webhook-timestamp", ts);
        }
        if (sig) {
            h.add("webhook-signature", sig);
        }
        return h;
    }

    time::datetime at(int64_t unix_seconds) {
        return time::datetime::from_unix(unix_seconds, time::zone::utc());
    }

    // The options of secrets the program holds: each pushed as its own
    // copy (a braced list of lvalues would copy by passing, which the type
    // refuses: DESIGN 761 Q5); a literal goes in a braced list as it is
    webhook::verify_options with(std::initializer_list<const char*> secrets, int64_t now = Stamp) {
        webhook::verify_options o;
        for (const char* s : secrets) {
            o.secrets.push_back(crypto::secret_text(string_view(s)));
        }
        o.at = at(now);
        return o;
    }
}

TEST(HttpWebhook_Tests, SignMatchesPythonsHmac) {
    auto h = webhook::sign(Secret, Id, time::datetime::from_unix(Stamp, time::zone::utc()), bytes(Body));
    EXPECT_EQ(h.get("webhook-id"), Id);
    EXPECT_EQ(h.get("webhook-timestamp"), "1614265330");
    EXPECT_EQ(h.get("webhook-signature"), Sig1);
    // a secret without its prefix: the same key
    EXPECT_EQ(webhook::sign("MfKQ9r8GKYqrTwjUPD8ILPZIo2LaLaSw", Id, time::datetime::from_unix(Stamp, time::zone::utc()), bytes(Body)).get("webhook-signature"), Sig1);
    EXPECT_THROW(webhook::sign(Secret, "a.b", time::datetime::from_unix(Stamp, time::zone::utc()), bytes(Body)), std::invalid_argument);
    EXPECT_THROW(webhook::sign(Secret, "", time::datetime::from_unix(Stamp, time::zone::utc()), bytes(Body)), std::invalid_argument);
}

TEST(HttpWebhook_Tests, VerifyWithinTheTolerance) {
    auto h = fields(Id, "1614265330", Sig1);
    EXPECT_TRUE(webhook::verify(h, bytes(Body), with({Secret})));
    // the body changed, the id, the timestamp: no signature verifies
    EXPECT_EQ(webhook::verify(h, bytes("{\"test\": 2432232315}"), with({Secret})).error().code(), crypto::errc::verification);
    EXPECT_FALSE(webhook::verify(fields("msg_x", "1614265330", Sig1), bytes(Body), with({Secret})));
    EXPECT_FALSE(webhook::verify(fields(Id, "1614265331", Sig1), bytes(Body), with({Secret})));
    EXPECT_FALSE(webhook::verify(h, bytes(Body), with({Secret2})));
    EXPECT_FALSE(webhook::verify(h, bytes(Body), with({})));
    // rotation: any of the secrets, any of the signatures
    EXPECT_TRUE(webhook::verify(h, bytes(Body), with({Secret2, Secret})));
    auto both = fields(Id, "1614265330", (std::string(Sig2) + " " + Sig1).c_str());
    EXPECT_TRUE(webhook::verify(both, bytes(Body), with({Secret})));
    EXPECT_TRUE(webhook::verify(both, bytes(Body), with({Secret2})));
    // the tolerance's edges: 300 s either way verifies, 301 does not
    EXPECT_TRUE(webhook::verify(h, bytes(Body), with({Secret}, Stamp + 300)));
    EXPECT_EQ(webhook::verify(h, bytes(Body), with({Secret}, Stamp + 301)).error().code(), crypto::errc::expired);
    EXPECT_TRUE(webhook::verify(h, bytes(Body), with({Secret}, Stamp - 300)));
    EXPECT_EQ(webhook::verify(h, bytes(Body), with({Secret}, Stamp - 301)).error().code(), crypto::errc::not_yet_valid);
    auto six = with({Secret}, Stamp + 301);
    six.tolerance = std::chrono::minutes(6);
    EXPECT_TRUE(webhook::verify(h, bytes(Body), six));
    // the clock's own time: a webhook signed now verifies now, the vector's
    // (2021) is long expired
    auto fresh = webhook::sign(Secret, Id, time::now(), bytes(Body));
    EXPECT_TRUE(webhook::verify(fresh, bytes(Body), {.secrets = {Secret}}));
    EXPECT_EQ(webhook::verify(h, bytes(Body), {.secrets = {Secret}}).error().code(), crypto::errc::expired);
    async::manual_clock clock;
    clock.install();
    auto signed_now = webhook::sign(Secret, Id, time::now(), bytes(Body));
    clock.advance(300s);
    EXPECT_TRUE(webhook::verify(signed_now, bytes(Body), {.secrets = {Secret}}));
    clock.advance(1s);
    EXPECT_EQ(webhook::verify(signed_now, bytes(Body), {.secrets = {Secret}}).error().code(), crypto::errc::expired);
    // an expired webhook with a forged signature says so, not "expired"
    EXPECT_EQ(webhook::verify(fields(Id, "1614265330", Sig2), bytes(Body), {.secrets = {Secret}}).error().code(), crypto::errc::verification);
}

TEST(HttpWebhook_Tests, MalformedHeaders) {
    const webhook::verify_options o = with({Secret});
    EXPECT_FALSE(webhook::verify(fields(nullptr, "1614265330", Sig1), bytes(Body), o));
    EXPECT_FALSE(webhook::verify(fields(Id, nullptr, Sig1), bytes(Body), o));
    EXPECT_FALSE(webhook::verify(fields(Id, "1614265330", nullptr), bytes(Body), o));
    for (const char* ts : {"", "+1614265330", "1614265330.0", "-1", "16142653300000000000000", " 1614265330x", "0x10"}) {
        EXPECT_FALSE(webhook::verify(fields(Id, ts, Sig1), bytes(Body), o)) << ts;
    }
    for (const char* sig : {"", "v1", "v1,", "v2,g0hM9SsE+OTPJTGt/tmIKtSyZlE3uFJELVlNIOLJ1OE=", "v1,g0hM9SsE+OTPJTGt/tmIKtSyZlE3uFJELVlNIOLJ1OE",
                            "v1,!!!!", "v1a,g0hM9SsE+OTPJTGt/tmIKtSyZlE3uFJELVlNIOLJ1OE=", "   "}) {
        EXPECT_FALSE(webhook::verify(fields(Id, "1614265330", sig), bytes(Body), o)) << sig;
    }
    // the first 16 entries read: a good one past them is not
    std::string many;
    for (int i = 0; i < 16; ++i) {
        many += std::string(Sig2) + " ";
    }
    EXPECT_FALSE(webhook::verify(fields(Id, "1614265330", (many + Sig1).c_str()), bytes(Body), o));
    // a field past 16 KiB: refused before it is read
    EXPECT_FALSE(webhook::verify(fields(Id, "1614265330", (std::string(Sig1) + " " + std::string(17000, 'a')).c_str()), bytes(Body), o));
    // an id of a "." (the review's L4): none sign() makes, refused before
    // any signature is weighed
    auto dotted = webhook::verify(fields("msg.1", "1614265330", Sig1), bytes(Body), o);
    ASSERT_FALSE(dotted);
    EXPECT_NE(std::string(dotted.error().message().as_string_view()).find("webhook-id"), std::string::npos);
    // spaces around the timestamp and between entries are read past
    EXPECT_TRUE(webhook::verify(fields(Id, " 1614265330 ", (std::string("  ") + Sig1 + "  ").c_str()), bytes(Body), o));
}

TEST(HttpWebhook_Tests, AsymmetricV1a) {
    auto key = crypto::ed25519::private_key::generate();
    auto other = crypto::ed25519::private_key::generate();
    auto h = webhook::sign(key, Id, time::now(), bytes(Body));
    EXPECT_TRUE(h.get("webhook-signature").as_string_view().starts_with("v1a,"));
    EXPECT_TRUE(webhook::verify(h, bytes(Body), {.keys = {key.public_key()}}));
    EXPECT_TRUE(webhook::verify(h, bytes(Body), {.keys = {other.public_key(), key.public_key()}}));
    EXPECT_FALSE(webhook::verify(h, bytes(Body), {.keys = {other.public_key()}}));
    EXPECT_FALSE(webhook::verify(h, bytes("{}"), {.keys = {key.public_key()}}));
    // both kinds in one field: either verifies
    auto sym = webhook::sign(Secret, Id, time::now(), bytes(Body));
    http::headers mixed = fields(Id, sgcl::string(std::to_string(time::now().unix_seconds())).c_str(),
                                 (std::string(h.get("webhook-signature").as_string_view()) + " " + std::string(sym.get("webhook-signature").as_string_view())).c_str());
    EXPECT_TRUE(webhook::verify(mixed, bytes(Body), {.secrets = {Secret}}));
    EXPECT_TRUE(webhook::verify(mixed, bytes(Body), {.keys = {key.public_key()}}));
}

TEST(HttpWebhook_Tests, MakeSecret) {
    static_assert(std::is_same_v<decltype(webhook::make_secret()), crypto::secret_text>);   // a new secret is a secret (RULES 3.17)
    auto a = webhook::make_secret();
    auto b = webhook::make_secret();
    EXPECT_FALSE(a == b);
    EXPECT_TRUE(a.as_string_view().starts_with("whsec_"));
    EXPECT_EQ(a.size(), 6u + 44u);   // "whsec_" and the base64 of 32 bytes, with its padding
    auto raw = encoding::base64::standard.decode(sgcl::string(a.as_string_view().substr(6)));
    ASSERT_TRUE(raw);
    EXPECT_EQ(raw->size(), 32u);
    // a secret made signs and verifies; the options take the program's
    // secret by a copy of its own
    auto h = webhook::sign(a, "msg_1", time::now(), bytes("x"));
    webhook::verify_options o;
    o.secrets.push_back(a.clone());
    EXPECT_TRUE(webhook::verify(h, bytes("x"), o));
    // a literal in a designated initializer, as the pages write it
    EXPECT_TRUE(webhook::verify(webhook::sign(Secret, "msg_1", time::now(), bytes("x")), bytes("x"), {.secrets = {Secret}}));
    EXPECT_TRUE(webhook::verify(webhook::sign("whsec_MfKQ9r8GKYqrTwjUPD8ILPZIo2LaLaSw", "msg_1", time::now(), bytes("x")), bytes("x"),
                                {.secrets = {"whsec_MfKQ9r8GKYqrTwjUPD8ILPZIo2LaLaSw"}}));
    // an lvalue secret_text never passes by value or in a braced list
    static_assert(!std::is_convertible_v<const crypto::secret_text&, crypto::secret_text>);
    static_assert(std::is_same_v<decltype(webhook::verify_options::secrets), vector<crypto::secret_text>>);
}

// DESIGN 769: the secrets of a receiver as secret_texts — a rotation keeps
// the old one beside the new, a webhook signed by either verifies, one
// signed by a third does not; the options copy their secrets with
// themselves; a moved-from (empty) secret signs with an empty key and
// verifies only against an empty secret
TEST(HttpWebhook_Tests, SecretTextSecretsAndRotation) {
    const crypto::secret_text old_secret = webhook::make_secret();
    const crypto::secret_text new_secret = webhook::make_secret();
    const crypto::secret_text other = webhook::make_secret();
    webhook::verify_options o;
    o.secrets.push_back(new_secret.clone());
    o.secrets.push_back(old_secret.clone());   // the rotated one, still trusted
    o.at = at(Stamp);
    const auto when = at(Stamp);
    EXPECT_TRUE(webhook::verify(webhook::sign(new_secret, Id, when, bytes(Body)), bytes(Body), o));
    EXPECT_TRUE(webhook::verify(webhook::sign(old_secret, Id, when, bytes(Body)), bytes(Body), o));
    EXPECT_EQ(webhook::verify(webhook::sign(other, Id, when, bytes(Body)), bytes(Body), o).error().code(), crypto::errc::verification);
    // the struct copied: the copy's secrets are its own, equal in value
    const webhook::verify_options copy = o;
    ASSERT_EQ(copy.secrets.size(), 2u);
    EXPECT_TRUE(copy.secrets[0] == o.secrets[0]);
    EXPECT_NE(copy.secrets[0].as_span().data(), o.secrets[0].as_span().data());
    EXPECT_TRUE(webhook::verify(webhook::sign(old_secret, Id, when, bytes(Body)), bytes(Body), copy));
    // the verifier keeps the decoded keys, not the secrets: the options may go
    http::response_recorder rec;
    {
        webhook::verify_options gone;
        gone.secrets.push_back(old_secret.clone());
        gone.at = at(Stamp);
        http::server s;
        s.route("POST /h", webhook::verifier(gone).wrap(http::handler([](http::request, http::response_writer w) { w.set_status(204); })));
        auto req = http::test_request("POST", "/h", sgcl::string(Body));
        for (auto [name, value] : webhook::sign(old_secret, Id, when, bytes(Body))) {
            req.set_header(name, value);
        }
        rec.serve(s, req);
    }
    EXPECT_EQ(rec.status(), 204);
    // a moved-from secret is empty: its key is empty, and only an empty
    // secret verifies what it signed
    crypto::secret_text taken = old_secret.clone();
    crypto::secret_text moved = std::move(taken);
    EXPECT_TRUE(taken.empty());
    auto by_empty = webhook::sign(taken, Id, when, bytes(Body));
    EXPECT_FALSE(webhook::verify(by_empty, bytes(Body), o));
    webhook::verify_options empty_one;
    empty_one.secrets.push_back(crypto::secret_text());
    empty_one.at = at(Stamp);
    EXPECT_TRUE(webhook::verify(by_empty, bytes(Body), empty_one));
    EXPECT_TRUE(webhook::verify(webhook::sign(moved, Id, when, bytes(Body)), bytes(Body), o));
}

TEST(HttpWebhook_Tests, VerifierAndSend) {
    const crypto::secret_text secret = webhook::make_secret();
    http::server s;
    std::string got;
    webhook::verify_options trusted;
    trusted.secrets.push_back(secret.clone());
    s.route("POST /hooks", webhook::verifier(trusted).wrap(http::handler([&](http::request r, http::response_writer w) -> async::task<> {
        auto body = co_await r.async_text();   // the body the verifier read, handed on (a handler runs on a worker: never text(), which waits)
        got = std::string(body->as_string_view());
        w.set_status(204);
    })));
    http::test_server ts(s);
    auto c = ts.client();
    auto payload = *encoding::json::parse(R"({"type": "invoice.paid", "data": {"id": 7}})");
    auto r = webhook::send(c, ts.url() + "/hooks", secret, payload);
    ASSERT_TRUE(r);
    EXPECT_EQ(r->status(), 204);
    EXPECT_EQ(got, std::string(payload.to_string().as_string_view()));
    // a wrong secret: 401, the handler not run
    got.clear();
    auto bad = webhook::send(c, ts.url() + "/hooks", webhook::make_secret(), payload);
    ASSERT_TRUE(bad);
    EXPECT_EQ(bad->status(), 401);
    EXPECT_EQ(bad->header("Content-Type"), "application/problem+json");
    (void)bad->text();
    EXPECT_EQ(got, "");
    // no headers at all
    auto plain = c.post(ts.url() + "/hooks", "application/json", "{}");
    ASSERT_TRUE(plain);
    EXPECT_EQ(plain->status(), 401);
    (void)plain->text();
}
