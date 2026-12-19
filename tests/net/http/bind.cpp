//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The binding of requests (http/bind.h): request::json<T> and async_json
// (the body within its limit by Content-Length and by a chunked body, the
// errors of the JSON with their paths, the untyped value), form<T> (an
// urlencoded and a multipart form, sequences from repeated names, an
// optional's empty value, an enum's names, a field absent left as it is,
// required ones, the errors of each kind), query<T>, and
// response_writer::json (the status, the type, what was buffered dropped,
// after the head, a value JSON has no text for). Through a response
// recorder and a server on the loopback.
#include <tests/types.h>
#include <tests/source_root.h>
#include <sgcl/io/file.h>
#include <sgcl/net/http/http.h>

#include <atomic>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <string>

using namespace sgcl;

namespace {
    namespace http = sgcl::net::http;

    std::string text(const sgcl::string& s) {
        return std::string(s.data(), s.size());
    }

    enum class size_kind { small, large };

    struct order {
        string item;
        int quantity = 0;
        optional<double> price;
        vector<string> tags;
        bool gift = false;
        size_kind size = size_kind::small;
        uint8_t rating = 0;

        void describe(field_list& f) {
            f.add("item", item).required();
            f.add("quantity", quantity);
            f.add("price", price);
            f.add("tags", tags);
            f.add("gift", gift);
            f.add("size", size).names({"small", "large"});
            f.add("rating", rating);
        }
    };

    struct numbers {
        vector<int> values;
        int fixed = 7;

        void describe(field_list& f) {
            f.add("values", values);
            f.add("fixed", fixed);
        }
    };

    struct nested {
        order inner;

        void describe(field_list& f) {
            f.add("inner", inner);
        }
    };

    struct measured {
        double value = 0;

        void describe(field_list& f) {
            f.add("value", value);
        }
    };

    http::request with_type(const char* method, const char* target, const std::string& body, const char* type) {
        auto r = http::test_request(method, target, sgcl::string(body));
        r.set_header("Content-Type", type);
        return r;
    }

    void expect_error(const io::error& e, encoding::errc code, const std::string& path_part) {
        EXPECT_EQ(e.code(), code) << text(e.message());
        EXPECT_NE(text(e.message()).find(path_part), std::string::npos) << text(e.message());
    }
}

// --- json --------------------------------------------------------------------------------------

TEST(HttpBindJson_Tests, IntoAStruct) {
    auto r = http::test_request("POST", "/orders",
                                "{\"item\":\"pen\",\"quantity\":3,\"price\":1.5,\"tags\":[\"a\",\"b\"],\"gift\":true,\"size\":\"large\",\"rating\":5,\"extra\":{}}");
    auto o = r.json<order>();
    ASSERT_TRUE(o) << text(o.error().message());
    EXPECT_EQ(o->item, "pen");
    EXPECT_EQ(o->quantity, 3);
    ASSERT_TRUE(o->price);
    EXPECT_EQ(*o->price, 1.5);
    ASSERT_EQ(o->tags.size(), 2u);
    EXPECT_EQ(o->tags[1], "b");
    EXPECT_TRUE(o->gift);
    EXPECT_EQ(o->size, size_kind::large);
    EXPECT_EQ(o->rating, 5);
    // the task form
    auto t = http::test_request("POST", "/", "{\"item\":\"cup\"}");
    auto a = async::spawn(t.async_json<order>()).wait();
    ASSERT_TRUE(a);
    EXPECT_EQ(a->item, "cup");
    EXPECT_EQ(a->quantity, 0);
    EXPECT_FALSE(a->price);
    // the untyped value
    auto u = http::test_request("POST", "/", "[1,{\"k\":null}]").json<encoding::json>();
    ASSERT_TRUE(u);
    EXPECT_TRUE(u->is_array());
    EXPECT_EQ(u->size(), 2u);
}

