//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The recursions of encoding the rules lint's G2 listed (package 1211, DESIGN
// 545, 546, 549), each at its deepest on a thread of exactly 128 KB
// (tests/common/small_stack.h), the stack it used below the call measured by
// painting: a walk bounded by a constant of the format or of the program's
// type (avro's and json_schema's schema of a type, protobuf's JSON of values
// without messages, XML Schema's unions and lists, settings' lists), the
// walks made loops (icalendar's components, email's parse and writer, cbor's
// keys inside keys, the path of an XML mapping's failure), and json's typed
// walks at their limit, by calls for their first levels and by frames below
// (package 1480; their frames held to the calls in json_typed.cpp). Each case carries plain data back from the small thread (pitfall 11).
#include <tests/common/memory_meter.h>
#include <tests/common/small_stack.h>
#include <tests/expected_access.h>
#include <tests/types.h>

#include <sgcl/core/deque.h>
#include <sgcl/core/dynamic_array.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/list.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/avro.h>
#include <sgcl/encoding/cbor.h>
#include <sgcl/encoding/detail/typed_walks.h>
#include <sgcl/encoding/email.h>
#include <sgcl/encoding/icalendar.h>
#include <sgcl/encoding/json.h>
#include <sgcl/encoding/json_schema.h>
#include <sgcl/encoding/protobuf.h>
#include <sgcl/encoding/settings.h>
#include <sgcl/encoding/xml.h>
#include <sgcl/encoding/xml_schema.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <vector>

using namespace sgcl;
using namespace sgcl::encoding;

namespace {
    // 128 KB in Release, where the figures of the marks hold; four times
    // as much in a build with assertions, whose frames keep every local in a
    // slot of its own (RULES 7: the depth tests' stack is Release's).
    // RECURSION_ROWS_STACK=<bytes> runs the cases on a stack of that size
    // instead, to measure what an old walk took where 128 KB does not hold it
    // (the figures of DESIGN 1211)
    size_t small_size() {
        static const size_t n = [] {
            const char* e = std::getenv("RECURSION_ROWS_STACK");
            const size_t v = e && *e ? size_t(std::strtoull(e, nullptr, 10)) : 0;
#if defined(NDEBUG)
            return v ? v : size_t(128 * 1024);
#else
            return v ? v : size_t(4 * 128 * 1024);
#endif
        }();
        return n;
    }
    const size_t Small = small_size();
    const size_t Painted = Small - 28 * 1024;

    // The region below the caller's frame painted, its lowest byte's address
    SGCL_NOINLINE uintptr_t paint() {
        auto* b = static_cast<volatile unsigned char*>(__builtin_alloca(Painted));
        for (size_t i = 0; i < Painted; ++i) {
            b[i] = 0xA5;
        }
        return uintptr_t(b);
    }

#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define RECURSION_ROWS_NO_ASAN __attribute__((no_sanitize("address")))
#endif
#endif
#ifndef RECURSION_ROWS_NO_ASAN
#define RECURSION_ROWS_NO_ASAN
#endif

    RECURSION_ROWS_NO_ASAN size_t untouched(uintptr_t low) {
        const auto* b = reinterpret_cast<const volatile unsigned char*>(low);
        size_t i = 0;
        while (i < Painted && b[i] == 0xA5) {
            ++i;
        }
        return i;
    }

    // The bytes of stack f took below this frame, on the small thread: the
    // painted region's bytes it wrote (a frame's word left as the paint was
    // is not told apart; a word or two)
    template<class F>
    SGCL_NOINLINE size_t stack_used(F&& f) {
        volatile char here = 0;
        const uintptr_t low = paint();
        f();
        return size_t(uintptr_t(&here) - (low + untouched(low)));
    }

    std::string kb(size_t bytes) {
        char b[32];
        std::snprintf(b, sizeof b, "%.1f KB", double(bytes) / 1024);
        return b;
    }

    std::string rep(const std::string& s, size_t n) {
        std::string o;
        o.reserve(s.size() * n);
        for (size_t i = 0; i < n; ++i) {
            o += s;
        }
        return o;
    }
}

// ---------------------------------------------------------------- avro: the schema of a type

namespace {
    // A record N levels of records deep: deep<0> holds an int
    template<int N>
    struct deep {
        deep<N - 1> inner;
        void describe(field_list& f) {
            f.add("inner", inner);
        }
    };

    template<>
    struct deep<0> {
        int32_t x = 0;
        void describe(field_list& f) {
            f.add("x", x);
        }
    };
}

// avro_schema::of walks the program's type, 64 levels at most (SchemaOf::type
// refuses past them): deep<63>'s int is the 64th level below the record of
// the call, deep<64>'s the 65th
TEST(EncodingRecursionRows, AvroSchemaOfAType64LevelsDeep) {
    bool ok = false;
    bool refused = false;
    size_t used = 0;
    small_stack::on_stack([&] {
        used = stack_used([&] {
            auto s = avro_schema::of<deep<63>>({}, "deep");
            ok = s.to_string().as_string_view().find("\"x\"") != std::string_view::npos;
        });
        try {
            (void)avro_schema::of<deep<64>>({}, "deep");
        } catch (const std::invalid_argument&) {
            refused = true;
        }
    }, Small);
    EXPECT_TRUE(ok);
    EXPECT_TRUE(refused);
    RecordProperty("stack", kb(used));
    std::printf("avro_schema::of at 64 levels: %s of the stack\n", kb(used).c_str());
}

namespace {
    int32_t tenfold_deep(const int32_t& v) {
        return v * 10;
    }

    // deep<N>'s views to its int, whose view is a value form (package 1565)
    template<int N>
    mapper_view<deep<N>> deep_forms() {
        if constexpr (N == 0) {
            return mapper_view<deep<0>>({{"x", &deep<0>::x, mapper_view<int32_t>(tenfold_deep)}});
        } else {
            return mapper_view<deep<N>>({{"inner", &deep<N>::inner, deep_forms<N - 1>()}});
        }
    }
}

// A value form is a level of its own in avro_schema::of's 64, as
// json_schema::of counts one: deep<62>'s int is the 63rd level below the
// record of the call, its form's value the 64th, taken; deep<63>'s form's
// value the 65th, refused (deep<63> through no form is taken, above)
TEST(EncodingRecursionRows, AvroSchemaOfFormsAtTheLimit) {
    const mapper_view<deep<62>> taken = deep_forms<62>();
    const mapper_view<deep<63>> past = deep_forms<63>();
    bool ok = false;
    bool refused = false;
    size_t used = 0;
    small_stack::on_stack([&] {
        used = stack_used([&] {
            auto s = avro_schema::of<deep<62>>(taken, "deep");
            ok = s.to_string().as_string_view().find("\"x\"") != std::string_view::npos;
        });
        try {
            (void)avro_schema::of<deep<63>>(past, "deep");
        } catch (const std::invalid_argument&) {
            refused = true;
        }
    }, Small);
    EXPECT_TRUE(ok);
    EXPECT_TRUE(refused);
    RecordProperty("stack", kb(used));
    std::printf("avro_schema::of at 64 levels, a value form the last: %s of the stack\n", kb(used).c_str());
}

// ---------------------------------------------------------------- protobuf: JSON of values without messages

namespace {
    struct pb_nested {
        std::vector<std::vector<std::vector<std::vector<std::vector<std::vector<int32_t>>>>>> v;
        void describe(field_list& f) {
            f.add("v", v).number(1);
        }
    };
}

// A field of vectors inside vectors, which protobuf has no form for, is
// refused at the second level of brackets, however many the input or the
// field's C++ type holds: no depth of calls (DESIGN 1653; until then read,
// a level of the type a call)
TEST(EncodingRecursionRows, ProtobufJsonFlatNestingOnASmallStack) {
    const json j = json::parse(string_view(R"({"v": [[[[[[1, 2], [3]]]]]]})")).value();
    const json deeper = json::parse(string_view(R"({"v": [[[[[[[1]]]]]]]})")).value();
    bool ok = false;
    bool refused = false;
    size_t used = 0;
    small_stack::on_stack([&] {
        used = stack_used([&] {
            auto r = protobuf::from_json<pb_nested>(j);
            ok = !r.has_value() && r.error().code() == errc::type_mismatch;
        });
        refused = !protobuf::from_json<pb_nested>(deeper).has_value();
    }, Small);
    EXPECT_TRUE(ok);
    EXPECT_TRUE(refused);
    RecordProperty("stack", kb(used));
    std::printf("protobuf::from_json of six levels of vectors: %s of the stack\n", kb(used).c_str());
}

// ---------------------------------------------------------------- XML Schema: unions and lists

namespace {
    const std::string Xsd = "xmlns:xs=\"http://www.w3.org/2001/XMLSchema\"";

    // n restricted unions inside one another, each a pattern of its own (so
    // that none is opened into its members: each a level of the check), the
    // innermost over `bottom`; named prefix1 ... prefix<n>
    std::string unions(const std::string& prefix, const std::string& bottom, int n) {
        std::string s;
        std::string below = bottom;
        for (int i = 1; i <= n; ++i) {
            const std::string name = prefix + std::to_string(i);
            s += "<xs:simpleType name=\"" + name + "\"><xs:restriction><xs:simpleType><xs:union memberTypes=\"" + below +
                 "\"/></xs:simpleType><xs:pattern value=\".*\"/></xs:restriction></xs:simpleType>";
            below = name;
        }
        return s;
    }
}

// The deepest check of a value the compiler lets through: 32 restricted
// unions, each a level of the check (MaxUnionDepth, 32: a restriction counts
// as its base union does), a list, 32 again and xs:int; a 33rd union on
// either side is refused
TEST(EncodingRecursionRows, XsdUnionsAndListsAtTheirDepthOnASmallStack) {
    const std::string body = unions("i", "xs:int", 32) + "<xs:simpleType name=\"L\"><xs:list itemType=\"i32\"/></xs:simpleType>" +
                             unions("o", "L", 32) + "<xs:element name=\"r\" type=\"o32\"/>";
    for (const std::string& past : {unions("i", "xs:int", 33) + "<xs:simpleType name=\"L\"><xs:list itemType=\"i33\"/></xs:simpleType>" +
                                        "<xs:element name=\"r\" type=\"L\"/>",
                                    "<xs:simpleType name=\"L\"><xs:list itemType=\"xs:int\"/></xs:simpleType>" + unions("o", "L", 33) +
                                        "<xs:element name=\"r\" type=\"o33\"/>"}) {
        auto refused = xml_schema::parse(string("<xs:schema " + Xsd + ">" + past + "</xs:schema>"));
        ASSERT_FALSE(refused);
        EXPECT_NE(refused.error().message().as_string_view().find("unions inside unions deeper than 32"), std::string_view::npos)
            << refused.error().message().as_string_view();
    }
    auto s = xml_schema::parse(string("<xs:schema " + Xsd + ">" + body + "</xs:schema>"));
    ASSERT_TRUE(s) << s.error().message().as_string_view();
    bool valid = false;
    bool invalid = false;
    size_t used = 0;
    small_stack::on_stack([&] {
        used = stack_used([&] {
            valid = s->validate(string("<r>1 2 3</r>")).has_value();
        });
        invalid = !s->validate(string("<r>1 x 3</r>")).has_value();
    }, Small);
    EXPECT_TRUE(valid);
    EXPECT_TRUE(invalid);
    RecordProperty("stack", kb(used));
    std::printf("xml_schema validate through 64 unions and a list: %s of the stack\n", kb(used).c_str());
}

// A list's item type whose basic members hold a list is refused (XML Schema
// Part 2, the item type of a list: atomic, or a union whose basic members
// are atomic; from memory, the text is not on disk): here the list hides
// under a restricted union that a union of the item's holds. The compiler
// looked one level of members down and took it, and a value's check then
// went list, union, union, list... as deep as the schema chained them
TEST(EncodingRecursionRows, XsdAListUnderARestrictedUnionIsNoListItem) {
    const std::string body = "<xs:simpleType name=\"L\"><xs:list itemType=\"xs:int\"/></xs:simpleType>" + unions("r", "L", 1) +
                             "<xs:simpleType name=\"U\"><xs:union memberTypes=\"r1\"/></xs:simpleType>"
                             "<xs:simpleType name=\"X\"><xs:list itemType=\"U\"/></xs:simpleType>";
    auto s = xml_schema::parse(string("<xs:schema " + Xsd + ">" + body + "</xs:schema>"));
    ASSERT_FALSE(s);
    EXPECT_NE(s.error().message().as_string_view().find("has an item type with a list among its members"), std::string_view::npos)
        << s.error().message().as_string_view();
    // the same list's item one union down was refused before, and still is
    const std::string flat = "<xs:simpleType name=\"L\"><xs:list itemType=\"xs:int\"/></xs:simpleType>"
                             "<xs:simpleType name=\"U\"><xs:union memberTypes=\"L\"/></xs:simpleType>"
                             "<xs:simpleType name=\"X\"><xs:list itemType=\"U\"/></xs:simpleType>";
    EXPECT_FALSE(xml_schema::parse(string("<xs:schema " + Xsd + ">" + flat + "</xs:schema>")));
}

