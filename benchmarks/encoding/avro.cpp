//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// encoding::avro, the typed walks. Go's standard library has no Avro; the
// reference on this machine is fastavro (Python, its writer and reader
// compiled), measured by a scratch program over the same records and
// schema, not kept in the tree.
//   avro sgcl [op=encode] [records=1000] [count] [shape=flat]
//
//   encode   avro::encode of each record, one datum each
//   decode   avro::decode of each record's bytes into a record made each time
//   json_encode, json_decode
//            the same datums through the json walk (avro::encode_json of each
//            record's json, avro::decode_json of its bytes): no typed walk, the
//            control of an A/B of the typed walks
//
// Shapes:
//   flat    record Flat { long id; string name; double score; boolean active; int n; }
//           record i: id i, name "Record number i", score i * 0.5, active i % 2, n -i
//   mixed   record Mixed { long id; string name; array<int> counts;
//           map<long> attrs; Address address; long tail; },
//           record Address { string street; string city; int zip; }:
//           counts 0..9 times i, attrs {"a": i, "b": -i, "c": 2i}, address
//           ("Street {i}", "City {i % 50}", 10000 + i), tail i * 7
//   batch   the mixed records as one datum: record Batch { array<Mixed> records; }
//   chain   record Link { long id; string name; union { null, Link } next; }:
//           each record a chain of 8 links through tracked_ptr (link k of
//           record i: id k, name "Link {k} of {i}"), what a pointer leads to
//           held while it is written (DESIGN 1521)
//   places  record Places { long id; map<Address> places; }: places
//           {"home", "post", "work"} of record i, each the mixed shape's
//           address of i, i + 1, i + 2 (a sorted_map of records: values that
//           may run the program's code, its entries held, DESIGN 1558)
//   enums   record Marked { long id; int tone; int mark; long serial; }, tone
//           an enum of a signed 32-bit type (i % 5 - 2), mark one of an
//           unsigned 8-bit type (i % 200), serial one of an unsigned 64-bit
//           type (i * 1000003 % 2^31, within the int every enum's schema
//           was before DESIGN 1565's round 4: the control of an enum's
//           writing and reading)
// Prints nanoseconds per record and megabytes of its encoding per second.
//
//   avro sgcl ownwrite [bytes=16] [count=100000] [rounds=3]
//
// encode of record Rec { long v; Inner in; }, record Inner { long a; bytes
// blob; } with blob a library vector<byte> (lib) or a contiguous byte type
// of the program's own (own); of record ORec { long v; union { null, bytes }
// blob; }, blob the optional's own value, either type (libopt, ownopt); and
// of record PRec { long v; PInner in; }, record PInner { long a; long c; }
// (plain, no bytes: the control); blob `bytes` bytes. Cases round-robin in
// one loop; prints nanoseconds per record of each (DESIGN 1515, round 5).
//
//   avro sgcl ownbytes [bytes=16] [count=100000] [rounds=3]
//
// decode of record Rec { long v; Inner in; }, record Inner { long a;
// bytes blob; }, blob `bytes` bytes, into four types: `in` a record by value
// (root) or, with the schema's `in` a union { null, Inner }, an optional's
// value (opt); blob a library vector<byte> (lib) or a contiguous byte type of
// the program's own with resize (own). Cases round-robin in one loop; prints
// nanoseconds per decode as lib_ns, own_ns, libopt_ns, ownopt_ns (DESIGN
// 1515, round 4: a program's own byte type with no optional above it set at
// once, below one a byte at a time). No reference: fastavro has no program's
// own byte type.
//
//   avro sgcl forms [elements=16] [count=100000] [rounds=3]
//
// record Nums { int n; array<int> v; } (n 7, v 0..elements-1 times 3, a
// library vector), encoded and decoded through no view (plain) and through
// a mapper whose entries' value forms give ten times the number and take a
// tenth back (form; the bytes those of the plain record of the tenfold
// numbers: through=1): encode (enc_), decode (dec_). Cases round-robin in one
// loop; prints nanoseconds per record of each (package 1565: avro through
// the value form in force). No reference: fastavro has no value form.
//
//   avro sgcl formkinds [elements=16] [count=100000] [rounds=3]
//
// encode of a record of one field v, record { array<int> v; } (list: a
// std::list) or record { map<int> v; } (lib: a library sorted_map; std: a
// std::map); element i the number 3i, key "k" and i in four digits; through
// no view (plain) and through a mapper whose entry's value form gives ten
// times the number (form; the bytes checked to be those of the tenfold
// numbers): the walks that elements running the program's code take (a std
// list from copies, a library map held, a std map by its keys; package
// 1565, round 1). Cases round-robin in one loop; prints nanoseconds per
// record as list_plain_ns, list_form_ns, lib_plain_ns, lib_form_ns,
// std_plain_ns, std_form_ns. No reference: fastavro has no value form.
//
//   avro sgcl ownseq [elements=16] [count=100000] [rounds=3]
//
// encode of record Seq { array<long> xs; } and of record RSeq { array<Item>
// rs; }, record Item { long n; }, the array a library vector (lib), a
// std::vector (std, numbers alone: a std container of records is refused)
// or a range of the program's own over pointers (own), numbers (seq_) and
// records (rec_); element i the number 3i: a program's own
// range taken by core's checked iteration, its begin() and its end() each
// followed by the walk's test (DESIGN 1624), the library's and std's by
// their own. Cases round-robin in one loop; prints nanoseconds per record as
// seq_lib_ns, seq_std_ns, seq_own_ns, rec_lib_ns, rec_own_ns.
// No reference: fastavro has no container type of the program's own.
//
//   avro sgcl ownmap [entries=16] [count=100000] [rounds=3]
//
// encode of record MSeq { map<long> xs; }, the map a library sorted_map
// (lib), a std::map (std) or a map of the program's own over a sorted
// std::vector, its iterators pointers (own) or of its own (step); entry i
// the number 3i under "k" and i in seven digits: a program's own map taken
// by core's checked walk, its begin() and its end() each followed by the
// walk's test (DESIGN 1650), its iterator's steps by none (DESIGN 1651). Cases round-robin in one
// loop; prints nanoseconds per record as lib_ns, std_ns, own_ns, step_ns.
// No reference: fastavro has no container type of the program's own.
#include <benchmarks/common.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/avro.h>
#include <sgcl/encoding/json.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <list>
#include <map>
#include <string>
#include <vector>

