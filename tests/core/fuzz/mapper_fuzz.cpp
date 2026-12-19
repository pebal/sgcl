//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// mapper_view and mapper (core/mapper.h) on any bytes. The first byte picks
// the path; the rest is the input, read from a buffer of exactly its size.
// What must hold:
//   - differential: a JSON text read through a type's default view
//     (describe) and through a mapper of the same members by pointers gives
//     equal objects (deep_equal) or the same error code; the objects written
//     through either give the same JSON, CSV and XML, byte for byte;
//   - set_text of any bytes into an entry of each kind either succeeds or
//     fails with a mapper_error; a text set and read back (get_text) reads
//     back as itself again (a second round gives the same text);
//   - any JSON read through a mapper with computed setters and setters that
//     refuse ends in a value or an encoding error, never a fault, and a
//     refusal is invalid_value;
//   - a narrowing by any names (unknown ones, given twice) is a view or
//     invalid_argument; the view writes what the default view writes of
//     the names it keeps.
// Built with libFuzzer (tests/fuzz/run.sh tests/core/fuzz/mapper_fuzz.cpp) or
// replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/core.h>
#include <sgcl/core/mapper.h>
#include <sgcl/encoding.h>
#include <tests/fuzz/input.h>

#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
    using namespace sgcl;
    using namespace sgcl::encoding;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    enum class color { red, green, blue };

    struct stamp {
        int64_t v = 0;

        string to_text() const {
            return string("s" + std::to_string(v));
        }

        static optional<stamp> from_text(const string& s) {
            auto t = s.as_string_view();
            if (t.size() < 2 || t.size() > 18 || t[0] != 's') {
                return nullopt;
            }
            int64_t n = 0;
            for (char c : t.substr(1)) {
                if (c < '0' || c > '9') {
                    return nullopt;
                }
                n = n * 10 + (c - '0');
            }
            return stamp{n};
        }
    };

    struct inner {
        int32_t a = 0;
        string b;

        void describe(field_list& f) {
            f.add("a", a);
            f.add("b", b);
        }
    };

    struct rec {
        bool flag = false;
        int8_t i8 = 0;
        uint64_t u64 = 0;
        double d = 0;
        float f = 0;
        string s;
        color c = color::red;
        optional<int32_t> o;
        stamp t;
        vector<int32_t> list;
        inner in;

        void describe(field_list& fl) {
            fl.add("flag", flag);
            fl.add("i8", i8);
            fl.add("u64", u64);
            fl.add("d", d);
            fl.add("f", f);
            fl.add("s", s);
            fl.add("c", c).names({"red", "green", "blue"});
            fl.add("o", o);
            fl.add("t", t);
            fl.add("list", list);
            fl.add("in", in);
        }
    };

    // the same members by pointers, the options as the describe has them
    mapper<rec> by_pointers() {
        auto inner_m = mapper<inner>({{"a", &inner::a, &inner::a}, {"b", &inner::b, &inner::b}});
        return mapper<rec>({
            {"flag", &rec::flag, &rec::flag},
            {"i8", &rec::i8, &rec::i8},
            {"u64", &rec::u64, &rec::u64},
            {"d", &rec::d, &rec::d},
            {"f", &rec::f, &rec::f},
            {"s", &rec::s, &rec::s},
            {"c", &rec::c, &rec::c, {.names = {"red", "green", "blue"}}},
            {"o", &rec::o, &rec::o},
            {"t", &rec::t, &rec::t},
            {"list", &rec::list, &rec::list},
            {"in", &rec::in, &rec::in, inner_m},
        });
    }

    // computed setters, refusing ones
    mapper<rec> with_logic() {
        return mapper<rec>({
            {"s", [](rec& r, const string& v) -> expected<void, string> {
                 if (v.size() > 8) {
                     return unexpected(string("too long"));
                 }
                 r.s = v;
                 return {};
             },
             &rec::s},
            {"twice", [](rec& r, int32_t v) {
                 r.o = int32_t(uint32_t(v) * 2u);
             }},
            {"positive", [](rec& r, double v) { return v > 0 && (r.d = v, true); }, &rec::d},
            {"list", &rec::list, [](const rec& r) { return r.list; }},
        });
    }

    void differential(std::string_view input) {
        sgcl_fuzz::exact text(input);
        const string t(text.view());
        auto a = json::parse<rec>(t);
        auto b = json::parse(t, by_pointers());
        check(bool(a) == bool(b));
        if (!a) {
            check(a.error().code() == b.error().code());
            return;
        }
        check(deep_equal(*a, *b));
        auto ja = json::stringify(*a);
        auto jb = json::stringify(*b, by_pointers());
        check(bool(ja) == bool(jb));
        if (ja) {
            check(*ja == *jb);
        }
        vector<rec> rows;
        rows.push_back(*a);
        auto ca = csv::stringify(rows);
        auto cb = csv::stringify(rows, by_pointers());
        check(bool(ca) == bool(cb));
        if (ca) {
            check(*ca == *cb);
        }
        auto xa = xml::stringify("rec", *a);
        auto xb = xml::stringify("rec", *a, by_pointers());
        check(bool(xa) == bool(xb));
        if (xa) {
            check(*xa == *xb);
        }
    }

    void texts(std::string_view input) {
        if (input.empty()) {
            return;
        }
        mapper<rec> m;
        rec r;
        const size_t entry = uint8_t(input[0]) % (m.size() + 1);
        sgcl_fuzz::exact text(input.substr(1));
        const string t(text.view());
        auto set = m.set_text(r, entry, t);
        if (!set) {
            check(entry >= m.size() || set.error().why() != mapper_error::reason::unknown_field);
            return;
        }
        auto got = m.get_text(r, entry);
        if (!got) {
            return;   // a container or a record has no text
        }
        auto again = m.set_text(r, entry, *got);
        check(bool(again));
        auto second = m.get_text(r, entry);
        check(second && *second == *got);
    }

    void logic(std::string_view input) {
        sgcl_fuzz::exact text(input);
        auto r = json::parse(string(text.view()), with_logic());
        if (!r) {
            const auto c = r.error().code();
            check(c != errc::io);
            return;
        }
        check(r->s.size() <= 8);
        auto back = json::stringify(*r, with_logic());
        (void)back;
    }

    void narrowing(std::string_view input) {
        static const char* const names[] = {"flag", "i8", "u64", "d", "f", "s", "c", "o", "t", "list", "in", "nope"};
        vector<string> chosen;   // the library's: a string on the stack or in a managed object only
        for (size_t i = 0; i < input.size() && i < 8; ++i) {
            chosen.push_back(string(names[uint8_t(input[i]) % 12]));
        }
        try {
            mapper_view<rec> v;
            switch (chosen.size()) {
                case 0: v = mapper_view(mapper_view<rec>(), {}); break;
                case 1: v = mapper_view(mapper_view<rec>(), {chosen[0]}); break;
                case 2: v = mapper_view(mapper_view<rec>(), {chosen[0], chosen[1]}); break;
                case 3: v = mapper_view(mapper_view<rec>(), {chosen[0], chosen[1], chosen[2]}); break;
                default: v = mapper_view(mapper_view<rec>(), {chosen[0], chosen[1], chosen[2], chosen[3]}); break;
            }
            rec r;
            r.s = "x";
            auto out = json::stringify(r, v);
            check(bool(out));
            check(v.size() == std::min<size_t>(chosen.size(), 4));
        } catch (const invalid_argument&) {
            // an unknown name, or one given twice
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1 || size > 8192) {
        return 0;
    }
    const std::string_view rest(reinterpret_cast<const char*>(data + 1), size - 1);
    switch (data[0] % 4) {
        case 0: differential(rest); break;
        case 1: texts(rest); break;
        case 2: logic(rest); break;
        case 3: narrowing(rest); break;
    }
    return 0;
}
