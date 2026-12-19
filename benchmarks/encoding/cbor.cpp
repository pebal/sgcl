//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// CBOR and MessagePack of the encoding module. Go's standard library has
// neither and no reference library is on the machine, so the numbers stand
// beside the module's own JSON over the same document (the bench_json case
// of the same corpus) and Go's json/v2 (benchmarks/go/json).
//   cbor sgcl [op=parse] [corpus=twitter] [seconds=2]
//
//   parse          cbor::parse of the CBOR of the corpus, a value made each time
//   write          to_bytes of the value parsed once (preferred serialization)
//   deterministic  to_bytes(cbor::deterministic): every map's keys sorted
//   diag           to_string, the diagnostic notation
//   equals         == of the value and a copy parsed apart: the maps' members
//                  matched by key (no Go equivalent: no reference)
//   mp_parse       msgpack::parse of the MessagePack of the corpus
//   mp_write       msgpack::encode of the value
//   stream_parse   cbor::parse(io::reader) of the CBOR of the corpus, read
//                  from memory through a stream (item_stream.h's reads)
//   mp_stream_parse  the same for msgpack::parse(io::reader)
//   stream_blob    cbor::parse(io::reader) of one byte string of 4 MiB (the
//                  declared length read in pieces as it comes)
//   mp_stream_blob   the same for MessagePack (bin 32)
//   stream_async   cbor::parse(io::reader) of the CBOR of the corpus over a
//                  source with async_read alone (io's bounce question:
//                  the item read by the task's form once, waited for)
//   mp_stream_async  the same for msgpack::parse(io::reader)
//   zeros_stream   cbor::parse(io::reader) of an array of 80 000 zeros, one
//                  byte an item (the corpus unused), over a synchronous
//                  stream; zeros_async over a source with async_read alone
//                  (DESIGN 869: a bounce block an item before)
//   mp_zeros_stream, mp_zeros_async  the same for MessagePack (array 32)
//   walk           every value of the value parsed once, by an explicit
//                  stack: a number as_int(0) and as_double(0), a text
//                  as_string()'s size, a boolean as_bool(false)
//                  (bench_json's walk over the same document)
//   parse_walk     cbor::parse of the CBOR and the same walk over the value
//   encodemap      cbor::encode of a hash map<string, int64_t> of `corpus`
//                  entries (keys "k" and seven digits), its keys in the order
//                  of their text (bench_json's stringifymap)
//   encodemapcode  encodemap's with keys of a type of the program's whose
//                  text is its own to_text (the program's code, after which
//                  the writing finds the map's place again, DESIGN 1507), the
//                  same texts (bench_json's stringifymapcode)
//   encodeflat     cbor::encode of a vector of `corpus` typed records
//                  (bench_json's stringify)
//   encoderows     cbor::encode of a vector of `corpus` records of plain
//                  members alone, encodeflat's without the tags, which the
//                  writer walks with no way kept (bench_json's stringifyrows)
//   decodeflat     cbor::decode of encodeflat's records (bench_json's typed)
//   decodemap      cbor::decode of a vector of `corpus` hash maps of 8 keys,
//                  k0 to k7 (bench_json's typedmap)
//   decodemixed    cbor::decode of a vector of `corpus` records, each with a
//                  set of four ids, a map of four attributes and a vector of
//                  four pointers to leaves (bench_json's typedmixed)
//   decodeseq      cbor::decode of a link of 20 records, each the object of
//                  the pointer of the one above it (40 levels: the walk's
//                  frames past its first 32), the innermost holding 1000
//                  typed records in a `corpus`: vector, deque or list, or
//                  pointers to them in a library's vector (ptrvector) or a
//                  program's own vector in place (ownptr) (bench_json's
//                  typedseq)
//
// The document: a corpus of nativejson-benchmark
// (~/Programming/oracles/nativejson/<corpus>.json) read as JSON and turned
// into CBOR by cbor::from_json. Prints nanoseconds per call and megabytes of
// the encoding per second.
#include <benchmarks/common.h>
#include <sgcl/core.h>
#include <sgcl/core/map.h>
#include <sgcl/core/set.h>
#include <sgcl/encoding/encoding.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

