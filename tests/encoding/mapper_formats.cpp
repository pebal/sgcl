//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The formats through mapper_view and mapper (core/mapper.h): the examples of
// the sketch (a public view hiding a field, a computed field, a setter with
// validation, a view extended into a mapper, narrowing, a type of another
// library, CSV columns), the view of a call over every T the value reaches,
// an entry's own view for its subtree, value forms (a relation written as
// its id, a setter of json as an own decoder), alternative representations
// of a scalar (exactly one key), a record no view reaches (unsupported_value
// with the path), the options of field_options, and the same views in XML,
// CSV, protobuf (and its JSON), CBOR graphs, the tools over describe,
// json_schema::of, settings and a stencil.
#include <tests/encoding/common.h>
#include <tests/common/memory_meter.h>
#include <tests/encoding/document_values.h>
#include <sgcl/encoding/settings.h>
#include <sgcl/txt/stencil.h>

#include <cmath>
#include <string>

using namespace sgcl::encoding;
using sgcl::field_list;
using sgcl::field_options;
using sgcl::mapper;
using sgcl::mapper_error;
using sgcl::mapper_view;

namespace {
    struct address {
        string city;
        string street;

        void describe(field_list& f) {
            f.add("city", city);
            f.add("street", street);
        }
    };

    struct user {
        int64_t id = 0;
        string name;
        string password_hash;
        tracked_ptr<user> manager;
        sgcl::vector<user> reports;
        address home;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("name", name);
            f.add("password_hash", password_hash);
            f.add("manager", manager);
            f.add("reports", reports).omit_empty();
            f.add("home", home);
        }
    };

    struct person {
        string first_name;
        string last_name;
        int birth_year = 0;
    };

    struct account {
        string email;
        int age = 0;
    };

    namespace geo {
        class point {
        public:
            double x() const noexcept {
                return _x;
            }

            double y() const noexcept {
                return _y;
            }

            void set_x(double v) noexcept {
                _x = v;
            }

            void set_y(double v) noexcept {
                _y = v;
            }

        private:
            double _x = 0;
            double _y = 0;
        };
    }

    struct marker {
        string label;
        geo::point at;

        void describe(field_list& f) {
            f.add("label", label);
            f.add("at", at);   // a record without a default view: given by the call
        }
    };

    struct order {
        int64_t id = 0;
        string customer;
        double net = 0;
        double vat_rate = 0.23;
    };

    struct panel {
        double width = 0;

        void describe(field_list& f) {
            f.add("width", width);
        }
    };

    struct post {
        int64_t id = 0;
        user author;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("author", author);
        }
    };

    struct message {
        int32_t id = 0;
        string text;
        sgcl::vector<int32_t> tags;
    };

    struct fixed_name {
        string name;

        explicit fixed_name(string s) noexcept
        : name(std::move(s)) {
        }

        void describe(field_list& f) {
            f.add("name", name);
        }
    };

    struct server_config {
        string host = "localhost";
        int32_t port = 80;

        void describe(field_list& f) {
            f.add("host", host);
            f.add("port", port);
        }
    };

    auto email_setter = [](account& a, const string& v) -> sgcl::expected<void, string> {
        if (v.as_string_view().find('@') == std::string_view::npos) {
            return sgcl::unexpected(string("not an e-mail address"));
        }
        a.email = v;
        return {};
    };
}

// --- the sketch's examples ---

TEST(MapperJson, PublicViewHidesAField) {
    user u;
    u.id = 7;
    u.name = "Ala";
    u.password_hash = "$argon2id$";
    auto public_view = mapper_view<user>({{"id", &user::id}, {"name", &user::name}});
    EXPECT_EQ(json::stringify(u).value(), R"({"id":7,"name":"Ala","password_hash":"$argon2id$","manager":null,"home":{"city":"","street":""}})");
    EXPECT_EQ(json::stringify(u, public_view).value(), R"({"id":7,"name":"Ala"})");
}

// A class with a virtual base, reached through a tracked_ptr to a derived
// object: the base's member read where the derived object holds it (on
// ece7cd6f5 the table made once for the type read U::a, 33)
namespace {
    struct vb_base {
        int x = 11;
    };

    struct vb_t : virtual vb_base {
        int y = 22;

        void describe(field_list& f) {
            f.add("x", x);
            f.add("y", y);
        }
    };

    struct vb_u : vb_t {
        int a = 33;
    };

    struct vb_holder {
        tracked_ptr<vb_t> p = make_tracked<vb_u>();

        void describe(field_list& f) {
            f.add("p", p);
        }
    };
}