// ---------------------------------------------------------------- settings: a list of lists

namespace {
    struct listed {
        std::vector<std::vector<std::vector<std::vector<int32_t>>>> v;
        void describe(field_list& f) {
            f.add("v", v);
        }
    };
}

// A setting's text is split at its commas a level of the field's type: four
// levels of vectors, each piece below the first one element
TEST(EncodingRecursionRows, SettingsAListOfListsOnASmallStack) {
    bool ok = false;
    size_t used = 0;
    small_stack::on_stack([&] {
        used = stack_used([&] {
            settings<listed>::options o;
            o.arguments = {"--v=1, 2,3"};
            o.watch = false;
            auto s = settings<listed>::load(o);
            if (s) {
                auto v = s->get();
                ok = v->v.size() == 3 && v->v[1][0][0].size() == 1 && v->v[1][0][0][0] == 2;
                s->close();
            }
        });
    }, Small);
    EXPECT_TRUE(ok);
    std::printf("settings of four levels of vectors: %s of the stack\n", kb(used).c_str());
}

// ---------------------------------------------------------------- icalendar: components inside components

namespace {
    std::string nested_calendar(size_t n, const char* bottom) {
        return "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:-//test//test//EN\r\n" + rep("BEGIN:X-C\r\n", n) + "SUMMARY:" + bottom + "\r\n" +
               rep("END:X-C\r\n", n) + "END:VCALENDAR\r\n";
    }
}

// 20 000 components inside one another, read with max_depth raised to take
// them and compared, on a thread of 128 KB: the tree was built and compared
// by a call a level
TEST(EncodingRecursionRows, IcalendarDeepComponentsOnASmallStack) {
    constexpr size_t N = 20000;
    const std::string a = nested_calendar(N, "a");
    const std::string b = nested_calendar(N, "b");
    icalendar::options o;
    o.max_depth = N + 1;
    bool read = false;
    bool same = false;
    bool apart = true;
    size_t depth = 0;
    size_t used = 0;
    small_stack::on_stack([&] {
        used = stack_used([&] {
            auto x = icalendar::parse(string(a), o);
            auto y = icalendar::parse(string(a), o);
            auto z = icalendar::parse(string(b), o);
            read = x && y && z;
            if (read) {
                same = *x == *y;
                apart = *x == *z;
                icalendar c = *x;
                while (!c.components().empty()) {
                    icalendar inner = c.components()[0];
                    c = inner;
                    ++depth;
                }
            }
        });
    }, Small);
    EXPECT_TRUE(read);
    EXPECT_TRUE(same);
    EXPECT_FALSE(apart);
    EXPECT_EQ(depth, N);
    std::printf("icalendar parse and == at %zu levels: %s of the stack\n", N, kb(used).c_str());
}

// ---------------------------------------------------------------- email: the parse and the writer

namespace {
    // A message of multiparts n deep, each a text part beside the next
    std::string nested_mail(size_t n) {
        std::string open, close;
        for (size_t i = 0; i < n; ++i) {
            const std::string b = "b" + std::to_string(i);
            open += "Content-Type: multipart/mixed; boundary=\"" + b + "\"\r\n\r\n--" + b + "\r\nContent-Type: text/plain\r\n\r\nt" +
                    std::to_string(i) + "\r\n--" + b + "\r\n";
            close.insert(0, "\r\n--" + b + "--\r\n");
        }
        return "From: a@b.example\r\nTo: c@d.example\r\nSubject: deep\r\nMIME-Version: 1.0\r\n" + open + "Content-Type: text/plain\r\n\r\nbottom" + close;
    }

    // messages/rfc822 n deep
    std::string nested_messages(size_t n) {
        std::string s;
        for (size_t i = 0; i < n; ++i) {
            s += "Subject: m" + std::to_string(i) + "\r\nContent-Type: message/rfc822\r\n\r\n";
        }
        return s + "Subject: bottom\r\nContent-Type: text/plain\r\n\r\nbottom\r\n";
    }

    // The multiparts under a part down its first parts
    size_t depth_of(const email::part& p) {
        size_t d = 0;
        email::part at = p;
        while (at.parts().size() == 2) {
            email::part inner = at.parts()[1];
            at = inner;
            ++d;
        }
        return d;
    }

    email::part deep_body(size_t n) {
        email::part p("text/plain; charset=utf-8", "bottom");
        for (size_t k = 1; k <= n; ++k) {
            email::part level("multipart/mixed");
            level.add(email::part("text/plain; charset=utf-8", string(("t" + std::to_string(k)).c_str())));
            level.add(p);
            p = level;
        }
        return p;
    }
}

// 10 000 multiparts and 10 000 messages inside one another, read with
// max_depth raised to take them, on a thread of 128 KB: each level was a
// call of the parse (entity, split) before; at the default limit, 32
TEST(EncodingRecursionRows, EmailParseOfDeepPartsOnASmallStack) {
    constexpr size_t N = 10000;
    const std::string parts = nested_mail(N);
    const std::string messages = nested_messages(N);
    email::limits l;
    l.max_depth = N + 1;
    l.max_parts = 2 * N + 2;
    size_t part_depth = 0;
    std::string bottom;
    bool messages_read = false;
    size_t used = 0;
    small_stack::on_stack([&] {
        used = stack_used([&] {
            auto m = email::parse(string_view(parts), l);
            if (m) {
                part_depth = depth_of(m->body());
                bottom = std::string(m->text().as_string_view());
            }
            messages_read = email::parse(string_view(messages), l).has_value();
        });
    }, Small);
    EXPECT_EQ(part_depth, N);
    EXPECT_EQ(bottom, "t0");   // the first text part, depth first
    EXPECT_TRUE(messages_read);
    // the default limits take 32 levels (the parts of the 32nd multipart, the
    // text of the 32nd message) and refuse the 33rd, with their places as before
    auto deep = email::parse(string_view(nested_mail(33)));
    ASSERT_FALSE(deep);
    EXPECT_EQ(deep.error().code(), errc::depth_limit);
    auto at_limit = email::parse(string_view(nested_mail(32)));
    ASSERT_TRUE(at_limit) << at_limit.error().message().as_string_view();
    EXPECT_EQ(depth_of(at_limit->body()), 32u);
    EXPECT_TRUE(email::parse(string_view(nested_mail(31))).has_value());
    EXPECT_TRUE(email::parse(string_view(nested_messages(32))).has_value());
    auto too_many = email::parse(string_view(nested_messages(33)));
    ASSERT_FALSE(too_many);
    EXPECT_EQ(too_many.error().code(), errc::depth_limit);
    std::printf("email parse of %zu multiparts and of %zu messages: %s of the stack\n", N, N, kb(used).c_str());
}

// A body 250 multiparts deep is written whole and reads back as it was
// under a max_depth that takes it: the writer wrote a part past 200 levels
// as a leaf, its parts dropped without a word (RULES 5, "Nothing silent")
TEST(EncodingRecursionRows, EmailWriterWritesEveryLevel) {
    email m("a@b.example", {"c@d.example"}, "deep", "");
    m.set_body(deep_body(250));
    const string text = m.to_string();
    email::limits l;
    l.max_depth = 300;
    auto back = email::parse(text.as_string_view(), l);
    ASSERT_TRUE(back) << back.error().message().as_string_view();
    EXPECT_EQ(depth_of(back->body()), 250u);
    EXPECT_EQ(back->to_string().size(), text.size());   // the same shape, its boundaries drawn again
}

// 10 000 levels written on a thread of 128 KB, and the work of the writer
// linear in what it writes: the boundaries checked in one pass over the
// text, not a scan of each multipart's body (which holds every level under
// it: depth times the text)
TEST(EncodingRecursionRows, EmailWriterOfDeepPartsOnASmallStack) {
    constexpr size_t N = 10000;
    email m("a@b.example", {"c@d.example"}, "deep", "");
    m.set_body(deep_body(N));
    size_t written = 0;
    size_t used = 0;
    small_stack::on_stack([&] {
        used = stack_used([&] {
            written = m.to_string().size();
        });
    }, Small);
    email::limits l;
    l.max_depth = N + 1;
    l.max_parts = 2 * N + 2;
    std::string text;
    {
        const string t = m.to_string();
        text = std::string(t.as_string_view());
    }
    EXPECT_EQ(text.size(), written);
    auto back = email::parse(string_view(text), l);
    ASSERT_TRUE(back);
    EXPECT_EQ(depth_of(back->body()), N);
    std::printf("email to_string of %zu levels: %s of the stack\n", N, kb(used).c_str());
}

// The writer's time at n and 4n levels, the least of three runs each: a
// ratio near 4 (the bytes written grow so); a scan of each body under the
// levels above it gave 16. The bound, 8, lies between them
TEST(EncodingRecursionRows, EmailWriterTimeIsLinearInTheDepth) {
    auto time_of = [](size_t n) {
        email m("a@b.example", {"c@d.example"}, "deep", "");
        m.set_body(deep_body(n));
        double best = 1e30;
        for (int r = 0; r < 3; ++r) {
            const auto t0 = std::chrono::steady_clock::now();
            const size_t s = m.to_string().size();
            const auto t1 = std::chrono::steady_clock::now();
            EXPECT_GT(s, n);
            best = std::min(best, std::chrono::duration<double>(t1 - t0).count());
        }
        return best;
    };
    (void)time_of(500);   // warm
    const double a = time_of(4000);
    const double b = time_of(16000);
    RecordProperty("ratio", std::to_string(b / a));
    EXPECT_LT(b / a, 8.0) << a << " s against " << b << " s";
}

// The parse's time at n and 4n levels of multiparts, the least of three runs
// each, under a max_depth that takes them: a ratio near 4 (the text grows so).
// Each multipart's next delimiter was searched for across its part, which
// holds every level under it (depth times the text: 16); now the lines that
// start with "--" are filed by key once and each delimiter is a lookup
TEST(EncodingRecursionRows, EmailParseTimeIsLinearInTheDepth) {
    auto time_of = [](size_t n) {
        const std::string text = nested_mail(n);
        email::limits l;
        l.max_depth = n + 1;
        l.max_parts = 2 * n + 2;
        double best = 1e30;
        for (int r = 0; r < 3; ++r) {
            const auto t0 = std::chrono::steady_clock::now();
            const bool ok = email::parse(string_view(text), l).has_value();
            const auto t1 = std::chrono::steady_clock::now();
            EXPECT_TRUE(ok);
            best = std::min(best, std::chrono::duration<double>(t1 - t0).count());
        }
        return best;
    };
    (void)time_of(500);   // warm
    const double a = time_of(2000);
    const double b = time_of(8000);
    RecordProperty("ratio", std::to_string(b / a));
    std::printf("email parse at 2000 and 8000 levels: %.4f s and %.4f s, a ratio of %.2f\n", a, b, b / a);
    EXPECT_LT(b / a, 8.0) << a << " s against " << b << " s";
}