using namespace sgcl;
using namespace sgcl::encoding;

namespace {
    volatile size_t sink = 0;

    struct Flat {
        int64_t id = 0;
        string name;
        double score = 0;
        bool active = false;
        int32_t n = 0;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("name", name);
            f.add("score", score);
            f.add("active", active);
            f.add("n", n);
        }
    };

    enum class Tone : int32_t {};
    enum class Mark : uint8_t {};
    enum class Serial : uint64_t {};

    struct Marked {
        int64_t id = 0;
        Tone tone{};
        Mark mark{};
        Serial serial{};

        void describe(field_list& f) {
            f.add("id", id);
            f.add("tone", tone);
            f.add("mark", mark);
            f.add("serial", serial);
        }
    };

    Marked marked(int i) {
        Marked m;
        m.id = i;
        m.tone = Tone(i % 5 - 2);
        m.mark = Mark(uint8_t(i % 200));
        m.serial = Serial((uint64_t(i) * 1000003u) % (uint64_t(1) << 31));
        return m;
    }

    struct Address {
        string street;
        string city;
        int32_t zip = 0;

        void describe(field_list& f) {
            f.add("street", street);
            f.add("city", city);
            f.add("zip", zip);
        }
    };

    struct Mixed {
        int64_t id = 0;
        string name;
        vector<int32_t> counts;
        sorted_map<string, int64_t> attrs;   // in key order: a record read back writes the same bytes
        Address address;
        int64_t tail = 0;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("name", name);
            f.add("counts", counts);
            f.add("attrs", attrs);
            f.add("address", address);
            f.add("tail", tail);
        }
    };

    struct Places {
        int64_t id = 0;
        sorted_map<string, Address> places;   // records as values: the map's entries held while it is written

        void describe(field_list& f) {
            f.add("id", id);
            f.add("places", places);
        }
    };

    struct Link {
        int64_t id = 0;
        string name;
        tracked_ptr<Link> next;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("name", name);
            f.add("next", next);
        }
    };

    Link chain(int i) {
        tracked_ptr<Link> next;
        for (int k = 8; k-- > 1;) {
            tracked_ptr<Link> l = make_tracked<Link>();
            l->id = k;
            l->name = string("Link " + std::to_string(k) + " of " + std::to_string(i));
            l->next = next;
            next = l;
        }
        Link top;
        top.name = string("Link 0 of " + std::to_string(i));
        top.next = next;
        return top;
    }

    struct Batch {
        vector<Mixed> records;

        void describe(field_list& f) {
            f.add("records", records);
        }
    };

    Flat flat(int i) {
        Flat r;
        r.id = i;
        r.name = string("Record number " + std::to_string(i));
        r.score = i * 0.5;
        r.active = i % 2;
        r.n = -i;
        return r;
    }

    Mixed mixed(int i) {
        Mixed r;
        r.id = i;
        r.name = string("Record number " + std::to_string(i));
        for (int k = 0; k < 10; ++k) {
            r.counts.push_back(k * i);
        }
        r.attrs.insert_or_assign(string("a"), int64_t(i));
        r.attrs.insert_or_assign(string("b"), -int64_t(i));
        r.attrs.insert_or_assign(string("c"), 2 * int64_t(i));
        r.address.street = string("Street " + std::to_string(i));
        r.address.city = string("City " + std::to_string(i % 50));
        r.address.zip = 10000 + i;
        r.tail = int64_t(i) * 7;
        return r;
    }

    Places places(int i) {
        Places r;
        r.id = i;
        const std::string names[] = {"home", "post", "work"};
        for (int k = 0; k < 3; ++k) {
            Address a;
            a.street = string("Street " + std::to_string(i + k));
            a.city = string("City " + std::to_string((i + k) % 50));
            a.zip = 10000 + i + k;
            r.places.insert_or_assign(string(names[k]), a);
        }
        return r;
    }

    template<class F>
    double timed(long count, F&& f) {
        for (long i = 0; i < std::min(count, 3L); ++i) {
            f();
        }
        auto t0 = bench::Clock::now();
        for (long i = 0; i < count; ++i) {
            f();
        }
        return bench::seconds_since(t0) / double(count) * 1e9;
    }

    // Each record a datum: ns a record over `count` passes of all of them
    template<class R>
    double run_each(const char* op, const vector<R>& recs, long& count, size_t& bytes) {
        const avro_schema s = avro_schema::of<R>({}, "R");
        vector<vector<byte>> wire;
        bytes = 0;
        for (const R& r : recs) {
            wire.push_back(avro::encode(r, s));
            bytes += wire.back().size();
        }
        // the records read back whole, each to its own bytes
        for (size_t i = 0; i < recs.size(); ++i) {
            auto back = avro::decode<R>(wire[i], s);
            if (!back || avro::encode(*back, s) != wire[i]) {
                std::fprintf(stderr, "avro: record %zu does not read back\n", i);
                std::exit(1);
            }
        }
        if (!count) {
            count = long(200'000'000 / (bytes ? bytes : 1)) + 1;
        }
        double ns;
        if (!std::strncmp(op, "json_", 5)) {
            vector<json> docs;
            for (const vector<byte>& w : wire) {
                auto j = avro::decode_json(w, s);
                if (!j) {
                    std::fprintf(stderr, "avro: a datum does not read as a json\n");
                    std::exit(1);
                }
                auto again = avro::encode_json(*j, s);
                if (!again || *again != w) {
                    std::fprintf(stderr, "avro: a json does not write back\n");
                    std::exit(1);
                }
                docs.push_back(*j);
            }
            if (!std::strcmp(op, "json_encode")) {
                ns = timed(count, [&] {
                    for (const json& d : docs) {
                        sink += avro::encode_json(d, s)->size();
                    }
                });
            } else {
                ns = timed(count, [&] {
                    for (const vector<byte>& w : wire) {
                        sink += avro::decode_json(w, s).has_value();
                    }
                });
            }
        } else if (!std::strcmp(op, "encode")) {
            ns = timed(count, [&] {
                for (const R& r : recs) {
                    sink += avro::encode(r, s).size();
                }
            });
        } else {
            ns = timed(count, [&] {
                for (const vector<byte>& w : wire) {
                    sink += avro::decode<R>(w, s).has_value();
                }
            });
        }
        return ns / double(recs.size());
    }

    double run_batch(const char* op, const Batch& b, long& count, size_t& bytes) {
        const avro_schema s = avro_schema::of<Batch>({}, "Batch");
        const vector<byte> wire = avro::encode(b, s);
        bytes = wire.size();
        auto back = avro::decode<Batch>(wire, s);
        if (!back || back->records.size() != b.records.size() || avro::encode(*back, s) != wire) {
            std::fprintf(stderr, "avro: the batch does not read back\n");
            std::exit(1);
        }
        if (!count) {
            count = long(200'000'000 / (bytes ? bytes : 1)) + 1;
        }
        double ns;
        if (!std::strcmp(op, "encode")) {
            ns = timed(count, [&] { sink += avro::encode(b, s).size(); });
        } else {
            ns = timed(count, [&] { sink += avro::decode<Batch>(wire, s).has_value(); });
        }
        return ns / double(b.records.size());
    }
}

