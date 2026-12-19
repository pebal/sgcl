//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// mapper_view and mapper (core/mapper.h): every constructor form, the rule of
// a mapper's entry (the second element writes, the third reads), narrowing
// and extension, the metadata at its boundaries, get/set and their texts by
// name and by index, make, as_value, the value form's precedence in the
// places of a text, immutability (copies share the state, a move is a
// copy, threads read through one view), and the default view made once
// from describe (offsets from a probe; a type without a default
// constructor described object by object).
#include <tests/types.h>
#include <sgcl/core/mapper.h>

#include <atomic>
#include <limits>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace mapper_test {
    enum class role { reader, writer, admin };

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
        int age = 0;
        optional<int> score;
        role access = role::reader;
        bool active = false;
        double weight = 0;
        tracked_ptr<user> manager;
        vector<string> tags;
        address home;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("name", name).required();
            f.add("password_hash", password_hash);
            f.add("age", age).min(0).max(150);
            f.add("score", score);
            f.add("access", access).names({"reader", "writer", "admin"});
            f.add("active", active);
            f.add("weight", weight);
            f.add("manager", manager);
            f.add("tags", tags);
            f.add("home", home);
        }
    };

    // described by a free function, in its own namespace
    namespace lib {
        struct point {
            double x = 0;
            double y = 0;
        };

        inline void describe(field_list& f, point& p) {
            f.add("x", p.x);
            f.add("y", p.y);
        }
    }

    struct base {
        int a = 1;

        void describe(field_list& f) {
            f.add("a", a);
        }
    };

    struct derived : base {
        int b = 2;

        void describe(field_list& f) {
            base::describe(f);
            f.add("b", b);
        }
    };

    // no default constructor: described object by object
    struct fixed_name {
        string name;
        int n = 0;

        explicit fixed_name(string s) noexcept
        : name(std::move(s)) {
        }

        void describe(field_list& f) {
            f.add("name", name);
            f.add("n", n);
        }
    };

    // virtual functions: described object by object
    struct shape {
        virtual ~shape() = default;
        virtual double area() const {
            return 0;
        }

        int sides = 0;

        void describe(field_list& f) {
            f.add("sides", sides);
        }
    };

    // a wide type: the index of the names
    struct wide {
        int v[40] = {};

        void describe(field_list& f) {
            static const char* const names[40] = {"f00", "f01", "f02", "f03", "f04", "f05", "f06", "f07", "f08", "f09",
                                                  "f10", "f11", "f12", "f13", "f14", "f15", "f16", "f17", "f18", "f19",
                                                  "f20", "f21", "f22", "f23", "f24", "f25", "f26", "f27", "f28", "f29",
                                                  "f30", "f31", "f32", "f33", "f34", "f35", "f36", "f37", "f38", "f39"};
            for (int i : range(40)) {
                f.add(names[i], v[i]);
            }
        }
    };

    struct keeps {
        int n = 0;
        vector<byte> unknown;

        void describe(field_list& f) {
            f.add("n", n).number(1);
            f.keep_unknown(unknown);
        }
    };

    // of another library: private members, getters and setters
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

    // the forms of a text: to_text, a conversion operator, none
    struct with_text {
        int v = 0;

        string to_text() const {
            return string("T" + std::to_string(v));
        }

        static optional<with_text> from_text(const string& s) {
            if (s.as_string_view().empty() || s.as_string_view()[0] != 'T') {
                return nullopt;
            }
            return with_text{std::stoi(std::string(s.as_string_view().substr(1)))};
        }
    };

    struct converts {
        int v = 3;

        explicit operator string() const {
            return string("C" + std::to_string(v));
        }

        void describe(field_list& f) {
            f.add("v", v);
        }
    };

    struct plain {
        int v = 4;

        void describe(field_list& f) {
            f.add("v", v);
        }
    };

    struct account {
        string email;
        int age = 0;
    };

    struct throws_on_get {
        int v = 0;
    };
}

using namespace mapper_test;

// --- constructors ---

TEST(MapperView, MemberEntriesReadInPlace) {
    auto view = mapper_view<user>({{"id", &user::id}, {"name", &user::name}});
    user u;
    u.id = 7;
    u.name = "Ala";
    EXPECT_EQ(view.size(), 2u);
    EXPECT_EQ(view.name(0), "id");
    EXPECT_EQ(view.name(1), "name");
    auto id = view.get<int64_t>(u, "id");
    ASSERT_TRUE(id);
    EXPECT_EQ(*id, 7);
    auto text = view.get_text(u, 1);
    ASSERT_TRUE(text);
    EXPECT_EQ(*text, "Ala");
    // a member entry is in place: no getter between it and the object
    const auto* t = detail::MapperAccess::table(view);
    ASSERT_NE(t, nullptr);
    EXPECT_FALSE(t->entries[0].flags & detail::GetsThrough);
    EXPECT_EQ(t->entries[0].offset, reinterpret_cast<char*>(&u.id) - reinterpret_cast<char*>(&u));
}

TEST(MapperView, EmptyListIsAViewOfNothing) {
    auto view = mapper_view<user>({});
    EXPECT_EQ(view.size(), 0u);
    EXPECT_FALSE(view.find("id"));
    EXPECT_EQ(view.name(0), "");
    user u;
    EXPECT_EQ(error_of(view.get<int>(u, 0)).why(), mapper_error::reason::unknown_field);
}

