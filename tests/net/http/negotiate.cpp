//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Proactive negotiation (request::accepts, accepts_language; the codings of
// precompressed files) and problem details (RFC 9457): the RFCs' examples,
// derived by hand from their text, the bounds of the fields, the JSON and
// XML forms, binding errors as problems, w.problem by the request's Accept.
#include <tests/types.h>
#include <sgcl/net/http/http.h>
#include <sgcl/net/http/problem.h>
// the library's own (DESIGN 571 point 2: src/, never installed)
#include <src/net/http/detail/negotiate.h>

#include <string>

using namespace sgcl;

namespace {
    namespace http = sgcl::net::http;

    http::request with(std::initializer_list<std::pair<const char*, const char*>> fields) {
        http::request r = http::test_request("GET", "/");
        for (auto& f : fields) {
            r.headers().add(f.first, f.second);
        }
        return r;
    }

    // The offer the Accept field chooses
    std::string choose(const char* accept, std::initializer_list<sgcl::string> offers) {
        auto r = with({{"Accept", accept}});
        return std::string(r.accepts(offers).as_string_view());
    }

    struct Person {
        sgcl::string name;
        int age = 0;

        void describe(field_list& f) {
            f.add("name", name);
            f.add("age", age);
        }
    };
}

TEST(HttpNegotiate_Tests, Rfc9110MediaRangesExample) {
    // RFC 9110 §12.5.1: "text/html and text/x-c are the equally preferred
    // media types, but if they do not exist, then send the text/x-dvi
    // representation, and if that does not exist, send the text/plain
    // representation"
    auto r = with({{"Accept", "text/plain; q=0.5, text/html, text/x-dvi; q=0.8, text/x-c"}});
    EXPECT_EQ(r.accepts({"text/plain", "text/x-dvi", "text/x-c", "text/html"}), "text/x-c");   // equal to html: the first offered
    EXPECT_EQ(r.accepts({"text/plain", "text/x-dvi"}), "text/x-dvi");
    EXPECT_EQ(r.accepts({"text/plain", "image/png"}), "text/plain");
    EXPECT_EQ(r.accepts({"image/png"}), "");
    // "audio/*; q=0.2, audio/basic": audio/basic preferred, any audio after it
    EXPECT_EQ(choose("audio/*; q=0.2, audio/basic", {"audio/mpeg", "audio/basic"}), "audio/basic");
    EXPECT_EQ(choose("audio/*; q=0.2, audio/basic", {"audio/mpeg", "video/mp4"}), "audio/mpeg");
}

TEST(HttpNegotiate_Tests, Rfc9110Table5Qualities) {
    // Table 5's qualities for its Accept, read pairwise: the heavier offer of
    // each pair wins, the lighter first offered
    const char* a = "text/*;q=0.3, text/plain;q=0.7, text/plain;format=flowed, text/plain;format=fixed;q=0.4, */*;q=0.5";
    // text/plain;format=flowed 1 > text/plain 0.7
    EXPECT_EQ(choose(a, {"text/plain", "text/plain;format=flowed"}), "text/plain;format=flowed");
    // text/plain 0.7 > image/jpeg 0.5
    EXPECT_EQ(choose(a, {"image/jpeg", "text/plain"}), "text/plain");
    // image/jpeg 0.5 > text/plain;format=fixed 0.4
    EXPECT_EQ(choose(a, {"text/plain;format=fixed", "image/jpeg"}), "image/jpeg");
    // text/plain;format=fixed 0.4 > text/html 0.3
    EXPECT_EQ(choose(a, {"text/html", "text/plain;format=fixed"}), "text/plain;format=fixed");
    // text/html;level=3: the table says 0.7, but no range of this Accept
    // names text/html; text/* (0.3) is its most specific match (the row is
    // RFC 7231's, whose Accept differed: a known erratum of the table). So
    // image/jpeg (0.5) beats it
    EXPECT_EQ(choose(a, {"text/html;level=3", "image/jpeg"}), "image/jpeg");
    // precedence: text/plain;format=flowed > text/plain > text/* > */*
    const char* p = "text/*;q=0.2, text/plain;q=0.4, text/plain;format=flowed;q=0.6, */*;q=0.1";
    EXPECT_EQ(choose(p, {"text/plain", "text/plain;format=flowed"}), "text/plain;format=flowed");
    EXPECT_EQ(choose(p, {"text/css", "text/plain"}), "text/plain");
    EXPECT_EQ(choose(p, {"image/gif", "text/css"}), "text/css");
}