TEST(MapperJson, AVirtualBaseThroughAPointerToADerivedObject) {
    vb_holder h;
    EXPECT_EQ(json::stringify(h).value(), R"({"p":{"x":11,"y":22}})");
    auto view = mapper_view<vb_t>({{"x", &vb_t::x}, {"y", &vb_t::y}});
    EXPECT_EQ(json::stringify(h, view).value(), R"({"p":{"x":11,"y":22}})");
    auto back = json::parse<vb_holder>(R"({"p":{"x":7,"y":8}})");
    ASSERT_TRUE(back);
    EXPECT_EQ(back->p->x, 7);
    EXPECT_EQ(back->p->y, 8);
}

TEST(MapperJson, TheCallsViewForEveryTReached) {
    user u;
    u.id = 1;
    u.name = "A";
    u.manager = make_tracked<user>();
    u.manager->id = 2;
    u.manager->password_hash = "secret";
    u.reports.push_back(user{});
    auto public_view = mapper_view<user>({{"id", &user::id}, {"manager", &user::manager}, {"reports", &user::reports}});
    EXPECT_EQ(json::stringify(u, public_view).value(), R"({"id":1,"manager":{"id":2,"manager":null,"reports":[]},"reports":[{"id":0,"manager":null,"reports":[]}]})");
    // a vector of users through the view
    sgcl::vector<user> all;
    all.push_back(u);
    auto text = json::stringify(all, mapper_view(public_view, {"id"}));
    ASSERT_TRUE(text);
    EXPECT_EQ(*text, R"([{"id":1}])");
}

TEST(MapperJson, AnEntrysViewForItsSubtree) {
    auto city = mapper_view<address>({{"city", &address::city}});
    auto view = mapper_view<user>({{"id", &user::id}, {"home", &user::home, city}});
    user u;
    u.home.city = "Kraków";
    u.home.street = "Długa";
    EXPECT_EQ(json::stringify(u, view).value(), R"({"id":0,"home":{"city":"Kraków"}})");
    EXPECT_EQ(json::stringify(u.home).value(), R"({"city":"Kraków","street":"Długa"})");
}

TEST(MapperJson, ComputedField) {
    auto card = mapper_view<person>({
        {"full_name", [](const person& p) { return string(std::string(p.first_name.as_string_view()) + " " + std::string(p.last_name.as_string_view())); }},
        {"born", &person::birth_year},
    });
    person p{"Ada", "Lovelace", 1815};
    EXPECT_EQ(json::stringify(p, card).value(), R"({"full_name":"Ada Lovelace","born":1815})");
    EXPECT_EQ(json::stringify(p, card, json::style{.indent = 2}).value(), "{\n  \"full_name\": \"Ada Lovelace\",\n  \"born\": 1815\n}");
}

TEST(MapperJson, SetterWithValidation) {
    auto form = mapper<account>({
        {"email", email_setter, [](const account& a) { return a.email; }},
        {"age", &account::age, &account::age, {.required = true, .min = 0, .max = 150}},
    });
    auto ok = json::parse(R"({"email":"ala@example.com","age":30})", form);
    ASSERT_TRUE(ok);
    EXPECT_EQ(ok->email, "ala@example.com");
    EXPECT_EQ(ok->age, 30);
    auto bad = json::parse(R"({"email":"ala","age":30})", form);
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().code(), errc::invalid_value);
    EXPECT_EQ(bad.error().message(), "1:10 /email: not an e-mail address");
    auto old = json::parse(R"({"email":"a@b","age":200})", form);
    ASSERT_FALSE(old);
    EXPECT_EQ(old.error().code(), errc::invalid_value);
    EXPECT_EQ(old.error().path(), "/age");
    auto missing = json::parse(R"({"email":"a@b"})", form);
    ASSERT_FALSE(missing);
    EXPECT_EQ(missing.error().code(), errc::missing_field);
    // the DOM reader the same
    auto j = json::parse(R"({"email":"ala","age":1})").value();
    auto dom = j.as(form);
    ASSERT_FALSE(dom);
    EXPECT_EQ(dom.error().code(), errc::invalid_value);
    EXPECT_EQ(dom.error().path(), "/email");
}

TEST(MapperJson, ViewExtendedIntoAMapper) {
    auto user_view = mapper_view<person>({
        {"born", &person::birth_year},
        {"full_name", [](const person& p) { return string(std::string(p.first_name.as_string_view()) + " " + std::string(p.last_name.as_string_view())); }},
    });
    auto user_mapper = mapper(user_view, {
        {"born", &person::birth_year},
        {"full_name", [](person& p, const string& v) {
             auto s = v.as_string_view();
             auto sp = s.find(' ');
             p.first_name = string(s.substr(0, sp));
             p.last_name = sp == s.npos ? string() : string(s.substr(sp + 1));
         }},
    });
    auto p = json::parse(R"({"born":1815,"full_name":"Ada Lovelace"})", user_mapper).value();
    EXPECT_EQ(p.last_name, "Lovelace");
    EXPECT_EQ(json::stringify(p, user_mapper).value(), R"({"born":1815,"full_name":"Ada Lovelace"})");
}