TEST(HttpBindJson_Tests, Errors) {
    struct Case {
        const char* body;
        encoding::errc code;
        const char* path;
    };
    for (Case c : {Case{"{\"item\":\"pen\",\"quantity\":\"three\"}", encoding::errc::type_mismatch, "/quantity"},
                   Case{"{\"quantity\":1}", encoding::errc::missing_field, "item"},
                   Case{"{\"item\":\"pen\",\"rating\":300}", encoding::errc::out_of_range, "/rating"},
                   Case{"{\"item\":\"pen\",\"tags\":[\"a\",1]}", encoding::errc::type_mismatch, "/tags"},
                   Case{"{\"item\":\"pen\",\"size\":\"medium\"}", encoding::errc::type_mismatch, "/size"}}) {
        SCOPED_TRACE(c.body);
        auto o = http::test_request("POST", "/", c.body).json<order>();
        ASSERT_FALSE(o);
        expect_error(o.error(), c.code, c.path);
        EXPECT_NE(text(o.error().message()).find("decode json"), std::string::npos);
    }
    for (const char* bad : {"{", "{\"item\":}", "nul", "{\"item\":\"pen\"} x"}) {
        SCOPED_TRACE(bad);
        auto o = http::test_request("POST", "/", bad).json<order>();
        ASSERT_FALSE(o);
        EXPECT_EQ(&o.error().code().category(), &encoding::encoding_category());
    }
    // no body: not JSON
    auto empty = http::test_request("POST", "/").json<order>();
    ASSERT_FALSE(empty);
    EXPECT_EQ(&empty.error().code().category(), &encoding::encoding_category());
    // read once: the second finds the body at its end
    auto once = http::test_request("POST", "/", "{\"item\":\"x\"}");
    ASSERT_TRUE(once.json<order>());
    EXPECT_FALSE(once.json<order>());
}

// The limit: a Content-Length past it refused before a byte is read, the
// body at exactly the limit taken, a byte past it refused; zero
TEST(HttpBindJson_Tests, Limit) {
    const std::string body = "{\"item\":\"0123456789\"}";   // 21 bytes
    auto exact = http::test_request("POST", "/", sgcl::string(body)).json<order>(body.size());
    ASSERT_TRUE(exact);
    EXPECT_EQ(exact->item, "0123456789");
    auto past = http::test_request("POST", "/", sgcl::string(body));
    auto p = past.json<order>(body.size() - 1);
    ASSERT_FALSE(p);
    EXPECT_EQ(p.error().code(), net::errc::body_too_large);
    EXPECT_EQ(*past.text(), sgcl::string(body));   // nothing was read
    EXPECT_EQ(http::test_request("POST", "/", "{}").json<order>(0).error().code(), net::errc::body_too_large);
    // the default: a megabyte
    std::string big = "{\"item\":\"" + std::string((1 << 20), 'x') + "\"}";
    EXPECT_EQ(http::test_request("POST", "/", sgcl::string(big)).json<order>().error().code(), net::errc::body_too_large);
    auto taken = http::test_request("POST", "/", sgcl::string(big)).json<order>(big.size());
    ASSERT_TRUE(taken);
    EXPECT_EQ(taken->item.size(), size_t(1) << 20);
}

// Over a server: a chunked body past the limit stopped while it is read; a
// body in pieces bound whole
TEST(HttpBindJson_Tests, ThroughAServer) {
    http::server s;
    s.route("POST /orders", [](http::request r, http::response_writer w) -> async::task<> {
        auto o = co_await r.async_json<order>(64);
        if (!o) {
            w.set_status(o.error().code() == net::errc::body_too_large ? 413 : 400);
            w.write(o.error().message());
            co_return;
        }
        (void)w.json(*o, 201);
    });
    http::test_server ts(s);
    http::client c;
    http::request ok("POST", ts.url() + "/orders");
    ok.set_body(io::reader(make_tracked<io::buffer>(sgcl::string("{\"item\":\"pen\",\"quantity\":2}"))));   // no length: chunked
    auto r = c.send(ok);
    ASSERT_TRUE(r) << text(r.error().message());
    EXPECT_EQ(r->status(), 201);
    EXPECT_EQ(r->header("Content-Type"), "application/json");
    auto back = encoding::json::parse<order>(*r->text());
    ASSERT_TRUE(back);
    EXPECT_EQ(back->item, "pen");
    EXPECT_EQ(back->quantity, 2);
    http::request big("POST", ts.url() + "/orders");
    big.set_body(io::reader(make_tracked<io::buffer>(sgcl::string("{\"item\":\"" + std::string(100, 'x') + "\"}"))));
    auto b = c.send(big);
    ASSERT_TRUE(b);
    EXPECT_EQ(b->status(), 413);
    (void)b->text();
    http::request bad("POST", ts.url() + "/orders");
    bad.set_body(sgcl::string("{\"item\":7}"));
    auto e = c.send(bad);
    ASSERT_TRUE(e);
    EXPECT_EQ(e->status(), 400);
    EXPECT_NE(text(*e->text()).find("/item"), std::string::npos);
}