TEST(HttpNegotiate_Tests, ZeroExcludesAndTiesKeepTheOfferOrder) {
    EXPECT_EQ(choose("application/json;q=0, */*", {"application/json", "text/html"}), "text/html");
    EXPECT_EQ(choose("application/json;q=0", {"application/json"}), "");
    EXPECT_EQ(choose("*/*", {"b/b", "a/a"}), "b/b");
    EXPECT_EQ(choose("a/a;q=0.5, b/b;q=0.5", {"b/b", "a/a"}), "b/b");
    // q anywhere among the parameters is the weight (RFC 9110 §12.5.1)
    EXPECT_EQ(choose("text/plain;q=0.2;format=flowed, text/html;q=0.3", {"text/plain;format=flowed", "text/html"}), "text/html");
    // a bad q leaves the element out
    EXPECT_EQ(choose("text/html;q=2, text/plain;q=0.1", {"text/html", "text/plain"}), "text/plain");
    EXPECT_EQ(choose("text/html;q=0.0001", {"text/html"}), "");
    // case: types without regard to it
    EXPECT_EQ(choose("TEXT/HTML", {"text/html"}), "text/html");
    // "*/html" is no media range
    EXPECT_EQ(choose("*/html", {"text/html"}), "");
    // a quoted comma stays inside its element
    EXPECT_EQ(choose("text/x;a=\"1,2\";q=0.9, text/y;q=0.8", {"text/y", "text/x;a=\"1,2\""}), "text/x;a=\"1,2\"");
}

TEST(HttpNegotiate_Tests, BoundsOfTheField) {
    // no field: the first offered; an empty list of offers: ""
    auto none = http::test_request("GET", "/");
    EXPECT_EQ(none.accepts({"application/json", "text/html"}), "application/json");
    EXPECT_EQ(none.accepts(vector<sgcl::string>()), "");
    // past 8 KiB: as no field
    std::string big = "text/html;q=0";
    while (big.size() <= net::http::detail::AcceptFieldMax) {
        big += ", x/y";
    }
    auto r = with({{"Accept", big.c_str()}});
    EXPECT_EQ(r.accepts({"text/html"}), "text/html");
    // at most 64 ranges read: the 65th, which would allow it, is not
    std::string many;
    for (int i = 0; i < 64; ++i) {
        many += "x/a" + std::to_string(i) + ", ";
    }
    many += "text/html";
    EXPECT_EQ(choose(many.c_str(), {"text/html"}), "");
    // two fields are one list
    auto two = with({{"Accept", "text/html;q=0.1"}, {"Accept", "application/json"}});
    EXPECT_EQ(two.accepts({"text/html", "application/json"}), "application/json");
}

TEST(HttpNegotiate_Tests, LanguageLookupRfc4647) {
    // RFC 4647 §3.4 (from memory: the RFC's text is not on disk): the
    // range shortened from its end until a tag is it
    auto r = with({{"Accept-Language", "zh-Hant-CN-x-private1-private2, en;q=0.5"}});
    EXPECT_EQ(r.accepts_language({"en", "zh-Hant"}), "zh-Hant");      // -x-private1-private2, -CN off ("x" single, off with them)
    EXPECT_EQ(r.accepts_language({"en", "zh"}), "zh");
    EXPECT_EQ(r.accepts_language({"en", "fr"}), "en");
    EXPECT_EQ(r.accepts_language({"fr"}), "");
    // lookup never widens a range: "en" does not take "en-GB"
    auto en = with({{"Accept-Language", "en"}});
    EXPECT_EQ(en.accepts_language({"en-GB"}), "");
    // weights, then the order; q=0 never; "*" the first offered
    auto w = with({{"Accept-Language", "de;q=0.4, fr-CH, fr;q=0.9, en;q=0"}});
    EXPECT_EQ(w.accepts_language({"en", "de", "fr"}), "fr");
    EXPECT_EQ(w.accepts_language({"en", "de"}), "de");
    EXPECT_EQ(w.accepts_language({"en"}), "");
    // "*" is skipped by lookup (RFC 4647 §3.4): nothing matched, the default ("")
    auto star = with({{"Accept-Language", "pl, *;q=0.1"}});
    EXPECT_EQ(star.accepts_language({"en", "de"}), "");
    EXPECT_EQ(star.accepts_language({"en", "pl"}), "pl");
    EXPECT_EQ(with({{"Accept-Language", "*"}}).accepts_language({"en"}), "");
    // §3.4's example list and its fallback, then the default
    auto fr = with({{"Accept-Language", "fr-FR, zh-Hant;q=0.9"}});
    EXPECT_EQ(fr.accepts_language({"zh", "fr"}), "fr");
    EXPECT_EQ(fr.accepts_language({"zh", "ja"}), "zh");
    EXPECT_EQ(fr.accepts_language({"ja"}), "");
    // a single digit subtag goes with the one after it, as a letter does
    EXPECT_EQ(with({{"Accept-Language", "de-CH-1-abc"}}).accepts_language({"de-CH"}), "de-CH");
    // no field: the first offered
    EXPECT_EQ(http::test_request("GET", "/").accepts_language({"pl", "en"}), "pl");
}