TEST(MapperJson, Narrowing) {
    auto brief = mapper_view(mapper_view<user>(), {"name", "id"});
    user u;
    u.id = 1;
    u.name = "Ala";
    EXPECT_EQ(json::stringify(u, brief).value(), R"({"name":"Ala","id":1})");
    auto only_name = mapper(mapper<user>(), {"name"});
    auto back = json::parse(R"({"id":9,"name":"Ola"})", only_name);
    ASSERT_TRUE(back);
    EXPECT_EQ(back->id, 0);
    EXPECT_EQ(back->name, "Ola");
    json::options strict;
    strict.reject_unknown_fields = true;
    EXPECT_EQ(error_of(json::parse(R"({"id":9,"name":"Ola"})", only_name, strict)).code(), errc::unknown_field);
}

TEST(MapperJson, ATypeOfAnotherLibrary) {
    auto point_mapper = mapper<geo::point>({
        {"x", &geo::point::set_x, &geo::point::x},
        {"y", &geo::point::set_y, &geo::point::y},
    });
    marker m{"home", {}};
    m.at.set_x(52.25);
    EXPECT_EQ(json::stringify(m, point_mapper).value(), R"({"label":"home","at":{"x":52.25,"y":0}})");
    auto back = json::parse<marker>(R"({"label":"a","at":{"x":1,"y":2}})", point_mapper);
    ASSERT_TRUE(back);
    EXPECT_EQ(back->at.y(), 2);
    // without the view, at run time: unsupported_value with the path
    auto none = json::stringify(m);
    ASSERT_FALSE(none);
    EXPECT_EQ(none.error().code(), errc::unsupported_value);
    EXPECT_EQ(none.error().path(), "/at");
    auto none_back = json::parse<marker>(R"({"label":"a","at":{"x":1}})");
    ASSERT_FALSE(none_back);
    EXPECT_EQ(none_back.error().code(), errc::unsupported_value);
    EXPECT_EQ(none_back.error().path(), "/at");
}

TEST(MapperJson, WriteOnlyEntriesAreNotWritten) {
    auto m = mapper<account>({{"email", email_setter}, {"age", &account::age, &account::age}});
    account a;
    a.email = "x@y";
    a.age = 3;
    EXPECT_EQ(json::stringify(a, m).value(), R"({"age":3})");
    auto r = json::parse(R"({"email":"q@w","age":4})", m).value();
    EXPECT_EQ(r.email, "q@w");
}

TEST(MapperJson, ReadOnlyEntriesAreNotRead) {
    auto view = mapper_view<account>({{"email", &account::email}});
    auto m = mapper(view, {{"age", &account::age, &account::age}});
    auto r = json::parse(R"({"email":"q@w","age":4})", m).value();
    EXPECT_EQ(r.email, "");   // mass assignment refused: the view's entry only reads
    EXPECT_EQ(r.age, 4);
}

TEST(MapperJson, EmptyViewWritesAnEmptyObject) {
    auto none = mapper_view<user>({});
    EXPECT_EQ(json::stringify(user{}, none).value(), "{}");
    auto r = json::parse(R"({"id":5})", mapper<user>({}));
    ASSERT_TRUE(r);
    EXPECT_EQ(r->id, 0);
}

TEST(MapperJson, OptionsOfEntries) {
    auto m = mapper<message>({
        {"id", &message::id, &message::id, {.quoted = true}},
        {"text", &message::text, &message::text, {.omit_empty = true, .max_length = 3}},
        {"tags", &message::tags, &message::tags, {.omit_empty = true}},
    });
    message msg;
    msg.id = 5;
    EXPECT_EQ(json::stringify(msg, m).value(), R"({"id":"5"})");
    EXPECT_EQ(error_of(json::parse(R"({"id":"1","text":"long"})", m)).code(), errc::invalid_value);
    auto r = json::parse(R"({"id":"7","text":"ab","tags":[1,2]})", m);
    ASSERT_TRUE(r);
    EXPECT_EQ(r->id, 7);
    EXPECT_EQ(r->tags.size(), 2u);
}

TEST(MapperJson, ARecordWithoutADefaultConstructorIsWritten) {
    fixed_name f(string("Ala"));
    EXPECT_EQ(json::stringify(f).value(), R"({"name":"Ala"})");
}

// --- value forms ---