TEST(MapperView, ComputedEntry) {
    auto card = mapper_view<user>({{"id", &user::id}, {"label", [](const user& u) { return string(std::string(u.name.as_string_view()) + "#" + std::to_string(u.id)); }}});
    user u;
    u.id = 3;
    u.name = "Ola";
    EXPECT_EQ(value_of(card.get_text(u, "label")), "Ola#3");
    EXPECT_EQ(value_of(card.get<string>(u, 1)), "Ola#3");
    const auto* t = detail::MapperAccess::table(card);
    EXPECT_TRUE(t->entries[1].flags & detail::GetsThrough);
}

TEST(MapperView, GetterReturningAReferenceATemporaryAndAPointer) {
    auto by_ref = mapper_view<user>({{"name", [](const user& u) -> const string& { return u.name; }}});
    auto temp = mapper_view<user>({{"twice", [](const user& u) { return u.age * 2; }}});
    auto ptr = mapper_view<user>({{"manager", [](const user& u) { return u.manager; }}});
    user u;
    u.name = "N";
    u.age = 21;
    u.manager = make_tracked<user>();
    u.manager->name = "M";
    EXPECT_EQ(value_of(by_ref.get<string>(u, 0)), "N");
    EXPECT_EQ(value_of(temp.get<int>(u, 0)), 42);
    auto m = ptr.get<tracked_ptr<user>>(u, 0);
    ASSERT_TRUE(m);
    EXPECT_EQ((*m)->name, "M");
}

TEST(MapperView, MemberFunctionGetters) {
    auto s = mapper_view<string>({{"size", &string::size}, {"hash", &string::hash}});
    string text("hello");
    EXPECT_EQ(value_of(s.get<size_t>(text, "size")), 5u);
    EXPECT_EQ(value_of(s.get<size_t>(text, "hash")), text.hash());
    // the value form of a string is the text itself
    EXPECT_EQ(s.get_text(text), "hello");
}

TEST(MapperView, ValueFormForms) {
    auto u = mapper_view<user>({{"id", &user::id}}, [](const user& x) { return x.name; });
    auto id = mapper_view<user>([](const user& x) { return x.id; });
    user x;
    x.id = 9;
    x.name = "Ela";
    EXPECT_EQ(u.size(), 1u);
    EXPECT_EQ(u.get_text(x), "Ela");
    EXPECT_EQ(id.size(), 0u);
    EXPECT_EQ(id.get_text(x), "9");
}

TEST(MapperView, DuplicateAndEmptyNamesThrow) {
    EXPECT_THROW((mapper_view<user>({{"id", &user::id}, {"id", &user::age}})), invalid_argument);
    EXPECT_THROW((mapper_view<user>({{"", &user::id}})), invalid_argument);
    EXPECT_THROW((mapper<user>({{"a", &user::id}, {"a", &user::age}})), invalid_argument);
    try {
        mapper_view<user>({{"id", &user::id}, {"id", &user::age}});
        FAIL();
    } catch (const invalid_argument& e) {
        EXPECT_NE(std::string(e.what()).find("\"id\""), std::string::npos);
    }
}

TEST(MapperView, NonAsciiNames) {
    auto v = mapper_view<user>({{"imię", &user::name}, {"wiek", &user::age}});
    user u;
    u.name = "Zoë";
    EXPECT_EQ(v.find("imię"), optional<size_t>(0));
    EXPECT_EQ(value_of(v.get_text(u, "imię")), "Zoë");
}

// --- the default view ---

TEST(MapperDefaultView, FromDescribe) {
    mapper_view<user> v;
    EXPECT_EQ(v.size(), 11u);
    EXPECT_EQ(v.name(0), "id");
    EXPECT_EQ(v.find("home"), optional<size_t>(10));
    EXPECT_EQ(v.find("nope"), nullopt);
    user u;
    u.age = 30;
    EXPECT_EQ(value_of(v.get<int>(u, "age")), 30);
    // no state: the default, the same for every view of the type
    mapper_view<user> w;
    EXPECT_EQ(detail::MapperAccess::table(v), nullptr);
    EXPECT_TRUE(v == w);
    // the table made once (the default), or each object's own
    field_list a;
    field_list b;
    user x;
    user y;
    if constexpr (detail::DescribeOnce) {
        EXPECT_EQ(detail::value_ops<user>()->default_view(&x, &a), detail::value_ops<user>()->default_view(&y, &b));
    } else {
        EXPECT_EQ(detail::value_ops<user>()->default_view(&x, &a), &detail::FieldAccess::table(a, detail::value_ops<user>()));
        EXPECT_EQ(detail::value_ops<user>()->default_view(&y, &b), &detail::FieldAccess::table(b, detail::value_ops<user>()));
    }
}

TEST(MapperDefaultView, FreeDescribeAndBases) {
    mapper_view<lib::point> p;
    EXPECT_EQ(p.size(), 2u);
    lib::point pt{1.5, 2};
    EXPECT_EQ(value_of(p.get_text(pt, "x")), "1.5");
    mapper_view<derived> d;
    EXPECT_EQ(d.size(), 2u);
    derived o;
    EXPECT_EQ(value_of(d.get<int>(o, "a")), 1);
    EXPECT_EQ(value_of(d.get<int>(o, "b")), 2);
}

TEST(MapperDefaultView, KeepUnknownOffset) {
    field_list scratch;
    keeps k;
    const detail::MapperTable* t = detail::value_ops<keeps>()->default_view(&k, &scratch);
    ASSERT_NE(t, nullptr);
    EXPECT_EQ(detail::FieldAccess::unknown(*t, &k), &k.unknown);
}