// Boundaries that a line's text holds in other forms: a delimiter with white
// space after it, a close with white space, a boundary ending in white space
// (RFC 2046 has none; the parse takes it as written), a line of a longer
// boundary that only begins with this one, a CR CR LF line in a part and at
// a part's end; each read as the search across the part read it
TEST(EncodingRecursionRows, EmailParseFindsTheDelimitersItFoundBefore) {
    // the contents of the leaves as they are in the message (7bit: no
    // decoding, the line breaks kept), depth first (two levels at most here)
    auto bytes_of = [](const email::part& p) {
        const vector<byte> c = p.content();
        return std::string(reinterpret_cast<const char*>(c.data()), c.size());
    };
    auto parts_of = [&](const std::string& text) -> std::vector<std::string> {
        std::vector<std::string> out;
        auto m = email::parse(string_view(text));
        if (!m) {
            out.push_back("error: " + std::string(m.error().message().as_string_view()));
            return out;
        }
        for (const email::part& p : m->body().parts()) {
            const vector<email::part> inner = p.parts();
            if (inner.empty()) {
                out.push_back(bytes_of(p));
            }
            for (const email::part& q : inner) {
                out.push_back(bytes_of(q));
            }
        }
        return out;
    };
    const std::string head = "From: a@b.example\r\nMIME-Version: 1.0\r\n";
    // white space after the delimiter and after the close; a longer boundary's line is text
    EXPECT_EQ(parts_of(head + "Content-Type: multipart/mixed; boundary=\"x\"\r\n\r\n--x \t\r\n\r\none\r\n--xy\r\n--x\r\n\r\ntwo\r\n--x-- \r\n"),
              (std::vector<std::string>{"one\r\n--xy", "two"}));
    // a boundary that ends in a space: its line must hold that space
    EXPECT_EQ(parts_of(head + "Content-Type: multipart/mixed; boundary=\"x \"\r\n\r\n--x \r\n\r\none\r\n--x\r\n--x  \r\n\r\ntwo\r\n--x --\r\n"),
              (std::vector<std::string>{"one\r\n--x", "two"}));
    // a CR CR LF line is no delimiter inside a part, and one as its last line
    EXPECT_EQ(parts_of(head + "Content-Type: multipart/mixed; boundary=\"x\"\r\n\r\n--x\r\n\r\none\r\n--x\r\r\nmore\r\n--x--\r\n"),
              (std::vector<std::string>{"one\r\n--x\r\r\nmore"}));
    // ... and is one as the last line of a part's text (the outer part ends
    // before the CR LF of the outer delimiter): the inner part ends there, an
    // empty part after it runs to the end
    EXPECT_EQ(parts_of(head + "Content-Type: multipart/mixed; boundary=\"o\"\r\n\r\n--o\r\nContent-Type: multipart/mixed; boundary=\"x\"\r\n\r\n"
                              "--x\r\n\r\none\r\n--x\r\r\n--o--\r\n"),
              (std::vector<std::string>{"one", ""}));
    // a boundary holding a LF (RFC 2231's encoded form gives it): its
    // delimiter line is the text before the LF, the rest on the next line
    EXPECT_EQ(parts_of(head + "Content-Type: multipart/mixed; boundary*=us-ascii''a%0Ab\r\n\r\n"
                              "--a\nb\r\n\r\none\r\n--a\nb\r\n\r\ntwo\r\n--a\nb--\r\n"),
              (std::vector<std::string>{"one", "two"}));
    // a boundary ending in a CR: its line ends CR CR LF, or CR LF, the
    // close "--" after the CR
    EXPECT_EQ(parts_of(head + "Content-Type: multipart/mixed; boundary*=us-ascii''x%0D\r\n\r\n"
                              "--x\r\r\n\r\none\r\n--x\r\n\r\ntwo\r\n--x\r--\r\n"),
              (std::vector<std::string>{"one", "two"}));
    EXPECT_EQ(parts_of(head + "Content-Type: multipart/mixed; boundary*=us-ascii''x%0D\r\n\r\n"
                              "--x\r\n\r\none\r\n--x\r\n\r\ntwo\r\n--x\r--\r\n"),
              (std::vector<std::string>{"one", "two"}));
}


namespace {
    // The parse's and the writer's memory a level: a part's node, its
    // fields and content, the multipart frame (its boundary its own, no
    // prefix copied: pitfall 9), the parse's keys of its two delimiter lines
    // (16 bytes a key). Measured in Debug (the figures in the test's
    // record): the parse 679 B peak and 999 B allocated a level, the writer
    // 754 B and 1568 B; each bound half as much again
    constexpr memory_linearity::Options MailParse{.n = 500, .peak_per_unit = 1020, .allocated_per_unit = 1500};
    constexpr memory_linearity::Options MailWrite{.n = 500, .peak_per_unit = 1130, .allocated_per_unit = 2350};

    template<class G, class F>
    void linear(G gen, F call, const memory_linearity::Options& o) {
        const memory_linearity::Result r = memory_linearity::measure(gen, call, o);
        if (r.skipped) {
            GTEST_SKIP() << r.reason;
        }
        ::testing::Test::RecordProperty("memory", r.describe());
        EXPECT_TRUE(r.ok) << r.describe();
    }
}

TEST(EncodingRecursionRows, EmailParseMemoryIsLinearInTheDepth) {
    linear([](size_t n) { return nested_mail(n); },
           [](const std::string& text) {
               email::limits l;
               l.max_depth = 1 << 20;
               l.max_parts = 1 << 20;
               return email::parse(string_view(text), l).has_value();
           },
           MailParse);
}

TEST(EncodingRecursionRows, EmailWriterMemoryIsLinearInTheDepth) {
    linear(
        [](size_t n) {
            email m("a@b.example", {"c@d.example"}, "deep", "");
            m.set_body(deep_body(n));
            return m;
        },
        [](const email& m) { return m.to_string().size() > 0; }, MailWrite);
}

namespace {
    // A message whose boundary ends in a space (RFC 2046 has none; the
    // parse takes it as written), its body a delimiter, one of n spaces
    // and tabs after "--x" (the boundary and its transport padding), the
    // close
    std::string spaced_mail(size_t n) {
        std::string body = "--x \r\n\r\n--x";
        body.reserve(body.size() + n + 16);
        for (size_t i = 0; i < n; ++i) {
            body += " \t"[i % 2];
        }
        body += "\r\n--x --\r\n";
        return "From: a@b.example\r\nMIME-Version: 1.0\r\nContent-Type: multipart/mixed; boundary=\"x \"\r\n\r\n" + body;
    }
}

// The index of the delimiter lines holds one key a line, whatever the white
// space at a line's end: the keys of n and of 4n bytes of it are as many.
// A boundary that ended in white space filed every line once more under
// each length of its white space (a key a byte: 100 000 and 400 000 bytes
// of it took 0.25 s and 4.4 s, the sort of the keys quadratic in the line)
TEST(EncodingRecursionRows, EmailIndexOfASpacedBoundaryIsOneKeyALine) {
    auto keys_of = [](size_t n) {
        const std::string text = spaced_mail(n);
        email::limits l;
        sgcl::encoding::detail::MailParser p{l, text};
        auto root = p.tree();
        EXPECT_TRUE(root && !p.failed) << n;
        return p.lines.size();
    };
    const size_t a = keys_of(100000);
    const size_t b = keys_of(400000);
    // "--x ", the delimiter line of white space, "--x --"
    EXPECT_EQ(a, 3u);
    EXPECT_EQ(b, a);
}

// The parse's memory a byte of that white space, the index's alone in a
// Release build (std::vector: operator new is counted; the message's text
// is managed, counted in Debug): a key a line, nothing a byte. The keys a
// byte took 16 to 32 B a byte
TEST(EncodingRecursionRows, EmailParseMemoryOfASpacedBoundaryIsLinear) {
    linear([](size_t n) { return spaced_mail(n); },
           [](const std::string& text) { return email::parse(string_view(text)).has_value(); },
           memory_linearity::Options{.n = 50000, .peak_per_unit = 2, .allocated_per_unit = 2, .which = memory_linearity::memory::unmanaged, .repeats = 1});
}

// ---------------------------------------------------------------- cbor: keys inside keys

namespace {
    // A map whose one key is the map of the level below, n levels; a big map
    // (17 members, past the index of keys) every 5th level
    cbor keyed(size_t n, int64_t bottom) {
        cbor c(bottom);
        for (size_t i = 0; i < n; ++i) {
            if (i % 5 == 4) {
                vector<cbor::member> m;
                for (int k = 0; k < 16; ++k) {
                    m.push_back(cbor::member{cbor(int64_t(1000 + k)), cbor(int64_t(k))});
                }
                m.push_back(cbor::member{c, cbor(int64_t(i))});
                c = cbor::map(m);
            } else {
                c = cbor::map({cbor::member{c, cbor(int64_t(i))}});
            }
        }
        return c;
    }
}

// Two values built alike, 10 000 keys inside keys, equal; one apart at the
// bottom not equal, on a thread of 128 KB: a key that is a container was
// compared by a call of the comparison
TEST(EncodingRecursionRows, CborKeysInsideKeysOnASmallStack) {
    constexpr size_t N = 10000;
    const cbor a = keyed(N, 7);
    const cbor b = keyed(N, 7);
    const cbor c = keyed(N, 8);
    bool same = false;
    bool apart = true;
    size_t used = 0;
    small_stack::on_stack([&] {
        used = stack_used([&] {
            same = a == b;
            apart = a == c;
        });
    }, Small);
    EXPECT_TRUE(same);
    EXPECT_FALSE(apart);
    std::printf("cbor == of %zu keys inside keys: %s of the stack\n", N, kb(used).c_str());
}

// What the comparison answers, as before, where keys are containers: the
// members in another order, a key equal only in its hash's bucket, a big map
// whose keys are maps, two keys alike in one map matched in order
TEST(EncodingRecursionRows, CborKeysThatAreContainersCompareAsBefore) {
    auto k = [](int64_t i) { return cbor::map({cbor::member{cbor(i), cbor::array({cbor(i), cbor("x")})}}); };
    const cbor x = cbor::map({cbor::member{k(1), cbor(1)}, cbor::member{k(2), cbor(2)}});
    const cbor y = cbor::map({cbor::member{k(2), cbor(2)}, cbor::member{k(1), cbor(1)}});
    const cbor z = cbor::map({cbor::member{k(2), cbor(1)}, cbor::member{k(1), cbor(2)}});
    EXPECT_TRUE(x == y);
    EXPECT_FALSE(x == z);
    vector<cbor::member> big1, big2, big3;
    for (int64_t i = 0; i < 40; ++i) {
        big1.push_back(cbor::member{k(i), cbor(i)});
        big2.push_back(cbor::member{k(39 - i), cbor(39 - i)});
        big3.push_back(cbor::member{k(39 - i), cbor(i == 20 ? 0 : 39 - i)});
    }
    EXPECT_TRUE(cbor::map(big1) == cbor::map(big2));
    EXPECT_FALSE(cbor::map(big1) == cbor::map(big3));
    const cbor scalar_keys = cbor::map({cbor::member{cbor(1), cbor(2)}, cbor::member{cbor("a"), k(3)}});
    const cbor scalar_keys2 = cbor::map({cbor::member{cbor("a"), k(3)}, cbor::member{cbor(1), cbor(2)}});
    EXPECT_TRUE(scalar_keys == scalar_keys2);
    EXPECT_FALSE(scalar_keys == x);
}

// ---------------------------------------------------------------- xml: the path of a failure

namespace {
    struct xnode {
        int32_t v = 0;
        tracked_ptr<xnode> next;
        void describe(field_list& f) {
            f.add("v", v);
            f.add("next", next);
        }
    };
}

// The path of a failure deep in a mapping, made by a loop over its links
TEST(EncodingRecursionRows, XmlPathOfADeepFailure) {
    std::string doc;
    constexpr int N = 300;
    for (int i = 0; i < N; ++i) {
        doc += i + 1 < N ? "<next><v>1</v>" : "<next><v>x</v>";   // the innermost's value is no number
    }
    for (int i = 0; i < N; ++i) {
        doc += "</next>";
    }
    auto r = xml::parse<xnode>(string("<xnode><v>1</v>" + doc + "</xnode>"));
    ASSERT_FALSE(r);
    std::string path = "/xnode";
    for (int i = 0; i < N; ++i) {
        path += "/next";
    }
    path += "/v";
    EXPECT_EQ(std::string(r.error().path().as_string_view()), path);
}

// ---------------------------------------------------------------- xml: the typed walks (package 1501)

namespace {
    // The hook of encoding/detail/typed_walks.h for a scope (the json
    // tests' walks_by_frames further down is the same)
    struct xml_walks_by_frames {
        bool was;
        explicit xml_walks_by_frames(bool on) : was(encoding::detail::typed_walks_by_frames) {
            encoding::detail::typed_walks_by_frames = on;
        }
        ~xml_walks_by_frames() {
            encoding::detail::typed_walks_by_frames = was;
        }
        xml_walks_by_frames(const xml_walks_by_frames&) = delete;
        xml_walks_by_frames& operator=(const xml_walks_by_frames&) = delete;
    };

    struct xlink {
        int32_t v = 0;
        tracked_ptr<xlink> next;
        void describe(field_list& f) {
            f.add("v", v);
            f.add("next", next);
        }
    };