TEST(MapperValueForm, ARelationAsItsId) {
    auto as_id = mapper_view<user>([](const user& u) { return u.id; });
    post p;
    p.id = 3;
    p.author.id = 42;
    auto view = mapper_view<post>({{"id", &post::id}, {"author", &post::author, as_id}});
    EXPECT_EQ(json::stringify(p, view).value(), R"({"id":3,"author":42})");
    // as_value of a view with entries
    auto full = mapper_view<user>({{"id", &user::id}, {"name", &user::name}}, [](const user& u) { return u.id; });
    auto view2 = mapper_view<post>({{"author", &post::author, full.as_value()}});
    EXPECT_EQ(json::stringify(p, view2).value(), R"({"author":42})");
    auto view3 = mapper_view<post>({{"author", &post::author, full}});
    EXPECT_EQ(json::stringify(p, view3).value(), R"({"author":{"id":42,"name":""}})");
    // read back through a mapper of one value
    auto by_id = mapper<user>([](user& u, int64_t v) { u.id = v; });
    auto pm = mapper<post>({{"id", &post::id, &post::id}, {"author", &post::author, &post::author, by_id}});
    auto back = json::parse(R"({"id":3,"author":42})", pm);
    ASSERT_TRUE(back);
    EXPECT_EQ(back->author.id, 42);
    EXPECT_EQ(error_of(json::parse(R"({"author":"x"})", pm)).code(), errc::type_mismatch);
}

TEST(MapperValueForm, ASetterOfJsonDecodesItsInput) {
    auto own = mapper<geo::point>([](geo::point& p, const json& j) {
        if (j.is_array()) {
            p.set_x(j[0].as_double(0));
            p.set_y(j[1].as_double(0));
        } else {
            p.set_x(j["x"].as_double(0));
            p.set_y(j["y"].as_double(0));
        }
    }, [](const geo::point& p) { return json::array({json(p.x()), json(p.y())}); });
    auto a = json::parse(R"([1,2])", own);
    ASSERT_TRUE(a);
    EXPECT_EQ(a->y(), 2);
    auto b = json::parse(R"({"x":3,"y":4})", own);
    ASSERT_TRUE(b);
    EXPECT_EQ(b->x(), 3);
    EXPECT_EQ(json::stringify(*b, own).value(), "[3,4]");
}

// --- representations of a scalar ---

TEST(MapperUnits, ExactlyOneRepresentation) {
    const double dpi = 96;
    auto length = mapper<double>({
        {"pt", [](double& v, double x) { v = x; }, [](double v) { return v; }},
        {"in", [](double& v, double x) { v = x * 72; }, [](double v) { return v / 72; }},
        {"px", [dpi](double& v, double x) { v = x * 72 / dpi; }, [dpi](double v) { return v * dpi / 72; }},
    }, [](double& v, const string& s) {
        auto t = std::string(s.as_string_view());
        double n = std::stod(t);
        v = t.ends_with("in") ? n * 72 : t.ends_with("px") ? n * 72 / 96 : n;
    }, [](double v) { return string(std::to_string(int(v)) + "pt"); });
    auto panel_m = mapper<panel>({{"width", &panel::width, &panel::width, length}});
    EXPECT_EQ(json::parse(R"({"width":{"in":2}})", panel_m).value().width, 144);
    EXPECT_EQ(json::parse(R"({"width":"2in"})", panel_m).value().width, 144);
    EXPECT_EQ(json::parse(R"({"width":{"px":192}})", panel_m).value().width, 144);
    auto two = json::parse(R"({"width":{"in":2,"px":192}})", panel_m);
    ASSERT_FALSE(two);
    EXPECT_EQ(two.error().code(), errc::type_mismatch);
    EXPECT_EQ(two.error().path(), "/width");
    EXPECT_NE(std::string(two.error().message().as_string_view()).find("one representation expected, got in, px"), std::string::npos);
    auto none = json::parse(R"({"width":{}})", panel_m);
    ASSERT_FALSE(none);
    EXPECT_EQ(error_of(json::parse(R"({"width":{"cm":1}})", panel_m)).code(), errc::unknown_field);
    // the DOM reader the same
    auto dom = json::parse(R"({"width":{"in":2,"pt":1}})").value().as(panel_m);
    ASSERT_FALSE(dom);
    EXPECT_EQ(dom.error().path(), "/width");
    // written: the first readable representation alone, which reads back
    // (DESIGN 1538; every one before it, which its reader refused)
    panel b{144};
    EXPECT_EQ(json::stringify(b, panel_m).value(), R"({"width":{"pt":144}})");
    EXPECT_EQ(json::parse(json::stringify(b, panel_m).value().as_string_view(), panel_m).value().width, 144);
    // the value form alone, at an entry (as_value gives a view: written only)
    auto as_text_view = mapper_view<panel>({{"width", &panel::width, length.as_value()}});
    EXPECT_EQ(json::stringify(b, as_text_view).value(), R"({"width":"144pt"})");
}