TEST(MapperDefaultView, WideTypeUsesTheIndex) {
    mapper_view<wide> v;
    EXPECT_EQ(v.size(), 40u);
    field_list scratch;
    wide w;
    const detail::MapperTable* t = detail::value_ops<wide>()->default_view(&w, &scratch);
    // the table made once has the index (the default), an object's
    // own list is walked; the type's names have it either way
    EXPECT_EQ(t->index.slots != nullptr, detail::DescribeOnce);
    EXPECT_NE(detail::RecordOps<wide>::names()->index.slots, nullptr);
    for (int i : range(40)) {
        w.v[i] = i * 3;
    }
    EXPECT_EQ(value_of(v.get<int>(w, "f27")), 81);
    EXPECT_EQ(v.find("f39"), optional<size_t>(39));
    EXPECT_EQ(v.find("f40"), nullopt);
    EXPECT_EQ(t->find("f00"), 0u);
    EXPECT_EQ(t->find_from(5, "f05"), 5u);
    EXPECT_EQ(t->find_from(5, "f07"), 7u);
}

TEST(MapperDefaultView, NoDefaultConstructorIsDescribedPerObject) {
    static_assert(!detail::RecordOps<fixed_name>::Probed && !detail::RecordOps<fixed_name>::Once);
    static_assert(!detail::RecordOps<shape>::Probed && !detail::RecordOps<shape>::Once);
    static_assert(detail::RecordOps<user>::Probed && detail::RecordOps<user>::Once == detail::DescribeOnce);
    mapper_view<fixed_name> v;
    EXPECT_EQ(v.size(), 0u);    // nothing to probe: known per object
    EXPECT_EQ(v.find("name"), nullopt);
    fixed_name f(string("Ala"));
    f.n = 5;
    EXPECT_EQ(value_of(v.get<int>(f, "n")), 5);
    EXPECT_EQ(value_of(v.get_text(f, 0)), "Ala");
    // a view over it cannot be narrowed: no probe
    EXPECT_THROW(mapper_view(v, {"name"}), invalid_argument);
    // one with virtual functions is probed for a view made over it
    mapper_view<shape> s;
    auto narrow = mapper_view(s, {"sides"});
    EXPECT_EQ(narrow.size(), 1u);
}

// A class with a virtual base and no virtual function (not
// std::is_polymorphic): inside a derived object the base sits elsewhere than
// in a complete object, so the place of a member of the base is no offset
// fixed for the type. Such a class, unless final, is described object by
// object, its members reached through their pointers, also when the table
// made once is in force (the default); a final one may keep it
// (its objects are always complete). On ece7cd6f5 x read
// U::a (33) and a set wrote it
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
        int b = 44;
    };

    struct vb_final final : virtual vb_base {
        int y = 22;

        void describe(field_list& f) {
            f.add("x", x);
            f.add("y", y);
        }
    };
}

TEST(MapperDefaultView, AVirtualBaseIsDescribedPerObject) {
    static_assert(!detail::RecordOps<vb_t>::Probed && !detail::RecordOps<vb_t>::Once);
    static_assert(!detail::MemberByOffset<vb_t>);
    static_assert(detail::RecordOps<vb_final>::Probed);
    static_assert(detail::RecordOps<vb_base>::Probed);
    tracked_ptr<vb_t> p = make_tracked<vb_u>();
    // the default view
    mapper_view<vb_t> def;
    EXPECT_EQ(value_of(def.get<int>(*p, "x")), 11);
    EXPECT_EQ(value_of(def.get<int>(*p, "y")), 22);
    EXPECT_EQ(value_of(def.get_text(*p, "x")), "11");
    // a view of member pointers, one of them into the virtual base
    auto members = mapper_view<vb_t>({{"x", &vb_t::x}, {"y", &vb_t::y}});
    EXPECT_EQ(value_of(members.get<int>(*p, "x")), 11);
    EXPECT_EQ(value_of(members.get<int>(*p, 1)), 22);
    // a mapper writes the base's member, not the derived object's
    auto m = mapper<vb_t>({{"x", &vb_t::x, &vb_t::x}});
    ASSERT_TRUE(m.set(*p, "x", 5));
    const vb_u& u = static_cast<const vb_u&>(*p);
    EXPECT_EQ(u.x, 5);
    EXPECT_EQ(u.a, 33);
    EXPECT_EQ(u.b, 44);
    // a complete object reads the same
    vb_t whole;
    EXPECT_EQ(value_of(def.get<int>(whole, "x")), 11);
    vb_final f;
    EXPECT_EQ(value_of(mapper_view<vb_final>().get<int>(f, "x")), 11);
    // a view made over the default one would take the places of a
    // complete object: refused, as for a type without a default
    // constructor; a final one narrows
    EXPECT_THROW(mapper_view(def, {"x"}), invalid_argument);
    EXPECT_THROW(mapper<vb_t>(def, {{"y", &vb_t::y, &vb_t::y}}), invalid_argument);
    auto narrow = mapper_view(mapper_view<vb_final>(), {"x"});
    EXPECT_EQ(value_of(narrow.get<int>(f, 0)), 11);
}

// --- narrowing ---