    // n records: the root's element at depth 0, record k's at depth k (a
    // level of XML is an element; a pointer adds none)
    tracked_ptr<xlink> xlink_of(size_t n) {
        tracked_ptr<xlink> head;
        for (size_t i = 0; i < n; ++i) {
            tracked_ptr<xlink> c = make_tracked<xlink>();
            c->v = 1;
            c->next = head;
            head = c;
        }
        return head;
    }

    // The text of n records, as the writer writes them
    std::string xlink_text(size_t n) {
        return "<l><v>1</v>" + rep("<next><v>1</v>", n - 1) + rep("</next>", n - 1) + "</l>";
    }

    size_t xlink_length(const xlink& c) {
        size_t n = 1;
        for (const xlink* p = c.next.get(); p; p = p->next.get()) {
            ++n;
        }
        return n;
    }

    // records nesting through a container: a vector and a deque are written
    // by frames (by index), a list inside its own iteration by calls. Read:
    // through pointers (xnested) by frames, each object made apart, held and
    // handed in at the end; by value (xvalued) by calls, inside the
    // container's own read_elements (an element made apart and added once
    // whole, as the calls read it)
    template<template<class> class C>
    struct xnested {
        int32_t v = 0;
        C<tracked_ptr<xnested>> sub;
        void describe(field_list& f) {
            f.add("v", v);
            f.add("sub", sub);
        }
    };
    template<class T>
    using xvector = vector<T>;
    template<class T>
    using xdeque = deque<T>;
    template<class T>
    using xlist = list<T>;

    template<template<class> class C>
    struct xvalued {
        int32_t v = 0;
        C<xvalued> sub;
        void describe(field_list& f) {
            f.add("v", v);
            f.add("sub", sub);
        }
    };

    template<template<class> class C>
    tracked_ptr<xvalued<C>> xvalued_of(size_t n) {
        xvalued<C> head;
        head.v = 1;
        for (size_t i = 1; i < n; ++i) {
            xvalued<C> c;
            c.v = 1;
            c.sub.push_back(std::move(head));
            head = std::move(c);
        }
        return make_tracked<xvalued<C>>(std::move(head));
    }

    template<template<class> class C>
    size_t xnested_depth(const xvalued<C>& n) {
        size_t d = 1;
        for (const xvalued<C>* p = &n; !p->sub.empty(); p = &p->sub.front()) {
            ++d;
        }
        return d;
    }

    template<template<class> class C>
    tracked_ptr<xnested<C>> xnested_of(size_t n) {
        tracked_ptr<xnested<C>> head;
        for (size_t i = 0; i < n; ++i) {
            tracked_ptr<xnested<C>> c = make_tracked<xnested<C>>();
            c->v = 1;
            if (head) {
                c->sub.push_back(head);
            }
            head = c;
        }
        return head;
    }

    // n records, the deepest at depth n - 1, its v element at n
    std::string xnested_text(size_t n) {
        return "<n><v>1</v>" + rep("<sub><v>1</v>", n - 1) + rep("</sub>", n - 1) + "</n>";
    }

    template<template<class> class C>
    size_t xnested_depth(const xnested<C>& n) {
        size_t d = 1;
        for (const xnested<C>* p = &n; !p->sub.empty(); p = p->sub.front().get()) {
            ++d;
        }
        return d;
    }

    // What a typed read or write gives, as plain data (from the small
    // thread: pitfall 11)
    struct xresult {
        bool ok = false;
        errc code{};
        std::string path;
        std::string message;
        size_t length = 0;
        size_t size = 0;
        size_t used = 0;
    };

    template<class T>
    void xtake(xresult& m, const expected<T, xml::error>& r, size_t (*length)(const T&)) {
        m.ok = r.has_value();
        if (r) {
            m.length = length(*r);
        } else {
            m.code = r.error().code();
            m.path = std::string(r.error().path().as_string_view());
            m.message = std::string(r.error().message().as_string_view());
        }
    }

    void xtake(xresult& m, const expected<string, xml::error>& w) {
        m.ok = w.has_value();
        if (w) {
            m.size = w->size();
        } else {
            m.code = w.error().code();
            m.path = std::string(w.error().path().as_string_view());
            m.message = std::string(w.error().message().as_string_view());
        }
    }
}

// xml's typed walks at their limit, 512 levels (512 records, the deepest at
// depth 511, its v element at 512: every element counts), and one level past
// it (its v element refused), on 128 KB: by calls for their first 32
// levels and frames below, and by frames from the first level (the hook);
// read from the tree (parsed under a deeper limit of its own) and written;
// through a mapper as well, next by a setter and a getter. The stack each
// takes is printed (what the marks of the rows in xml_fields.cpp say). The
// old walks, a level a few calls, took about 0.45 KB a level written and
// 0.3 KB read (DISABLED_MeasureTypedWalks): 512 levels passed 128 KB
TEST(EncodingRecursionRows, XmlTypedWalksAtTheirLimitOnASmallStack) {
    tracked_ptr<xlink> w_at = xlink_of(512);
    tracked_ptr<xlink> w_past = xlink_of(513);
    xml::options deeper;
    deeper.max_depth = 1024;
    const std::string t_at = xlink_text(512);
    const std::string t_past = xlink_text(513);
    const xml r_at = xml::parse(string_view(t_at), deeper).value();
    const xml r_past = xml::parse(string_view(t_past), deeper).value();
    auto through = mapper<xlink>({{"v", &xlink::v, &xlink::v},
                                  {"next",
                                   [](xlink& a, const tracked_ptr<xlink>& v) -> expected<void, string> {
                                       a.next = v;
                                       return {};
                                   },
                                   [](const xlink& a) { return a.next; }}});
    const std::string past_path = "/l" + rep("/next", 512) + "/v";
    for (bool frames : {false, true}) {
        xml_walks_by_frames hook(frames);
        const char* how = frames ? "frames" : "calls";
        xresult wrote, wrote_past, read, read_past, mwrote, mread, mread_past;
        small_stack::on_stack([&] {
            wrote.used = stack_used([&] { xtake(wrote, xml::stringify("l", *w_at)); });
            xtake(wrote_past, xml::stringify("l", *w_past));
            read.used = stack_used([&] { xtake(read, r_at.as<xlink>(), xlink_length); });
            xtake(read_past, r_past.as<xlink>(), xlink_length);
            mwrote.used = stack_used([&] { xtake(mwrote, xml::stringify("l", *w_at, through)); });
            mread.used = stack_used([&] { xtake(mread, r_at.as(through), xlink_length); });
            xtake(mread_past, r_past.as(through), xlink_length);
        }, Small);
        EXPECT_TRUE(wrote.ok) << how << ": " << wrote.message;
        EXPECT_EQ(wrote.size, t_at.size()) << how;
        EXPECT_FALSE(wrote_past.ok) << how;
        EXPECT_EQ(wrote_past.code, errc::unsupported_value) << how;
        EXPECT_EQ(wrote_past.path, past_path) << how;
        EXPECT_EQ(wrote_past.message, past_path + ": nested deeper than 512 elements: a cycle?") << how;
        EXPECT_TRUE(read.ok) << how << ": " << read.message;
        EXPECT_EQ(read.length, 512u) << how;
        EXPECT_FALSE(read_past.ok) << how;
        EXPECT_EQ(read_past.code, errc::depth_limit) << how;
        EXPECT_EQ(read_past.path, past_path) << how;
        EXPECT_EQ(read_past.message, past_path + ": nested deeper than 512 elements") << how;
        EXPECT_TRUE(mwrote.ok) << how << ": " << mwrote.message;
        EXPECT_TRUE(mread.ok) << how << ": " << mread.message;
        EXPECT_EQ(mread.length, 512u) << how;
        EXPECT_FALSE(mread_past.ok) << how;
        EXPECT_EQ(mread_past.code, errc::depth_limit) << how;
        EXPECT_EQ(mread_past.path, past_path) << how;
        std::printf("xml typed by %s: stringify of 512 levels %s, as<T> of 512 levels %s; through a mapper %s, %s of the stack\n", how, kb(wrote.used).c_str(),
                    kb(read.used).c_str(), kb(mwrote.used).c_str(), kb(mread.used).c_str());
    }
}

// Records nesting through a vector, a deque and a list, by pointers and by
// value, by calls for the first 32 levels and frames below, and by frames
// from the first level (the hook). The writer writes a vector's and a
// deque's elements by frames, a list's inside its own iteration by calls.
// The reader reads pointers by frames at any depth, each object made apart,
// held and handed to the container at the end
// (XmlTyped_Tests.FramesReadPointersAsTheCallsWhileASetterChangesTheirList);
// records by value by calls inside the container's own read_elements, each
// element made apart and added once whole as the calls read it (a setter of
// the program may erase or grow the container:
// XmlTyped_Tests.FramesReadAListAsTheCallsWhileASetterChangesIt), each such
// level below the calls' asking for the stack left, and what lies below it
// read by calls too. On 128 KB: 50 records (the deepest's v at depth 50)
// written and read, the stack each takes printed; 512 (the limit) written
// and read, or refused with the net's words where the stack runs low (by
// calls), never a crash. On a thread of 512 KB (what macOS gives a thread
// other than the main one) and on the test's own the 512 are read (records
// by value on the first may refuse with the net's words in a build that
// takes more stack a level). The figures a level are what the pages say
// (as.md, README.md, from.md): about 0.9 KB a record by value and its vector
// read and 1 KB a list written, in Release
namespace {
    struct xthrough {
        bool wrote_ok = false;
        bool wrote_deep_ok = false;
        errc wrote_deep_code{};
        std::string wrote_deep_message;
        size_t read_at = 0;
        bool read_deep_ok = false;
        size_t read_deep = 0;
        errc read_deep_code{};
        std::string read_deep_message;
        size_t write_used = 0;
        size_t read_used = 0;
        bool read_default_ok = false;   // the 512 on a thread of 512 KB, what macOS gives a thread other than the main one
        size_t read_default = 0;
        std::string read_default_message;
        std::string wrote_message;   // the 50's, refused
        std::string read_message;
    };

    // In a build with assertions a level by calls takes several times the
    // stack: there the 50 by calls may be refused on 128 KB, with the net's
    // words, never a crash; in Release they are written and read whole
#ifdef NDEBUG
    constexpr bool calls_may_refuse_fifty = false;
#else
    constexpr bool calls_may_refuse_fifty = true;
#endif

    template<template<class> class C>
    tracked_ptr<xnested<C>> xchain_of(const xnested<C>*, size_t n) {
        return xnested_of<C>(n);
    }

    template<template<class> class C>
    tracked_ptr<xvalued<C>> xchain_of(const xvalued<C>*, size_t n) {
        return xvalued_of<C>(n);
    }