// --- XML ---

TEST(MapperXml, ViewsBothWays) {
    auto view = mapper_view<person>({{"born", &person::birth_year, {.attribute = true}}, {"name", [](const person& p) { return p.first_name; }}});
    person p{"Ada", "Lovelace", 1815};
    EXPECT_EQ(xml::stringify("person", p, view).value(), R"(<person born="1815"><name>Ada</name></person>)");
    auto m = mapper<person>({{"born", &person::birth_year, &person::birth_year, {.attribute = true}}, {"name", [](person& x, const string& v) { x.first_name = v; }}});
    auto back = xml::parse(R"(<person born="1900"><name>Ela</name></person>)", m);
    ASSERT_TRUE(back);
    EXPECT_EQ(back->birth_year, 1900);
    EXPECT_EQ(back->first_name, "Ela");
    auto refused = mapper<account>({{"email", email_setter}});
    auto bad = xml::parse(R"(<a><email>x</email></a>)", refused);
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().code(), errc::invalid_value);
    EXPECT_EQ(bad.error().path(), "/a/email");
}

TEST(MapperXml, ATypeOfAnotherLibrary) {
    auto point_mapper = mapper<geo::point>({{"x", &geo::point::set_x, &geo::point::x}, {"y", &geo::point::set_y, &geo::point::y}});
    marker m{"home", {}};
    m.at.set_y(3);
    auto text = xml::stringify("marker", m, point_mapper);
    ASSERT_TRUE(text);
    EXPECT_EQ(*text, "<marker><label>home</label><at><x>0</x><y>3</y></at></marker>");
    auto back = xml::parse<marker>(*text, point_mapper);
    ASSERT_TRUE(back);
    EXPECT_EQ(back->at.y(), 3);
    EXPECT_EQ(error_of(xml::stringify("marker", m)).code(), errc::unsupported_value);
}

// --- CSV ---

TEST(MapperCsv, ColumnsOfAView) {
    auto columns = mapper_view<order>({
        {"id", &order::id},
        {"customer", &order::customer},
        {"gross", [](const order& o) { return o.net * (1 + o.vat_rate); }},
    });
    sgcl::vector<order> orders;
    orders.push_back(order{1, "Ala", 100});
    orders.push_back(order{2, "Ola", 50});
    EXPECT_EQ(csv::stringify(orders, columns).value(), "id,customer,gross\n1,Ala,123\n2,Ola,61.5\n");
    auto rows = mapper<order>({{"id", &order::id}, {"customer", &order::customer}, {"net", &order::net}});
    csv::reader r(string("id,customer,net\n3,Ela,10.5\n"));
    auto o = r.read(rows);
    ASSERT_TRUE(o);
    EXPECT_EQ(o->customer, "Ela");
    EXPECT_EQ(o->net, 10.5);
    EXPECT_FALSE(r.read(rows));
    auto all = csv::parse(string("id,customer,net\n4,A,1\n5,B,2\n"), rows);
    ASSERT_TRUE(all);
    EXPECT_EQ(all->size(), 2u);
    // a refusal of a setter, with its column
    auto strict = mapper<account>({{"email", email_setter}});
    auto bad = csv::parse(string("email\nnope\n"), strict);
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().code(), errc::invalid_value);
    EXPECT_EQ(bad.error().path(), "/email");
}

TEST(MapperCsv, ARecordCellByItsValueForm) {
    auto as_id = mapper_view<user>([](const user& u) { return u.id; });
    auto view = mapper_view<post>({{"id", &post::id}, {"author", &post::author, as_id}});
    sgcl::vector<post> posts;
    post p;
    p.id = 1;
    p.author.id = 9;
    posts.push_back(p);
    EXPECT_EQ(csv::stringify(posts, view).value(), "id,author\n1,9\n");
    // without one: a data place, unsupported_value
    auto plain = mapper_view<post>({{"author", &post::author}});
    EXPECT_EQ(error_of(csv::stringify(posts, plain)).code(), errc::unsupported_value);
}

// --- protobuf and its JSON ---

TEST(MapperProtobuf, NumbersFromOptions) {
    auto m = mapper<message>({
        {"id", &message::id, &message::id, {.number = 1}},
        {"text", &message::text, &message::text, {.number = 2}},
        {"tags", &message::tags, &message::tags, {.number = 3}},
    });
    message msg;
    msg.id = 150;
    msg.text = "hi";
    msg.tags.push_back(1);
    msg.tags.push_back(2);
    auto wire = protobuf::encode(msg, m);
    // 08 96 01 12 02 68 69 1a 02 01 02
    ASSERT_EQ(wire.size(), 11u);
    EXPECT_EQ(uint8_t(wire[0]), 0x08);
    EXPECT_EQ(uint8_t(wire[1]), 0x96);
    auto back = protobuf::decode(wire, m);
    ASSERT_TRUE(back);
    EXPECT_EQ(back->id, 150);
    EXPECT_EQ(back->text, "hi");
    EXPECT_EQ(back->tags.size(), 2u);
    auto j = protobuf::to_json(msg, m);
    EXPECT_EQ(j.to_string(), R"({"id":150,"text":"hi","tags":[1,2]})");
    auto from = protobuf::from_json<message>(j, m);
    ASSERT_TRUE(from);
    EXPECT_EQ(from->text, "hi");
}

