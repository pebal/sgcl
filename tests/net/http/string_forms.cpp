//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The text forms of http (DESIGN 962, 973): what only reads its text (a
// lookup by name, a parse, a path opened and closed in the call, a text
// written or sent before the call returns) takes a string_view, so every
// text a caller holds passes as it is, and a text built per call (a
// document node, a class with as_string() alone) passes through its
// as_string(), spelled at the call. What keeps its text (a field set, a
// URL, a body, a realm) or hands it to a callee that keeps it (a
// coroutine, a server's serve) takes const string&, which a
// std::string_view reaches only through string(sv) (DESIGN 985). The
// literal constructor of a cookie refuses a null pointer and a literal 0,
// which a string_view takes in C++20, and reads a char array to its first
// NUL or its end.
#include <sgcl/core/mixin/text.h>
#include <sgcl/encoding/json.h>
#include <sgcl/io/file.h>
#include <sgcl/net/http.h>
#include <sgcl/txt/stencil_set.h>
#include <tests/common/text_kinds.h>
#include <tests/expected_access.h>
#include <tests/types.h>

#include <gtest/gtest.h>

#include <string>
#include <string_view>
#include <type_traits>

namespace {
    using namespace sgcl;
    namespace http = sgcl::net::http;

    struct Viewed : sgcl::mixin::text<Viewed> {   // a text of the program's with a view
        using families = sgcl::families<sgcl::family::text>;
        char chars[16] = "content-type";
        string_view as_string_view() const noexcept { return chars; }
    };

    struct Built : sgcl::mixin::text<Built> {   // a text built per call: no view
        using families = sgcl::families<sgcl::family::text>;
        string as_string() const { return string("content-type"); }
    };

    struct Handler {
        void operator()(http::request, http::response_writer) const {}
    };

    // The forms that read their text and keep nothing of it
    template<class A>
    concept HeadReads = requires(const A& a, const http::headers& h, http::headers& m, const http::request& r, const http::response& res,
                                 const http::response_recorder& rec, http::session& s, http::request& rw) {
        h.get(a); h.get_all(a); h.contains(a); m.erase(a); h.date(a);
        r.header(a); r.path_value(a); r.query(a); r.cookie(a); rw.set_basic_auth(a, a);
        res.header(a); rec.header(a);
        s.get(a); s.contains(a); s.erase(a);
    };

    template<class A>
    concept WriteReads = requires(const A& a, http::response_writer& w, const http::request& r, const http::event_stream& e, const http::websocket& ws,
                                  const io::file& f, const slice<const byte>& b, const txt::html_stencil_set& set, const txt::value& v) {
        w.write(a); w.error(500, a); w.html(set, a, v);
        e.comment(a); e.async_comment(a); ws.send(a);
        http::serve_content(r, w, a, f); http::serve_content(r, w, a, b);
    };

    template<class A>
    concept OtherReads = requires(const A& a, const http::cookie_jar& j, const io::reader& in, const http::assets& as, const http::cache& c,
                                  http::server& srv, const Handler& h) {
        http::cookie::parse(a); http::cookie(a);
        j.remove(a, a, a); j.remove(a); j.save(a); j.load(a); j.load_json(a);
        http::problem::parse(a);
        http::multipart_reader(in, a); http::multipart_reader(in, a, http::multipart_reader::limits());
        srv.route(a, h);
        as.url(a); as.integrity(a); as.preload(a); as.preload_links(a); as.early_hints(a);
        c.erase(a);
        http::public_suffix(a); http::registrable_domain(a); http::is_public_suffix(a);
        http::public_suffix(a, http::suffix_rules::icann); http::registrable_domain(a, http::suffix_rules::icann);
        http::is_public_suffix(a, http::suffix_rules::icann);
        http::test_request("GET", "/", a);
    };

    // What keeps its text, or hands it to a callee that keeps it, takes
    // const string&: a text built per call reaches it through its string
    template<class A>
    concept KeptForms = requires(const A& a, http::headers& m, http::request& r, http::response_writer& w, const http::client& cl,
                                 const http::event_stream& e, const http::websocket& ws, http::session& s, const time::datetime& t,
                                 const crypto::secret_text& pw) {
        m.set(a, a); m.add(a, a); m.set_date(a, t);
        http::request(a, a); r.set_header(a, a); r.add_header(a, a); r.set_body(a); r.set_credentials(a, "pw"); r.set_credentials(a, pw);
        r.set_url(a);
        w.set_header(a, a); w.add_header(a, a); w.redirect(a);
        http::cookie(a, a); http::form::part(a, a); http::form::file(a, a); http::form::file(a, a, a);
        cl.get(a); cl.head(a); cl.post(a, a, a);
        e.send(a); http::event_source(a); ws.close(1000, a); http::websocket::connect(a);
        s.set(a, a);
        http::file_server(a); http::serve(a, a); http::cache::on_disk(a); http::serve_file(r, w, a);
        http::test_request(a, a);
        http::basic_auth(a, [](const string&, string_view) { return true; });
    };