// --- form and query --------------------------------------------------------------------------

TEST(HttpBindForm_Tests, Urlencoded) {
    auto r = with_type("POST", "/", "item=fountain+pen&quantity=3&price=&tags=a&tags=b%26c&gift=true&size=large&rating=255&unknown=1",
                       "application/x-www-form-urlencoded");
    auto o = r.form<order>();
    ASSERT_TRUE(o) << text(o.error().message());
    EXPECT_EQ(o->item, "fountain pen");
    EXPECT_EQ(o->quantity, 3);
    EXPECT_FALSE(o->price);   // empty: none
    ASSERT_EQ(o->tags.size(), 2u);
    EXPECT_EQ(o->tags[0], "a");
    EXPECT_EQ(o->tags[1], "b&c");
    EXPECT_TRUE(o->gift);
    EXPECT_EQ(o->size, size_kind::large);
    EXPECT_EQ(o->rating, 255);
    // the task form; strconv.ParseBool's words; a price
    auto t = with_type("POST", "/", "item=x&gift=F&price=2.25", "application/x-www-form-urlencoded; charset=utf-8");
    auto a = async::spawn(t.async_form<order>()).wait();
    ASSERT_TRUE(a);
    EXPECT_FALSE(a->gift);
    EXPECT_EQ(a->price, optional<double>(2.25));
    // a field absent keeps its value
    auto n = with_type("POST", "/", "values=1&values=-2&values=3", "application/x-www-form-urlencoded").form<numbers>();
    ASSERT_TRUE(n);
    EXPECT_EQ(n->values.size(), 3u);
    EXPECT_EQ(n->values[1], -2);
    EXPECT_EQ(n->fixed, 7);
    // the untyped form() stays as it was
    auto plain = with_type("POST", "/", "a=1", "application/x-www-form-urlencoded").form();
    ASSERT_TRUE(plain);
    EXPECT_EQ(plain->get("a"), "1");
}

TEST(HttpBindForm_Tests, Multipart) {
    const std::string body = "--XyZ\r\n"
                             "Content-Disposition: form-data; name=\"item\"\r\n\r\n"
                             "mug\r\n"
                             "--XyZ\r\n"
                             "Content-Disposition: form-data; name=\"tags\"\r\n\r\n"
                             "one\r\n"
                             "--XyZ\r\n"
                             "Content-Disposition: form-data; name=\"tags\"\r\n\r\n"
                             "two\r\n"
                             "--XyZ\r\n"
                             "Content-Disposition: form-data; name=\"item\"; filename=\"a.txt\"\r\n\r\n"
                             "a file: not a field\r\n"
                             "--XyZ--\r\n";
    auto o = with_type("POST", "/", body, "multipart/form-data; boundary=XyZ").form<order>();
    ASSERT_TRUE(o) << text(o.error().message());
    EXPECT_EQ(o->item, "mug");
    ASSERT_EQ(o->tags.size(), 2u);
    EXPECT_EQ(o->tags[1], "two");
}