using namespace sgcl;
using encoding::cbor;

namespace {
    volatile size_t sink = 0;

    std::string corpus_text(const char* name) {
        // HOME is unset under env -i, as the A/B runs a case
        const char* home = std::getenv("HOME");
        std::string path = std::string(home ? home : "") + "/Programming/oracles/nativejson/" + name + ".json";
        std::ifstream f(path, std::ios::binary);
        if (!f) {
            std::fprintf(stderr, "cbor: no corpus %s\n", path.c_str());
            std::exit(2);
        }
        std::stringstream s;
        s << f.rdbuf();
        return s.str();
    }

    // A stream over bytes in memory, read as a socket gives them: at most
    // 64 KiB a read
    struct over {
        using families = sgcl::families<io::family::reader>;

        const vector<byte>* data;
        size_t at = 0;

        expected<size_t, io::error> read(span<std::byte> b) {
            const size_t n = std::min({b.size(), data->size() - at, size_t(64) << 10});
            std::memcpy(b.data(), data->data() + at, n);
            at += n;
            return n;
        }
    };

    // The same bytes through a source that has the asynchronous half alone
    struct over_async {
        using families = sgcl::families<io::family::reader>;

        const vector<byte>* data;
        size_t at = 0;

        async::task<expected<size_t, io::error>> async_read(slice<std::byte> b) {
            const size_t n = std::min({b.size(), data->size() - at, size_t(64) << 10});
            std::memcpy(b.data(), data->data() + at, n);
            at += n;
            co_return n;
        }
    };

    // An array of n zeros: CBOR's head of a 4-byte count, MessagePack's array 32
    vector<byte> zeros(size_t n, bool mp) {
        vector<byte> v;
        v.push_back(byte(mp ? 0xdd : 0x9a));
        for (int s = 24; s >= 0; s -= 8) {
            v.push_back(byte((n >> s) & 0xff));
        }
        for (size_t i = 0; i < n; ++i) {
            v.push_back(byte(0));
        }
        return v;
    }

    template<class F>
    double timed(double seconds, long& count, F&& f) {
        for (int i = 0; i < 20; ++i) {
            f();
        }
        auto t0 = bench::Clock::now();
        count = 0;
        while (bench::seconds_since(t0) < seconds) {
            for (int i = 0; i < 10; ++i) {
                f();
            }
            count += 10;
        }
        return bench::seconds_since(t0) / double(count) * 1e9;
    }