namespace {
    // A contiguous byte type of the program's own with resize: its bytes in
    // a std::vector (DESIGN 1515, round 4)
    struct OwnBytes {
        using value_type = std::byte;
        using iterator = std::byte*;
        using const_iterator = const std::byte*;

        std::vector<std::byte> v;

        std::byte* begin() {
            return v.data();
        }
        std::byte* end() {
            return v.data() + v.size();
        }
        const std::byte* begin() const {
            return v.data();
        }
        const std::byte* end() const {
            return v.data() + v.size();
        }
        std::byte* data() {
            return v.data();
        }
        const std::byte* data() const {
            return v.data();
        }
        size_t size() const {
            return v.size();
        }
        void resize(size_t n) {
            v.resize(n);
        }
        void push_back(std::byte b) {
            v.push_back(b);
        }
        void clear() {
            v.clear();
        }
    };

    template<class B>
    struct BlobInner {
        int64_t a = 0;
        B blob;

        void describe(field_list& f) {
            f.add("a", a);
            f.add("blob", blob);
        }
    };

    // in: a record by value (In = BlobInner<B>) or an optional's value
    template<class In>
    struct BlobRec {
        int64_t v = 0;
        In in;

        void describe(field_list& f) {
            f.add("v", v);
            f.add("in", in);
        }
    };

    template<class B>
    const BlobInner<B>& inner_of(const BlobRec<BlobInner<B>>& r) {
        return r.in;
    }

    template<class B>
    const BlobInner<B>& inner_of(const BlobRec<optional<BlobInner<B>>>& r) {
        return *r.in;
    }

    template<class R>
    double blob_decode(const vector<byte>& w, const avro_schema& s, long count) {
        auto t0 = bench::Clock::now();
        for (long i = 0; i < count; ++i) {
            auto r = avro::decode<R>(w.as_span(), s);
            sink += r ? inner_of(*r).blob.size() : 0;
        }
        return bench::seconds_since(t0) / double(count) * 1e9;
    }