TEST(MapperNarrowing, SubsetReorderedAndErrors) {
    auto brief = mapper_view(mapper_view<user>(), {"name", "id"});
    static_assert(std::is_same_v<decltype(brief), mapper_view<user>>);
    EXPECT_EQ(brief.size(), 2u);
    EXPECT_EQ(brief.name(0), "name");
    EXPECT_EQ(brief.name(1), "id");
    auto none = mapper_view(mapper_view<user>(), {});
    EXPECT_EQ(none.size(), 0u);
    auto all = mapper_view(mapper_view<user>(), {"id", "name", "password_hash", "age", "score", "access", "active", "weight", "manager", "tags", "home"});
    EXPECT_EQ(all.size(), 11u);
    EXPECT_THROW(mapper_view(mapper_view<user>(), {"nope"}), invalid_argument);
    EXPECT_THROW(mapper_view(mapper_view<user>(), {"id", "id"}), invalid_argument);
    // a narrowed view narrowed again
    auto only = mapper_view(brief, {"id"});
    user u;
    u.id = 4;
    EXPECT_EQ(only.size(), 1u);
    EXPECT_EQ(value_of(only.get<int>(u, 0)), 4);
    // the options are kept: names of an enum
    auto acc = mapper_view(mapper_view<user>(), {"access"});
    u.access = role::admin;
    EXPECT_EQ(value_of(acc.get_text(u, 0)), "admin");
}

TEST(MapperNarrowing, MapperKeepsItsSetters) {
    auto only_name = mapper(mapper<user>(), {"name"});
    static_assert(std::is_same_v<decltype(only_name), mapper<user>>);
    user u;
    ASSERT_TRUE(only_name.set(u, "name", string("Ola")));
    EXPECT_EQ(u.name, "Ola");
    EXPECT_EQ(error_of(only_name.set(u, "id", 5)).why(), mapper_error::reason::unknown_field);
}

// --- the entry rule of a mapper ---

TEST(MapperEntries, SecondWritesThirdReads) {
    auto m = mapper<user>({{"id", &user::id}, {"name", &user::name, &user::name}});
    EXPECT_FALSE(m.readable(0));
    EXPECT_TRUE(m.writable(0));
    EXPECT_TRUE(m.readable(1));
    EXPECT_TRUE(m.writable(1));
    user u;
    ASSERT_TRUE(m.set(u, "id", 12));
    EXPECT_EQ(u.id, 12);
    EXPECT_EQ(error_of(m.get<int>(u, "id")).why(), mapper_error::reason::write_only);
    // write and read of one member: in place, at one offset
    const auto* t = detail::MapperAccess::table(m);
    EXPECT_FALSE(t->entries[1].flags & (detail::GetsThrough | detail::SetsThrough));
    EXPECT_EQ(t->entries[1].offset, reinterpret_cast<char*>(&u.name) - reinterpret_cast<char*>(&u));
}

TEST(MapperEntries, MixedMembersAndCallables) {
    auto m = mapper<user>({
        {"name", &user::name, [](const user& u) { return string(std::string(u.name.as_string_view()) + "!"); }},
        {"age", [](user& u, int v) { u.age = v * 2; }, &user::age},
        {"other", &user::name, &user::password_hash},   // writes one member, reads another (one type)
    });
    user u;
    u.password_hash = "h";
    ASSERT_TRUE(m.set(u, "other", string("x")));
    EXPECT_EQ(u.name, "x");
    EXPECT_EQ(value_of(m.get<string>(u, "other")), "h");
    ASSERT_TRUE(m.set(u, "name", string("Ala")));
    EXPECT_EQ(u.name, "Ala");
    EXPECT_EQ(value_of(m.get<string>(u, "name")), "Ala!");
    ASSERT_TRUE(m.set(u, "age", 10));
    EXPECT_EQ(u.age, 20);
    EXPECT_EQ(value_of(m.get<int>(u, "age")), 20);
}

TEST(MapperEntries, SettersRefuse) {
    auto form = mapper<account>({
        {"email",
         [](account& a, const string& v) -> expected<void, string> {
             if (v.as_string_view().find('@') == std::string_view::npos) {
                 return unexpected(string("not an e-mail address"));
             }
             a.email = v;
             return {};
         },
         [](const account& a) { return a.email; }},
        {"age", [](account& a, int v) { return v >= 0 && (a.age = v, true); }, &account::age},
    });
    account a;
    auto bad = form.set(a, "email", string("ala"));
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().why(), mapper_error::reason::refused);
    EXPECT_EQ(bad.error().field(), "email");
    EXPECT_EQ(bad.error().detail(), "not an e-mail address");
    EXPECT_EQ(bad.error().message(), "email: not an e-mail address");
    ASSERT_TRUE(form.set(a, "email", string("a@b.c")));
    EXPECT_EQ(a.email, "a@b.c");
    auto neg = form.set(a, "age", -1);
    ASSERT_FALSE(neg);
    EXPECT_EQ(neg.error().why(), mapper_error::reason::refused);
    EXPECT_EQ(neg.error().detail(), "");
    EXPECT_EQ(neg.error().message(), "age: refused");
    EXPECT_EQ(a.age, 0);
}

TEST(MapperEntries, MemberFunctionSettersOfAForeignType) {
    auto pm = mapper<geo::point>({{"x", &geo::point::set_x, &geo::point::x}, {"y", &geo::point::set_y, &geo::point::y}});
    geo::point p;
    ASSERT_TRUE(pm.set(p, "x", 52.25));
    ASSERT_TRUE(pm.set_text(p, "y", string("21")));
    EXPECT_EQ(p.x(), 52.25);
    EXPECT_EQ(p.y(), 21);
    EXPECT_EQ(value_of(pm.get_text(p, "x")), "52.25");
}

// --- extension ---