TEST(MapperProtobuf, AJsonSetterIsUnsupported) {
    auto own = mapper<geo::point>([](geo::point& p, const json& j) { p.set_x(j.as_double(0)); });
    struct holder {
        geo::point at;
    };
    auto m = mapper<holder>({{"at", &holder::at, &holder::at, own, {.number = 1}}});
    sgcl::vector<byte> wire;
    wire.push_back(byte(0x0a));
    wire.push_back(byte(0x00));
    auto r = protobuf::decode(wire, m);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), errc::unsupported_value);
    EXPECT_EQ(r.error().path(), "/at");
}

// --- CBOR graphs ---

TEST(MapperCbor, ViewsBothWays) {
    auto m = mapper<user>({{"id", &user::id, &user::id}, {"manager", &user::manager, &user::manager}});
    user u;
    u.id = 1;
    u.manager = make_tracked<user>();
    u.manager->id = 2;
    u.manager->name = "dropped";
    auto bytes = cbor::encode(u, m);
    ASSERT_TRUE(bytes);
    auto back = cbor::decode(*bytes, m);
    ASSERT_TRUE(back);
    EXPECT_EQ(back->manager->id, 2);
    EXPECT_EQ(back->manager->name, "");
    auto refused = mapper<account>({{"email", email_setter, [](const account& a) { return a.email; }}});
    account a;
    a.email = "nope";
    auto bad = cbor::decode(cbor::encode(a, refused).value(), refused);
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().code(), errc::invalid_value);
}

// --- the tools over describe ---

TEST(MapperTools, ThroughAView) {
    auto view = mapper_view<user>({{"id", &user::id}, {"name", &user::name}});
    user a;
    a.id = 1;
    a.name = "A";
    a.password_hash = "x";
    user b = a;
    b.password_hash = "y";
    EXPECT_FALSE(deep_equal(a, b));
    EXPECT_TRUE(deep_equal(a, b, view));
    EXPECT_EQ(deep_hash(a, view), deep_hash(b, view));
    EXPECT_EQ(debug_string(a, view), R"({id: 1, name: "A"})");
    b.name = "B";
    auto changes = diff_fields(a, b, view);
    ASSERT_EQ(changes.size(), 1u);
    EXPECT_EQ(changes[0].path, "/name");
    auto m = mapper<user>({{"id", &user::id, &user::id}});
    auto copy = clone(a, m);
    EXPECT_EQ(copy.id, 1);
    EXPECT_EQ(copy.name, "");
    auto checked = mapper_view<account>({{"age", &account::age, {.min = 0}}});
    account acc;
    acc.age = -1;
    auto problems = validate(acc, checked);
    ASSERT_EQ(problems.size(), 1u);
    EXPECT_EQ(problems[0].path(), "/age");
    auto computed = mapper_view<person>({{"len", [](const person& p) { return int(p.first_name.size()); }, {.max = 2}}});
    EXPECT_EQ(validate(person{"Ada", "", 0}, computed).size(), 1u);
}

// deep_hash keeps the views over the parts it visits later beside them (not
// in each part): the elements of a vector, hashed through the call's view,
// are still hashed under it (password_hash hidden, id seen)
TEST(MapperTools, HashOfPartsThroughAView) {
    auto view = mapper_view<user>({{"id", &user::id}, {"name", &user::name}});
    auto users = [](const char* secret, int64_t last) {
        sgcl::vector<user> v;
        for (int64_t i = 1; i <= 3; ++i) {
            user u;
            u.id = i == 3 ? last : i;
            u.name = "U";
            u.password_hash = secret;
            v.push_back(u);
        }
        return v;
    };
    EXPECT_EQ(deep_hash(users("x", 3), view), deep_hash(users("y", 3), view));
    EXPECT_NE(deep_hash(users("x", 3)), deep_hash(users("y", 3)));
    EXPECT_NE(deep_hash(users("x", 3), view), deep_hash(users("x", 4), view));
}