TEST(HttpNegotiate_Tests, LanguageBasicFiltering) {
    // RFC 4647 §3.3.1 (RFC 9110 §12.5.4's example: "da, en-gb;q=0.8,
    // en;q=0.7": Danish, then British English, then any English)
    auto r = with({{"Accept-Language", "da, en-gb;q=0.8, en;q=0.7"}});
    EXPECT_EQ(r.accepts_languages({"en-US", "en-GB", "da", "fr", "en"}), (vector<sgcl::string>{"da", "en-GB", "en-US", "en"}));
    // a range is a prefix up to a "-" only: "en" takes "en-US", not "eng"
    EXPECT_EQ(with({{"Accept-Language", "en"}}).accepts_languages({"eng", "en-US", "EN"}), (vector<sgcl::string>{"en-US", "EN"}));
    // the longest matching range decides: q=0 excludes "de-AT" alone
    auto z = with({{"Accept-Language", "de, de-AT;q=0, *;q=0.1"}});
    EXPECT_EQ(z.accepts_languages({"de-AT", "de-DE", "fr"}), (vector<sgcl::string>{"de-DE", "fr"}));
    // no field: all, in order; an empty one: none
    EXPECT_EQ(http::test_request("GET", "/").accepts_languages({"pl", "en"}), (vector<sgcl::string>{"pl", "en"}));
    EXPECT_EQ(with({{"Accept-Language", ""}}).accepts_languages({"pl"}), vector<sgcl::string>());
}

TEST(HttpNegotiate_Tests, CodingsOfPrecompressedFiles) {
    using namespace net::http::detail;
    auto coding = [](const char* ae, unsigned avail) {
        http::headers h;
        if (ae) {
            h.add("Accept-Encoding", ae);
        }
        return best_coding(h, avail);
    };
    const unsigned all = CodingBr | CodingZstd | CodingGzip;
    EXPECT_EQ(coding(nullptr, all), 0u);                                   // no field: identity
    EXPECT_EQ(coding("gzip, deflate, br, zstd", all), CodingBr);           // equal q: br, zstd, gzip
    EXPECT_EQ(coding("gzip, deflate, zstd", all), CodingZstd);
    EXPECT_EQ(coding("gzip;q=1, br;q=0.5", all), CodingGzip);              // heavier first
    EXPECT_EQ(coding("br;q=0, *", all), CodingZstd);                       // br excluded, the rest by *
    EXPECT_EQ(coding("br", CodingGzip), 0u);                               // what the file has
    EXPECT_EQ(coding("x-gzip", CodingGzip), CodingGzip);
    EXPECT_EQ(coding("gzip;q=0.5, identity", CodingGzip), 0u);             // identity named heavier
    EXPECT_EQ(coding("*;q=0", all), 0u);
    EXPECT_EQ(coding("", all), 0u);
}