TEST(HttpBindForm_Tests, Errors) {
    struct Case {
        const char* body;
        encoding::errc code;
        const char* path;
    };
    for (Case c : {Case{"item=x&quantity=abc", encoding::errc::type_mismatch, "/quantity"}, Case{"item=x&quantity=99999999999", encoding::errc::out_of_range, "/quantity"},
                   Case{"item=x&rating=256", encoding::errc::out_of_range, "/rating"}, Case{"item=x&rating=-1", encoding::errc::out_of_range, "/rating"},
                   Case{"item=x&size=medium", encoding::errc::type_mismatch, "/size"}, Case{"item=x&gift=yes", encoding::errc::type_mismatch, "/gift"},
                   Case{"item=x&price=1.5.5", encoding::errc::type_mismatch, "/price"}, Case{"quantity=1", encoding::errc::missing_field, "/item"},
                   Case{"item=x&quantity=", encoding::errc::type_mismatch, "/quantity"}}) {
        SCOPED_TRACE(c.body);
        auto o = with_type("POST", "/", c.body, "application/x-www-form-urlencoded").form<order>();
        ASSERT_FALSE(o);
        expect_error(o.error(), c.code, c.path);
        EXPECT_NE(text(o.error().message()).find("decode form"), std::string::npos);
    }
    // a bad element of a sequence: the element named
    auto s = with_type("POST", "/", "values=1&values=x&values=3", "application/x-www-form-urlencoded").form<numbers>();
    ASSERT_FALSE(s);
    expect_error(s.error(), encoding::errc::type_mismatch, "\"x\"");
    auto big = with_type("POST", "/", "values=1&values=9999999999", "application/x-www-form-urlencoded").form<numbers>();
    ASSERT_FALSE(big);
    EXPECT_EQ(big.error().code(), encoding::errc::out_of_range);
    // a field of a struct: no text for it
    auto deep = with_type("POST", "/", "inner=x", "application/x-www-form-urlencoded").form<nested>();
    ASSERT_FALSE(deep);
    EXPECT_EQ(deep.error().code(), encoding::errc::unsupported_value);
    // another type: no fields, so the required one is missing
    auto json_typed = with_type("POST", "/", "item=x", "application/json").form<order>();
    ASSERT_FALSE(json_typed);
    EXPECT_EQ(json_typed.error().code(), encoding::errc::missing_field);
    // a long value is cut in the message
    auto long_value = with_type("POST", "/", "item=x&quantity=" + std::string(200, 'z'), "application/x-www-form-urlencoded").form<order>();
    ASSERT_FALSE(long_value);
    EXPECT_LT(text(long_value.error().message()).size(), 150u);
}

TEST(HttpBindQuery_Tests, IntoAStruct) {
    auto r = http::test_request("GET", "/search?item=a%20b+c&quantity=-4&tags=x&tags=&size=small&gift=1");
    auto o = r.query<order>();
    ASSERT_TRUE(o) << text(o.error().message());
    EXPECT_EQ(o->item, "a b c");
    EXPECT_EQ(o->quantity, -4);
    ASSERT_EQ(o->tags.size(), 2u);
    EXPECT_EQ(o->tags[1], "");
    EXPECT_TRUE(o->gift);
    auto missing = http::test_request("GET", "/search").query<order>();
    ASSERT_FALSE(missing);
    expect_error(missing.error(), encoding::errc::missing_field, "/item");
    EXPECT_NE(text(missing.error().message()).find("decode query"), std::string::npos);
    auto n = http::test_request("GET", "/n").query<numbers>();
    ASSERT_TRUE(n);
    EXPECT_TRUE(n->values.empty());
    EXPECT_EQ(n->fixed, 7);
    auto bad = http::test_request("GET", "/n?fixed=abc").query<numbers>();
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().code(), encoding::errc::type_mismatch);
}

// --- response_writer::json -------------------------------------------------------------------