    // The records of encodeflat and decodeseq: bench_json's
    struct record {
        int64_t id = 0;
        string name;
        string email;
        double score = 0;
        bool active = false;
        vector<string> tags;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("name", name);
            f.add("email", email);
            f.add("score", score);
            f.add("active", active);
            f.add("tags", tags);
        }
    };

    // encoderows' record: encodeflat's without the tags
    struct row_record {
        int64_t id = 0;
        string name;
        string email;
        double score = 0;
        bool active = false;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("name", name);
            f.add("email", email);
            f.add("score", score);
            f.add("active", active);
        }
    };

    vector<record> records(size_t n) {
        vector<record> out;
        for (size_t i = 0; i < n; ++i) {
            record r;
            r.id = int64_t(i * 7919);
            r.name = string("user " + std::to_string(i));
            r.email = string("user" + std::to_string(i) + "@example.com");
            r.score = double(i % 1000) / 8.0;
            r.active = i % 3 == 0;
            r.tags = {string("t" + std::to_string(i % 5)), string("group, " + std::to_string(i % 11))};
            out.push_back(r);
        }
        return out;
    }

    // decodemixed's record: bench_json's typedmixed, a set, a map and a
    // vector of pointers, the containers whose reading keeps the way to
    // them (DESIGN 1528)
    struct mixed_leaf {
        int64_t value = 0;
        string name;

        void describe(field_list& f) {
            f.add("value", value);
            f.add("name", name);
        }
    };

    struct mixed_record {
        int64_t id = 0;
        set<int64_t> ids;
        map<string, int64_t> attrs;
        vector<tracked_ptr<mixed_leaf>> kids;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("ids", ids);
            f.add("attrs", attrs);
            f.add("kids", kids);
        }
    };

    // n records, each with four ids, four attributes and four kids
    vector<mixed_record> mixed_records(size_t n) {
        vector<mixed_record> out;
        for (size_t i = 0; i < n; ++i) {
            mixed_record r;
            r.id = int64_t(i);
            for (size_t k = 0; k < 4; ++k) {
                r.ids.insert(int64_t(i * 4 + k));
                r.attrs.insert_or_assign(string("a" + std::to_string(k)), int64_t(i + k));
                r.kids.push_back(make_tracked<mixed_leaf>(mixed_leaf{int64_t(i * 4 + k), string("kid " + std::to_string(k))}));
            }
            out.push_back(std::move(r));
        }
        return out;
    }

    // encodemapcode's key: the text "k" and seven digits by its own to_text
    struct code_key {
        int64_t n = 0;

        string to_text() const {
            char key[16];
            std::snprintf(key, sizeof key, "k%07lld", static_cast<long long>(n));
            return string(key);
        }

        static optional<code_key> from_text(const string& t) {
            const std::string s(t.as_string_view());
            if (s.size() != 8 || s[0] != 'k') {
                return nullopt;
            }
            return code_key{std::strtoll(s.c_str() + 1, nullptr, 10)};
        }

        friend bool operator==(const code_key& a, const code_key& b) noexcept {
            return a.n == b.n;
        }
    };

    struct code_key_hash {
        size_t operator()(const code_key& k) const noexcept {
            return size_t(uint64_t(k.n) * 0x9E3779B97F4A7C15ull);
        }
    };

    // typedseq's and decodeseq's ownptr corpus: a program's own vector of
    // pointers to records in place (a clear and a push_back of no result),
    // which the readers' frames read by its index
    struct own_ptrs {
        using value_type = tracked_ptr<record>;
        vector<tracked_ptr<record>> v;

        const tracked_ptr<record>* begin() const {
            return v.data();
        }
        const tracked_ptr<record>* end() const {
            return v.data() + v.size();
        }
        size_t size() const {
            return v.size();
        }
        void push_back(tracked_ptr<record>&& p) {
            v.push_back(std::move(p));
        }
        void clear() {
            v.clear();
        }
    };

    // a record into a link's items, by value or as a pointer to a copy
    template<class C>
    void put_record(C& items, const record& r) {
        if constexpr (std::is_same_v<typename C::value_type, tracked_ptr<record>>) {
            items.push_back(tracked_ptr<record>(make_tracked<record>(r)));
        } else {
            items.push_back(r);
        }
    }

    // decodeseq's link: the object of the pointer of the one above it, the
    // innermost holding the records
    template<class C>
    struct seq_link {
        tracked_ptr<seq_link> next;
        C items;

        void describe(field_list& f) {
            f.add("next", next);
            f.add("items", items);
        }
    };

    // The cases of a program's value (cbor::encode, cbor::decode): their
    // corpus is a count or a kind, no document
    int typed_case(const char* op, const char* corpus, double seconds) {
        long count = 0;
        double ns = 0;
        size_t size = 0;
        const size_t n = size_t(std::atol(corpus)) ? size_t(std::atol(corpus)) : 1000;
        if (!std::strcmp(op, "encodemap")) {
            map<string, int64_t> m;
            char key[16];
            for (size_t i = 0; i < n; ++i) {
                std::snprintf(key, sizeof key, "k%07zu", (i * 7919) % 10000000);
                m.insert_or_assign(string(key), int64_t(i));
            }
            const vector<byte> out = cbor::encode(m).value();
            size = out.size();
            // the case's input has its property: n entries
            if (m.size() != n || cbor::parse(out)->size() != n) {
                std::fprintf(stderr, "cbor: encodemap wrote no map of %zu entries\n", n);
                std::exit(1);
            }
            ns = timed(seconds, count, [&] { sink += cbor::encode(m)->size(); });
        } else if (!std::strcmp(op, "encodemapcode")) {
            map<code_key, int64_t, code_key_hash> m;
            map<string, int64_t> plain;
            char key[16];
            for (size_t i = 0; i < n; ++i) {
                m.insert_or_assign(code_key{int64_t((i * 7919) % 10000000)}, int64_t(i));
                std::snprintf(key, sizeof key, "k%07zu", (i * 7919) % 10000000);
                plain.insert_or_assign(string(key), int64_t(i));
            }
            const vector<byte> out = cbor::encode(m).value();
            size = out.size();
            // the case's input has its property: n entries, encodemap's bytes
            if (m.size() != n || cbor::parse(out)->size() != n || out != cbor::encode(plain).value()) {
                std::fprintf(stderr, "cbor: encodemapcode wrote no map of %zu entries, or not encodemap's bytes\n", n);
                std::exit(1);
            }
            ns = timed(seconds, count, [&] { sink += cbor::encode(m)->size(); });
        } else if (!std::strcmp(op, "encodeflat")) {
            const vector<record> rs = records(n);
            size = cbor::encode(rs)->size();
            ns = timed(seconds, count, [&] { sink += cbor::encode(rs)->size(); });
        } else if (!std::strcmp(op, "encoderows")) {
            vector<row_record> rs;
            for (const record& r : records(n)) {
                rs.push_back(row_record{r.id, r.name, r.email, r.score, r.active});
            }
            const vector<byte> out = cbor::encode(rs).value();
            size = out.size();
            // the case's input has its property: n records of five members
            if (cbor::parse(out)->size() != n) {
                std::fprintf(stderr, "cbor: encoderows wrote no array of %zu records\n", n);
                std::exit(1);
            }
            ns = timed(seconds, count, [&] { sink += cbor::encode(rs)->size(); });
        } else if (!std::strcmp(op, "decodeflat")) {
            const vector<byte> in = cbor::encode(records(n)).value();
            size = in.size();
            // the case's input has its property: n records of six members
            auto back = cbor::decode<vector<record>>(in).value();
            if (back.size() != n || back[n - 1].tags.size() != 2) {
                std::fprintf(stderr, "cbor: decodeflat read %zu records of %zu\n", size_t(back.size()), n);
                std::exit(1);
            }
            ns = timed(seconds, count, [&] { sink += cbor::decode<vector<record>>(in)->size(); });
        } else if (!std::strcmp(op, "decodemap")) {
            // bench_json's typedmap: n maps of 8 keys
            vector<map<string, int64_t>> ms;
            for (size_t i = 0; i < n; ++i) {
                map<string, int64_t> m;
                for (int k = 0; k < 8; ++k) {
                    m.insert_or_assign(string("k" + std::to_string(k)), int64_t(i + size_t(k)));
                }
                ms.push_back(std::move(m));
            }
            const vector<byte> in = cbor::encode(ms).value();
            size = in.size();
            // the case's input has its property: n maps of 8 entries
            auto back = cbor::decode<vector<map<string, int64_t>>>(in).value();
            if (back.size() != n || back[n - 1].size() != 8) {
                std::fprintf(stderr, "cbor: decodemap read %zu maps of %zu\n", size_t(back.size()), n);
                std::exit(1);
            }
            ns = timed(seconds, count, [&] { sink += cbor::decode<vector<map<string, int64_t>>>(in)->size(); });
        } else if (!std::strcmp(op, "decodemixed")) {
            const vector<byte> in = cbor::encode(mixed_records(n)).value();
            size = in.size();
            // the case's input has its property: n records, each with four
            // ids, four attributes and four kids
            auto back = cbor::decode<vector<mixed_record>>(in).value();
            if (back.size() != n || back[n - 1].ids.size() != 4 || back[n - 1].attrs.size() != 4 || back[n - 1].kids.size() != 4 || !back[n - 1].kids[3]) {
                std::fprintf(stderr, "cbor: decodemixed read %zu records, not %zu of four ids, attributes and kids\n", size_t(back.size()), n);
                std::exit(1);
            }
            ns = timed(seconds, count, [&] { sink += cbor::decode<vector<mixed_record>>(in)->size(); });
        } else if (!std::strcmp(op, "decodeseq")) {
            auto run_seq = [&]<class C>(std::type_identity<C>) {
                constexpr size_t Links = 20;
                tracked_ptr<seq_link<C>> head;
                for (size_t i = 0; i < Links; ++i) {
                    tracked_ptr<seq_link<C>> l = make_tracked<seq_link<C>>();
                    if (!head) {
                        for (const record& r : records(1000)) {
                            put_record(l->items, r);
                        }
                    }
                    l->next = head;
                    head = l;
                }
                const vector<byte> in = cbor::encode(*head).value();
                size = in.size();
                // the case's input has its property: 20 links, the innermost
                // holding the 1000 records
                auto back = cbor::decode<seq_link<C>>(in).value();
                size_t links = 1;
                const seq_link<C>* q = &back;
                for (; q->next; q = q->next.get()) {
                    ++links;
                }
                if (links != Links || q->items.size() != 1000) {
                    std::fprintf(stderr, "cbor: decodeseq read %zu links and %zu records\n", links, size_t(q->items.size()));
                    std::exit(1);
                }
                ns = timed(seconds, count, [&] { sink += size_t(bool(cbor::decode<seq_link<C>>(in)->next)); });
            };
            if (!std::strcmp(corpus, "vector")) {
                run_seq(std::type_identity<vector<record>>{});
            } else if (!std::strcmp(corpus, "deque")) {
                run_seq(std::type_identity<deque<record>>{});
            } else if (!std::strcmp(corpus, "list")) {
                run_seq(std::type_identity<list<record>>{});
            } else if (!std::strcmp(corpus, "ptrvector")) {
                run_seq(std::type_identity<vector<tracked_ptr<record>>>{});
            } else if (!std::strcmp(corpus, "ownptr")) {
                run_seq(std::type_identity<own_ptrs>{});
            } else {
                std::fprintf(stderr, "cbor: decodeseq of no kind called %s\n", corpus);
                return 2;
            }
        }
        std::printf("sgcl op=%s corpus=%s bytes=%zu count=%ld ns/op=%.0f MB/s=%.0f\n", op, corpus, size, count, ns, double(size) / ns * 1e3);
        return 0;
    }
}