    int own_bytes_case(int argc, char** argv) {
        using Lib = BlobRec<BlobInner<vector<byte>>>;
        using Own = BlobRec<BlobInner<OwnBytes>>;
        using LibOpt = BlobRec<optional<BlobInner<vector<byte>>>>;
        using OwnOpt = BlobRec<optional<BlobInner<OwnBytes>>>;
        const long n = argc > 3 ? std::atol(argv[3]) : 16;
        const long count = argc > 4 ? std::atol(argv[4]) : 100000;
        const int rounds = argc > 5 ? std::atoi(argv[5]) : 3;
        if (n < 0 || count < 1 || rounds < 1) {
            std::fprintf(stderr, "avro: ownbytes from 0 bytes, a count and rounds from 1\n");
            return 2;
        }
        auto root = avro_schema::parse(string(R"({"type":"record","name":"Rec","fields":[{"name":"v","type":"long"},{"name":"in","type":)"
                                              R"({"type":"record","name":"Inner","fields":[{"name":"a","type":"long"},{"name":"blob","type":"bytes"}]}}]})"));
        auto opt = avro_schema::parse(string(R"({"type":"record","name":"Rec","fields":[{"name":"v","type":"long"},{"name":"in","type":["null",)"
                                             R"({"type":"record","name":"Inner","fields":[{"name":"a","type":"long"},{"name":"blob","type":"bytes"}]}]}]})"));
        if (!root || !opt) {
            std::fprintf(stderr, "avro: the ownbytes schemas do not parse\n");
            return 1;
        }
        Lib l;
        l.v = 3;
        l.in.a = 5;
        LibOpt lo;
        lo.v = 3;
        lo.in.emplace();
        lo.in->a = 5;
        for (long i = 0; i < n; ++i) {
            l.in.blob.push_back(std::byte(i * 31 + 7));
            lo.in->blob.push_back(std::byte(i * 31 + 7));
        }
        const vector<byte> w = avro::encode(l, *root);
        const vector<byte> wo = avro::encode(lo, *opt);
        // each type reads the blob back whole
        auto own = avro::decode<Own>(w.as_span(), *root);
        auto own_opt = avro::decode<OwnOpt>(wo.as_span(), *opt);
        if (!own || !own_opt || own->in.blob.size() != size_t(n) || !own_opt->in || own_opt->in->blob.size() != size_t(n)) {
            std::fprintf(stderr, "avro: the program's own type does not read back\n");
            return 1;
        }
        double ns[4] = {};
        for (int r = -1; r < rounds; ++r) {   // round -1 the warm-up, discarded
            const long c = r < 0 ? count / 10 + 1 : count;
            const double t[4] = {blob_decode<Lib>(w, *root, c), blob_decode<Own>(w, *root, c), blob_decode<LibOpt>(wo, *opt, c), blob_decode<OwnOpt>(wo, *opt, c)};
            for (int k = 0; k < 4 && r >= 0; ++k) {
                ns[k] += t[k];
            }
        }
        std::printf("sgcl op=ownbytes bytes=%ld count=%ld lib_ns=%.1f own_ns=%.1f libopt_ns=%.1f ownopt_ns=%.1f\n", n, count, ns[0] / rounds, ns[1] / rounds,
                    ns[2] / rounds, ns[3] / rounds);
        return 0;
    }
}

namespace {
    // The bytes as an optional's own value: record ORec { long v; union {
    // null, bytes } blob; }
    template<class B>
    struct OptBlob {
        int64_t v = 0;
        optional<B> blob;

        void describe(field_list& f) {
            f.add("v", v);
            f.add("blob", blob);
        }
    };

    // The control without bytes: record PRec { long v; PInner in; }, record
    // PInner { long a; long c; }
    struct PlainInner {
        int64_t a = 0;
        int64_t c = 0;

        void describe(field_list& f) {
            f.add("a", a);
            f.add("c", c);
        }
    };

    template<class R>
    double blob_write(const R& r, const avro_schema& s, long count) {
        auto t0 = bench::Clock::now();
        for (long i = 0; i < count; ++i) {
            sink += avro::encode(r, s).size();
        }
        return bench::seconds_since(t0) / double(count) * 1e9;
    }

    template<class B>
    void fill_blob(B& b, size_t n) {
        for (size_t i = 0; i < n; ++i) {
            b.push_back(std::byte(i * 31 + 7));
        }
    }

