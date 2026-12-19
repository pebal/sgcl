//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// oauth2::detail::cut_secret_members (src/net/oauth2/token_json.h, DESIGN
// 1608): the secret members of a token endpoint's answer cut out of its
// text. The expected rests and values are written by hand from RFC 8259
// (§4 an object's members and their commas, §7 a string's escapes, §8.1
// UTF-8) and held against json::parse, the reference: the rest's tree is
// the whole text's tree without the members cut, and each value is the
// tree's string. Then the boundaries (empty, one member, the members at
// every place, a run of them, escaped keys, duplicates, values that are no
// strings, damaged escapes and UTF-8, a text that is no object), depth on a
// thread of 128 KB, and the token roads of oauth2 that the scanner changed:
// a token that is no string refused, a null one read as none, an error
// answer read as before, the tokens out of raw.
#include <sgcl/core/string.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/encoding/json.h>
#include <sgcl/net/http/server.h>
#include <sgcl/net/oauth2.h>
#include <sgcl/net/socket.h>
#include <src/net/oauth2/token_json.h>
#include <tests/common/small_stack.h>
#include <tests/types.h>

#include <gtest/gtest.h>

#include <atomic>
#include <cstddef>
#include <string>
#include <string_view>

using namespace sgcl;

namespace {
    namespace oauth2 = sgcl::net::oauth2;
    namespace http = sgcl::net::http;
    using oauth2::detail::cut_secret_members;
    using oauth2::detail::CutFault;

    constexpr std::string_view Tokens[] = {"access_token", "refresh_token"};

    std::string text(const string& s) {
        return std::string(s.as_string_view());
    }

    // The whole text's tree without the named members: json::parse's
    // reading of what the cut must leave
    encoding::json without(const encoding::json& whole) {
        encoding::json out = whole;
        for (std::string_view n : Tokens) {
            out = out.erase(string(n));
        }
        return out;
    }

    // The cut held against json::parse of the whole text: the same
    // acceptance, the rest's tree the whole's without the members, each
    // value the tree's string (null and absent: empty)
    void agrees(std::string_view whole_text) {
        SCOPED_TRACE(std::string(whole_text));
        auto whole = encoding::json::parse(whole_text);
        auto cut = cut_secret_members(whole_text, Tokens);
        ASSERT_TRUE(whole) << "the case is valid JSON";
        ASSERT_TRUE(cut);
        auto rest = encoding::json::parse(cut->rest.as_string_view());
        ASSERT_TRUE(rest) << text(cut->rest);
        EXPECT_EQ(*rest, without(*whole)) << text(cut->rest);
        for (size_t k = 0; k < 2; ++k) {
            const encoding::json& v = (*whole)[string(Tokens[k])];
            const std::string want = v.is_string() ? text(v.as_string()) : std::string();
            EXPECT_EQ(std::string(cut->values[k].as_string_view()), want) << Tokens[k];
        }
    }
}

// The members at every place: first, last, alone, between two kept, and
// runs of them from the first member, to the last, and in the middle. The
// rests written by hand (RFC 8259 §4: one comma between two members, none
// before the first nor after the last)
TEST(OAuth2TokenJson_Tests, CutsTheMembersAtEveryPlace) {
    struct Case {
        std::string_view in;
        std::string_view rest;
        std::string_view access;
        std::string_view refresh;
    };
    const Case cases[] = {
        {R"({})", R"({})", "", ""},
        {R"({"x":1})", R"({"x":1})", "", ""},
        {R"({"access_token":"a1"})", R"({})", "a1", ""},
        {R"({"access_token":"a1","x":1})", R"({"x":1})", "a1", ""},
        {R"({"x":1,"access_token":"a1"})", R"({"x":1})", "a1", ""},
        {R"({"x":1,"access_token":"a1","y":2})", R"({"x":1,"y":2})", "a1", ""},
        {R"({"access_token":"a1","refresh_token":"r1"})", R"({})", "a1", "r1"},
        {R"({"access_token":"a1","refresh_token":"r1","x":1})", R"({"x":1})", "a1", "r1"},
        {R"({"x":1,"access_token":"a1","refresh_token":"r1"})", R"({"x":1})", "a1", "r1"},
        {R"({"x":1,"access_token":"a1","refresh_token":"r1","y":2})", R"({"x":1,"y":2})", "a1", "r1"},
        {R"({"refresh_token":"r1","x":1,"access_token":"a1"})", R"({"x":1})", "a1", "r1"},
        {R"({"x":1,"refresh_token":"r1","y":2,"access_token":"a1","z":3})", R"({"x":1,"y":2,"z":3})", "a1", "r1"},
        {" {\n \"access_token\" : \"a1\" ,\n \"x\" : [1, {\"access_token\":\"inner\"}] \n} \r\n", " {\n  \n \"x\" : [1, {\"access_token\":\"inner\"}] \n} \r\n", "a1", ""},   // the member and its comma go, the white space beside them stays
        {R"({"access_token":null,"x":1})", R"({"x":1})", "", ""},
    };
    for (const Case& c : cases) {
        SCOPED_TRACE(std::string(c.in));
        auto cut = cut_secret_members(c.in, Tokens);
        ASSERT_TRUE(cut);
        EXPECT_EQ(text(cut->rest), c.rest);
        EXPECT_EQ(cut->values[0].as_string_view(), c.access);
        EXPECT_EQ(cut->values[1].as_string_view(), c.refresh);
        if (c.in.find("null") == std::string_view::npos) {
            agrees(c.in);
        }
    }
}

