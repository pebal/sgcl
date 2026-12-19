//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Avro on any bytes. The first byte chooses:
// - a schema's JSON (the rest of the input): parsed or refused; a schema
//   that parses is parsed again from its canonical form, whose canonical
//   form and fingerprint are the same (format(parse(s)) idempotent); it is
//   read as itself (can_read: every pair of its types, within the plan's
//   budget), and a record of its fields' defaults alone (encoded when it
//   was parsed) is decoded, written again to the same bytes, and resolved
//   through the schema as its own reader;
// - a datum (the rest) of one of a fixed set of schemas (every type, a
//   recursive one, logical types): decoded or refused, under the limits;
//   a datum that decodes is encoded again from its JSON form and decoded
//   once more to the same json (read(write(x)) == x), and read through
//   resolution as a reader of promoted types, which must read it too.
//
// The first writer's datum is also read as a type (the typed walk): it reads
// what the json walk reads, to the same values, and written again by the
// type reads back the same. The third writer's (a chain of records through
// a union with null) is read as a type of a pointer chain, and the typed
// walk, which keeps its steps and holds what a pointer leads to (DESIGN
// 1521), writes the same bytes as the json walk, which keeps none.
//
// The fifth writer's inputs with the first byte's high bit set are also read
// as a datum of the record U (a union of null, int and string; an array, a
// std list and a map of ints; a union of null and int) through a mapper whose
// value form gives each int XORed with a constant (its own inverse; a setter
// that refuses 0x7fffffff) (package 1565): what the forms read is what the
// type reads through no view with the form applied, refused alike (a string
// branch is no int: type_mismatch through the setter's type too), refused
// apart only by the setter (invalid_value, the plain reading holding
// 0x7fffffff); written through the forms it gives the plain reading's
// bytes. How many inputs reached the forms' paths is printed at the run's
// end, and a run of 1000 such inputs or more that missed one fails.
//
//   tests/fuzz/run.sh tests/encoding/fuzz/avro_datum_fuzz.cpp 300
#include <sgcl/encoding/avro.h>
#include <tests/fuzz/input.h>
#include <tests/fuzz/memory.h>
#include <tests/encoding/document_values.h>

#include <sgcl/core/sorted_map.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <list>

namespace {
    using namespace sgcl;
    using namespace sgcl::encoding;