    int own_write_case(int argc, char** argv) {
        const long n = argc > 3 ? std::atol(argv[3]) : 16;
        const long count = argc > 4 ? std::atol(argv[4]) : 100000;
        const int rounds = argc > 5 ? std::atoi(argv[5]) : 3;
        if (n < 0 || count < 1 || rounds < 1) {
            std::fprintf(stderr, "avro: ownwrite from 0 bytes, a count and rounds from 1\n");
            return 2;
        }
        auto root = avro_schema::parse(string(R"({"type":"record","name":"Rec","fields":[{"name":"v","type":"long"},{"name":"in","type":)"
                                              R"({"type":"record","name":"Inner","fields":[{"name":"a","type":"long"},{"name":"blob","type":"bytes"}]}}]})"));
        auto opt = avro_schema::parse(string(R"({"type":"record","name":"ORec","fields":[{"name":"v","type":"long"},{"name":"blob","type":["null","bytes"]}]})"));
        auto plain_s = avro_schema::parse(string(R"({"type":"record","name":"PRec","fields":[{"name":"v","type":"long"},{"name":"in","type":)"
                                                 R"({"type":"record","name":"PInner","fields":[{"name":"a","type":"long"},{"name":"c","type":"long"}]}}]})"));
        if (!root || !opt || !plain_s) {
            std::fprintf(stderr, "avro: the ownwrite schemas do not parse\n");
            return 1;
        }
        BlobRec<BlobInner<vector<byte>>> lib;
        BlobRec<BlobInner<OwnBytes>> own;
        OptBlob<vector<byte>> libopt;
        OptBlob<OwnBytes> ownopt;
        BlobRec<PlainInner> plain;
        lib.v = own.v = libopt.v = ownopt.v = plain.v = 3;
        lib.in.a = own.in.a = plain.in.a = 5;
        plain.in.c = 1234567;
        fill_blob(lib.in.blob, size_t(n));
        fill_blob(own.in.blob, size_t(n));
        fill_blob(libopt.blob.emplace(), size_t(n));
        fill_blob(ownopt.blob.emplace(), size_t(n));
        // each pair writes the same bytes
        if (avro::encode(lib, *root) != avro::encode(own, *root) || avro::encode(libopt, *opt) != avro::encode(ownopt, *opt) ||
            avro::encode(own, *root).size() < size_t(n) || avro::encode(ownopt, *opt).size() < size_t(n)) {
            std::fprintf(stderr, "avro: the program's own type writes otherwise than the library's\n");
            return 1;
        }
        double ns[5] = {};
        for (int r = -1; r < rounds; ++r) {   // round -1 the warm-up, discarded
            const long c = r < 0 ? count / 10 + 1 : count;
            const double t[5] = {blob_write(lib, *root, c), blob_write(own, *root, c), blob_write(libopt, *opt, c), blob_write(ownopt, *opt, c),
                                 blob_write(plain, *plain_s, c)};
            for (int k = 0; k < 5 && r >= 0; ++k) {
                ns[k] += t[k];
            }
        }
        std::printf("sgcl op=ownwrite bytes=%ld count=%ld lib_ns=%.1f own_ns=%.1f libopt_ns=%.1f ownopt_ns=%.1f plain_ns=%.1f\n", n, count, ns[0] / rounds,
                    ns[1] / rounds, ns[2] / rounds, ns[3] / rounds, ns[4] / rounds);
        return 0;
    }
}

namespace {
    // record Nums { int n; array<int> v; }
    struct Nums {
        int32_t n = 0;
        vector<int32_t> v;

        void describe(field_list& f) {
            f.add("n", n);
            f.add("v", v);
        }
    };

    int32_t tenfold(const int32_t& x) {
        return x * 10;
    }

    void untenfold(int32_t& t, int32_t x) {
        t = x / 10;
    }

    mapper<Nums> nums_form() {
        const mapper<int32_t> ten(untenfold, tenfold);
        return mapper<Nums>({{"n", &Nums::n, &Nums::n, ten}, {"v", &Nums::v, &Nums::v, ten}});
    }

    Nums nums(long elements, int scale) {
        Nums m;
        m.n = 7 * scale;
        for (long i = 0; i < elements; ++i) {
            m.v.push_back(int32_t(i * 3 * scale));
        }
        return m;
    }

    template<class F>
    double each_ns(long count, F&& f) {
        auto t0 = bench::Clock::now();
        for (long i = 0; i < count; ++i) {
            f();
        }
        return bench::seconds_since(t0) / double(count) * 1e9;
    }

    int forms_case(int argc, char** argv) {
        const long n = argc > 3 ? std::atol(argv[3]) : 16;
        const long count = argc > 4 ? std::atol(argv[4]) : 100000;
        const int rounds = argc > 5 ? std::atoi(argv[5]) : 3;
        if (n < 0 || count < 1 || rounds < 1) {
            std::fprintf(stderr, "avro: forms from 0 elements, a count and rounds from 1\n");
            return 2;
        }
        const Nums m = nums(n, 1);
        const mapper<Nums> form = nums_form();
        const avro_schema s = avro_schema::of<Nums>();
        if (s.to_string() != avro_schema::of<Nums>(form).to_string()) {
            std::fprintf(stderr, "avro: the form changes the schema\n");
            return 1;
        }
        const vector<byte> data = avro::encode(m, s);
        const vector<byte> form_data = avro::encode(m, s, form);
        // whether encode and decode go through the form (printed: a build
        // before package 1565 measured beside one after it goes past it)
        auto back = avro::decode(avro::encode(nums(n, 10), s).as_span(), s, form);
        const bool through = form_data == avro::encode(nums(n, 10), s) && back && avro::encode(*back, s) == data;
        double ns[4] = {};
        for (int r = -1; r < rounds; ++r) {   // round -1 the warm-up, discarded
            const long c = r < 0 ? count / 10 + 1 : count;
            const double t[4] = {
                each_ns(c, [&] { sink += avro::encode(m, s).size(); }),
                each_ns(c, [&] { sink += avro::encode(m, s, form).size(); }),
                each_ns(c, [&] { sink += avro::decode<Nums>(data.as_span(), s).has_value(); }),
                each_ns(c, [&] { sink += avro::decode(form_data.as_span(), s, form).has_value(); }),
            };
            for (int k = 0; k < 4 && r >= 0; ++k) {
                ns[k] += t[k];
            }
        }
        std::printf("sgcl op=forms elements=%ld count=%ld through=%d enc_plain_ns=%.1f enc_form_ns=%.1f dec_plain_ns=%.1f dec_form_ns=%.1f\n", n, count,
                    int(through), ns[0] / rounds, ns[1] / rounds, ns[2] / rounds, ns[3] / rounds);
        return 0;
    }

    // One container of a kind, its value form over its numbers
    struct ListK {
        std::list<int32_t> v;

        void describe(field_list& f) {
            f.add("v", v);
        }