// The values decoded (RFC 8259 §7): every two-character escape, \u of one,
// two and three bytes of UTF-8, a surrogate pair (U+1F600: F0 9F 98 80),
// UTF-8 as it came, and a NUL by \u0000; a key compared after its escapes
TEST(OAuth2TokenJson_Tests, DecodesTheValuesAndTheKeys) {
    const std::string_view in = R"({"access_token":"q\"b\\s\/b\bf\fn\nr\rt\tAé€😀é\u0000","refresh_token":""})";
    auto cut = cut_secret_members(in, Tokens);
    ASSERT_TRUE(cut);
    const std::string want = std::string("q\"b\\s/b\bf\fn\nr\rt\tA\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80\xC3\xA9") + std::string(1, '\0');
    EXPECT_EQ(std::string(cut->values[0].as_string_view()), want);
    EXPECT_TRUE(cut->values[1].empty());
    EXPECT_EQ(text(cut->rest), "{}");
    agrees(in);
}

// What the scan refuses, each against json::parse, which refuses it too
// (or, for a value that is no string, reads it, where the cut refuses it as
// a token that is none: RFC 6749 §5.1 makes the tokens strings)
TEST(OAuth2TokenJson_Tests, RefusesWhatIsNoTokenAnswer) {
    struct Case {
        std::string_view in;
        CutFault fault;
        bool parses;   // json::parse's answer
    };
    const Case cases[] = {
        {"", CutFault::syntax, false},
        {"   ", CutFault::syntax, false},
        {"[1]", CutFault::syntax, true},
        {"\"x\"", CutFault::syntax, true},
        {"{", CutFault::syntax, false},
        {R"({"access_token":"a")", CutFault::syntax, false},
        {R"({"access_token":"a",})", CutFault::syntax, false},
        {R"({,"access_token":"a"})", CutFault::syntax, false},
        {R"({"access_token" "a"})", CutFault::syntax, false},
        {R"({"access_token":"a"} x)", CutFault::syntax, false},
        {R"({"access_token":"a"}})", CutFault::syntax, false},
        {R"({"access_token":"a" "x":1})", CutFault::syntax, false},
        {R"({"access_token":"\x"})", CutFault::syntax, false},
        {R"({"access_token":"\u12"})", CutFault::syntax, false},
        {R"({"access_token":"\ud800"})", CutFault::syntax, false},
        {R"({"access_token":"\udc00"})", CutFault::syntax, false},
        {R"({"access_token":"\ud800A"})", CutFault::syntax, false},
        {"{\"access_token\":\"a\x01\"}", CutFault::syntax, false},
        {"{\"access_token\":\"\xC0\xAF\"}", CutFault::syntax, false},
        {"{\"access_token\":\"\xED\xA0\x80\"}", CutFault::syntax, false},
        {"{\"access_token\":\"\xF4\x90\x80\x80\"}", CutFault::syntax, false},
        {"{\"access_token\":\"\xE2\x82\"}", CutFault::syntax, false},
        {R"({"access_token":"a","access_token":"b"})", CutFault::duplicate, false},
        {R"({"access_token":"a","access_token":"b"})", CutFault::duplicate, false},
        {R"({"access_token":5})", CutFault::not_string, true},
        {R"({"refresh_token":{"t":"r"}})", CutFault::not_string, true},
        {R"({"access_token":["a"]})", CutFault::not_string, true},
        {R"({"access_token":true})", CutFault::not_string, true},
    };
    for (const Case& c : cases) {
        SCOPED_TRACE(std::string(c.in));
        auto cut = cut_secret_members(c.in, Tokens);
        ASSERT_FALSE(cut);
        EXPECT_EQ(cut.error(), c.fault);
        EXPECT_EQ(bool(encoding::json::parse(c.in)), c.parses);
    }
}