    // N: a chain through C, by pointers (xnested) or by value (xvalued)
    template<class N>
    void xml_through(const char* what, bool written_by_frames, bool read_by_frames) {
        tracked_ptr<N> at = xchain_of(static_cast<const N*>(nullptr), 50);
        tracked_ptr<N> deep = xchain_of(static_cast<const N*>(nullptr), 512);
        const std::string at_text = xnested_text(50);
        const std::string deep_text = xnested_text(512);
        xml::options deeper;
        deeper.max_depth = 1024;
        const xml at_tree = xml::parse(string_view(at_text)).value();
        const xml deep_tree = xml::parse(string_view(deep_text), deeper).value();
        for (bool frames : {false, true}) {
            xml_walks_by_frames hook(frames);
            const char* how = frames ? "frames" : "calls";
            xthrough r;
            small_stack::on_stack([&] {
                r.write_used = stack_used([&] {
                    auto w = xml::stringify("n", *at);
                    r.wrote_ok = w && w->as_string_view() == string_view(at_text);
                    if (!w) {
                        r.wrote_message = std::string(w.error().message().as_string_view());
                    }
                });
                if (auto w = xml::stringify("n", *deep)) {
                    r.wrote_deep_ok = w->as_string_view() == string_view(deep_text);
                } else {
                    r.wrote_deep_code = w.error().code();
                    r.wrote_deep_message = std::string(w.error().message().as_string_view());
                }
                r.read_used = stack_used([&] {
                    if (auto x = at_tree.as<N>()) {
                        r.read_at = xnested_depth(*x);
                    } else {
                        r.read_message = std::string(x.error().message().as_string_view());
                    }
                });
                if (auto x = deep_tree.as<N>()) {
                    r.read_deep_ok = true;
                    r.read_deep = xnested_depth(*x);
                } else {
                    r.read_deep_code = x.error().code();
                    r.read_deep_message = std::string(x.error().message().as_string_view());
                }
            }, Small);
            if (r.wrote_ok || written_by_frames || !calls_may_refuse_fifty) {
                EXPECT_TRUE(r.wrote_ok) << what << " " << how << ": " << r.wrote_message.substr(0, 300);
            } else {
                EXPECT_NE(r.wrote_message.find("nesting too deep for the thread's stack (written by calls"), std::string::npos) << what << " " << how << ": " << r.wrote_message.substr(0, 300);
            }
            EXPECT_TRUE(r.wrote_deep_ok || !written_by_frames) << what << " " << how << ": " << r.wrote_deep_message.substr(0, 300);
            if (!r.wrote_deep_ok) {
                EXPECT_EQ(r.wrote_deep_code, errc::unsupported_value) << what << " " << how << ": " << r.wrote_deep_message;
                EXPECT_NE(r.wrote_deep_message.find("nesting too deep for the thread's stack (written by calls: the elements of a container other than a vector, a deque or a fixed array"),
                          std::string::npos)
                    << what << " " << how << ": " << r.wrote_deep_message.substr(0, 300);
            }
            if (r.read_at || read_by_frames || !calls_may_refuse_fifty) {
                EXPECT_EQ(r.read_at, 50u) << what << " " << how << ": " << r.read_message.substr(0, 300);
            } else {
                EXPECT_NE(r.read_message.find("nesting too deep for the thread's stack (read by calls"), std::string::npos) << what << " " << how << ": " << r.read_message.substr(0, 300);
            }
            EXPECT_TRUE(r.read_deep_ok || !read_by_frames) << what << " " << how << ": " << r.read_deep_message.substr(0, 300);
            if (r.read_deep_ok) {
                EXPECT_EQ(r.read_deep, 512u) << what << " " << how;
            } else {
                EXPECT_EQ(r.read_deep_code, errc::depth_limit) << what << " " << how << ": " << r.read_deep_message.substr(0, 300);
                EXPECT_NE(r.read_deep_message.find("nesting too deep for the thread's stack (read by calls: the elements of a vector, a deque or a list other than pointers"), std::string::npos)
                    << what << " " << how << ": " << r.read_deep_message.substr(0, 300);
            }
            // on a thread of 512 KB: the 512 read whole, or refused with the
            // net's words, never a crash
            small_stack::on_stack([&] {
                if (auto x = deep_tree.as<N>()) {
                    r.read_default_ok = true;
                    r.read_default = xnested_depth(*x);
                } else {
                    r.read_default_message = std::string(x.error().message().as_string_view());
                }
            }, 512 * 1024);
            EXPECT_TRUE(r.read_default_ok || !read_by_frames) << what << " " << how << ": " << r.read_default_message.substr(0, 300);
            if (r.read_default_ok) {
                EXPECT_EQ(r.read_default, 512u) << what << " " << how;
            } else {
                EXPECT_NE(r.read_default_message.find("nesting too deep for the thread's stack (read by calls"), std::string::npos)
                    << what << " " << how << ": " << r.read_default_message.substr(0, 300);
            }
            // on the test's own thread the 512 are read whole
            auto whole = deep_tree.as<N>();
            ASSERT_TRUE(whole.has_value()) << what << " " << how << ": " << whole.error().message().as_string_view();
            EXPECT_EQ(xnested_depth(*whole), 512u) << what << " " << how;
            std::printf("xml typed through a %s by %s, 50 records: written %s, read %s of the stack (%zu and %zu bytes a level); 512 on 128 KB: written %s, read %s; "
                        "read on 512 KB: %s\n",
                        what, how, kb(r.write_used).c_str(), kb(r.read_used).c_str(), r.write_used / 50, r.read_used / 50, r.wrote_deep_ok ? "whole" : "refused",
                        r.read_deep_ok ? "whole" : "refused", r.read_default_ok ? "whole" : "refused");
        }
    }
}

TEST(EncodingRecursionRows, XmlTypedThroughAVectorOnASmallStack) {
    xml_through<xnested<xvector>>("vector of pointers", true, true);
    xml_through<xvalued<xvector>>("vector of records", true, false);
}

// (a deque does not take its element's type incomplete: no deque of records
// by value nests through itself; its records by value are read by the same
// calls as a vector's, XmlTyped_Tests.FramesReadAListAsTheCallsWhileASetterChangesIt)
TEST(EncodingRecursionRows, XmlTypedThroughADequeOnASmallStack) {
    xml_through<xnested<xdeque>>("deque of pointers", true, true);
}

TEST(EncodingRecursionRows, XmlTypedThroughAListOnASmallStack) {
    xml_through<xnested<xlist>>("list of pointers", false, true);
    xml_through<xvalued<xlist>>("list of records", false, false);
}

// ---------------------------------------------------------------- json_schema: the schema of a type

namespace {
    // A record N levels of vectors of records deep: a level two of the walk
    // (the field, the element)
    template<int N>
    struct listed_deep {
        vector<listed_deep<N - 1>> v;
        void describe(field_list& f) {
            f.add("v", v);
        }
    };

    template<>
    struct listed_deep<0> {
        int32_t x = 0;
        void describe(field_list& f) {
            f.add("x", x);
        }
    };
}

// json_schema::of walks the program's type, 64 levels at most (a level a
// field, an element, an optional, a pointer, an alternative, a value form):
// deep<63>'s int is the 64th level below the record of the call, deep<64>'s
// the 65th, refused with std::invalid_argument (it answered {} past its old
// bound of 256 levels, whose 726 KB of stack no small thread holds);
// listed_deep<31>'s int is the 63rd, listed_deep<32>'s the 65th
TEST(EncodingRecursionRows, JsonSchemaOfAType64LevelsDeep) {
    bool ok = false;
    bool refused = false;
    bool listed = false;
    bool listed_refused = false;
    size_t used = 0;
    size_t used_listed = 0;
    small_stack::on_stack([&] {
        used = stack_used([&] {
            const json s = json_schema::of<deep<63>>();
            ok = s.to_string().as_string_view().find("\"x\"") != std::string_view::npos;
        });
        used_listed = stack_used([&] {
            const json s = json_schema::of<listed_deep<31>>();
            listed = s.to_string().as_string_view().find("\"x\"") != std::string_view::npos;
        });
        try {
            (void)json_schema::of<deep<64>>();
        } catch (const std::invalid_argument&) {
            refused = true;
        }
        try {
            (void)json_schema::of<listed_deep<32>>();
        } catch (const std::invalid_argument&) {
            listed_refused = true;
        }
    }, Small);
    EXPECT_TRUE(ok);
    EXPECT_TRUE(refused);
    EXPECT_TRUE(listed);
    EXPECT_TRUE(listed_refused);
    RecordProperty("stack", kb(used));
    RecordProperty("stack_listed", kb(used_listed));
    std::printf("json_schema::of at 64 levels of records: %s, of records in vectors: %s of the stack\n", kb(used).c_str(), kb(used_listed).c_str());
}

// ---------------------------------------------------------------- json: the typed walks

namespace {
    struct jchain {
        int32_t value = 0;
        tracked_ptr<jchain> next;
        void describe(field_list& f) {
            f.add("value", value);
            f.add("next", next);
        }
    };

    tracked_ptr<jchain> jchain_of(size_t n) {
        tracked_ptr<jchain> head;
        for (size_t i = 0; i < n; ++i) {
            tracked_ptr<jchain> c = make_tracked<jchain>();
            c->value = int32_t(i);
            c->next = head;
            head = c;
        }
        return head;
    }

    size_t jchain_length(const jchain& c) {
        size_t n = 1;
        for (const jchain* p = c.next.get(); p; p = p->next.get()) {
            ++n;
        }
        return n;
    }

    // n records, one inside the other: the deepest at depth n - 1
    std::string jchain_text(size_t n) {
        return rep("{\"value\": 1, \"next\": ", n - 1) + "{\"value\": 1}" + std::string(n - 1, '}');
    }

    struct jresult {
        bool ok = false;
        errc code{};
        size_t length = 0;
        size_t used = 0;
    };
}

// Each of the three typed walks at json's limit (512 levels: max_depth of
// the readers, the writer's own) and one past it, on 128 KB: by calls for
// their first 32 levels and frames below, the stack each takes printed
// (what the marks of the rows in json.cpp say). The old walks, a level a
// few calls, took 49.9, 100.0 and 96.9 KB of it, and overflowed it under a
// raised max_depth (JsonTypedReadersUnderARaisedDepthOnASmallStack). The
// same by frames from the first level is
// JsonTyped_Tests.FramesAtTheLimitOnASmallStack (the hook)
TEST(EncodingRecursionRows, JsonTypedWalksAtTheirLimitOnASmallStack) {
    const std::string at = jchain_text(512);
    const std::string past = jchain_text(513);
    json::options deeper;
    deeper.max_depth = 1024;
    const json dom_at = value_of(json::parse(string_view(at)));
    const json dom_past = value_of(json::parse(string_view(past), deeper));
    tracked_ptr<jchain> c_at = jchain_of(512);
    tracked_ptr<jchain> c_past = jchain_of(513);
    {
        jresult parse_at, parse_past, as_at, as_past, write_at, write_past;
        small_stack::on_stack([&] {
            parse_at.used = stack_used([&] {
                auto r = json::parse<jchain>(string_view(at));
                parse_at.ok = r.has_value();
                parse_at.length = r ? jchain_length(*r) : 0;
            });
            {
                auto r = json::parse<jchain>(string_view(past));
                parse_past.ok = r.has_value();
                parse_past.code = r ? errc{} : r.error().code();
            }
            as_at.used = stack_used([&] {
                auto r = dom_at.as<jchain>();
                as_at.ok = r.has_value();
                as_at.length = r ? jchain_length(*r) : 0;
            });
            {
                auto r = dom_past.as<jchain>();
                as_past.ok = r.has_value();
                as_past.code = r ? errc{} : r.error().code();
            }
            write_at.used = stack_used([&] {
                auto r = json::stringify(*c_at);
                write_at.ok = r.has_value();
                write_at.length = r ? r->size() : 0;
            });
            {
                auto r = json::stringify(*c_past);
                write_past.ok = r.has_value();
                write_past.code = r ? errc{} : r.error().code();
            }
        }, Small);
        const char* how = "calls";
        EXPECT_TRUE(parse_at.ok) << how;
        EXPECT_EQ(parse_at.length, 512u) << how;
        EXPECT_FALSE(parse_past.ok) << how;
        EXPECT_EQ(parse_past.code, errc::depth_limit) << how;
        EXPECT_TRUE(as_at.ok) << how;
        EXPECT_EQ(as_at.length, 512u) << how;
        EXPECT_FALSE(as_past.ok) << how;
        EXPECT_EQ(as_past.code, errc::depth_limit) << how;
        EXPECT_TRUE(write_at.ok) << how;
        EXPECT_GT(write_at.length, 0u) << how;
        EXPECT_FALSE(write_past.ok) << how;
        EXPECT_EQ(write_past.code, errc::unsupported_value) << how;
        RecordProperty(std::string("parse_") + how, kb(parse_at.used));
        RecordProperty(std::string("as_") + how, kb(as_at.used));
        RecordProperty(std::string("stringify_") + how, kb(write_at.used));
        std::printf("json at 512 levels by %s: parse %s, as %s, stringify %s of the stack\n", how, kb(parse_at.used).c_str(), kb(as_at.used).c_str(), kb(write_at.used).c_str());
    }
}

// The two readers under a max_depth the program raised, 4000 levels on 128
// KB: below their 32 levels of calls the frames take no stack a level,
// where the old walks took one for every level (on the old code, 512 levels
// of this chain took 49.9 KB to parse, 100.0 KB to read from the document
// and 96.9 KB to write); the levels past 4096 refused as before
TEST(EncodingRecursionRows, JsonTypedReadersUnderARaisedDepthOnASmallStack) {
    json::options o;
    o.max_depth = 4096;
    const std::string at = jchain_text(4000);
    const std::string past = jchain_text(4097);
    const json dom = value_of(json::parse(string_view(at), o));
    json::options more;
    more.max_depth = 8192;
    const json dom_past = value_of(json::parse(string_view(past), more));
    jresult parse_at, as_at;
    errc parse_past{}, as_past{};
    small_stack::on_stack([&] {
        parse_at.used = stack_used([&] {
            auto r = json::parse<jchain>(string_view(at), o);
            parse_at.length = r ? jchain_length(*r) : 0;
        });
        as_at.used = stack_used([&] {
            auto r = dom.as<jchain>(o);
            as_at.length = r ? jchain_length(*r) : 0;
        });
        auto p = json::parse<jchain>(string_view(past), o);
        parse_past = p ? errc{} : p.error().code();
        auto a = dom_past.as<jchain>(o);
        as_past = a ? errc{} : a.error().code();
    }, Small);
    EXPECT_EQ(parse_at.length, 4000u);
    EXPECT_EQ(as_at.length, 4000u);
    EXPECT_EQ(parse_past, errc::depth_limit);
    EXPECT_EQ(as_past, errc::depth_limit);
    std::printf("json at 4000 levels: parse %s, as %s of the stack\n", kb(parse_at.used).c_str(), kb(as_at.used).c_str());
}