        void put(const char*, int32_t x) {
            v.push_back(x);
        }
    };

    struct LibK {
        sorted_map<string, int32_t> v;

        void describe(field_list& f) {
            f.add("v", v);
        }

        void put(const char* key, int32_t x) {
            v.insert_or_assign(string(key), x);
        }
    };

    struct StdK {
        std::map<std::string, int32_t> v;

        void describe(field_list& f) {
            f.add("v", v);
        }

        void put(const char* key, int32_t x) {
            v.emplace(key, x);
        }
    };

    // The kind's record, the record of its tenfold numbers (what the form
    // writes) and its form; false where the form's bytes are not those
    template<class K>
    struct KindCase {
        K k;
        K k10;
        mapper<K> form = mapper<K>({{"v", &K::v, &K::v, mapper<int32_t>(untenfold, tenfold)}});
        avro_schema s = avro_schema::of<K>();

        bool make(long n) {
            for (long i = 0; i < n; ++i) {
                char key[8];
                std::snprintf(key, sizeof key, "k%04ld", i);
                k.put(key, int32_t(i * 3));
                k10.put(key, int32_t(i * 30));
            }
            return avro::encode(k, s, form) == avro::encode(k10, s);
        }
    };

    int form_kinds_case(int argc, char** argv) {
        const long n = argc > 3 ? std::atol(argv[3]) : 16;
        const long count = argc > 4 ? std::atol(argv[4]) : 100000;
        const int rounds = argc > 5 ? std::atoi(argv[5]) : 3;
        if (n < 0 || n > 9999 || count < 1 || rounds < 1) {
            std::fprintf(stderr, "avro: formkinds from 0 to 9999 elements, a count and rounds from 1\n");
            return 2;
        }
        KindCase<ListK> list;
        KindCase<LibK> lib;
        KindCase<StdK> std_map;
        if (!list.make(n) || !lib.make(n) || !std_map.make(n)) {
            std::fprintf(stderr, "avro: the forms' bytes are not the tenfold numbers'\n");
            return 1;
        }
        double ns[6] = {};
        for (int r = -1; r < rounds; ++r) {   // round -1 the warm-up, discarded
            const long c = r < 0 ? count / 10 + 1 : count;
            const double t[6] = {
                each_ns(c, [&] { sink += avro::encode(list.k, list.s).size(); }),
                each_ns(c, [&] { sink += avro::encode(list.k, list.s, list.form).size(); }),
                each_ns(c, [&] { sink += avro::encode(lib.k, lib.s).size(); }),
                each_ns(c, [&] { sink += avro::encode(lib.k, lib.s, lib.form).size(); }),
                each_ns(c, [&] { sink += avro::encode(std_map.k, std_map.s).size(); }),
                each_ns(c, [&] { sink += avro::encode(std_map.k, std_map.s, std_map.form).size(); }),
            };
            for (int j = 0; j < 6 && r >= 0; ++j) {
                ns[j] += t[j];
            }
        }
        std::printf("sgcl op=formkinds elements=%ld count=%ld list_plain_ns=%.1f list_form_ns=%.1f lib_plain_ns=%.1f lib_form_ns=%.1f std_plain_ns=%.1f "
                    "std_form_ns=%.1f\n",
                    n, count, ns[0] / rounds, ns[1] / rounds, ns[2] / rounds, ns[3] / rounds, ns[4] / rounds, ns[5] / rounds);
        return 0;
    }
}

namespace {
    // A range of the program's own over a std::vector: its begin(), end()
    // and size() are the program's code (DESIGN 1624)
    template<class T>
    struct OwnRange {
        using value_type = T;
        std::vector<T> v;

        const T* begin() const {
            return v.data();
        }
        const T* end() const {
            return v.data() + v.size();
        }
        size_t size() const {
            return v.size();
        }
        void push_back(const T& x) {
            v.push_back(x);
        }
        void clear() {
            v.clear();
        }
    };

    struct Item {
        int64_t n = 0;

        void describe(field_list& f) {
            f.add("n", n);
        }
    };

    template<class C>
    struct SeqOf {
        C xs;

        void describe(field_list& f) {
            f.add("xs", xs);
        }
    };

    template<class C>
    struct RecsOf {
        C rs;

        void describe(field_list& f) {
            f.add("rs", rs);
        }
    };

    // A map of the program's own over a sorted std::vector of entries: its
    // begin(), end(), size() and find are the program's code; its iterators
    // pointers, or (OwnSteps) an iterator of its own, whose steps no test
    // follows (DESIGN 1651)
    template<bool OwnSteps>
    struct OwnEntries {
        using key_type = std::string;
        using mapped_type = int64_t;
        using value_type = std::pair<std::string, int64_t>;

        struct iterator {
            using value_type = std::pair<std::string, int64_t>;
            using difference_type = std::ptrdiff_t;
            using iterator_category = std::forward_iterator_tag;

            const value_type* p = nullptr;

            const value_type& operator*() const {
                return *p;
            }
            const value_type* operator->() const {
                return p;
            }
            iterator& operator++() {
                ++p;
                return *this;
            }
            iterator operator++(int) {
                iterator t = *this;
                ++p;
                return t;
            }
            friend bool operator==(const iterator& a, const iterator& b) noexcept {
                return a.p == b.p;
            }
        };
        using const_iterator = std::conditional_t<OwnSteps, iterator, const value_type*>;

        std::vector<value_type> v;