    template<template<class> class C>
    constexpr bool every_text = C<const char*>::value && C<char*>::value && C<char[8]>::value && C<std::string>::value
                             && C<std::string_view>::value && C<string>::value && C<string_slice>::value && C<Viewed>::value;

    // the texts a const string& takes implicitly: every one but a
    // std::string_view, which DESIGN 985 makes explicit
    template<template<class> class C>
    constexpr bool kept_text = C<const char*>::value && C<char*>::value && C<char[8]>::value && C<std::string>::value
                            && C<string>::value && C<string_slice>::value && C<Viewed>::value;

    template<class A> struct HR { static constexpr bool value = HeadReads<A>; };
    template<class A> struct WR { static constexpr bool value = WriteReads<A>; };
    template<class A> struct OR { static constexpr bool value = OtherReads<A>; };
    template<class A> struct KF { static constexpr bool value = KeptForms<A>; };

    template<class A>
    concept ServesFile = requires(const A& a, const http::request& r, http::response_writer& w) { http::serve_file(r, w, a); };

    template<class T>
    concept FromZero = requires { T(0); };

    template<class T>
    concept FromNull = requires { T(nullptr); };

    template<class D>
    concept NodeLooksUp = requires(const D& j, const http::headers& h) { h.get(j); };

    // A NUL-less array with text after it that changes the answer, were it
    // read past its end
    struct Unterminated {
        char field[3] = {'a', '=', '1'};
        char after[9] = "; Secure";
    };
    static_assert(sizeof(Unterminated) == 12);
}

TEST(HttpStringForms_Tests, ReadOnlyFormsTakeEveryText) {
    static_assert(every_text<HR> && every_text<WR> && every_text<OR>);
    static_assert(!HeadReads<Built> && !WriteReads<Built> && !OtherReads<Built>);
    static_assert(!HeadReads<int*> && !OtherReads<double>);
    // a document node is a text built per call: its as_string() at the call
    static_assert(!NodeLooksUp<encoding::json>);
    static_assert(requires(const encoding::json& j, const http::headers& h, const http::request& r) {
        h.get(j.as_string()); r.cookie(j.as_string()); http::cookie::parse(j.as_string());
    });
}

TEST(HttpStringForms_Tests, KeptFormsStayStrings) {
    static_assert(kept_text<KF> && KeptForms<Built>);
    // a std::string_view reaches them through string(sv), a copy spelled at
    // the call: string converts from a view only explicitly (DESIGN 985)
    static_assert(!KeptForms<std::string_view> && !std::is_convertible_v<std::string_view, string>);
    static_assert(requires(std::string_view sv) { requires KeptForms<decltype(string(sv))>; });
    static_assert(!KeptForms<std::nullptr_t>);
    // serve_file's path becomes the io::file's name the writer keeps (DESIGN 973): a view reaches it only as string(sv)
    static_assert(!ServesFile<std::string_view> && ServesFile<string> && ServesFile<const char*>);
}

// The forms by their signatures: the lookups a view, the setters a string
TEST(HttpStringForms_Tests, TheSignatures) {
    static_assert(std::is_same_v<decltype(&http::headers::get), string (http::headers::*)(string_view) const noexcept>);
    static_assert(std::is_same_v<decltype(&http::headers::contains), bool (http::headers::*)(string_view) const noexcept>);
    static_assert(std::is_same_v<decltype(&http::headers::erase), http::headers& (http::headers::*)(string_view) noexcept>);
    static_assert(std::is_same_v<decltype(&http::headers::set), http::headers& (http::headers::*)(const string&, const string&) noexcept>);
    static_assert(std::is_same_v<decltype(&http::request::cookie), string (http::request::*)(string_view) const noexcept>);
    static_assert(std::is_same_v<decltype(&http::request::set_url), http::request& (http::request::*)(const string&) noexcept>);
    static_assert(std::is_same_v<decltype(&http::cookie::parse), expected<http::cookie, io::error> (*)(string_view) noexcept>);
    static_assert(std::is_same_v<decltype(&http::session::set), void (http::session::*)(const string&, const string&)>);
    static_assert(std::is_same_v<decltype(&http::serve_file), void (*)(const http::request&, const http::response_writer&, const string&, const http::serve_options&)>);
    // the memory store's id, a bearer secret: handed out as a crypto::secret_text (RULES 3.17, DESIGN 973)
    static_assert(std::is_same_v<decltype(&http::session::id), crypto::secret_text (http::session::*)() const noexcept>);
    // load_json and problem::parse follow json::parse, a view since DESIGN 969
    static_assert(std::is_same_v<decltype(&http::cookie_jar::load_json), expected<void, io::error> (http::cookie_jar::*)(string_view) const noexcept>);
    static_assert(std::is_same_v<decltype(&http::problem::parse), expected<http::problem, encoding::error> (*)(string_view) noexcept>);
    // response_writer::write and websocket::send of a text and of bytes: a view beside a span, no text template
    static_assert(requires(const http::response_writer& w, const http::websocket& ws, span<const byte> b, const vector<byte>& v) {
        { w.write(b) } -> std::same_as<expected<size_t, io::error>>;
        { w.write(v) } -> std::same_as<expected<size_t, io::error>>;
        { ws.send(b) } -> std::same_as<expected<void, io::error>>;
        { ws.send(v) } -> std::same_as<expected<void, io::error>>;
    });
}