// ---------------------------------------------------------------- json: mappers, setters, getters, value forms

namespace {
    // The hook of encoding/detail/typed_walks.h for a scope: the typed
    // walks by frames from their first level (true), or by calls for their
    // first 32 levels (false)
    struct walks_by_frames {
        bool was;
        explicit walks_by_frames(bool on) : was(encoding::detail::typed_walks_by_frames) {
            encoding::detail::typed_walks_by_frames = on;
        }
        ~walks_by_frames() {
            encoding::detail::typed_walks_by_frames = was;
        }
        walks_by_frames(const walks_by_frames&) = delete;
        walks_by_frames& operator=(const walks_by_frames&) = delete;
    };

    // A record with no describe: read and written through a mapper alone
    struct mlink {
        int32_t v = 0;
        tracked_ptr<mlink> next;
    };

    // n links, the deepest at depth n - 1 holding `last`, as the writer
    // writes them (compact, a null next)
    std::string mlink_text(size_t n, int32_t last = 2) {
        return rep("{\"v\":1,\"next\":", n - 1) + "{\"v\":" + std::to_string(last) + ",\"next\":null}" + std::string(n - 1, '}');
    }

    size_t mlink_length(const mlink& c) {
        size_t n = 1;
        for (const mlink* p = c.next.get(); p; p = p->next.get()) {
            ++n;
        }
        return n;
    }

    // A record reached through a value form: vnode's w is a vlink, which
    // its mapper reads and writes as the vnode it points to
    struct vnode;

    struct vlink {
        tracked_ptr<vnode> p;
    };

    struct vnode {
        int32_t v = 0;
        vlink w;
    };

    std::string vnode_text(size_t n) {
        return rep("{\"v\":1,\"w\":", n - 1) + "{\"v\":2,\"w\":null}" + std::string(n - 1, '}');
    }

    size_t vnode_length(const vnode& c) {
        size_t n = 1;
        for (const vnode* p = c.w.p.get(); p; p = p->w.p.get()) {
            ++n;
        }
        return n;
    }

    // What a typed read or write of these chains gives, as plain data (from
    // the small thread: pitfall 11)
    struct mresult {
        bool ok = false;
        errc code{};
        size_t offset = 0;
        std::string path;
        std::string message;
        size_t length = 0;
        std::string text;
        size_t used = 0;
    };

    template<class T>
    void take(mresult& m, const expected<T, json::error>& r, size_t (*length)(const T&)) {
        m.ok = r.has_value();
        if (r) {
            m.length = length(*r);
        } else {
            m.code = r.error().code();
            m.offset = r.error().offset();
            m.path = std::string(r.error().path().as_string_view());
            m.message = std::string(r.error().message().as_string_view());
        }
    }

    void take(mresult& m, const expected<string, json::error>& w) {
        m.ok = w.has_value();
        if (w) {
            m.text = std::string(w->as_string_view());
        } else {
            m.code = w.error().code();
            m.path = std::string(w.error().path().as_string_view());
            m.message = std::string(w.error().message().as_string_view());
        }
    }
}

// A chain of 500 records read and written through a mapper on 128 KB, by
// calls for the first 32 levels and frames below, and by frames from the
// first level (the hook): an entry in place, a setter with a getter that
// gives its value (held for the frame, the setter's call once the value
// is read), an entry with a constraint, and a value form whose getter's
// value is a record of its own. The old frames went down through a mapper
// by calls with the stack's net under them: the chain was refused at about
// 80 levels from text and 85 through setters (the calls before them read
// 500 in 49.2 KB of the stack, 0.45 KB a level through setters)
TEST(EncodingRecursionRows, JsonMappersAtTheLimitOnASmallStack) {
    const size_t n = 500;
    auto in_place = mapper<mlink>({{"v", &mlink::v, &mlink::v}, {"next", &mlink::next, &mlink::next}});
    auto through = mapper<mlink>({{"v", &mlink::v, &mlink::v},
                                  {"next",
                                   [](mlink& a, const tracked_ptr<mlink>& v) -> expected<void, string> {
                                       a.next = v;
                                       return {};
                                   },
                                   [](const mlink& a) { return a.next; }}});
    auto bounded = mapper<mlink>({{"v", &mlink::v, &mlink::v, {.min = 0, .max = 9}}, {"next", &mlink::next, &mlink::next}});
    auto as_link = mapper<vlink>([](vlink& l, const tracked_ptr<vnode>& p) { l.p = p; }, [](const vlink& l) { return l.p; });
    auto through_form = mapper<vnode>({{"v", &vnode::v, &vnode::v}, {"w", &vnode::w, &vnode::w, as_link}});
    const std::string text = mlink_text(n);
    const std::string refused = mlink_text(n, 10);
    const std::string vtext = vnode_text(n);
    const json dom = value_of(json::parse(string_view(text)));
    const json dom_refused = value_of(json::parse(string_view(refused)));
    const json vdom = value_of(json::parse(string_view(vtext)));
    tracked_ptr<mlink> head = make_tracked<mlink>(value_of(json::parse(string_view(text), in_place)));
    tracked_ptr<vnode> vhead = make_tracked<vnode>(value_of(json::parse(string_view(vtext), through_form)));
    const std::string path = rep("/next", n - 1) + "/v";
    for (bool frames : {false, true}) {
        walks_by_frames hook(frames);
        const char* how = frames ? "frames" : "calls";
        mresult parsed[3], read[3], written[3], parsed_refused, read_refused, vparsed, vread, vwritten;
        const mapper<mlink>* ms[3] = {&in_place, &through, &bounded};
        small_stack::on_stack([&] {
            for (int k = 0; k < 3; ++k) {
                parsed[k].used = stack_used([&] { take(parsed[k], json::parse(string_view(text), *ms[k]), mlink_length); });
                read[k].used = stack_used([&] { take(read[k], dom.as(*ms[k]), mlink_length); });
                written[k].used = stack_used([&] { take(written[k], json::stringify(*head, *ms[k])); });
            }
            take(parsed_refused, json::parse(string_view(refused), bounded), mlink_length);
            take(read_refused, dom_refused.as(bounded), mlink_length);
            vparsed.used = stack_used([&] { take(vparsed, json::parse(string_view(vtext), through_form), vnode_length); });
            vread.used = stack_used([&] { take(vread, vdom.as(through_form), vnode_length); });
            vwritten.used = stack_used([&] { take(vwritten, json::stringify(*vhead, through_form)); });
        }, Small);
        const char* names[3] = {"in place", "setter", "constraint"};
        for (int k = 0; k < 3; ++k) {
            EXPECT_TRUE(parsed[k].ok) << how << " " << names[k] << ": " << parsed[k].path;
            EXPECT_EQ(parsed[k].length, n) << how << " " << names[k];
            EXPECT_TRUE(read[k].ok) << how << " " << names[k] << ": " << read[k].path;
            EXPECT_EQ(read[k].length, n) << how << " " << names[k];
            EXPECT_TRUE(written[k].ok) << how << " " << names[k] << ": " << written[k].path;
            EXPECT_EQ(written[k].text, text) << how << " " << names[k];
            std::printf("json mapper (%s) at %zu levels by %s: parse %s, as %s, stringify %s of the stack\n", names[k], n, how, kb(parsed[k].used).c_str(),
                        kb(read[k].used).c_str(), kb(written[k].used).c_str());
        }
        // the constraint's failure at the deepest record: its place and path
        EXPECT_FALSE(parsed_refused.ok) << how;
        EXPECT_EQ(parsed_refused.code, errc::invalid_value) << how;
        EXPECT_EQ(parsed_refused.offset, refused.find("10,")) << how;
        EXPECT_EQ(parsed_refused.path, path) << how;
        // as<T> checks it as parse<T> does (package 1493), by calls and
        // frames alike: the code and the path (a document has no place)
        EXPECT_FALSE(read_refused.ok) << how;
        EXPECT_EQ(read_refused.code, errc::invalid_value) << how;
        EXPECT_EQ(read_refused.path, path) << how;
        EXPECT_TRUE(vparsed.ok) << how << ": " << vparsed.path;
        EXPECT_EQ(vparsed.length, n) << how;
        EXPECT_TRUE(vread.ok) << how << ": " << vread.path;
        EXPECT_EQ(vread.length, n) << how;
        EXPECT_TRUE(vwritten.ok) << how << ": " << vwritten.path;
        EXPECT_EQ(vwritten.text, vtext) << how;
        std::printf("json value form at %zu levels by %s: parse %s, as %s, stringify %s of the stack\n", n, how, kb(vparsed.used).c_str(), kb(vread.used).c_str(),
                    kb(vwritten.used).c_str());
    }
}

namespace {
    // records nesting through a map and through a sequence made apart
    // (dynamic_array: no push_back), which the writer writes inside their
    // own iteration, by calls
    struct mapnode {
        int32_t v = 0;
        map<string, tracked_ptr<mapnode>> by;
        void describe(field_list& f) {
            f.add("v", v);
            f.add("by", by).omit_empty();
        }
    };

    struct madenode {
        int32_t v = 0;
        dynamic_array<tracked_ptr<madenode>> in;
        void describe(field_list& f) {
            f.add("v", v);
            f.add("in", in).omit_empty();
        }
    };

    // n records, each in the container of the one above it (a record and
    // its container two levels): the deepest at depth 2(n - 1)
    tracked_ptr<mapnode> mapnode_of(size_t n) {
        tracked_ptr<mapnode> head;
        for (size_t i = 0; i < n; ++i) {
            tracked_ptr<mapnode> c = make_tracked<mapnode>();
            if (head) {
                c->by.insert_or_assign(string("a"), head);
            }
            head = c;
        }
        return head;
    }

    tracked_ptr<madenode> madenode_of(size_t n) {
        tracked_ptr<madenode> head;
        for (size_t i = 0; i < n; ++i) {
            tracked_ptr<madenode> c = make_tracked<madenode>();
            if (head) {
                c->in = dynamic_array<tracked_ptr<madenode>>(1);
                c->in[0] = head;
            }
            head = c;
        }
        return head;
    }
}

namespace {
    // The most levels of n_max a writing writes on the small stack, the
    // others refused: a bisection over the values make(n) builds outside it
    template<class Make, class Write>
    size_t most_written(Make make, Write write, size_t n_max) {
        size_t lo = 0;
        size_t hi = n_max;
        while (lo < hi) {
            const size_t mid = (lo + hi + 1) / 2;
            auto v = make(mid);
            bool ok = false;
            small_stack::on_stack([&] { ok = write(v); }, Small);
            if (ok) {
                lo = mid;
            } else {
                hi = mid - 1;
            }
        }
        return lo;
    }
}