TEST(MapperExtension, InheritsReadOnlyAddsSettersAppends) {
    auto view = mapper_view<user>({{"id", &user::id}, {"full", [](const user& u) { return u.name; }}});
    auto m = mapper(view, {
        {"id", &user::id},
        {"full", [](user& u, const string& v) { u.name = v; }},
        {"age", &user::age, &user::age},
    });
    static_assert(std::is_same_v<decltype(m), mapper<user>>);
    EXPECT_EQ(m.size(), 3u);
    EXPECT_TRUE(m.readable(0));
    EXPECT_TRUE(m.writable(0));
    EXPECT_TRUE(m.writable(1));
    EXPECT_EQ(m.name(2), "age");
    user u;
    ASSERT_TRUE(m.set(u, "full", string("Ada")));
    EXPECT_EQ(value_of(m.get<string>(u, "full")), "Ada");
    // an entry the extension does not name stays read only
    auto partial = mapper(view, {{"id", &user::id}});
    EXPECT_FALSE(partial.writable(1));
    EXPECT_EQ(error_of(partial.set(u, "full", string("x"))).why(), mapper_error::reason::read_only);
}

TEST(MapperExtension, ReplacesTheGetterAndChecksTheType) {
    auto view = mapper_view<user>({{"n", &user::name}});
    auto m = mapper(view, {{"n", &user::name, [](const user& u) { return string("<" + std::string(u.name.as_string_view()) + ">"); }}});
    user u;
    u.name = "x";
    EXPECT_EQ(value_of(m.get<string>(u, "n")), "<x>");
    EXPECT_THROW(mapper(view, {{"n", &user::age}}), invalid_argument);
}

TEST(MapperExtension, OfTheDefaultViewAndOfAMapper) {
    auto m = mapper(mapper_view<user>(), {{"id", &user::id}});
    EXPECT_EQ(m.size(), 11u);
    EXPECT_TRUE(m.writable(0));
    EXPECT_FALSE(m.writable(1));
    auto from_mapper = mapper(mapper<user>(), {{"extra", &user::age, &user::age}});
    static_assert(std::is_same_v<decltype(from_mapper), mapper<user>>);
    EXPECT_EQ(from_mapper.size(), 12u);
}

// --- metadata at the boundaries ---

TEST(MapperMetadata, Boundaries) {
    auto v = mapper_view<user>({{"id", &user::id}});
    EXPECT_EQ(v.name(1), "");
    EXPECT_EQ(v.name(2), "");
    EXPECT_EQ(v.name(SIZE_MAX), "");
    EXPECT_FALSE(v.readable(1));
    EXPECT_FALSE(v.readable(SIZE_MAX));
    EXPECT_EQ(v.find(""), nullopt);
    EXPECT_EQ(v.find(string("id")), optional<size_t>(0));
    user u;
    auto e = v.get<int>(u, SIZE_MAX);
    ASSERT_FALSE(e);
    EXPECT_EQ(e.error().why(), mapper_error::reason::unknown_field);
    EXPECT_EQ(e.error().message(), "#18446744073709551615: no such entry");
    auto m = mapper<user>({{"id", &user::id, &user::id}});
    EXPECT_FALSE(m.writable(1));
    EXPECT_EQ(error_of(m.set(u, 1, 5)).why(), mapper_error::reason::unknown_field);
    EXPECT_EQ(error_of(m.set(u, "nope", 5)).why(), mapper_error::reason::unknown_field);
}

// --- get, set and their texts ---

TEST(MapperGetSet, EveryKind) {
    mapper<user> m;
    user u;
    ASSERT_TRUE(m.set(u, "id", 5));
    ASSERT_TRUE(m.set(u, "name", string("Ala")));
    ASSERT_TRUE(m.set(u, "score", optional<int>(3)));
    ASSERT_TRUE(m.set(u, "access", role::writer));
    ASSERT_TRUE(m.set(u, "active", true));
    ASSERT_TRUE(m.set(u, "weight", 70.5f));
    ASSERT_TRUE(m.set(u, "tags", vector<string>{"a", "b"}));
    address h;
    h.city = "Kraków";
    ASSERT_TRUE(m.set(u, "home", h));
    EXPECT_EQ(u.id, 5);
    EXPECT_EQ(*u.score, 3);
    EXPECT_EQ(u.access, role::writer);
    EXPECT_TRUE(u.active);
    EXPECT_EQ(u.weight, 70.5);
    EXPECT_EQ(u.tags.size(), 2u);
    EXPECT_EQ(u.home.city, "Kraków");
    EXPECT_EQ(value_of(m.get<role>(u, "access")), role::writer);
    EXPECT_EQ(value_of(m.get<bool>(u, "active")), true);
    EXPECT_EQ(value_of(m.get<vector<string>>(u, "tags")).size(), 2u);
    EXPECT_EQ(value_of(m.get<address>(u, "home")).city, "Kraków");
    // another type than the entry's: a mismatch, numbers aside
    EXPECT_EQ(error_of(m.get<string>(u, "id")).why(), mapper_error::reason::type_mismatch);
    EXPECT_EQ(error_of(m.set(u, "name", 5)).why(), mapper_error::reason::type_mismatch);
    EXPECT_EQ(error_of(m.get<bool>(u, "id")).why(), mapper_error::reason::type_mismatch);
}