// What the scan passes over is the rest's parse to judge: a member kept
// with a damaged value, a closing bracket of the other kind, a duplicate of
// a kept key. The cut answers; json::parse of the rest refuses, as it
// refuses the whole
TEST(OAuth2TokenJson_Tests, LeavesTheRestToTheParse) {
    for (std::string_view in : {R"({"access_token":"a","x":[1})", R"({"access_token":"a","x":{"y":1]})", R"({"x":1,"access_token":"a","x":2})",
                                R"({"access_token":"a","x":"\q"})", R"({"access_token":"a","x":tru})"}) {
        SCOPED_TRACE(std::string(in));
        auto cut = cut_secret_members(in, Tokens);
        EXPECT_FALSE(encoding::json::parse(in));
        if (cut) {
            EXPECT_EQ(cut->values[0].as_string_view(), "a");
            EXPECT_FALSE(encoding::json::parse(cut->rest.as_string_view())) << text(cut->rest);
        }
    }
    // a key that cannot be a name (longer than the longest, past ASCII, a
    // damaged escape) is kept as it came
    auto kept = cut_secret_members(R"({"access_token_and_more_than_thirty_two":"a","áccess_token":"b","access\u00_token":"c"})", Tokens);
    ASSERT_TRUE(kept);
    EXPECT_TRUE(kept->values[0].empty());
    EXPECT_EQ(text(kept->rest), R"({"access_token_and_more_than_thirty_two":"a","áccess_token":"b","access\u00_token":"c"})");
}

// At most three names; fewer names cut fewer members; none cuts none
TEST(OAuth2TokenJson_Tests, CutsOnlyTheNamesGiven) {
    constexpr std::string_view device[] = {"device_code"};
    auto d = cut_secret_members(R"({"device_code":"dc","access_token":"a"})", device);
    ASSERT_TRUE(d);
    EXPECT_EQ(d->values[0].as_string_view(), "dc");
    EXPECT_EQ(text(d->rest), R"({"access_token":"a"})");
    auto none = cut_secret_members(R"({"access_token":"a"})", span<const std::string_view>());
    ASSERT_TRUE(none);
    EXPECT_EQ(text(none->rest), R"({"access_token":"a"})");
    constexpr std::string_view four[] = {"a", "b", "c", "d"};
    auto past = cut_secret_members(R"({"a":"1","b":"2","c":"3","d":"4"})", four);
    ASSERT_TRUE(past);
    EXPECT_EQ(text(past->rest), R"({"d":"4"})") << "the fourth name is not read";
}

// A nesting of 200 000 levels beside the token, on a thread of 128 KB: the
// scan counts brackets (no recursion), the token cut, and the rest's parse
// refuses the depth past its 512 levels
TEST(OAuth2TokenJson_Tests, DeepNestingOnASmallStack) {
    std::string in = R"({"access_token":"a1","x":)";
    in.append(200000, '[');
    in.append(200000, ']');
    in += '}';
    bool cut_ok = false, token_ok = false, rest_refused = false;
    small_stack::on_stack([&] {
        auto cut = cut_secret_members(in, Tokens);
        cut_ok = bool(cut);
        if (cut) {
            token_ok = cut->values[0].as_string_view() == "a1";
            rest_refused = !encoding::json::parse(cut->rest.as_string_view());
        }
    }, 128 * 1024);
    EXPECT_TRUE(cut_ok);
    EXPECT_TRUE(token_ok);
    EXPECT_TRUE(rest_refused);
}

// The scan's work is one pass: n against 4n members kept, the rest's size
// exact (no slack: the text less the cut)
TEST(OAuth2TokenJson_Tests, TheRestIsTheTextLessTheCut) {
    for (size_t n : {size_t(1000), size_t(4000)}) {
        std::string in = R"({"access_token":"tok")";
        for (size_t i = 0; i < n; ++i) {
            in += ",\"k" + std::to_string(i) + "\":[\"x\"]";
        }
        in += '}';
        auto cut = cut_secret_members(in, Tokens);
        ASSERT_TRUE(cut);
        EXPECT_EQ(cut->rest.size(), in.size() - std::string_view(R"("access_token":"tok",)").size());
    }
}

// --- the token roads -----------------------------------------------------------

namespace {
    // A token endpoint of the library's server answering one canned body
    struct Endpoint {
        http::server srv;
        net::listener l = net::tcp::listen("127.0.0.1:0");
        async::task<expected<void, io::error>> serving;
        std::atomic<int> asked{0};

        Endpoint(int status, std::string body) {
            srv.route("/", [this, status, body](http::request, http::response_writer w) {
                ++asked;
                w.set_status(status);
                w.set_header("Content-Type", "application/json");
                (void)w.write(string(std::string_view(body)));
            });
            serving = async::spawn(srv.async_serve(l));
        }