// A value nesting through maps or through sequences made apart, on 128 KB:
// such a container's elements are written inside its own iteration, which
// alone keeps an element another actor may erase (a concurrent or a weak
// container's, a map's that a callback erases), and what lies below them by
// calls as well, a level asking for the stack left. 100 records through
// them (200 levels) are written; 256 (the deepest at depth 510) are, or are
// refused where the stack runs low, never past it; 257 are past the 511
// levels the writer takes. The stack each takes printed: the calls take
// about 0.63 KB a record and its map (63.3 KB the 100; 0.4 KB before the
// map's entries were held, DESIGN 1558, whose walk adds its state to every
// level), 0.43 KB a record and its sequence (43.0 KB), Release on arm64; and
// the most records written on 128 KB, by a bisection
TEST(EncodingRecursionRows, JsonWriterThroughMapsOnASmallStack) {
    tracked_ptr<mapnode> m_at = mapnode_of(100);
    tracked_ptr<mapnode> m_deep = mapnode_of(256);
    tracked_ptr<mapnode> m_past = mapnode_of(257);
    tracked_ptr<madenode> d_at = madenode_of(100);
    tracked_ptr<madenode> d_deep = madenode_of(256);
    tracked_ptr<madenode> d_past = madenode_of(257);
    for (bool frames : {false, true}) {
        walks_by_frames hook(frames);
        mresult maps, made, maps_deep, made_deep, maps_past, made_past;
        small_stack::on_stack([&] {
            maps.used = stack_used([&] { take(maps, json::stringify(*m_at)); });
            made.used = stack_used([&] { take(made, json::stringify(*d_at)); });
            take(maps_deep, json::stringify(*m_deep));
            take(made_deep, json::stringify(*d_deep));
            take(maps_past, json::stringify(*m_past));
            take(made_past, json::stringify(*d_past));
        }, Small);
        const char* how = frames ? "frames" : "calls";
        EXPECT_TRUE(maps.ok) << how << ": " << maps.message;
        EXPECT_EQ(maps.text.size(), 100 * std::string("{\"v\":0}").size() + 99 * std::string(",\"by\":{\"a\":}").size()) << how;
        EXPECT_TRUE(made.ok) << how << ": " << made.message;
        EXPECT_EQ(made.text.size(), 100 * std::string("{\"v\":0}").size() + 99 * std::string(",\"in\":[]").size()) << how;
        for (const mresult* r : {&maps_deep, &made_deep}) {
            if (!r->ok) {
                EXPECT_EQ(r->code, errc::unsupported_value) << how;
                EXPECT_NE(r->message.find("nesting too deep for the thread's stack"), std::string::npos) << how << ": " << r->message.substr(0, 200);
            }
        }
        EXPECT_EQ(maps_past.code, errc::unsupported_value) << how;
        EXPECT_EQ(made_past.code, errc::unsupported_value) << how;
        std::printf("json stringify of 100 records through maps by %s: %s, through sequences made apart: %s of the stack; 256 of them %s, %s\n", how, kb(maps.used).c_str(),
                    kb(made.used).c_str(), maps_deep.ok ? "written" : "refused", made_deep.ok ? "written" : "refused");
        const size_t most_maps = most_written(mapnode_of, [](const tracked_ptr<mapnode>& v) { return json::stringify(*v).has_value(); }, 256);
        const size_t most_made = most_written(madenode_of, [](const tracked_ptr<madenode>& v) { return json::stringify(*v).has_value(); }, 256);
        EXPECT_GE(most_maps, 100u) << how;
        EXPECT_GE(most_made, 100u) << how;
        std::printf("json stringify by %s on 128 KB: the most records written through maps %zu of 256, through sequences made apart %zu\n", how, most_maps, most_made);
    }
}

namespace {
    struct lnode {
        vector<tracked_ptr<lnode>> v;
        void describe(field_list& f) {
            f.add("v", v);
        }
    };

    struct rnode {
        tracked_ptr<rnode> next;
        void describe(field_list& f) {
            f.add("next", next);
        }
    };

    // the reader's allocations (operator new: its counts, its frames) for a
    // text of n levels of `open`, refused at max_depth
    template<class T>
    memory_meter::amounts refused_at_depth(const std::string& open, const std::string& close, size_t n) {
        (void)json::parse<T>(string_view(open + "null" + close));   // the thread's reader made first, outside the meter
        std::string text;
        text.reserve((open.size() + close.size()) * n + 4);
        for (size_t i = 0; i < n; ++i) {
            text += open;
        }
        text += "null";
        for (size_t i = 0; i < n; ++i) {
            text += close;
        }
        memory_meter m;
        auto r = json::parse<T>(string_view(text));
        m.stop();
        EXPECT_FALSE(r.has_value()) << n;
        EXPECT_EQ(r ? errc{} : r.error().code(), errc::depth_limit) << n;
        return m.unmanaged();
    }
}

// The count of a list's elements before the list is read stops where the
// walk refuses (max_depth, 512): a text of a million levels of lists and
// one of four million cost the reader what 512 levels cost, its counts
// and frames. The count went on to the text's end: 97 MB and 24 ms for a
// million levels, before the walk refused the 513th
TEST(EncodingRecursionRows, JsonTypedCountStopsWhereTheWalkRefuses) {
    for (int kind = 0; kind < 2; ++kind) {
        const char* what = kind ? "records" : "lists";
        const auto a = kind ? refused_at_depth<rnode>("{\"next\":", "}", 1000000) : refused_at_depth<lnode>("{\"v\":[", "]}", 1000000);
        const auto b = kind ? refused_at_depth<rnode>("{\"next\":", "}", 4000000) : refused_at_depth<lnode>("{\"v\":[", "]}", 4000000);
        std::printf("json typed reader refusing %s of 1M and 4M levels: %zu B in %zu allocations, %zu B in %zu allocations\n", what, a.allocated_bytes, a.allocations,
                    b.allocated_bytes, b.allocations);
        // what 512 levels need, at most (a frame, a count, a record's frame
        // a level), and as much at four times the text
        EXPECT_LT(a.allocated_bytes, size_t(512 * 1024)) << what;
        EXPECT_LT(b.allocated_bytes, a.allocated_bytes + 64 * 1024) << what;
        EXPECT_LT(b.allocations, a.allocations + 64) << what;
    }
}

// ---------------------------------------------------------------- cbor: the graph writer and reader (package 1493)

namespace {
    struct clink {
        int32_t v = 0;
        tracked_ptr<clink> next;
        void describe(field_list& f) {
            f.add("v", v).number(1);
            f.add("next", next).number(2);
        }
    };

    // n links: from the root pointer at depth 0, link k's record at depth
    // 2k + 1 and its next at 2k + 2, the last one's null next at 2n
    tracked_ptr<clink> clink_of(size_t n) {
        tracked_ptr<clink> head;
        for (size_t i = 0; i < n; ++i) {
            tracked_ptr<clink> c = make_tracked<clink>();
            c->v = 1;
            c->next = head;
            head = c;
        }
        return head;
    }

    size_t clink_length(const tracked_ptr<clink>& c) {
        size_t n = 0;
        for (const clink* p = c.get(); p; p = p->next.get()) {
            ++n;
        }
        return n;
    }

    // The bytes of n links, as the writer writes them: {1: 1, 2: next}
    std::vector<byte> clink_bytes(size_t n) {
        std::vector<byte> b;
        b.reserve(4 * n + 1);
        for (size_t i = 0; i < n; ++i) {
            for (uint8_t x : {0xa2, 0x01, 0x01, 0x02}) {
                b.push_back(byte(x));
            }
        }
        b.push_back(byte(0xf6));
        return b;
    }

    struct cresult {
        bool ok = false;
        errc code{};
        size_t offset = 0;
        std::string path;
        std::string message;
        size_t length = 0;
        size_t size = 0;
        size_t used = 0;
    };

    template<class T>
    void ctake(cresult& m, const expected<T, cbor::error>& r, size_t (*length)(const T&)) {
        m.ok = r.has_value();
        if (r) {
            m.length = length(*r);
        } else {
            m.code = r.error().code();
            m.offset = r.error().offset();
            m.path = std::string(r.error().path().as_string_view());
            m.message = std::string(r.error().message().as_string_view());
        }
    }

    void ctake(cresult& m, const expected<sgcl::vector<byte>, cbor::error>& w) {
        m.ok = w.has_value();
        if (w) {
            m.size = w->size();
        } else {
            m.code = w.error().code();
            m.message = std::string(w.error().message().as_string_view());
        }
    }

    span<const byte> as_span(const std::vector<byte>& b) {
        return span<const byte>(b.data(), b.size());
    }
}

// The graph writer at its limit (a chain of values 1000 levels deep: 500
// links) and one link past it, the reader at max_depth (512: 256 links) and
// one link past it, on 128 KB: by calls for their first 32 levels and frames
// below, and by frames from the first level (the hook); the stack each takes
// printed (what the marks of the rows in cbor_graph.cpp say). Through a
// mapper as well: next by a setter and a getter. The old walks, a level a
// few calls, overflowed it (the writer of 500 links took about 180 KB, the
// reader of 256 about 70 KB, in DISABLED_MeasureTypedWalks' figures)
TEST(EncodingRecursionRows, CborGraphWalksAtTheirLimitOnASmallStack) {
    tracked_ptr<clink> w_at = clink_of(500);
    tracked_ptr<clink> w_past = clink_of(501);
    const std::vector<byte> r_at = clink_bytes(256);
    const std::vector<byte> r_past = clink_bytes(257);
    auto through = mapper<clink>({{"v", &clink::v, &clink::v},
                                  {"next",
                                   [](clink& a, const tracked_ptr<clink>& v) -> expected<void, string> {
                                       a.next = v;
                                       return {};
                                   },
                                   [](const clink& a) { return a.next; }}});
    // the mapper's records keyed by names: {"v": 1, "next": next}
    const std::vector<byte> m_at = [&] {
        auto b = cbor::encode(clink_of(256), through).value();
        return std::vector<byte>(b.begin(), b.end());
    }();
    for (bool frames : {false, true}) {
        walks_by_frames hook(frames);
        const char* how = frames ? "frames" : "calls";
        cresult wrote, wrote_past, read, read_past, mwrote, mread;
        small_stack::on_stack([&] {
            wrote.used = stack_used([&] { ctake(wrote, cbor::encode(w_at)); });
            ctake(wrote_past, cbor::encode(w_past));
            read.used = stack_used([&] { ctake(read, cbor::decode<tracked_ptr<clink>>(as_span(r_at)), clink_length); });
            ctake(read_past, cbor::decode<tracked_ptr<clink>>(as_span(r_past)), clink_length);
            mwrote.used = stack_used([&] { ctake(mwrote, cbor::encode(w_at, through)); });
            mread.used = stack_used([&] { ctake(mread, cbor::decode<tracked_ptr<clink>>(as_span(m_at), through), clink_length); });
        }, Small);
        EXPECT_TRUE(wrote.ok) << how << ": " << wrote.message;
        EXPECT_EQ(wrote.size, 4u * 500 + 1) << how;
        EXPECT_FALSE(wrote_past.ok) << how;
        EXPECT_EQ(wrote_past.code, errc::unsupported_value) << how;
        EXPECT_TRUE(read.ok) << how << ": " << read.message;
        EXPECT_EQ(read.length, 256u) << how;
        EXPECT_FALSE(read_past.ok) << how;
        EXPECT_EQ(read_past.code, errc::depth_limit) << how;
        // the 257th record, at depth 513: its head, the path of the links above it
        EXPECT_EQ(read_past.offset, 4u * 256) << how;
        EXPECT_EQ(read_past.path, rep("/next", 256)) << how;
        EXPECT_TRUE(mwrote.ok) << how << ": " << mwrote.message;
        EXPECT_TRUE(mread.ok) << how << ": " << mread.message;
        EXPECT_EQ(mread.length, 256u) << how;
        std::printf("cbor graph by %s: encode of 500 links %s, decode of 256 links %s; through a mapper %s, %s of the stack\n", how, kb(wrote.used).c_str(),
                    kb(read.used).c_str(), kb(mwrote.used).c_str(), kb(mread.used).c_str());
    }
}

namespace {
    // a record holding a list of pointers to records
    struct lnode2 {
        vector<tracked_ptr<lnode2>> v;
        void describe(field_list& f) {
            f.add("v", v).number(1);
        }
    };

    // {1: [null, null]}
    const std::vector<byte>& lnode2_bytes_small() {
        static const std::vector<byte> b{byte(0xa1), byte(0x01), byte(0x82), byte(0xf6), byte(0xf6)};
        return b;
    }
}