TEST(MapperGetSet, NumbersConvertWithTheirRangeChecked) {
    mapper<user> m;
    user u;
    u.id = std::numeric_limits<int64_t>::min();
    EXPECT_EQ(error_of(m.get<int8_t>(u, "id")).why(), mapper_error::reason::out_of_range);
    EXPECT_EQ(error_of(m.get<uint64_t>(u, "id")).why(), mapper_error::reason::out_of_range);
    EXPECT_EQ(value_of(m.get<double>(u, "id")), -9223372036854775808.0);
    u.id = 200;
    EXPECT_EQ(value_of(m.get<uint8_t>(u, "id")), 200);
    EXPECT_EQ(error_of(m.get<int8_t>(u, "id")).why(), mapper_error::reason::out_of_range);
    EXPECT_EQ(error_of(m.set(u, "age", int64_t(1) << 40)).why(), mapper_error::reason::out_of_range);
    EXPECT_EQ(error_of(m.set(u, "age", 1.5)).why(), mapper_error::reason::type_mismatch);
    ASSERT_TRUE(m.set(u, "age", 7.0));
    EXPECT_EQ(u.age, 7);
    EXPECT_EQ(error_of(m.set(u, "age", std::numeric_limits<double>::infinity())).why(), mapper_error::reason::out_of_range);
    u.weight = 2.5;
    EXPECT_EQ(error_of(m.get<int>(u, "weight")).why(), mapper_error::reason::type_mismatch);
    u.weight = 1e30;
    EXPECT_EQ(error_of(m.get<int>(u, "weight")).why(), mapper_error::reason::out_of_range);
    u.weight = 1e300;
    EXPECT_EQ(error_of(m.get<float>(u, "weight")).why(), mapper_error::reason::out_of_range);
    u.weight = 3;
    EXPECT_EQ(value_of(m.get<int>(u, "weight")), 3);
    ASSERT_TRUE(m.set(u, "weight", uint64_t(5)));
    EXPECT_EQ(u.weight, 5);
}

TEST(MapperText, EveryKindAndItsLimits) {
    mapper<user> m;
    user u;
    ASSERT_TRUE(m.set_text(u, "id", string("-0")));
    EXPECT_EQ(u.id, 0);
    EXPECT_EQ(error_of(m.set_text(u, "id", string(" 1"))).why(), mapper_error::reason::type_mismatch);
    EXPECT_EQ(error_of(m.set_text(u, "id", string(""))).why(), mapper_error::reason::type_mismatch);
    EXPECT_EQ(error_of(m.set_text(u, "age", string("99999999999"))).why(), mapper_error::reason::out_of_range);
    EXPECT_EQ(error_of(m.set_text(u, "weight", string("1e400"))).why(), mapper_error::reason::out_of_range);
    ASSERT_TRUE(m.set_text(u, "weight", string("NaN")));
    EXPECT_EQ(value_of(m.get_text(u, "weight")), "NaN");
    ASSERT_TRUE(m.set_text(u, "weight", string("-Inf")));
    EXPECT_EQ(value_of(m.get_text(u, "weight")), "-Inf");
    ASSERT_TRUE(m.set_text(u, "weight", string("0.1")));
    EXPECT_EQ(value_of(m.get_text(u, "weight")), "0.1");
    ASSERT_TRUE(m.set_text(u, "active", string("1")));
    EXPECT_TRUE(u.active);
    ASSERT_TRUE(m.set_text(u, "active", string("False")));
    EXPECT_FALSE(u.active);
    EXPECT_EQ(error_of(m.set_text(u, "active", string("yes"))).why(), mapper_error::reason::type_mismatch);
    EXPECT_EQ(value_of(m.get_text(u, "active")), "false");
    ASSERT_TRUE(m.set_text(u, "access", string("admin")));
    EXPECT_EQ(u.access, role::admin);
    EXPECT_EQ(error_of(m.set_text(u, "access", string("root"))).why(), mapper_error::reason::type_mismatch);
    ASSERT_TRUE(m.set_text(u, "score", string("12")));
    EXPECT_EQ(*u.score, 12);
    EXPECT_EQ(value_of(m.get_text(u, "score")), "12");
    ASSERT_TRUE(m.set_text(u, "score", string("")));   // "" resets an optional
    EXPECT_FALSE(u.score);
    EXPECT_EQ(value_of(m.get_text(u, "score")), "");
    // containers have no text; a record's is its type's name in a text place
    EXPECT_EQ(error_of(m.get_text(u, "tags")).why(), mapper_error::reason::no_text);
    EXPECT_EQ(error_of(m.set_text(u, "tags", string("a"))).why(), mapper_error::reason::no_text);
    EXPECT_EQ(value_of(m.get_text(u, "home")), "mapper_test::address");
    EXPECT_EQ(value_of(m.get_text(u, "manager")), "");
}

TEST(MapperText, ValueFormPrecedence) {
    // the view's unnamed entry first
    auto named = mapper_view<converts>({{"v", &converts::v}}, [](const converts& c) { return string("U" + std::to_string(c.v)); });
    converts c;
    EXPECT_EQ(named.get_text(c), "U3");
    // then to_text (a type with it is one value, not fields)
    mapper_view<with_text> wt([](const with_text& w) { return w.v; });
    with_text w{8};
    EXPECT_EQ(wt.get_text(w), "8");
    auto by_text = mapper_view<with_text>({});
    EXPECT_EQ(by_text.get_text(w), "T8");
    // then a conversion operator to a string, the kind kept: a record
    mapper_view<converts> conv;
    EXPECT_EQ(conv.get_text(c), "C3");
    EXPECT_EQ(conv.size(), 1u);
    // then the type's name
    mapper_view<plain> pl;
    plain p;
    EXPECT_EQ(pl.get_text(p), "mapper_test::plain");
    // a record entry through its entry's view: its value form
    auto inner = mapper_view<address>([](const address& a) { return a.city; });
    auto outer = mapper_view<user>({{"home", &user::home, inner}});
    user u;
    u.home.city = "Gdańsk";
    EXPECT_EQ(value_of(outer.get_text(u, "home")), "Gdańsk");
}