TEST(HttpProblem_Tests, JsonFormMembers) {
    http::problem p;
    p.type = "https://example.com/probs/out-of-credit";
    p.title = "You do not have enough credit.";
    p.detail = "Your current balance is 30, but that costs 50.";
    p.instance = "/account/12345/msgs/abc";
    p.extensions = *encoding::json::parse(R"({"balance": 30, "accounts": ["/account/12345", "/account/67890"], "status": 1})");
    auto j = *encoding::json::parse(p.to_json(403));
    // RFC 9457 §3's example, members compared after parsing
    EXPECT_EQ(j["type"].as_string(), "https://example.com/probs/out-of-credit");
    EXPECT_EQ(j["title"].as_string(), "You do not have enough credit.");
    EXPECT_EQ(j["detail"].as_string(), "Your current balance is 30, but that costs 50.");
    EXPECT_EQ(j["instance"].as_string(), "/account/12345/msgs/abc");
    EXPECT_EQ(j["status"].as_int(0), 403);                    // the extension's "status" left out
    EXPECT_EQ(j["balance"].as_int(0), 30);
    EXPECT_EQ(j["accounts"].size(), 2u);
    // about:blank: the reason phrase as title; empty members not written
    auto b = *encoding::json::parse(http::problem().to_json(404));
    EXPECT_EQ(b["type"].as_string(), "about:blank");
    EXPECT_EQ(b["title"].as_string(), "Not Found");
    EXPECT_FALSE(b.contains("detail"));
    EXPECT_FALSE(b.contains("instance"));
    // a type of its own with no title: none written
    http::problem t;
    t.type = "https://example.com/x";
    EXPECT_FALSE(encoding::json::parse(t.to_json(400))->contains("title"));
}