// The reader under a max_depth the program raised, on 128 KB: 4000 links
// (8000 levels) under 8192 read, 4097 (past 8192) refused; and 2700 levels
// of records each holding a list of two pointers, the first to the next
// record (a list's items counted before it is made), read and refused the
// same way. Below its 32 levels of calls the reader takes no stack a level
TEST(EncodingRecursionRows, CborGraphReaderUnderARaisedDepthOnASmallStack) {
    cbor::options o;
    o.max_depth = 8192;
    const std::vector<byte> at = clink_bytes(4000);
    const std::vector<byte> past = clink_bytes(4097);
    // {1: [next, null]} n times: record k at depth 3k + 1, its list at 3k
    // + 2, the list's pointers at 3k + 3
    auto lists = [](size_t n) {
        std::vector<byte> b;
        for (size_t i = 0; i < n; ++i) {
            for (uint8_t x : {0xa1, 0x01, 0x82}) {
                b.push_back(byte(x));
            }
        }
        b.push_back(byte(0xf6));
        for (size_t i = 0; i < n; ++i) {
            b.push_back(byte(0xf6));
        }
        return b;
    };
    const std::vector<byte> l_at = lists(2700);
    const std::vector<byte> l_past = lists(2731);   // the 2731st record at 8191, its pointers at 8193
    cresult read, read_past, lread, lread_past;
    small_stack::on_stack([&] {
        read.used = stack_used([&] { ctake(read, cbor::decode<tracked_ptr<clink>>(as_span(at), o), clink_length); });
        ctake(read_past, cbor::decode<tracked_ptr<clink>>(as_span(past), o), clink_length);
        lread.used = stack_used([&] {
            auto r = cbor::decode<tracked_ptr<lnode2>>(as_span(l_at), o);
            lread.ok = r.has_value();
            lread.message = r ? std::string() : std::string(r.error().message().as_string_view());
        });
        auto r = cbor::decode<tracked_ptr<lnode2>>(as_span(l_past), o);
        lread_past.ok = r.has_value();
        lread_past.code = r ? errc{} : r.error().code();
    }, Small);
    EXPECT_TRUE(read.ok) << read.message;
    EXPECT_EQ(read.length, 4000u);
    EXPECT_FALSE(read_past.ok);
    EXPECT_EQ(read_past.code, errc::depth_limit);
    EXPECT_TRUE(lread.ok) << lread.message;
    EXPECT_FALSE(lread_past.ok);
    EXPECT_EQ(lread_past.code, errc::depth_limit);
    std::printf("cbor graph decode of 4000 links: %s, of 2700 levels of lists: %s of the stack\n", kb(read.used).c_str(), kb(lread.used).c_str());
}

namespace {
    // records nesting through a map, which the graph writer writes inside
    // its own iteration, by calls
    struct cmapnode {
        int32_t v = 0;
        map<string, tracked_ptr<cmapnode>> by;
        void describe(field_list& f) {
            f.add("v", v).number(1);
            f.add("by", by).number(2).omit_empty();
        }
    };

    // n records, each in the map of the one above it: from the root
    // pointer at depth 0, record k at depth 3k + 1
    tracked_ptr<cmapnode> cmapnode_of(size_t n) {
        tracked_ptr<cmapnode> head;
        for (size_t i = 0; i < n; ++i) {
            tracked_ptr<cmapnode> c = make_tracked<cmapnode>();
            if (head) {
                c->by.insert_or_assign(string("a"), head);
            }
            head = c;
        }
        return head;
    }
}

// A value nesting through maps on 128 KB: a map's entries are written
// inside its own iteration, which alone keeps an entry another actor may
// erase, and what lies below them by calls, a level asking for the stack
// left. 50 records through them (150 levels) are written; 333 (the
// deepest at depth 997) are, or are refused where the stack runs low, never
// past it; 335 (the deepest at depth 1003) are past the 1000 levels the
// writer takes. The reader reads the 50 back. The calls take about 1.2 KB
// a record, its map and the map's pointer (60.9 KB the 50; 1.0 KB before
// the map's entries were held, DESIGN 1558), Release on arm64; and the most
// records written on 128 KB, by a bisection
TEST(EncodingRecursionRows, CborGraphWriterThroughMapsOnASmallStack) {
    tracked_ptr<cmapnode> at = cmapnode_of(50);
    tracked_ptr<cmapnode> deep = cmapnode_of(333);
    tracked_ptr<cmapnode> past = cmapnode_of(335);
    const auto bytes = cbor::encode(at).value();
    cbor::options o;
    o.max_depth = 1000;
    for (bool frames : {false, true}) {
        walks_by_frames hook(frames);
        const char* how = frames ? "frames" : "calls";
        cresult wrote, wrote_deep, wrote_past;
        bool read = false;
        small_stack::on_stack([&] {
            wrote.used = stack_used([&] { ctake(wrote, cbor::encode(at)); });
            ctake(wrote_deep, cbor::encode(deep));
            ctake(wrote_past, cbor::encode(past));
            auto r = cbor::decode<tracked_ptr<cmapnode>>(span<const byte>(bytes.data(), bytes.size()), o);
            read = r && deep_equal(*r, at);
        }, Small);
        EXPECT_TRUE(wrote.ok) << how << ": " << wrote.message;
        EXPECT_EQ(wrote.size, bytes.size()) << how;
        if (!wrote_deep.ok) {
            EXPECT_EQ(wrote_deep.code, errc::unsupported_value) << how;
            EXPECT_NE(wrote_deep.message.find("nesting too deep for the thread's stack"), std::string::npos) << how << ": " << wrote_deep.message;
        }
        EXPECT_FALSE(wrote_past.ok) << how;
        EXPECT_EQ(wrote_past.code, errc::unsupported_value) << how;
        EXPECT_TRUE(read) << how;
        std::printf("cbor graph encode of 50 records through maps by %s: %s of the stack; 333 of them %s\n", how, kb(wrote.used).c_str(), wrote_deep.ok ? "written" : "refused");
        const size_t most = most_written(cmapnode_of, [](const tracked_ptr<cmapnode>& v) { return cbor::encode(v).has_value(); }, 333);
        EXPECT_GE(most, 50u) << how;
        std::printf("cbor graph encode by %s on 128 KB: the most records written through maps %zu of 333\n", how, most);
    }
}

namespace {
    // the reader's allocations (operator new: its counts, its frames) for
    // bytes refused at max_depth
    memory_meter::amounts cbor_refused(const std::vector<byte>& b) {
        (void)cbor::decode<tracked_ptr<lnode2>>(as_span(lnode2_bytes_small()));   // the thread's first walk outside the meter
        memory_meter m;
        auto r = cbor::decode<tracked_ptr<lnode2>>(as_span(b));
        m.stop();
        EXPECT_FALSE(r.has_value());
        EXPECT_EQ(r ? errc{} : r.error().code(), errc::depth_limit);
        return m.unmanaged();
    }
}

// The count of a list's items before the list is made stops where the walk
// refuses (max_depth, 512): bytes of a million levels of lists of two and of
// four million cost the reader what 512 levels cost, its counts and frames
TEST(EncodingRecursionRows, CborGraphCountStopsWhereTheWalkRefuses) {
    auto lists = [](size_t n) {
        std::vector<byte> b;
        b.reserve(4 * n + 1);
        for (size_t i = 0; i < n; ++i) {
            for (uint8_t x : {0xa1, 0x01, 0x82}) {
                b.push_back(byte(x));
            }
        }
        b.push_back(byte(0xf6));
        for (size_t i = 0; i < n; ++i) {
            b.push_back(byte(0xf6));
        }
        return b;
    };
    const auto a = cbor_refused(lists(1000000));
    const auto b = cbor_refused(lists(4000000));
    std::printf("cbor graph reader refusing lists of 1M and 4M levels: %zu B in %zu allocations, %zu B in %zu allocations\n", a.allocated_bytes, a.allocations,
                b.allocated_bytes, b.allocations);
    EXPECT_LT(a.allocated_bytes, size_t(512 * 1024));
    EXPECT_LT(b.allocated_bytes, a.allocated_bytes + 64 * 1024);
    EXPECT_LT(b.allocations, a.allocations + 64);
}

// Lists that each say they hold as many items as there are bytes after
// their head, 2000 of them one inside the other, each holding one before
// the input ends: a declared count is weighed against the bytes left, but
// over the levels open the bytes left are counted again at each, so making
// each list's count of elements up front would make about 2000 x 7000 / 2
// of them (7 million, 56 MB). The frames make no more of a list than its
// items read before the walk stops and one (_count): what the reader
// allocates is what the same lists saying 2 allocate, which fail at the
// same byte with the same path (managed memory counted in builds with
// assertions, RULES 7)
TEST(EncodingRecursionRows, CborGraphInflatedCountsMakeWhatArrived) {
    const size_t d = 2000;
    auto nested = [d](bool lying) {
        std::vector<byte> b;
        const size_t total = 7 * d + 1;
        for (size_t i = 0; i < d; ++i) {
            const uint32_t left = uint32_t(total - 7 * (i + 1));
            const uint32_t count = lying ? left : std::min<uint32_t>(left, 2);
            for (uint8_t x : {uint8_t(0xa1), uint8_t(0x01), uint8_t(0x9a), uint8_t(count >> 24), uint8_t(count >> 16), uint8_t(count >> 8), uint8_t(count)}) {
                b.push_back(byte(x));
            }
        }
        b.push_back(byte(0xf6));
        return b;
    };
    const std::vector<byte> two = nested(false);
    const std::vector<byte> lying = nested(true);
    cbor::options o;
    o.max_depth = 8192;   // the innermost pointer at depth 3 x 2000
    for (bool frames : {false, true}) {
        walks_by_frames hook(frames);
        (void)cbor::decode<tracked_ptr<lnode2>>(as_span(two), o);
        memory_meter m2;
        auto r2 = cbor::decode<tracked_ptr<lnode2>>(as_span(two), o);
        m2.stop();
        memory_meter ml;
        auto r = cbor::decode<tracked_ptr<lnode2>>(as_span(lying), o);
        ml.stop();
        ASSERT_FALSE(r2.has_value()) << frames;
        ASSERT_FALSE(r.has_value()) << frames;
        EXPECT_EQ(r.error().code(), errc::unexpected_end) << frames;
        EXPECT_EQ(r.error().offset(), lying.size()) << frames;
        EXPECT_EQ(r.error().offset(), r2.error().offset()) << frames;
        EXPECT_EQ(r.error().path(), r2.error().path()) << frames;
        EXPECT_LT(ml.unmanaged().allocated_bytes, m2.unmanaged().allocated_bytes + 4096) << frames;
        EXPECT_LT(ml.managed().allocated_bytes, m2.managed().allocated_bytes + 4096) << frames;
        std::printf("cbor graph reader of %zu lists by %s: saying 2, %zu B unmanaged and %zu B managed; saying the bytes left, %zu B and %zu B\n", d,
                    frames ? "frames" : "calls", m2.unmanaged().allocated_bytes, m2.managed().allocated_bytes, ml.unmanaged().allocated_bytes,
                    ml.managed().allocated_bytes);
    }
}

// ---------------------------------------------------------------- measures (run by name, on the stack RECURSION_ROWS_STACK names)

namespace {
    struct chain {
        int32_t value = 0;
        tracked_ptr<chain> next;
        void describe(field_list& f) {
            f.add("value", value);
            f.add("next", next);
        }
    };

    tracked_ptr<chain> chain_of(size_t n) {
        tracked_ptr<chain> head;
        for (size_t i = 0; i < n; ++i) {
            tracked_ptr<chain> c = make_tracked<chain>();
            c->value = int32_t(i);
            c->next = head;
            head = c;
        }
        return head;
    }

    std::string json_chain(size_t n) {
        return rep("{\"value\": 1, \"next\": ", n) + "null" + std::string(n, '}');
    }

    std::string xml_chain(size_t n) {
        return "<chain><value>1</value>" + rep("<next><value>1</value>", n) + rep("</next>", n) + "</chain>";
    }

    template<class F>
    void measure(const char* what, size_t n, F f) {
        size_t used = 0;
        bool ok = false;
        small_stack::on_stack([&] {
            used = stack_used([&] { ok = f(); });
        }, Small);
        std::printf("%s at %zu levels: %s of the stack (%.0f B a level), %s\n", what, n, kb(used).c_str(), double(used) / double(n), ok ? "ok" : "failed");
    }
}

// The stack each typed walk of these rows takes a level, for the entry and
// for the rows still recursing: json's three, cbor's graph both ways, the
// XML mapping both ways
TEST(EncodingRecursionRows, DISABLED_MeasureTypedWalks) {
    for (size_t n : {100, 400}) {
        const std::string jt = json_chain(n);
        measure("json::parse<chain>", n, [&] { return json::parse<chain>(string_view(jt)).has_value(); });
        const json dom = json::parse(string_view(jt)).value();
        measure("json::as<chain>", n, [&] { return dom.as<chain>().has_value(); });
        tracked_ptr<chain> c = chain_of(n);
        measure("json::stringify(chain)", n, [&] { return json::stringify(*c).has_value(); });
        measure("cbor::encode(chain)", n, [&] { return cbor::encode(*c).has_value(); });
        auto bytes = cbor::encode(*c).value();
        measure("cbor::decode<chain>", n, [&] { return cbor::decode<chain>(span<const byte>(bytes.data(), bytes.size())).has_value(); });
        measure("xml::stringify(chain)", n, [&] { return xml::stringify("chain", *c).has_value(); });
        const std::string xt = xml_chain(n);
        measure("xml::parse<chain>", n, [&] { return xml::parse<chain>(string_view(xt)).has_value(); });
    }
}