TEST(MapperGetSet, GetterAndSetterThrowing) {
    auto v = mapper_view<throws_on_get>({{"v", [](const throws_on_get& t) -> int {
                                               if (t.v < 0) {
                                                   throw std::runtime_error("negative");
                                               }
                                               return t.v;
                                           }}});
    throws_on_get t{-1};
    EXPECT_THROW(v.get<int>(t, 0), std::runtime_error);
    t.v = 2;
    EXPECT_EQ(value_of(v.get<int>(t, 0)), 2);   // the view is unchanged by a throw
    auto m = mapper<throws_on_get>({{"v", [](throws_on_get&, int) { throw std::runtime_error("no"); }}});
    EXPECT_THROW(m.set(t, "v", 1), std::runtime_error);
    EXPECT_EQ(t.v, 2);
}

TEST(MapperGetSet, ReadOnlyAndWriteOnly) {
    auto view = mapper_view<user>({{"id", &user::id}});
    auto m = mapper(view, {{"name", &user::name}});
    user u;
    EXPECT_EQ(error_of(m.set(u, "id", 1)).why(), mapper_error::reason::read_only);
    EXPECT_EQ(error_of(m.set_text(u, "id", string("1"))).why(), mapper_error::reason::read_only);
    EXPECT_EQ(error_of(m.get<string>(u, "name")).why(), mapper_error::reason::write_only);
    EXPECT_EQ(error_of(m.get_text(u, "name")).why(), mapper_error::reason::write_only);
    EXPECT_EQ(error_of(m.get_text(u, "name")).message(), "name: the entry has no getter");
}

// --- make, as_value ---

TEST(MapperMake, ByNameAndByIndex) {
    auto length = mapper<double>({
        {"pt", [](double& v, double x) { v = x; }, [](double v) { return v; }},
        {"in", [](double& v, double x) { v = x * 72; }, [](double v) { return v / 72; }},
    });
    auto a = length.make("in", 2.0);
    ASSERT_TRUE(a);
    EXPECT_EQ(*a, 144);
    auto i = length.find("pt");
    ASSERT_TRUE(i);
    auto b = length.make(*i, 12.0);
    ASSERT_TRUE(b);
    EXPECT_EQ(*b, 12);
    EXPECT_EQ(value_of(length.get<double>(144.0, "in")), 2);
    EXPECT_EQ(error_of(length.make("cm", 1.0)).why(), mapper_error::reason::unknown_field);
    EXPECT_EQ(error_of(length.make(7, 1.0)).why(), mapper_error::reason::unknown_field);
    auto u = mapper<user>().make("name", string("Ala"));
    ASSERT_TRUE(u);
    EXPECT_EQ(u->name, "Ala");
}

TEST(MapperAsValue, OnlyTheValueForm) {
    auto view = mapper_view<user>({{"id", &user::id}, {"name", &user::name}}, [](const user& u) { return u.id; });
    auto id = view.as_value();
    EXPECT_EQ(id.size(), 0u);
    user u;
    u.id = 77;
    EXPECT_EQ(id.get_text(u), "77");
    const auto* t = detail::MapperAccess::table(id);
    ASSERT_NE(t, nullptr);
    EXPECT_TRUE(detail::writes_value_form(*t));
    // a view without a value form: as_value writes the type as itself
    auto none = mapper_view<user>({{"id", &user::id}}).as_value();
    EXPECT_FALSE(detail::writes_value_form(*detail::MapperAccess::table(none)));
}

// --- aliasing (DESIGN 408) ---

// The value given to set is the object's own member: read before it is
// written, whether the entry writes in place or through a setter
TEST(MapperGetSet, ASetFromTheObjectsOwnMember) {
    user u;
    u.name = "self";
    u.age = 7;
    auto m = mapper<user>({{"name", &user::name, &user::name}, {"age", &user::age, &user::age}});
    ASSERT_TRUE(m.set(u, "name", u.name));
    EXPECT_EQ(u.name, "self");
    ASSERT_TRUE(m.set(u, 1, u.age));
    EXPECT_EQ(u.age, 7);
    ASSERT_TRUE(m.set_text(u, "name", u.name));
    EXPECT_EQ(u.name, "self");
    // through a setter that reads the object while it writes it
    auto through = mapper<user>({{"name", [](user& x, const string& v) { x.name = string(std::string(v.as_string_view()) + "!" + std::string(x.name.as_string_view())); }, &user::name}});
    ASSERT_TRUE(through.set(u, "name", u.name));
    EXPECT_EQ(u.name, "self!self");
    // the default view's set of a member: the same
    ASSERT_TRUE(mapper<user>().set(u, "name", u.name));
    EXPECT_EQ(u.name, "self!self");
}