TEST(MapperSchema, OfAView) {
    auto view = mapper_view<person>({{"born", &person::birth_year, {.required = true}}, {"name", [](const person& p) { return p.first_name; }}});
    auto s = json_schema::of(view);
    EXPECT_EQ(exact_string(s["properties"]["born"]["type"]).value(), "integer");
    EXPECT_EQ(exact_string(s["properties"]["name"]["type"]).value(), "string");
    EXPECT_EQ(exact_string(s["required"][0]).value(), "born");
}

TEST(MapperSettings, LoadThroughAMapper) {
    auto m = mapper<server_config>({{"host", &server_config::host, &server_config::host}, {"port", [](server_config& c, int32_t p) { return p > 0 && (c.port = p, true); }, &server_config::port}});
    settings<server_config>::options o;
    o.arguments.push_back(string("--port=9090"));
    o.watch = false;
    auto s = settings<server_config>::load(o, m);
    ASSERT_TRUE(s);
    EXPECT_EQ(s->get()->port, 9090);
    settings<server_config>::options bad;
    bad.arguments.push_back(string("--port=0"));
    bad.watch = false;
    auto r = settings<server_config>::load(bad, m);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), errc::invalid_value);
}

TEST(MapperStencil, RenderThroughAView) {
    auto t = sgcl::txt::stencil(string("{{ name }} ({{ id }})"));
    auto view = mapper_view<user>({{"id", &user::id}, {"name", [](const user& u) { return string(std::string(u.name.as_string_view()) + "!"); }}});
    user u;
    u.id = 5;
    u.name = "Ala";
    EXPECT_EQ(t.render(u, view), "Ala! (5)");
    EXPECT_EQ(t.render(u, mapper_view<user>()), "Ala (5)");
}

// --- the tools over object graphs: an entry's view down to the first pointer ---

// An object reached through a tracked_ptr is one object however it is
// reached: clone makes one copy of it, deep_hash one hash, the cbor graph
// one shareable item. So below a pointer only the call's view holds; an
// entry's view holds over the entry's value down to the first pointer
TEST(MapperTools, AnEntrysViewStopsAtAPointer) {
    auto author = mapper<user>({{"id", &user::id, &user::id}, {"manager", &user::manager, &user::manager}});
    auto pm = mapper<post>({{"id", &post::id, &post::id}, {"author", &post::author, &post::author, author}});
    post p;
    p.id = 1;
    p.author.id = 2;
    p.author.name = "hidden";
    p.author.manager = make_tracked<user>();
    p.author.manager->id = 3;
    p.author.manager->name = "M";
    // the manager: a user under no view of the call, so its default view
    EXPECT_EQ(std::string(debug_string(p, pm).as_string_view()), R"({id: 1, author: {id: 2, manager: {id: 3, name: "M", password_hash: "", manager: null, reports: [], home: {city: "", street: ""}}}})");
    auto copy = clone(p, pm);
    EXPECT_EQ(copy.author.id, 2);
    EXPECT_EQ(copy.author.name, "");
    ASSERT_TRUE(copy.author.manager);
    EXPECT_NE(copy.author.manager.get(), p.author.manager.get());
    EXPECT_EQ(copy.author.manager->name, "M");
    auto bytes = cbor::encode(p, pm);
    ASSERT_TRUE(bytes);
    auto back = cbor::decode(*bytes, pm);
    ASSERT_TRUE(back);
    EXPECT_EQ(back->author.name, "");
    ASSERT_TRUE(back->author.manager);
    EXPECT_EQ(back->author.manager->name, "M");
    EXPECT_TRUE(deep_equal(p, *back, pm));
    EXPECT_EQ(deep_hash(p, pm), deep_hash(*back, pm));
    EXPECT_EQ(deep_hash(copy, pm), deep_hash(p, pm));
    // the manager's name differs: below the pointer the default view sees it
    back->author.manager->name = "N";
    EXPECT_FALSE(deep_equal(p, *back, pm));
    auto changes = diff_fields(p, *back, pm);
    ASSERT_EQ(changes.size(), 1u);
    EXPECT_EQ(changes[0].path, "/author/manager/name");
    // the author's own name is under the entry's view: not compared
    back->author.manager->name = "M";
    back->author.name = "other";
    EXPECT_TRUE(deep_equal(p, *back, pm));
    EXPECT_TRUE(diff_fields(p, *back, pm).empty());
    // a tree format writes the entry's view below the pointer too
    EXPECT_EQ(json::stringify(p, pm).value(), R"({"id":1,"author":{"id":2,"manager":{"id":3,"manager":null}}})");
}