    const char* const Writers[] = {
        R"({"type":"record","name":"All","fields":[{"name":"n","type":"null"},{"name":"b","type":"boolean"},{"name":"i","type":"int"},{"name":"l","type":"long"},
            {"name":"f","type":"float"},{"name":"d","type":"double"},{"name":"y","type":"bytes"},{"name":"s","type":"string"}]})",
        R"({"type":"record","name":"M","fields":[{"name":"c","type":{"type":"enum","name":"C","symbols":["R","G","B"]}},{"name":"x","type":{"type":"fixed","name":"F","size":3}},
            {"name":"t","type":{"type":"array","items":"string"}},{"name":"m","type":{"type":"map","values":["null","double","M"]}}]})",
        R"({"type":"record","name":"N","fields":[{"name":"v","type":"int"},{"name":"next","type":["null","N"]}]})",
        R"({"type":"array","items":{"type":"array","items":"null"}})",
        R"(["null","int","string",{"type":"map","values":"long"}])",
        R"({"type":"record","name":"L","fields":[{"name":"d","type":{"type":"bytes","logicalType":"decimal","precision":20,"scale":3}},
            {"name":"t","type":{"type":"long","logicalType":"timestamp-micros"}},{"name":"u","type":{"type":"string","logicalType":"uuid"}}]})",
    };

    // The first writer's record as a type (its null field left to the
    // reader's skip): the typed walk, which follows the type's operations
    struct All {
        bool b = false;
        int32_t i = 0;
        int64_t l = 0;
        float f = 0;
        double d = 0;
        sgcl::vector<std::byte> y;
        string s;

        void describe(field_list& fl) {
            fl.add("b", b);
            fl.add("i", i);
            fl.add("l", l);
            fl.add("f", f);
            fl.add("d", d);
            fl.add("y", y);
            fl.add("s", s);
        }
    };

    // The third writer's record as a type: its next through a pointer
    struct N {
        int32_t v = 0;
        tracked_ptr<N> next;

        void describe(field_list& fl) {
            fl.add("v", v);
            fl.add("next", next);
        }
    };

    // The record U, read through the value forms
    const char* const Formed = R"({"type":"record","name":"U","fields":[{"name":"o","type":["null","int","string"]},{"name":"v","type":{"type":"array","items":"int"}},)"
                               R"({"name":"l","type":{"type":"array","items":"int"}},{"name":"m","type":{"type":"map","values":"int"}},{"name":"p","type":["null","int"]}]})";

    struct U {
        optional<int32_t> o;
        sgcl::vector<int32_t> v;
        std::list<int32_t> l;   // written from copies under the form
        sorted_map<string, int32_t> m;
        optional<int32_t> p;

        void describe(field_list& fl) {
            fl.add("o", o);
            fl.add("v", v);
            fl.add("l", l);
            fl.add("m", m);
            fl.add("p", p);
        }
    };

    constexpr int32_t Xor = 0x5a5a5a5a;
    constexpr int32_t Refused = 0x7fffffff;
    int32_t xor_get(const int32_t& v) {
        return v ^ Xor;
    }
    bool xor_set(int32_t& v, int32_t from) {
        if (from == Refused) {
            return false;
        }
        v = from ^ Xor;
        return true;
    }

    // made on each input, on the stack: a mapper holds a tracked word
    mapper<U> formed_mapper() {
        const mapper<int32_t> xf(xor_set, xor_get);
        return mapper<U>({
            {"o", &U::o, &U::o, xf},
            {"v", &U::v, &U::v, xf},
            {"l", &U::l, &U::l, xf},
            {"m", &U::m, &U::m, xf},
            {"p", &U::p, &U::p, xf},
        });
    }

    // The inputs that reached the forms' paths
    struct Reach {
        size_t inputs = 0;
        size_t read = 0;       // read through the forms, a value set by a setter
        size_t mismatch = 0;   // refused alike, type_mismatch (a string branch)
        size_t refused = 0;    // refused by the setter alone
    };
    Reach reach;

    void report() {
        std::fprintf(stderr, "avro_datum_fuzz: %zu inputs of U; read %zu, type_mismatch %zu, refused by the setter %zu\n", reach.inputs, reach.read, reach.mismatch,
                     reach.refused);
        if (reach.inputs >= 1000 && (reach.read == 0 || reach.mismatch == 0)) {
            __builtin_trap();
        }
    }

    bool holds(const U& u, int32_t x) {
        if ((u.o && *u.o == x) || (u.p && *u.p == x)) {
            return true;
        }
        for (int32_t e : u.v) {
            if (e == x) {
                return true;
            }
        }
        for (int32_t e : u.l) {
            if (e == x) {
                return true;
            }
        }
        for (const auto& e : u.m) {
            if (e.second == x) {
                return true;
            }
        }
        return false;
    }

    // The plain reading with the form applied
    bool xored_equal(const U& plain, const U& formed) {
        if (plain.o.has_value() != formed.o.has_value() || (plain.o && (*plain.o ^ Xor) != *formed.o)) {
            return false;
        }
        if (plain.p.has_value() != formed.p.has_value() || (plain.p && (*plain.p ^ Xor) != *formed.p)) {
            return false;
        }
        if (plain.v.size() != formed.v.size() || plain.l.size() != formed.l.size() || plain.m.size() != formed.m.size()) {
            return false;
        }
        for (size_t i = 0; i < plain.v.size(); ++i) {
            if ((plain.v[i] ^ Xor) != formed.v[i]) {
                return false;
            }
        }
        auto f = formed.l.begin();
        for (int32_t e : plain.l) {
            if ((e ^ Xor) != *f++) {
                return false;
            }
        }
        for (const auto& e : plain.m) {
            auto it = formed.m.find(e.first);
            if (it == formed.m.end() || (e.second ^ Xor) != it->second) {
                return false;
            }
        }
        return true;
    }

    void run_formed(const sgcl_fuzz::exact& bytes, const avro_options& o) {
        ++reach.inputs;
        const avro_schema s = avro_schema::parse(string(Formed)).value();
        const mapper<U> m = formed_mapper();
        auto plain = avro::decode<U>(bytes.bytes(), s, mapper<U>(), o);
        auto formed = avro::decode<U>(bytes.bytes(), s, m, o);
        if (!plain) {
            // refused alike, or by the setter first (a 0x7fffffff read before
            // the plain reading's refusal further on)
            if (formed || (formed.error().code() != plain.error().code() && formed.error().code() != errc::invalid_value)) {
                __builtin_trap();
            }
            if (plain.error().code() == errc::type_mismatch) {
                ++reach.mismatch;
            }
            return;
        }
        if (!formed) {
            if (formed.error().code() != errc::invalid_value || !holds(*plain, Refused)) {
                __builtin_trap();
            }
            ++reach.refused;
            return;
        }
        if (!xored_equal(*plain, *formed)) {
            __builtin_trap();
        }
        if (plain->o || plain->p || !plain->v.empty() || !plain->l.empty() || !plain->m.empty()) {
            ++reach.read;
        }
        // written through the forms: the plain reading's bytes
        const vector<byte> e = avro::encode(*plain, s);
        sgcl_fuzz::output(e.size());
        if (!(avro::encode(*formed, s, m) == e)) {
            __builtin_trap();
        }
    }

    // A json number and a value alike; NaN and the infinities, which JSON
    // has no number for, written otherwise by the json walk
    bool same_double(const json& j, double v, bool single = false) {
        auto d = exact_double(j);
        if (!d) {
            return !std::isfinite(v);
        }
        double a = single ? double(float(*d)) : *d;
        return a == v || (a != a && v != v);
    }

    // All's own schema (the first writer's fields but the null one)
    const char* const Readers0 = R"({"type":"record","name":"All","fields":[{"name":"b","type":"boolean"},{"name":"i","type":"int"},{"name":"l","type":"long"},)"
                                 R"({"name":"f","type":"float"},{"name":"d","type":"double"},{"name":"y","type":"bytes"},{"name":"s","type":"string"}]})";

    // A reader of each writer: types promoted, a field added with its default
    const char* const Readers[] = {
        R"({"type":"record","name":"All","fields":[{"name":"i","type":"double"},{"name":"l","type":"float"},{"name":"y","type":"string"},{"name":"s","type":"bytes"},
            {"name":"extra","type":["null","int"],"default":null}]})",
        R"({"type":"record","name":"M","fields":[{"name":"c","type":{"type":"enum","name":"C","symbols":["R","G"],"default":"R"}},{"name":"m","type":{"type":"map","values":["null","double","M"]}}]})",
        R"({"type":"record","name":"N","fields":[{"name":"v","type":"long"},{"name":"next","type":["null","N"]},{"name":"w","type":"string","default":"z"}]})",
        R"({"type":"array","items":{"type":"array","items":"null"}})",
        R"(["null","long","string",{"type":"map","values":"double"}])",
        R"({"type":"record","name":"L","fields":[{"name":"d","type":"bytes"},{"name":"t","type":"double"}]})",
    };
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1) {
        return 0;
    }
    static const bool reported = std::atexit(report) == 0;
    (void)reported;
    std::string_view rest(reinterpret_cast<const char*>(data) + 1, size - 1);
    if (data[0] & 1) {
        auto s = avro_schema::parse(string(rest));
        if (!s) {
            return 0;
        }
        auto again = avro_schema::parse(s->canonical());
        if (!again || again->canonical() != s->canonical() || again->fingerprint() != s->fingerprint()) {
            __builtin_trap();
        }
        // read as itself: a "no" is the spec's (a union's first branch of a
        // name may be another namespace's type) or the plan's budget
        (void)avro::can_read(*s, *s);
        auto e = avro::encode_json(json::object({}), *s);
        if (!e) {
            return 0;   // no record, a field without a default, or a default that does not encode
        }
        sgcl_fuzz::output(e->size());
        avro_options o;
        o.max_items = 1u << 16;
        o.max_bytes = 1u << 20;
        auto j = avro::decode_json(*e, *s, o);
        if (!j) {
            // a default nested past max_depth, or of items of no bytes past their budget
            if (j.error().code() != errc::limit_exceeded && j.error().code() != errc::depth_limit) {
                __builtin_trap();
            }
            return 0;
        }
        sgcl_fuzz::output(j->to_string().size() * 4);
        auto written = avro::encode_json(*j, *s);
        if (!written || !(*written == *e)) {
            __builtin_trap();
        }
        if (auto r = avro::decode_json(*e, *s, *s, o)) {
            sgcl_fuzz::output(r->to_string().size() * 4);
        }
        return 0;
    }
    size_t k = (data[0] >> 1) % (sizeof(Writers) / sizeof(Writers[0]));
    // parsed for each input: a schema is a handle, kept on the stack
    avro_schema writer = avro_schema::parse(string(Writers[k])).value();
    avro_schema reader = avro_schema::parse(string(Readers[k])).value();
    const sgcl_fuzz::exact bytes(rest);
    avro_options o;
    o.max_items = 1u << 16;
    o.max_bytes = 1u << 20;
    if (k == 4 && (data[0] & 0x80)) {
        run_formed(bytes, o);
    }
    auto j = avro::decode_json(bytes.bytes(), writer, o);
    if (k == 0) {
        // the typed walk reads what the json walk reads, to the same values
        auto t = avro::decode<All>(bytes.bytes(), writer, mapper<All>(), o);
        if (t.has_value() != j.has_value()) {
            __builtin_trap();
        }
        if (t) {
            const json& v = *j;
            if (exact_bool(v["b"]) != optional<bool>(t->b) || exact_int(v["i"]) != optional<int64_t>(t->i) || exact_int(v["l"]) != optional<int64_t>(t->l) ||
                exact_string(v["s"]) != optional<string>(t->s) || !same_double(v["d"], t->d) || !same_double(v["f"], double(t->f), true)) {
                __builtin_trap();
            }
            // and written again by the type, read again to the same
            auto again = avro::decode<All>(avro::encode(*t, avro_schema::parse(string(Readers0)).value()), avro_schema::parse(string(Readers0)).value(), mapper<All>(), o);
            if (!again || again->s != t->s || again->y != t->y || again->l != t->l) {
                __builtin_trap();
            }
        }
    }
    if (!j) {
        return 0;
    }
    sgcl_fuzz::output(j->to_string().size() * 4);
    auto e = avro::encode_json(*j, writer);
    if (!e) {
        __builtin_trap();
    }
    sgcl_fuzz::output(e->size());
    if (k == 2) {
        // the typed walk writes what the json walk writes; it reads 128
        // levels at most, the json walk max_depth's
        auto t = avro::decode<N>(bytes.bytes(), writer, mapper<N>(), o);
        if (!t) {
            if (t.error().code() != errc::depth_limit) {
                __builtin_trap();
            }
        } else if (!(avro::encode(*t, writer) == *e)) {
            __builtin_trap();
        }
    }
    auto back = avro::decode_json(*e, writer, o);
    if (!back) {
        // items of no bytes are held to 1024 and 16 a byte of the data: the
        // datum written again in one block takes fewer bytes than the input's
        // blocks did, and may pass its own budget
        if (back.error().code() != errc::limit_exceeded) {
            __builtin_trap();
        }
        return 0;
    }
    sgcl_fuzz::output(back->to_string().size() * 4);
    if (!(*back == *j)) {
        __builtin_trap();
    }
    if (!avro::can_read(reader, writer)) {
        __builtin_trap();
    }
    auto resolved = avro::decode_json(bytes.bytes(), writer, reader, o);
    if (!resolved) {
        // reading as the reader refuses only what the reader cannot hold: a string
        // from bytes that are not UTF-8 (the "y" field of All, "d" of L promoted)
        if (resolved.error().code() != errc::invalid_utf8) {
            __builtin_trap();
        }
    } else {
        sgcl_fuzz::output(resolved->to_string().size() * 4);
    }
    return 0;
}