// A view made over itself, and a mapper extended into itself: the new state
// is made from the old one before the handle takes it
TEST(MapperState, AViewOrAMapperMadeOverItself) {
    auto mv = mapper_view<user>({{"id", &user::id}, {"name", &user::name}});
    const auto before = mv;
    mv = mapper_view<user>(mv, {"name"});
    EXPECT_EQ(mv.size(), 1u);
    EXPECT_EQ(mv.name(0), "name");
    EXPECT_EQ(before.size(), 2u);   // the old state, shared before, unchanged
    auto mm = mapper<user>({{"id", &user::id, &user::id}});
    mm = mapper(mm, {{"name", &user::name, &user::name}});
    EXPECT_EQ(mm.size(), 2u);
    user u;
    ASSERT_TRUE(mm.set(u, "name", string("Ala")));
    // an extension keeps the entries it extends read only
    EXPECT_EQ(error_of(mm.set(u, "id", 3)).why(), mapper_error::reason::read_only);
    EXPECT_EQ(u.name, "Ala");
    EXPECT_EQ(u.id, 0);
    // narrowed to all its names: an equal view, a state of its own
    auto all = mapper_view<user>(before, {"id", "name"});
    EXPECT_EQ(all.size(), 2u);
    EXPECT_FALSE(all == before);
}

// --- immutability ---

TEST(MapperState, CopiesShareMoveIsACopy) {
    auto a = mapper_view<user>({{"id", &user::id}});
    auto b = a;
    EXPECT_TRUE(a == b);
    auto c = std::move(a);
    EXPECT_TRUE(c == b);
    EXPECT_TRUE(a == b);   // the moved-from view keeps its state
    EXPECT_EQ(a.size(), 1u);
    EXPECT_FALSE(a == mapper_view<user>());
    mapper_view<user> d;
    d = std::move(c);
    EXPECT_TRUE(d == b);
    EXPECT_EQ(c.size(), 1u);
    d = d;   // self-assignment
    EXPECT_TRUE(d == b);
    auto m = mapper<user>({{"id", &user::id, &user::id}});
    auto n = std::move(m);
    EXPECT_TRUE(n == m);
    mapper_view<user> sliced = n;   // a mapper as a view: the same state
    EXPECT_TRUE(sliced == n);
}

TEST(MapperState, AHandleOfOneWord) {
    static_assert(req::handle<mapper_view<user>>);
    static_assert(req::handle<mapper<user>>);
    static_assert(sizeof(mapper<user>) == sizeof(void*));
    atomic<mapper_view<user>> current(mapper_view<user>({{"id", &user::id}}));
    current.store(mapper_view<user>({{"name", &user::name}}));
    EXPECT_EQ(current.load().name(0), "name");
}

TEST(MapperState, ThreadsReadThroughOneView) {
    auto view = mapper_view<user>({{"id", &user::id}, {"twice", [](const user& u) { return u.id * 2; }}});
    std::atomic<int> wrong = 0;
    std::vector<std::thread> threads;
    for (int t : range(8)) {
        threads.emplace_back([&wrong, t, view_word = detail::MapperAccess::table(view)] {
            // the table is plain data: shared by the threads as it is
            for (int i : range(2000)) {
                user u;
                u.id = t * 10000 + i;
                int64_t twice = 0;
                auto emit = [&](const void* v, const detail::ValueOps* o) {
                    twice = o->get_int(v);
                    return true;
                };
                detail::emit_entry(*view_word, view_word->entries[1], &u, emit);
                if (twice != u.id * 2) {
                    ++wrong;
                }
            }
        });
    }
    for (auto& th : threads) {
        th.join();
    }
    EXPECT_EQ(wrong.load(), 0);
}

TEST(MapperState, ClosuresAreManagedAndKeptByTheView) {
    auto view = [] {
        tracked_ptr<string> prefix = make_tracked<string>("p:");
        return mapper_view<user>({{"tag", [prefix](const user& u) { return string(std::string(prefix->as_string_view()) + std::string(u.name.as_string_view())); }}});
    }();
    collector::force_collect(true);
    collector::force_collect(true);
    user u;
    u.name = "x";
    EXPECT_EQ(value_of(view.get_text(u, 0)), "p:x");
}

TEST(MapperError, Messages) {
    EXPECT_EQ(mapper_error(mapper_error::reason::unknown_field, string("a")).message(), "a: no such entry");
    EXPECT_EQ(mapper_error(mapper_error::reason::read_only, string("a")).message(), "a: the entry has no setter");
    EXPECT_EQ(mapper_error(mapper_error::reason::write_only, string("a")).message(), "a: the entry has no getter");
    EXPECT_EQ(mapper_error(mapper_error::reason::type_mismatch, string("a")).message(), "a: not a value of the entry's type");
    EXPECT_EQ(mapper_error(mapper_error::reason::out_of_range, string("a")).message(), "a: out of the entry's range");
    EXPECT_EQ(mapper_error(mapper_error::reason::refused, string("a"), string("no")).message(), "a: no");
    EXPECT_EQ(mapper_error(mapper_error::reason::no_text, string("a")).message(), "a: the entry's type has no text");
    EXPECT_TRUE(mapper_error(mapper_error::reason::refused, string("a"), string("no")) == mapper_error(mapper_error::reason::refused, string("a"), string("no")));
    EXPECT_FALSE(mapper_error(mapper_error::reason::refused, string("a")) == mapper_error(mapper_error::reason::refused, string("b")));
}

TEST(MapperTypeName, NormalizedAcrossCompilers) {
    EXPECT_STREQ(detail::type_name_of<user>(), "mapper_test::user");
    EXPECT_STREQ(detail::type_name_of<geo::point>(), "mapper_test::geo::point");
    EXPECT_STREQ((detail::type_name_of<std::pair<int, double>>()), "std::pair<int, double>");
}

// --- the field_list API, moved to core ---

TEST(FieldList, AddsAndCountsFields) {
    field_list f;
    user u;
    u.describe(f);
    EXPECT_EQ(f.size(), 11u);
}