// The cookie's literal constructor refuses a null pointer and a literal 0, as
// it did before the view; a literal, a pointer and a string construct,
// explicitly; a char array is read to its first NUL or its end
TEST(HttpStringForms_Tests, TheCookieLiteral) {
    static_assert(!FromNull<http::cookie> && !FromZero<http::cookie>);
    static_assert(std::is_constructible_v<http::cookie, const char*> && std::is_constructible_v<http::cookie, string>
                  && std::is_constructible_v<http::cookie, const char (&)[4]> && std::is_constructible_v<http::cookie, std::string_view>
                  && std::is_constructible_v<http::cookie, string_slice> && std::is_constructible_v<http::cookie, std::string>);
    static_assert(!std::is_convertible_v<string_view, http::cookie> && !std::is_convertible_v<const char*, http::cookie>
                  && !std::is_convertible_v<const char (&)[4], http::cookie>);
    static_assert(std::is_constructible_v<http::cookie, const char*, const char*>);   // (name, value) stays
    const http::cookie c("sid=abc; Path=/; HttpOnly");
    EXPECT_EQ(c.name, "sid");
    EXPECT_EQ(c.value, "abc");
    EXPECT_TRUE(c.http_only);
    EXPECT_EQ(c.to_string(), http::cookie(string("sid=abc; Path=/; HttpOnly")).to_string());
    EXPECT_THROW(http::cookie("no pair"), bad_expected_access<io::error>);
    const Unterminated u;
    const http::cookie a(u.field);
    EXPECT_EQ(a.name, "a");
    EXPECT_EQ(a.value, "1");
    EXPECT_FALSE(a.secure);   // read past the array, "; Secure" would have set it
    char filled[16] = "b=2";
    EXPECT_EQ(http::cookie(filled).value, "2");   // a NUL inside: read to it
}

TEST(HttpStringForms_Tests, EveryKindReadsAlike) {
    http::headers h;
    h.add("Content-Type", "text/html");
    h.add("Date", "Sun, 06 Nov 1994 08:49:37 GMT");
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("content-type", [&](const auto& t) { return h.get(t); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("content-type", [&](const auto& t) { return h.contains(t); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("content-type", [&](const auto& t) { return h.get_all(t).size(); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("date", [&](const auto& t) { return h.date(t).has_value(); }));
    EXPECT_EQ(h.get(Viewed()), "text/html");
    EXPECT_EQ(h.get(Built().as_string()), "text/html");

    http::request r("GET", "https://example.com/?a=1&b=2");
    r.set_header("Cookie", "x=7; session=abc");
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("session", [&](const auto& t) { return r.cookie(t); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("b", [&](const auto& t) { return r.query(t); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("cookie", [&](const auto& t) { return r.header(t); }));
    EXPECT_EQ(r.cookie("session"), "abc");
    EXPECT_EQ(r.query("b"), "2");
    EXPECT_EQ(r.query("zz"), "");

    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("www.example.co.uk", [](const auto& t) { return http::registrable_domain(t); }));
    EXPECT_EQ(http::registrable_domain("www.example.co.uk"), "example.co.uk");
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("a=1; Secure", [](const auto& t) { return value_of(http::cookie::parse(t)).secure; }));
    // a refusal names the text, a copy made on the failure's path
    EXPECT_EQ(error_of(http::cookie::parse(std::string_view("nothing"))).code(), net::errc::invalid_cookie);

    // erase by every kind, the fields of the name gone
    for (auto kind : {0, 1, 2}) {
        http::headers e;
        e.add("X-A", "1").add("X-B", "2").add("x-a", "3");
        if (kind == 0) {
            e.erase("x-a");
        } else if (kind == 1) {
            e.erase(std::string_view("X-A"));
        } else {
            e.erase(string("X-a"));
        }
        EXPECT_EQ(e.size(), 1u);
        EXPECT_EQ(e.get("x-b"), "2");
    }
}

// The view a test_request's body is copied from: its bytes the body's, a
// view of none no body at all
TEST(HttpStringForms_Tests, ATestRequestsBodyIsCopied) {
    std::string body = "{\"a\":1}";
    const http::request r = http::test_request("POST", "/x", std::string_view(body));
    body.assign(body.size(), 'z');   // the caller's text changed after the call: the request's is its own
    EXPECT_EQ(value_of(r.async_text().wait()), "{\"a\":1}");
    EXPECT_EQ(r.header("Content-Length"), "7");
    EXPECT_FALSE(http::test_request("GET", "/").content_length().has_value());
}