        ~Endpoint() {
            srv.close();
            (void)serving.wait();
        }

        oauth2::config config() const {
            oauth2::config c;
            c.client_id = "c";
            c.client_secret = "s";
            c.endpoints.token = string("http://127.0.0.1:" + std::to_string(l.local_endpoint().port()) + "/token");
            c.endpoints.device_authorization = c.endpoints.token;
            return c;
        }
    };
}

// A 2xx whose token is no string: invalid_response, as the old reading's
// "no access_token" was for an access token; a refresh token no string is
// refused now (RFC 6749 §5.1: both strings), where it was read as none
TEST(OAuth2TokenJson_Tests, ATokenThatIsNoStringIsRefused) {
    for (const char* body : {R"({"access_token":5,"token_type":"Bearer"})", R"({"access_token":"a","refresh_token":{"x":1}})"}) {
        SCOPED_TRACE(body);
        Endpoint e(200, body);
        auto c = e.config();
        auto t = c.client_credentials();
        ASSERT_FALSE(t);
        EXPECT_EQ(text(t.error().code()), "invalid_response");
        c.http.close();
    }
}

// A null refresh token is none (as Go's decoding of a string field reads
// null); the tokens are out of raw, the server's own members in it; a
// duplicate token, as json::parse refuses a duplicate key, is a malformed
// answer; an error answer reads as before
TEST(OAuth2TokenJson_Tests, TheAnswersRead) {
    {
        Endpoint e(200, R"({"access_token":"a1","refresh_token":null,"token_type":"bearer","tenant":"eu","expires_in":60})");
        auto c = e.config();
        auto t = c.client_credentials();
        ASSERT_TRUE(t) << text(t.error().message());
        EXPECT_EQ(t->access_token.as_string_view(), "a1");
        EXPECT_TRUE(t->refresh_token.empty());
        EXPECT_FALSE(t->raw.contains(string("access_token")));
        EXPECT_FALSE(t->raw.contains(string("refresh_token")));
        EXPECT_EQ(text(t->raw["tenant"].as_string()), "eu");
        EXPECT_EQ(text(t->token_type), "bearer");
        EXPECT_TRUE(t->expiry.has_value());
        c.http.close();
    }
    {
        Endpoint e(200, R"({"access_token":"a","access_token":"b"})");
        auto c = e.config();
        auto t = c.client_credentials();
        ASSERT_FALSE(t);
        ASSERT_TRUE(t.error().transport());
        EXPECT_EQ(t.error().transport()->code(), net::errc::malformed_response);
        c.http.close();
    }
    {
        Endpoint e(400, R"({"error":"invalid_client","error_description":"no such client"})");
        auto c = e.config();
        auto t = c.client_credentials();
        ASSERT_FALSE(t);
        EXPECT_EQ(text(t.error().code()), "invalid_client");
        EXPECT_EQ(text(t.error().description()), "no such client");
        EXPECT_EQ(t.error().status(), 400);
        c.http.close();
    }
    {
        // the device code read into its secret_text, the rest of the answer as before
        Endpoint e(200, R"({"device_code":"d\"c","user_code":"U-1","verification_uri":"http://as/d","interval":2})");
        auto c = e.config();
        auto d = c.device_authorize();
        ASSERT_TRUE(d) << text(d.error().message());
        static_assert(std::is_same_v<decltype(d->device_code), crypto::secret_text>);
        EXPECT_EQ(d->device_code.as_string_view(), "d\"c");
        EXPECT_EQ(text(d->user_code), "U-1");
        EXPECT_EQ(d->interval, duration(std::chrono::seconds(2)));
        // a copy of the struct copies the code into storage of its own
        const oauth2::device_authorization copy = *d;
        EXPECT_EQ(copy.device_code.as_string_view(), "d\"c");
        EXPECT_NE(copy.device_code.as_string_view().data(), d->device_code.as_string_view().data());
        c.http.close();
    }
}

// pkce's verifier is a secret_text (RFC 7636 §4.1): 43 characters of
// base64url, its challenge the S256 of it; a copy is its own storage
TEST(OAuth2TokenJson_Tests, PkceVerifierIsASecret) {
    const oauth2::pkce p = oauth2::pkce::generate();
    static_assert(std::is_same_v<decltype(p.verifier), crypto::secret_text>);
    EXPECT_EQ(p.verifier.size(), 43u);
    for (char ch : p.verifier.as_string_view()) {
        EXPECT_TRUE((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '-' || ch == '_') << ch;
    }
    const oauth2::pkce copy = p;
    EXPECT_EQ(copy.verifier, p.verifier);
    EXPECT_NE(copy.verifier.as_string_view().data(), p.verifier.as_string_view().data());
    EXPECT_EQ(copy.challenge, p.challenge);
}