        const_iterator begin() const {
            return const_iterator{v.data()};
        }
        const_iterator end() const {
            return const_iterator{v.data() + v.size()};
        }
        size_t size() const {
            return v.size();
        }
        const_iterator find(const std::string& k) const {
            size_t lo = 0, hi = v.size();
            while (lo < hi) {
                const size_t mid = (lo + hi) / 2;
                if (v[mid].first < k) {
                    lo = mid + 1;
                } else {
                    hi = mid;
                }
            }
            return lo < v.size() && v[lo].first == k ? const_iterator{v.data() + lo} : end();
        }
        int64_t& operator[](const std::string& k) {
            for (auto& e : v) {
                if (e.first == k) {
                    return e.second;
                }
            }
            v.emplace_back(k, 0);
            return v.back().second;
        }
        void clear() {
            v.clear();
        }
    };

    int own_map_case(int argc, char** argv) {
        const long n = argc > 3 ? std::atol(argv[3]) : 16;
        const long count = argc > 4 ? std::atol(argv[4]) : 100000;
        const int rounds = argc > 5 ? std::atoi(argv[5]) : 3;
        if (n < 0 || count < 1 || rounds < 1) {
            std::fprintf(stderr, "avro: ownmap from 0 entries, a count and rounds from 1\n");
            return 2;
        }
        auto s = avro_schema::parse(string(R"({"type":"record","name":"MSeq","fields":[{"name":"xs","type":{"type":"map","values":"long"}}]})"));
        if (!s) {
            std::fprintf(stderr, "avro: the ownmap schema does not parse\n");
            return 1;
        }
        SeqOf<sorted_map<string, int64_t>> lib;
        SeqOf<std::map<std::string, int64_t>> std_map;
        SeqOf<OwnEntries<false>> own;
        SeqOf<OwnEntries<true>> step;
        for (long i = 0; i < n; ++i) {
            char key[24];
            std::snprintf(key, sizeof key, "k%07ld", i);
            lib.xs.emplace(key, 3 * i);
            std_map.xs.emplace(key, 3 * i);
            own.xs.v.emplace_back(key, 3 * i);
            step.xs.v.emplace_back(key, 3 * i);
        }
        // each kind writes the same bytes
        if (avro::encode(lib, *s) != avro::encode(std_map, *s) || avro::encode(lib, *s) != avro::encode(own, *s) || avro::encode(lib, *s) != avro::encode(step, *s)) {
            std::fprintf(stderr, "avro: the program's own map writes otherwise than the library's\n");
            return 1;
        }
        double ns[4] = {};
        for (int r = -1; r < rounds; ++r) {   // round -1 the warm-up, discarded
            const long c = r < 0 ? count / 10 + 1 : count;
            const double t[4] = {
                each_ns(c, [&] { sink += avro::encode(lib, *s).size(); }),
                each_ns(c, [&] { sink += avro::encode(std_map, *s).size(); }),
                each_ns(c, [&] { sink += avro::encode(own, *s).size(); }),
                each_ns(c, [&] { sink += avro::encode(step, *s).size(); }),
            };
            for (int j = 0; j < 4 && r >= 0; ++j) {
                ns[j] += t[j];
            }
        }
        std::printf("sgcl op=ownmap entries=%ld count=%ld lib_ns=%.1f std_ns=%.1f own_ns=%.1f step_ns=%.1f\n", n, count, ns[0] / rounds, ns[1] / rounds,
                    ns[2] / rounds, ns[3] / rounds);
        return 0;
    }

    int own_seq_case(int argc, char** argv) {
        const long n = argc > 3 ? std::atol(argv[3]) : 16;
        const long count = argc > 4 ? std::atol(argv[4]) : 100000;
        const int rounds = argc > 5 ? std::atoi(argv[5]) : 3;
        if (n < 0 || count < 1 || rounds < 1) {
            std::fprintf(stderr, "avro: ownseq from 0 elements, a count and rounds from 1\n");
            return 2;
        }
        auto seq_s = avro_schema::parse(string(R"({"type":"record","name":"Seq","fields":[{"name":"xs","type":{"type":"array","items":"long"}}]})"));
        auto rec_s = avro_schema::parse(string(R"({"type":"record","name":"RSeq","fields":[{"name":"rs","type":{"type":"array","items":)"
                                               R"({"type":"record","name":"Item","fields":[{"name":"n","type":"long"}]}}}]})"));
        if (!seq_s || !rec_s) {
            std::fprintf(stderr, "avro: the ownseq schemas do not parse\n");
            return 1;
        }
        SeqOf<vector<int64_t>> seq_lib;
        SeqOf<std::vector<int64_t>> seq_std;
        SeqOf<OwnRange<int64_t>> seq_own;
        RecsOf<vector<Item>> rec_lib;
        RecsOf<OwnRange<Item>> rec_own;
        for (long i = 0; i < n; ++i) {
            seq_lib.xs.push_back(3 * i);
            seq_std.xs.push_back(3 * i);
            seq_own.xs.push_back(3 * i);
            rec_lib.rs.push_back(Item{3 * i});
            rec_own.rs.push_back(Item{3 * i});
        }
        // each kind writes the same bytes
        if (avro::encode(seq_lib, *seq_s) != avro::encode(seq_std, *seq_s) || avro::encode(seq_lib, *seq_s) != avro::encode(seq_own, *seq_s) ||
            avro::encode(rec_lib, *rec_s) != avro::encode(rec_own, *rec_s)) {
            std::fprintf(stderr, "avro: the program's own range writes otherwise than the library's\n");
            return 1;
        }
        double ns[5] = {};
        for (int r = -1; r < rounds; ++r) {   // round -1 the warm-up, discarded
            const long c = r < 0 ? count / 10 + 1 : count;
            const double t[5] = {
                each_ns(c, [&] { sink += avro::encode(seq_lib, *seq_s).size(); }),
                each_ns(c, [&] { sink += avro::encode(seq_std, *seq_s).size(); }),
                each_ns(c, [&] { sink += avro::encode(seq_own, *seq_s).size(); }),
                each_ns(c, [&] { sink += avro::encode(rec_lib, *rec_s).size(); }),
                each_ns(c, [&] { sink += avro::encode(rec_own, *rec_s).size(); }),
            };
            for (int j = 0; j < 5 && r >= 0; ++j) {
                ns[j] += t[j];
            }
        }
        std::printf("sgcl op=ownseq elements=%ld count=%ld seq_lib_ns=%.1f seq_std_ns=%.1f seq_own_ns=%.1f rec_lib_ns=%.1f rec_own_ns=%.1f\n", n,
                    count, ns[0] / rounds, ns[1] / rounds, ns[2] / rounds, ns[3] / rounds, ns[4] / rounds);
        return 0;
    }
}