TEST(HttpProblem_Tests, XmlFormAppendixB) {
    http::problem p;
    p.type = "https://example.com/probs/out-of-credit";
    p.title = "You do not have enough credit.";
    p.detail = "Your current balance is 30, but that costs 50.";
    p.instance = "https://example.net/account/12345/msgs/abc";
    p.extensions = *encoding::json::parse(R"({"balance": 30, "accounts": ["https://example.net/account/12345", "https://example.net/account/67890"], "1bad": 1, "xmlno": 2, "a<b": 3})");
    // RFC 9457 Appendix B's example, its whitespace aside
    EXPECT_EQ(p.to_xml(403),
              "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<problem xmlns=\"urn:ietf:rfc:7807\">"
              "<type>https://example.com/probs/out-of-credit</type><title>You do not have enough credit.</title>"
              "<detail>Your current balance is 30, but that costs 50.</detail><status>403</status>"
              "<instance>https://example.net/account/12345/msgs/abc</instance><balance>30</balance>"
              "<accounts><i>https://example.net/account/12345</i><i>https://example.net/account/67890</i></accounts></problem>");
    // text escaped; an object nested as elements
    http::problem q;
    q.detail = "a < b & c";
    q.extensions = *encoding::json::parse(R"({"o": {"k": [true, null]}})");
    EXPECT_EQ(q.to_xml(400), "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<problem xmlns=\"urn:ietf:rfc:7807\"><type>about:blank</type>"
                             "<title>Bad Request</title><detail>a &lt; b &amp; c</detail><status>400</status><o><k><i>true</i><i></i></k></o></problem>");
    // names an element cannot carry left out: a prefix no declaration binds
    // (the problem_fuzz harness's "ac:ounts"), a character past ASCII
    http::problem r;
    r.extensions = *encoding::json::parse(R"({"ac:ounts": 1, "×": 2, "ok": 3})");
    EXPECT_EQ(r.to_xml(400), "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<problem xmlns=\"urn:ietf:rfc:7807\"><type>about:blank</type>"
                             "<title>Bad Request</title><status>400</status><ok>3</ok></problem>");
}

TEST(HttpProblem_Tests, DeepExtensionsWithoutRecursion) {
    // 100 000 arrays inside one another: the XML writer's stack is its own
    std::string text(100000, '[');
    text += std::string(100000, ']');
    encoding::json::options o;
    o.max_depth = 200000;
    http::problem p;
    p.extensions = encoding::json::object({{"deep", *encoding::json::parse(sgcl::string(text), o)}});
    const auto xml = p.to_xml(400);
    EXPECT_GT(xml.size(), 600000u);
}

TEST(HttpProblem_Tests, ParseIgnoresMembersOfTheWrongType) {
    auto p = http::problem::parse(R"({"type": 5, "title": "T", "status": 409, "detail": ["x"], "instance": "/i", "balance": 30})");
    ASSERT_TRUE(p);
    EXPECT_EQ(p->type, "about:blank");   // §3.1: ignored, the default
    EXPECT_EQ(p->title, "T");
    EXPECT_EQ(p->status, 409);
    EXPECT_EQ(p->detail, "");
    EXPECT_EQ(p->instance, "/i");
    EXPECT_EQ(p->extensions["balance"].as_int(0), 30);
    EXPECT_FALSE(http::problem::parse("[1]"));
    EXPECT_FALSE(http::problem::parse("{"));
    // round trip
    http::problem q;
    q.title = "x";
    q.detail = "y";
    q.extensions = encoding::json::object({{"n", 1}});
    auto back = http::problem::parse(q.to_json(418));
    ASSERT_TRUE(back);
    EXPECT_EQ(back->title, "x");
    EXPECT_EQ(back->detail, "y");
    EXPECT_EQ(back->status, 418);
    EXPECT_EQ(back->extensions["n"].as_int(0), 1);
}

TEST(HttpProblem_Tests, BindingErrorsAsProblems) {
    // a JSON value of the wrong type: 422, its pointer
    auto r = http::test_request("POST", "/", R"({"name": "a", "age": "old"})");
    auto bad = r.json<Person>();
    ASSERT_FALSE(bad);
    auto p = http::problem::from(bad.error());
    EXPECT_EQ(p.status, 422);
    ASSERT_TRUE(p.extensions["errors"].is_array());
    EXPECT_EQ(p.extensions["errors"][0]["pointer"].as_string(), "#/age");
    EXPECT_FALSE(p.extensions["errors"][0]["detail"].as_string().empty());
    // not JSON at all: 400
    auto r2 = http::test_request("POST", "/", "{nope");
    auto p2 = http::problem::from(r2.json<Person>().error());
    EXPECT_EQ(p2.status, 400);
    EXPECT_FALSE(p2.detail.empty());
    // a form's field: 422 and its name
    auto r3 = http::test_request("GET", "/?age=x");
    auto p3 = http::problem::from(r3.query<Person>().error());
    EXPECT_EQ(p3.status, 422);
    EXPECT_EQ(p3.extensions["errors"][0]["pointer"].as_string(), "#/age");
    // past the limit: 413
    auto r4 = http::test_request("POST", "/", R"({"name": "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"})");
    EXPECT_EQ(http::problem::from(r4.json<Person>(8).error()).status, 413);
}

TEST(HttpProblem_Tests, WriterNegotiatesTheForm) {
    http::server s;
    s.route("/", [](http::request, http::response_writer w) {
        w.write("dropped");
        w.problem(404);
    });
    // a handler that reads the body is a task (it runs on a worker): the
    // async_ form, never json(), which blocks the thread (DESIGN 846)
    s.route("/bind", [](http::request r, http::response_writer w) -> async::task<> {
        auto v = co_await r.async_json<Person>();
        if (!v) {
            w.problem(v.error());
        }
    });
    {
        http::response_recorder rec;
        rec.serve(s, http::test_request("GET", "/"));
        EXPECT_EQ(rec.status(), 404);
        EXPECT_EQ(rec.header("Content-Type"), "application/problem+json");
        EXPECT_EQ(encoding::json::parse(rec.body())->operator[]("title").as_string(), "Not Found");
    }
    {
        auto r = http::test_request("GET", "/");
        r.headers().add("Accept", "application/xml, application/json;q=0.5");
        http::response_recorder rec;
        rec.serve(s, r);
        EXPECT_EQ(rec.header("Content-Type"), "application/problem+xml");
        EXPECT_TRUE(rec.body().as_string_view().starts_with("<?xml"));
    }
    {
        auto r = http::test_request("POST", "/bind", R"({"age": true})");
        http::response_recorder rec;
        rec.serve(s, r);
        EXPECT_EQ(rec.status(), 422);
        EXPECT_EQ(encoding::json::parse(rec.body())->operator[]("errors")[0]["pointer"].as_string(), "#/age");
    }
    // over a server: the request's Accept reaches the writer
    http::test_server ts(s);
    auto c = ts.client();
    http::request q(sgcl::string("GET"), ts.url() + "/");
    q.set_header(sgcl::string("Accept"), sgcl::string("application/problem+xml"));
    auto resp = c.send(q);
    ASSERT_TRUE(resp);
    EXPECT_EQ(resp->status(), 404);
    EXPECT_EQ(resp->header("Content-Type"), "application/problem+xml");
    (void)resp->text();
}