TEST(HttpBindResponse_Tests, Json) {
    order o;
    o.item = "pen";
    o.quantity = 2;
    o.tags = {sgcl::string("a")};
    o.size = size_kind::large;
    http::response_recorder rec;
    auto w = rec.writer();
    w.set_header("Content-Length", "999");
    w.write("dropped");
    ASSERT_TRUE(w.json(o, 201));
    EXPECT_EQ(rec.status(), 201);
    EXPECT_EQ(rec.header("Content-Type"), "application/json");
    EXPECT_EQ(rec.header("Content-Length"), "");
    auto back = encoding::json::parse<order>(rec.body());
    ASSERT_TRUE(back) << text(rec.body());
    EXPECT_EQ(back->item, "pen");
    EXPECT_EQ(back->quantity, 2);
    EXPECT_EQ(back->size, size_kind::large);
    EXPECT_EQ(text(rec.body()).find("dropped"), std::string::npos);
    // the default status; a json value; a string
    http::response_recorder plain;
    ASSERT_TRUE(plain.writer().json(encoding::json::parse(sgcl::string("{\"a\":[1,2]}")).value()));
    EXPECT_EQ(plain.status(), 200);
    EXPECT_EQ(plain.body(), "{\"a\":[1,2]}");
    http::response_recorder str;
    ASSERT_TRUE(str.writer().json(sgcl::string("q\"")));
    EXPECT_EQ(str.body(), "\"q\\\"\"");
    // NaN: no text; a 500
    http::response_recorder nan;
    measured m;
    m.value = std::numeric_limits<double>::quiet_NaN();
    auto e = nan.writer().json(m);
    ASSERT_FALSE(e);
    EXPECT_EQ(e.error().code(), encoding::errc::unsupported_value);
    EXPECT_EQ(nan.status(), 500);
    // after the head went: the status as it was, the text after what was sent
    http::response_recorder late;
    auto lw = late.writer();
    lw.write("x");
    ASSERT_TRUE(lw.flush());
    ASSERT_TRUE(lw.json(1, 202));
    EXPECT_EQ(late.status(), 200);
    EXPECT_EQ(late.body(), "x1");
}

// --- through a mapper or a view (core/mapper.h) -------------------------------------------------

namespace {
    struct signup {
        string email;
        int age = 0;
        string role = "user";
    };

    mapper<signup> signup_mapper() {
        return mapper<signup>({
            {"email",
             [](signup& s, const string& v) -> expected<void, string> {
                 if (v.as_string_view().find('@') == std::string_view::npos) {
                     return unexpected(string("not an e-mail address"));
                 }
                 s.email = v;
                 return {};
             },
             &signup::email},
            {"age", &signup::age, &signup::age, {.required = true}},
        });
    }
}

TEST(HttpBindMapper_Tests, JsonFormQueryAndResponse) {
    auto m = signup_mapper();
    // json: the setter checks; role is not the mapper's to write (mass assignment)
    auto ok = http::test_request("POST", "/", "{\"email\":\"a@b\",\"age\":30,\"role\":\"admin\"}").json(m);
    ASSERT_TRUE(ok) << text(ok.error().message());
    EXPECT_EQ(ok->email, "a@b");
    EXPECT_EQ(ok->role, "user");
    auto bad = http::test_request("POST", "/", "{\"email\":\"x\",\"age\":1}").json(m);
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().code(), encoding::errc::invalid_value);
    EXPECT_EQ(text(bad.error().path()), "/email");
    auto a = async::spawn(http::test_request("POST", "/", "{\"email\":\"q@w\",\"age\":2}").async_json(m)).wait();
    ASSERT_TRUE(a);
    EXPECT_EQ(a->age, 2);
    // a form
    auto f = with_type("POST", "/", "email=c%40d&age=5&role=admin", "application/x-www-form-urlencoded").form(m);
    ASSERT_TRUE(f) << text(f.error().message());
    EXPECT_EQ(f->email, "c@d");
    EXPECT_EQ(f->age, 5);
    EXPECT_EQ(f->role, "user");
    auto refused = with_type("POST", "/", "email=nope&age=5", "application/x-www-form-urlencoded").form(m);
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), encoding::errc::invalid_value);
    auto af = async::spawn(with_type("POST", "/", "email=e%40f&age=6", "application/x-www-form-urlencoded").async_form(m)).wait();
    ASSERT_TRUE(af);
    EXPECT_EQ(af->age, 6);
    // a query: required age missing
    auto q = http::test_request("GET", "/s?email=g%40h&age=7").query(m);
    ASSERT_TRUE(q);
    EXPECT_EQ(q->age, 7);
    auto missing = http::test_request("GET", "/s?email=g%40h").query(m);
    ASSERT_FALSE(missing);
    EXPECT_EQ(missing.error().code(), encoding::errc::missing_field);
    // the response through a view
    auto view = mapper_view<signup>({{"email", &signup::email}});
    http::response_recorder rec;
    signup s;
    s.email = "z@z";
    ASSERT_TRUE(rec.writer().json(s, view, 201));
    EXPECT_EQ(rec.status(), 201);
    EXPECT_EQ(rec.body(), "{\"email\":\"z@z\"}");
}