// clone writes through the mapper's setters: a setter of a member function
// or a lambda gets a copy made apart, its refusal is invalid_argument
TEST(MapperTools, CloneThroughSetters) {
    auto m = mapper<account>({{"email", email_setter, [](const account& a) { return a.email; }}, {"age", &account::age, &account::age}});
    account a;
    a.email = "a@b";
    a.age = 7;
    auto copy = clone(a, m);
    EXPECT_EQ(copy.email, "a@b");
    EXPECT_EQ(copy.age, 7);
    a.email = "nope";
    EXPECT_THROW((void)clone(a, m), std::invalid_argument);
    // a value form copied through its setter
    auto as_id = mapper<user>([](user& u, int64_t v) { u.id = v; }, [](const user& u) { return u.id; });
    user u;
    u.id = 9;
    u.name = "dropped";
    auto c = clone(u, as_id);
    EXPECT_EQ(c.id, 9);
    EXPECT_EQ(c.name, "");
    // a vector of them: every element through the view
    sgcl::vector<user> all;
    all.push_back(u);
    all.push_back(u);
    auto cs = clone(all, as_id);
    ASSERT_EQ(cs.size(), 2u);
    EXPECT_EQ(cs[1].id, 9);
    EXPECT_EQ(cs[1].name, "");
    // a getter's value read, a member written: the point by its functions
    auto pt = mapper<geo::point>({{"x", &geo::point::set_x, &geo::point::x}, {"y", &geo::point::set_y, &geo::point::y}});
    geo::point g;
    g.set_x(1.5);
    g.set_y(-2);
    auto gc = clone(g, pt);
    EXPECT_EQ(gc.x(), 1.5);
    EXPECT_EQ(gc.y(), -2);
}

// --- memory (DESIGN 554): a view costs nothing per value ---

namespace {
    sgcl::vector<user> users_of(size_t n) {
        sgcl::vector<user> v;
        for (size_t i = 0; i < n; ++i) {
            user u;
            u.id = int64_t(i);
            u.name = "user";
            u.password_hash = "$argon2id$v=19$m=65536";
            v.push_back(u);
        }
        return v;
    }
}

// The text of a vector of users through a view with a computed entry: the
// text alone, about 20 bytes a user. Unmanaged: the writer's buffer of the
// text, grown by doubling (measured 54.6 B of peak, 65.5 allocated a user in
// Release; without the view the same buffer of the whole user's text, 196.6
// and 262.1): nothing of the view's per user, the views of the walk on its
// stack and the getter's value on the stack for its write; from 8000 users
// on, past the room the writer keeps on its stack
TEST(MapperMemory, JsonThroughAViewMakesTheTextOnly) {
    auto view = mapper_view<user>({{"id", &user::id}, {"len", [](const user& u) { return int(u.name.size()); }}});
    auto f = [&](const sgcl::vector<user>& v) { return json::stringify(v, view).value(); };
    EXPECT_MEMORY_LINEAR(users_of, f, memory_linearity::Options{.n = 8000, .peak_per_unit = 72, .allocated_per_unit = 80, .which = memory_linearity::memory::unmanaged});
}

// Managed (counted in Debug): the string of the text
TEST(MapperMemory, JsonThroughAViewMakesTheTextOnlyManaged) {
    auto view = mapper_view<user>({{"id", &user::id}, {"len", [](const user& u) { return int(u.name.size()); }}});
    auto f = [&](const sgcl::vector<user>& v) { return json::stringify(v, view).value(); };
    EXPECT_MEMORY_LINEAR(users_of, f, memory_linearity::Options{.n = 8000, .peak_per_unit = 64, .allocated_per_unit = 80, .which = memory_linearity::memory::managed});
}

// deep_hash through a view whose entry is computed. Unmanaged: the walk's
// list of the vector's elements (without a view 49.2 B of peak, 65.5
// allocated a user) and the roots of the getter's values it keeps, one a
// user (measured 49.2 and 81.9 in Debug)
TEST(MapperMemory, DeepHashThroughAGetter) {
    auto view = mapper_view<user>({{"id", &user::id}, {"len", [](const user& u) { return int(u.name.size()); }}});
    auto f = [&](const sgcl::vector<user>& v) { return deep_hash(v, view); };
    EXPECT_MEMORY_LINEAR(users_of, f, memory_linearity::Options{.peak_per_unit = 96, .allocated_per_unit = 112, .which = memory_linearity::memory::unmanaged});
}

// Managed (counted in Debug): the getter's value kept for the walk's steps,
// a managed copy each, and the list that holds them, freed with the walk
TEST(MapperMemory, DeepHashThroughAGetterKeepsOneCopyPerValue) {
    auto view = mapper_view<user>({{"id", &user::id}, {"len", [](const user& u) { return int(u.name.size()); }}});
    auto f = [&](const sgcl::vector<user>& v) { return deep_hash(v, view); };
    EXPECT_MEMORY_LINEAR(users_of, f, memory_linearity::Options{.peak_per_unit = 96, .allocated_per_unit = 128, .which = memory_linearity::memory::managed});
}