int main(int argc, char** argv) {
    const char* variant = argc > 1 ? argv[1] : "sgcl";
    const char* op = argc > 2 ? argv[2] : "parse";
    const char* corpus = argc > 3 ? argv[3] : "twitter";
    double seconds = argc > 4 ? std::atof(argv[4]) : 2.0;
    if (std::strcmp(variant, "sgcl") != 0) {
        std::fprintf(stderr, "usage: cbor sgcl [parse|write|deterministic|diag|equals|mp_parse|mp_write|stream_parse|mp_stream_parse|stream_blob|mp_stream_blob|stream_async|mp_stream_async|zeros_stream|zeros_async|mp_zeros_stream|mp_zeros_async|encodemap|encodemapcode|encodeflat|encoderows|decodeflat|decodemap|decodemixed|decodeseq] [corpus] [seconds]\n");
        return 2;
    }
    if (!std::strcmp(op, "encodemap") || !std::strcmp(op, "encodemapcode") || !std::strcmp(op, "encodeflat") || !std::strcmp(op, "encoderows") || !std::strcmp(op, "decodeflat") || !std::strcmp(op, "decodemap") || !std::strcmp(op, "decodemixed") || !std::strcmp(op, "decodeseq")) {
        return typed_case(op, corpus, seconds);
    }
    auto j = encoding::json::parse(string(corpus_text(corpus))).value();
    cbor value = cbor::from_json(j);
    vector<byte> bytes = value.to_bytes();
    size_t size = bytes.size();
    long count = 0;
    double ns;
    if (!std::strcmp(op, "parse")) {
        ns = timed(seconds, count, [&] { sink += cbor::parse(bytes)->size(); });
    } else if (!std::strcmp(op, "write")) {
        ns = timed(seconds, count, [&] { sink += value.to_bytes().size(); });
    } else if (!std::strcmp(op, "deterministic")) {
        ns = timed(seconds, count, [&] { sink += value.to_bytes(cbor::deterministic).size(); });
    } else if (!std::strcmp(op, "diag")) {
        ns = timed(seconds, count, [&] { sink += value.to_string().size(); });
    } else if (!std::strcmp(op, "equals")) {
        const cbor other = cbor::parse(bytes).value();
        ns = timed(seconds, count, [&] { sink += size_t(value == other); });
    } else if (!std::strcmp(op, "walk") || !std::strcmp(op, "parse_walk")) {
        auto walk = [&](const cbor& top) {
            uint64_t n = 0;
            std::vector<const cbor*> stack{&top};
            while (!stack.empty()) {
                const cbor& v = *stack.back();
                stack.pop_back();
                switch (v.type()) {
                    case cbor::kind::integer:
                    case cbor::kind::floating: n += uint64_t(v.as_int(0)) + uint64_t(v.as_double(0)); break;
                    case cbor::kind::text: n += v.as_string().size(); break;
                    case cbor::kind::boolean: n += v.as_bool(false); break;
                    case cbor::kind::array:
                        for (const cbor& e : v.elements()) {
                            stack.push_back(&e);
                        }
                        break;
                    case cbor::kind::map:
                        for (const auto& m : v.members()) {
                            stack.push_back(&m.value);
                        }
                        break;
                    default: break;
                }
            }
            return n;
        };
        if (op[0] == 'w') {
            ns = timed(seconds, count, [&] { sink += walk(value); });
        } else {
            ns = timed(seconds, count, [&] { sink += walk(cbor::parse(bytes).value()); });
        }
    } else if (!std::strcmp(op, "mp_parse")) {
        auto mp = encoding::msgpack::encode(value);
        size = mp.size();
        ns = timed(seconds, count, [&] { sink += encoding::msgpack::parse(mp)->size(); });
    } else if (!std::strcmp(op, "mp_write")) {
        size = encoding::msgpack::encode(value).size();
        ns = timed(seconds, count, [&] { sink += encoding::msgpack::encode(value).size(); });
    } else if (!std::strcmp(op, "stream_parse") || !std::strcmp(op, "mp_stream_parse") || !std::strcmp(op, "stream_blob") ||
               !std::strcmp(op, "mp_stream_blob")) {
        const bool mp = op[0] == 'm';
        const bool blob = std::strstr(op, "blob") != nullptr;
        const cbor item = blob ? cbor::bytes(vector<byte>(size_t(4) << 20)) : value;
        const vector<byte> in = mp ? encoding::msgpack::encode(item) : item.to_bytes();
        size = in.size();
        ns = timed(seconds, count, [&] {
            tracked_ptr<over> o = make_tracked<over>(&in);
            io::reader r(o);
            sink += mp ? encoding::msgpack::parse(r)->size() : cbor::parse(r)->size();
        });
    } else if (!std::strcmp(op, "stream_async") || !std::strcmp(op, "mp_stream_async") || !std::strcmp(op, "zeros_stream") ||
               !std::strcmp(op, "zeros_async") || !std::strcmp(op, "mp_zeros_stream") || !std::strcmp(op, "mp_zeros_async")) {
        const bool mp = op[0] == 'm';
        const bool async = std::strstr(op, "async") != nullptr;
        const bool z = std::strstr(op, "zeros") != nullptr;
        const vector<byte> in = z ? zeros(80000, mp) : mp ? encoding::msgpack::encode(value) : value.to_bytes();
        size = in.size();
        const size_t expect = z ? 80000 : value.size();
        ns = timed(seconds, count, [&] {
            io::reader r = async ? io::reader(tracked_ptr<over_async>(make_tracked<over_async>(&in))) : io::reader(tracked_ptr<over>(make_tracked<over>(&in)));
            auto size_of = [](const auto& v) { return v ? v->size() : SIZE_MAX; };
            const size_t got = mp ? size_of(encoding::msgpack::parse(r)) : size_of(cbor::parse(r));
            if (got != expect) {
                std::fprintf(stderr, "cbor: %s did not read the document\n", op);
                std::exit(1);
            }
            sink += got;
        });
    } else {
        std::fprintf(stderr, "cbor: no op called %s\n", op);
        return 2;
    }
    std::printf("%s op=%s corpus=%s bytes=%zu count=%ld ns/op=%.0f MB/s=%.0f\n", variant, op, corpus, size, count, ns,
                double(size) / ns * 1e3);
}