// --- json returns what its write returned (DESIGN 665) ------------------------------------------

// DESIGN 665: json is a write of the value's text, and returns what that
// write returned, as write does: after a write(file) that failed (a
// directory is no file to read) the writer's first error, nothing taken;
// on a writer kept past its response io::errc::closed. Both forms; the
// writer's error first, before the value is encoded (FIX 1)
TEST(HttpBindResponse_Tests, JsonReturnsTheWritersError) {
    auto view = mapper_view<signup>({{"email", &signup::email}});
    signup s;
    s.email = "z@z";
    measured nan;
    nan.value = std::numeric_limits<double>::quiet_NaN();     // no JSON text: on a live writer a 500
    http::response_recorder rec;
    auto w = rec.writer();
    ASSERT_TRUE(w.write("abc"));
    auto dir = io::open(".");
    ASSERT_TRUE(dir);
    auto failed = w.write(*dir);
    ASSERT_FALSE(failed);
    auto j = w.json(42);
    ASSERT_FALSE(j);
    EXPECT_EQ(j.error().code(), failed.error().code());
    auto v = w.json(s, view, 201);
    ASSERT_FALSE(v);
    EXPECT_EQ(v.error().code(), failed.error().code());
    // the writer's error comes before the value's: a value with no text
    // returns it too, and nothing of the response changes (no 500 written)
    auto no_text = w.json(nan);
    ASSERT_FALSE(no_text);
    EXPECT_EQ(no_text.error().code(), failed.error().code());
    auto no_text_view = w.json(nan, mapper_view<measured>());
    ASSERT_FALSE(no_text_view);
    EXPECT_EQ(no_text_view.error().code(), failed.error().code());
    EXPECT_EQ(rec.body(), "abc");                               // nothing taken, nothing dropped
    EXPECT_EQ(rec.status(), 200);
    EXPECT_EQ(rec.header("Content-Type"), "");
    // a status out of range is the program's mistake, whatever the writer's state
    EXPECT_THROW((void)w.json(42, 99), std::invalid_argument);
    EXPECT_THROW((void)w.json(s, view, 1000), std::invalid_argument);

    // a writer kept past its response: a task the handler started holds it,
    // and writes once the client has the response
    async::event go, done;
    static std::atomic<int> late{0};
    late = 0;                                                   // each --gtest_repeat iteration counts its own
    http::server srv;
    srv.route("/", [go, done, view](http::request, http::response_writer w) {
        (void)w.write("first");
        async::go([](http::response_writer w, async::event go, async::event done, mapper_view<signup> view) -> async::task<> {
            co_await go;
            signup s;
            s.email = "z@z";
            auto plain = w.json(42);
            auto viewed = w.json(s, view);
            measured nan;
            nan.value = std::numeric_limits<double>::quiet_NaN();
            auto no_text = w.json(nan);
            late = int(!plain && plain.error().code() == io::errc::closed) + int(!viewed && viewed.error().code() == io::errc::closed) +
                   int(!no_text && no_text.error().code() == io::errc::closed);
            done.set();
        }(w, go, done, view));
    });
    http::test_server ts(srv);
    auto c = ts.client();
    auto r = c.get(ts.url() + "/");
    ASSERT_TRUE(r);
    auto body = r->text();
    ASSERT_TRUE(body);
    EXPECT_EQ(text(*body), "first");
    go.set();
    done.wait();
    EXPECT_EQ(late.load(), 3);
}