int main(int argc, char** argv) {
    const char* variant = argc > 1 ? argv[1] : "sgcl";
    const char* op = argc > 2 ? argv[2] : "encode";
    if (!bench::has_variant(variant, {"sgcl"}) || !bench::has_variant(op, {"encode", "decode", "json_encode", "json_decode", "ownbytes", "ownwrite", "forms", "formkinds", "ownseq", "ownmap"})) {
        std::fprintf(stderr, "usage: avro sgcl [encode|decode|json_encode|json_decode|ownbytes|ownwrite|forms|formkinds|ownseq|ownmap] [records] [count] [flat|mixed|batch|chain|places]\n");
        return 2;
    }
    if (!std::strcmp(op, "formkinds")) {
        return form_kinds_case(argc, argv);
    }
    if (!std::strcmp(op, "ownseq")) {
        return own_seq_case(argc, argv);
    }
    if (!std::strcmp(op, "ownmap")) {
        return own_map_case(argc, argv);
    }
    if (!std::strcmp(op, "ownbytes")) {
        return own_bytes_case(argc, argv);
    }
    if (!std::strcmp(op, "forms")) {
        return forms_case(argc, argv);
    }
    if (!std::strcmp(op, "ownwrite")) {
        return own_write_case(argc, argv);
    }
    const int records = argc > 3 ? std::atoi(argv[3]) : 1000;
    long count = argc > 4 ? std::atol(argv[4]) : 0;
    const char* shape = argc > 5 ? argv[5] : "flat";
    if (records < 1 || count < 0 || !bench::has_variant(shape, {"flat", "mixed", "batch", "chain", "places", "enums"})) {
        std::fprintf(stderr, "avro: records from 1, a shape (flat, mixed, batch, chain, places, enums)\n");
        return 2;
    }
    size_t bytes = 0;
    double ns;
    if (!std::strcmp(shape, "flat")) {
        vector<Flat> recs;
        for (int i = 0; i < records; ++i) {
            recs.push_back(flat(i));
        }
        ns = run_each(op, recs, count, bytes);
    } else if (!std::strcmp(shape, "enums")) {
        vector<Marked> recs;
        for (int i = 0; i < records; ++i) {
            recs.push_back(marked(i));
        }
        ns = run_each(op, recs, count, bytes);
    } else if (!std::strcmp(shape, "places")) {
        vector<Places> recs;
        for (int i = 0; i < records; ++i) {
            recs.push_back(places(i));
        }
        if (recs.back().places.size() != 3) {
            std::fprintf(stderr, "avro: a places record lacks its three entries\n");
            return 1;
        }
        ns = run_each(op, recs, count, bytes);
    } else if (!std::strcmp(shape, "chain")) {
        vector<Link> recs;
        for (int i = 0; i < records; ++i) {
            recs.push_back(chain(i));
        }
        int links = 0;
        for (const Link* l = &recs.back(); l; l = l->next.get()) {
            ++links;
        }
        if (links != 8) {
            std::fprintf(stderr, "avro: a chain of %d links, not 8\n", links);
            return 1;
        }
        ns = run_each(op, recs, count, bytes);
    } else {
        vector<Mixed> recs;
        for (int i = 0; i < records; ++i) {
            recs.push_back(mixed(i));
        }
        if (recs.back().counts.size() != 10 || recs.back().attrs.size() != 3) {
            std::fprintf(stderr, "avro: a mixed record lacks its array or its map\n");
            return 1;
        }
        if (!std::strcmp(shape, "mixed") || !std::strncmp(op, "json_", 5)) {
            ns = run_each(op, recs, count, bytes);
        } else {
            Batch b;
            b.records = recs;
            ns = run_batch(op, b, count, bytes);
        }
    }
    const double per = double(bytes) / double(records);
    std::printf("%s op=%s records=%d shape=%s bytes=%zu count=%ld ns/op=%.1f MB/s=%.0f\n", variant, op, records, shape, bytes, count, ns, per / ns * 1e3);
    return 0;
}
