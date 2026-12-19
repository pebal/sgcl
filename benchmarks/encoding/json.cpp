//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// JSON and CSV of the encoding module against Go's (benchmarks/go/json,
// the same ops over the same texts).
//   json sgcl [op=parse] [corpus=twitter] [seconds=2]
//
//   parse     json::parse of the text, a tree made each time
//             (Go: json/v2 Unmarshal into any)
//   jsonc     the same with comments and trailing_commas: the cost of the
//             translation (no reference: Go has no JSONC)
//   json5     the same with json5 (no reference: Go has no JSON5)
//   path      json_path "$..user.screen_name" compiled once, select over
//             the tree parsed once (no reference: Go's standard library
//             has no JSONPath)
//   pathfilter json_path "$.statuses[?@.retweet_count > 0 && @.user.followers_count > 100].id"
//             the same (no reference)
//   write     to_string of the tree parsed once (Go: json/v2 Marshal of the any)
//   pretty    to_string(json::pretty) (Go: Marshal with an indent of two)
//   tokens    json::reader::next to the end (Go: jsontext.Decoder.ReadToken)
//   skip      json::reader::skip: the text checked (Go: jsontext.Value.IsValid)
//   typed     json::parse<records> of `corpus` records (Go: Unmarshal into
//             a slice of structs); corpus is the count
//   stringify json::stringify of the same records (Go: Marshal)
//   typeddeep json::parse<deep_link> of `corpus` records (default 250), each in the
//             list of the one above: {"value": i, "next": [{...}]}, two levels
//             a record (500 at 250, max_depth 512), the typed reader's calls
//             for 32 levels and its frames below
//             (Go: Unmarshal into a struct with a []*link)
//   stringifydeep json::stringify of that deep_link (Go: Marshal)
//   asdeep    json::as<deep_link> of the text parsed once (no reference: Go
//             reads a typed value from its text alone)
//   typedmap  json::parse<vector<map<string, int64_t>>> of `corpus` objects of
//             8 keys, k0 to k7 (Go: Unmarshal into a []map[string]int64): a
//             map's keys checked for one given twice, a level a map
//   typedmixed json::parse<vector<mixed_record>> of `corpus` records, each
//             with a set of four ids, a map of four attributes and a vector
//             of four pointers to leaves (Go: Unmarshal into a slice of
//             structs, the set a slice): the containers whose reading keeps
//             the way to them
//   csv       csv::reader::next over `corpus` rows (Go: csv.Reader, ReuseRecord off)
//   csvtyped  csv::reader::read<T> of the same rows (Go: csv.Reader and strconv per field)
//   csvwrite  csv::writer of the same rows (Go: csv.Writer)
//   qpencode  quoted_printable::standard's encoder into an io::buffer, given
//             `corpus` KiB of text in pieces of 8 KiB, then closed: lines of
//             60 characters, every eleventh byte é in UTF-8, so that a fifth
//             of the bytes encode to =XX (Go: mime/quotedprintable.Writer
//             over a bytes.Buffer); MB/s of the input
//   qpdecode  the decoder over that text encoded, read in pieces of 8 KiB
//             (Go: mime/quotedprintable.Reader); MB/s of the decoded bytes
//   tokenwrite json::writer of the same records, token by token: an array of
//             objects, a key and a value at a time, tags an array (Go:
//             jsontext.Encoder.WriteToken of the same tokens); corpus 1 is
//             one record, where making the writer shows
//   csvstream csv::reader::next over the same rows from a stream, 4 KB a
//             read (the stream case's reader of the program's own; Go:
//             csv.Reader over a bytes.Reader whose WriteTo is hidden)
//   stream    json::parse of a stream of the text, 4 KB a read (a reader
//             of the program's own; Go: json/v2 UnmarshalRead from a
//             bytes.Reader whose WriteTo is hidden)
//   jsoncstream the same with comments and trailing_commas: the stream read
//             whole, then translated (no reference)
//   streamasync json::parse of a stream with async_read alone, 1 KB a read:
//             the reader's refill on its own block, io's bounce never taken
//             (DESIGN 836; no reference: Go has no such stream)
//   stringifymap  json::stringify of a hash map<string, int64_t> of `corpus`
//             entries (keys "k" and seven digits, given in an order of their
//             own), its keys sorted by their text (style::sort_keys, the
//             default) (Go: v2 Marshal of a map[string]int64 with
//             Deterministic(true), which sorts its keys)
//   stringifymapcode  stringifymap's with keys of a type of the program's
//             whose text is its own to_text (the program's code, after which
//             the writing finds the map's place again, DESIGN 1507), the
//             same texts (Go: map keys of a type with MarshalText)
//   stringifyrows json::stringify of a vector of `corpus` records of plain
//             members alone (stringify's without the tags: numbers, texts,
//             a bool), which the writer walks with no way kept (Go: Marshal
//             of a slice of such structs)
//   stringifynames json::stringify of a record of a std::list<std::string> of
//             `corpus` names (default 1000; "name-of-the-element-" and seven
//             digits) by a view with no value form: std's own iteration (Go:
//             v2 Marshal of a struct of a []string)
//   stringifynamesview the same list by a view whose value form gives each
//             name's length (a getter of the program's an element: the list
//             written from copies made first, DESIGN 1564) (Go: v2 Marshal of
//             a []sizedName, whose MarshalJSON gives the length)
//   stringifypairs json::stringify of a record of a std::list of pairs of a
//             name (stringifynames') and its number, `corpus` of them
//             (default 1000), by a view of the record's member alone: no
//             view over a type inside the pair, so std's own iteration, no
//             copies (DESIGN 1564) (Go: v2 Marshal of a struct of a [][2]any)
//   stringifynumbers json::stringify of a record of a std::list<int64_t> of
//             `corpus` numbers (default 1000) by a view with no value form (Go:
//             v2 Marshal of a struct of a []int64)
//   stringifynumbersview the same list by a view whose value form gives each
//             number plus one (Go: a []nextInt whose MarshalJSON gives it)
//   typedseq  parse<T> of a link of 20 records, each the object of the
//             pointer of the one above it (40 levels: the walk's frames past
//             its first 32), the innermost holding 1000 typed records in a
//             `corpus`: vector, deque or list, or pointers to them in a
//             library's vector (ptrvector) or a program's own vector in place
//             (ownptr) (Go: one struct of a *link and a []record, the same
//             text, whatever the corpus)
//   load      json::load of the corpus written to a file once (Go: os.ReadFile
//             and json/v2 Unmarshal into any)
//   save      save of the tree parsed once into that file, a new line after it
//             (Go: Marshal, the new line, os.WriteFile)
//   fields    over twitter's statuses parsed once: retweet_count and
//             user.followers_count as_int(0), id as_uint(0), favorited
//             as_bool(false), text as_string() when is_string(), else a
//             fallback, the user's utc_offset as_double(0) (Go: type
//             assertions on the any, the fallback where the kind differs)
//   walk      every value of the tree parsed once, by an explicit stack: a
//             number as_int(0) and as_double(0), a string as_string()'s
//             size, a boolean as_bool(false), a key's size (Go: a type switch
//             over the any, the same reads)
//   letgo     the let-go loops of DESIGN 870, 1378 and 1418: `n` holders, the
//             corpus naming them, each made, given its input and let go of
//             mid-work, no collection between (Go: the same work, the
//             objects dropped):
//               csvread   a csv::reader of "a,b" and a record of a field of
//                         1 MiB, read as a T of its first column (Go:
//                         csv.Reader.Read)
//               csvwrite  a csv::writer given 1 MB of records of 100
//                         characters, never flushed (Go: csv.Writer over a
//                         bytes.Buffer, never flushed)
//               jsonread  a json::reader of an object of 100 000 keys, let
//                         go of with every key read and the object open (Go:
//                         jsontext.Decoder ReadToken, which checks the names
//                         too)
//               jsonwrite a json::writer given 1 MB of strings of 100
//                         characters in an array, never flushed (Go:
//                         jsontext.Encoder over a bytes.Buffer)
//               xmlread   an xml::reader of <r> and a comment of 1 MiB, let
//                         go of after the comment (Go: xml.Decoder.RawToken)
//               xmlwrite  an xml::writer given 1 MB of texts of 100
//                         characters in an element, never flushed (Go:
//                         xml.Encoder over a bytes.Buffer, never flushed)
//               csvflushed, jsonflushed, xmlflushed  the writers of 40
//                         KB into io::discard, flushed before they are let go
//                         of
//               jsondeep  a json::writer of 100 000 arrays open, flushed
//                         every 100 (Go: jsontext.Encoder into io.Discard,
//                         10 000 levels: it refuses one past them)
//               xmldeep   an xml::writer of 1 000 elements open, names of 4 000
//                         characters, flushed at each (Go: xml.Encoder into
//                         io.Discard, flushed at each)
//               xmlattrs  an xml::writer of one tag of 10 000 attributes,
//                         flushed every 100 (Go: one StartElement of them)
//             prints the time a holder, the collector's cycles and CPU over
//             the loop, the process's CPU and its peak resident memory
//
// A corpus of nativejson-benchmark is read from
// ~/Programming/oracles/nativejson/<corpus>.json (twitter, citm_catalog,
// canada); "strings" is made here: 2000 long ASCII strings, an escape in each; so is "deep": 400
// arrays nested 1 to 128 deep around a number, whose pretty form indents its lines by 0 to 256
// spaces (what an indentation costs past the short runs); "long" is one string token of 16 MB. Prints nanoseconds per call and megabytes of text per second;
// SGCL_BENCH_GC=1 adds the collector's line over the timed loop (benchmarks/gc_line.h).
#include <benchmarks/common.h>
#include <benchmarks/gc_line.h>
#include <sgcl/core.h>
#include <sgcl/core/map.h>
#include <sgcl/core/set.h>
#include <sgcl/encoding.h>
#include <sgcl/encoding/quoted_printable.h>
#include <sgcl/io.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <list>
#include <sstream>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>
#include <sys/resource.h>
#include <unistd.h>

using namespace sgcl;
using encoding::json;

namespace {
    volatile size_t sink = 0;

    // the records of typed, stringify, csv and csvwrite: the same on the Go side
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

    // A record in the list of the one above it: a level of the typed walks a
    // record, a list and a pointer
    struct deep_link {
        int64_t value = 0;
        vector<tracked_ptr<deep_link>> next;

        void describe(field_list& f) {
            f.add("value", value);
            f.add("next", next);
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

    // typedseq's link: the object of the pointer of the one above it,
    // the innermost holding the records
    template<class C>
    struct seq_link {
        tracked_ptr<seq_link> next;
        C items;

        void describe(field_list& f) {
            f.add("next", next);
            f.add("items", items);
        }
    };

    // stringifymap's map: n entries, keys "k" and seven digits
    map<string, int64_t> key_map(size_t n) {
        map<string, int64_t> m;
        char key[16];
        for (size_t i = 0; i < n; ++i) {
            std::snprintf(key, sizeof key, "k%07zu", (i * 7919) % 10000000);
            m.insert_or_assign(string(key), int64_t(i));
        }
        return m;
    }

    // stringifymapcode's key: the text "k" and seven digits by its own
    // to_text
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

    map<code_key, int64_t, code_key_hash> code_key_map(size_t n) {
        map<code_key, int64_t, code_key_hash> m;
        for (size_t i = 0; i < n; ++i) {
            m.insert_or_assign(code_key{int64_t((i * 7919) % 10000000)}, int64_t(i));
        }
        return m;
    }

    tracked_ptr<deep_link> deep_links(size_t n) {
        tracked_ptr<deep_link> head;
        for (size_t i = n; i-- > 0;) {
            tracked_ptr<deep_link> l = make_tracked<deep_link>();
            l->value = int64_t(i);
            if (head) {
                l->next.push_back(head);
            }
            head = l;
        }
        return head;
    }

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

    // stringifynames' record: a list of std's, its names plain
    struct names_bag {
        std::list<std::string> names;
    };

    // stringifypairs' record: a list of std's of composite plain elements
    struct pairs_bag {
        std::list<std::pair<std::string, int64_t>> pairs;
    };

    // stringifynumbers' record
    struct numbers_bag {
        std::list<int64_t> numbers;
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

    // typedmixed's record: a set, a map and a vector of pointers, the
    // containers whose reading keeps the way to them (DESIGN 1528)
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

    // The text as a stream, `piece` bytes a read: the synchronous form
    struct PieceReader {
        using families = sgcl::families<io::family::reader>;

        const char* data;
        size_t size;
        size_t piece;
        size_t pos = 0;

        expected<size_t, io::error> read(span<byte> out) {
            size_t k = std::min({out.size(), piece, size - pos});
            std::memcpy(out.data(), data + pos, k);
            pos += k;
            return k;
        }
    };

    // The same with the asynchronous form alone
    struct AsyncPieceReader {
        using families = sgcl::families<io::family::reader>;

        const char* data;
        size_t size;
        size_t piece;
        size_t pos = 0;

        async::task<expected<size_t, io::error>> async_read(slice<byte> out) {
            size_t k = std::min({out.size(), piece, size - pos});
            std::memcpy(out.data(), data + pos, k);
            pos += k;
            co_return k;
        }
    };

    // qpencode's text: lines of 60 characters, every eleventh byte the two
    // bytes of é (U+00E9), `kib` KiB in all
    std::string qp_text(size_t kib) {
        std::string t;
        t.reserve(kib << 10);
        size_t column = 0;
        for (size_t k = 0; t.size() < (kib << 10); ++k) {
            if (column == 60) {
                t += "\r\n";
                column = 0;
            } else if (k % 11 == 10) {
                t += "\xc3\xa9";
                column += 2;
            } else {
                t += char('a' + k % 26);
                ++column;
            }
        }
        t.resize(kib << 10);
        return t;
    }

    std::string corpus_text(const char* name) {
        if (!std::strcmp(name, "strings")) {
            // long ASCII strings with an escape now and then: where the
            // search of the plain part of a string is all the work
            std::string t = "[";
            for (int i = 0; i < 2000; ++i) {
                t += (i ? ",\"" : "\"") + std::string(size_t(200 + i % 800), char('a' + i % 26)) + "\\n" + std::string(100, 'q') + "\"";
            }
            return t + "]";
        }
        if (!std::strcmp(name, "small")) {
            // a document of 100 bytes: where making the reader is a part
            // of the cost that shows
            return R"({"id":12345,"name":"Ada Lovelace","email":"ada@example.com","score":98.5,"active":true,"tags":["x"]})";
        }
        if (!std::strcmp(name, "long")) {
            // one string token of 16 MB: a reader's room that grows with
            // the token while the stream comes in pieces (streamasync)
            return "\"" + std::string(size_t(16) << 20, 'a') + "\"";
        }
        if (!std::strcmp(name, "deep")) {
            std::string t = "[";
            for (int i = 0; i < 400; ++i) {
                size_t depth = size_t(1 + i * 37 % 128);
                t += (i ? "," : "") + std::string(depth, '[') + std::to_string(i) + std::string(depth, ']');
            }
            return t + "]";
        }
        const char* home = std::getenv("HOME");
        std::string path = std::string(home ? home : "") + "/Programming/oracles/nativejson/" + name + ".json";
        std::ifstream f(path, std::ios::binary);
        if (!f) {
            std::fprintf(stderr, "json: no corpus %s\n", path.c_str());
            std::exit(2);
        }
        std::stringstream ss;
        ss << f.rdbuf();
        return ss.str();
    }

    // The file of load and save: in TMPDIR (or /tmp), named by the process
    std::string bench_file() {
        const char* dir = std::getenv("TMPDIR");
        return std::string(dir && *dir ? dir : "/tmp") + "/sgcl-bench-json-" + std::to_string(::getpid()) + ".json";
    }

    // Calls of f for about `seconds`, after one call not timed (the first
    // case in a process reads high: the road is walked before it is timed)
    template<class F>
    double timed(double seconds, long& count, F&& f) {
        f();
        bench::GcLine gc;   // SGCL_BENCH_GC=1: the collector's line over the timed loop
        auto t0 = bench::Clock::now();
        count = 0;
        do {
            f();
            ++count;
        } while (bench::seconds_since(t0) < seconds);
        const double ns = bench::seconds_since(t0) / double(count) * 1e9;
        gc.print("timed", double(count));
        return ns;
    }
}

namespace {
    struct ColumnA {
        int a = 0;

        void describe(field_list& f) {
            f.add("a", a);
        }
    };

    // One holder of a let-go loop (letgo above), let go of when it returns
    template<class One>
    int let_go_loop(const char* kind, size_t n, One&& one) {
        one();   // the first holder warms the paths, not measured
        const auto s0 = collector::get_statistics();
        const double cpu0 = bench::cpu_seconds();
        const auto t0 = bench::Clock::now();
        for (size_t i = 0; i < n; ++i) {
            one();
        }
        const double wall = bench::seconds_since(t0);
        const double cpu = bench::cpu_seconds() - cpu0;
        const auto s1 = collector::get_statistics();
        rusage u{};
        ::getrusage(RUSAGE_SELF, &u);
        std::printf("sgcl op=letgo corpus=%s n=%zu ns/op=%.0f cycles=%zu gc_cpu_s=%.4f cpu_s=%.4f maxrss=%zu sink=%zu\n", kind, n,
                    wall * 1e9 / double(n), size_t(s1.cycles - s0.cycles), s1.cpu_seconds - s0.cpu_seconds, cpu, size_t(u.ru_maxrss),
                    size_t(sink));
        return 0;
    }

    int let_go(const char* kind, size_t n) {
        const string v(std::string(100, 'x'));
        if (!std::strcmp(kind, "csvread")) {
            std::string t = "a,b\n1,";
            t.append(size_t(1) << 20, 'x');
            t += "\n";
            const string text(t);
            return let_go_loop(kind, n, [&] {
                encoding::csv::reader rd(text);
                auto r = rd.read<ColumnA>();
                sink += r ? size_t(r->a) : 0;
            });
        }
        if (!std::strcmp(kind, "csvwrite")) {
            return let_go_loop(kind, n, [&] {
                encoding::csv::writer w{io::writer(io::discard)};
                for (size_t k = 0; k < (size_t(1) << 20) / 101; ++k) {
                    w.write({v});
                }
                sink += 1;
            });
        }
        if (!std::strcmp(kind, "jsonread")) {
            std::string t = "{";
            char key[32];
            for (size_t i = 0; i < 100000; ++i) {
                std::snprintf(key, sizeof key, "%s\"k%07zu\":1", i ? "," : "", i);
                t += key;
            }
            t += "}";
            const string text(t);
            return let_go_loop(kind, n, [&] {
                json::reader rd(text);
                for (size_t k = 0; k < 1 + 2 * 100000 && rd.next(); ++k) {
                    sink += 1;
                }
            });
        }
        if (!std::strcmp(kind, "jsonwrite")) {
            return let_go_loop(kind, n, [&] {
                json::writer w{io::writer(io::discard)};
                w.begin_array();
                for (size_t k = 0; k < (size_t(1) << 20) / 103; ++k) {
                    w.value(v);
                }
                w.end_array();
                sink += 1;
            });
        }
        if (!std::strcmp(kind, "xmlread")) {
            std::string t = "<r><!--";
            t.append(size_t(1) << 20, 'x');
            t += "--></r>";
            const string text(t);
            return let_go_loop(kind, n, [&] {
                encoding::xml::reader rd(text);
                for (int k = 0; k < 2; ++k) {
                    if (auto tok = rd.next()) {
                        sink += tok->text().size();
                    }
                }
            });
        }
        if (!std::strcmp(kind, "xmlwrite")) {
            return let_go_loop(kind, n, [&] {
                encoding::xml::writer w{io::writer(io::discard)};
                w.start(string("e"));
                for (size_t k = 0; k < (size_t(1) << 20) / 100; ++k) {
                    w.text(v);
                }
                w.end();
                sink += 1;
            });
        }
        if (!std::strcmp(kind, "csvflushed")) {
            return let_go_loop(kind, n, [&] {
                encoding::csv::writer w{io::writer(io::discard)};
                for (size_t k = 0; k < 40000 / 101; ++k) {
                    w.write({v});
                }
                sink += w.flush().has_value();
            });
        }
        if (!std::strcmp(kind, "jsonflushed")) {
            return let_go_loop(kind, n, [&] {
                json::writer w{io::writer(io::discard)};
                w.begin_array();
                for (size_t k = 0; k < 40000 / 103; ++k) {
                    w.value(v);
                }
                w.end_array();
                sink += w.flush().has_value();
            });
        }
        if (!std::strcmp(kind, "xmlflushed")) {
            return let_go_loop(kind, n, [&] {
                encoding::xml::writer w{io::writer(io::discard)};
                w.start(string("e"));
                for (size_t k = 0; k < 40000 / 100; ++k) {
                    w.text(v);
                }
                w.end();
                sink += w.flush().has_value();
            });
        }
        if (!std::strcmp(kind, "jsondeep")) {
            return let_go_loop(kind, n, [&] {
                json::writer w{io::writer(io::discard)};
                for (size_t k = 0; k < 100000; ++k) {
                    w.begin_array();
                    if ((k + 1) % 100 == 0) {
                        sink += w.flush().has_value();
                    }
                }
            });
        }
        if (!std::strcmp(kind, "xmldeep")) {
            const string name(std::string(4000, 'e'));
            return let_go_loop(kind, n, [&] {
                encoding::xml::writer w{io::writer(io::discard)};
                for (size_t k = 0; k < 1000; ++k) {
                    w.start(name);
                    sink += w.flush().has_value();
                }
            });
        }
        if (!std::strcmp(kind, "xmlattrs")) {
            vector<string> names;
            for (size_t k = 0; k < 10000; ++k) {
                names.push_back(string("attribute_" + std::to_string(k)));
            }
            const string e("e");
            const string value("v");
            return let_go_loop(kind, n, [&] {
                encoding::xml::writer w{io::writer(io::discard)};
                w.start(e);
                for (size_t k = 0; k < names.size(); ++k) {
                    w.attribute(names[k], value);
                    if ((k + 1) % 100 == 0) {
                        sink += w.flush().has_value();
                    }
                }
            });
        }
        std::fprintf(stderr, "json: no letgo case called %s\n", kind);
        return 2;
    }
}

int main(int argc, char** argv) {
    const char* variant = argc > 1 ? argv[1] : "sgcl";
    if (!bench::has_variant(variant, {"sgcl"})) {
        std::fprintf(stderr, "usage: json sgcl [parse|write|pretty|tokens|skip|load|save|fields|...] [corpus] [seconds]\n");
        return 2;
    }
    const char* op = argc > 2 ? argv[2] : "parse";
    const char* corpus = argc > 3 ? argv[3] : "twitter";
    double seconds = argc > 4 ? std::atof(argv[4]) : 2.0;
    long count = 0;
    double ns = 0;
    size_t bytes = 0;
    if (!std::strcmp(op, "parse") || !std::strcmp(op, "jsonc") || !std::strcmp(op, "json5") || !std::strcmp(op, "path") || !std::strcmp(op, "pathfilter") || !std::strcmp(op, "write") || !std::strcmp(op, "pretty") || !std::strcmp(op, "tokens") || !std::strcmp(op, "skip") || !std::strcmp(op, "load") || !std::strcmp(op, "save") || !std::strcmp(op, "fields") || !std::strcmp(op, "walk") || !std::strcmp(op, "stream") || !std::strcmp(op, "jsoncstream") || !std::strcmp(op, "streamasync")) {
        string text(corpus_text(corpus));
        bytes = text.size();
        if (!std::strcmp(op, "parse")) {
            ns = timed(seconds, count, [&] { sink += json::parse(text)->size(); });
        } else if (!std::strcmp(op, "jsonc") || !std::strcmp(op, "json5")) {
            json::options o;
            o.comments = o.trailing_commas = true;
            o.json5 = !std::strcmp(op, "json5");
            ns = timed(seconds, count, [&] { sink += json::parse(text, o)->size(); });
        } else if (!std::strcmp(op, "stream") || !std::strcmp(op, "jsoncstream")) {
            json::options o;
            o.comments = o.trailing_commas = !std::strcmp(op, "jsoncstream");
            ns = timed(seconds, count, [&] {
                tracked_ptr<PieceReader> in(make_tracked<PieceReader>(PieceReader{text.data(), text.size(), 4096}));
                sink += json::parse(io::reader(in), o)->size();
            });
        } else if (!std::strcmp(op, "streamasync")) {
            ns = timed(seconds, count, [&] {
                tracked_ptr<AsyncPieceReader> in(make_tracked<AsyncPieceReader>(AsyncPieceReader{text.data(), text.size(), 1024}));
                sink += json::parse(io::reader(in))->size();
            });
        } else if (!std::strcmp(op, "path") || !std::strcmp(op, "pathfilter")) {
            json tree = json::parse(text).value();
            auto q = encoding::json_path::parse(string(!std::strcmp(op, "path") ? "$..user.screen_name" : "$.statuses[?@.retweet_count > 0 && @.user.followers_count > 100].id")).value();
            ns = timed(seconds, count, [&] { sink += q.select(tree).size(); });
        } else if (!std::strcmp(op, "write") || !std::strcmp(op, "pretty")) {
            json tree = json::parse(text).value();
            auto& style = !std::strcmp(op, "pretty") ? json::pretty : json::compact;
            ns = timed(seconds, count, [&] { sink += tree.to_string(style).size(); });
        } else if (!std::strcmp(op, "load") || !std::strcmp(op, "save")) {
            std::string path = bench_file();
            {
                std::ofstream f(path, std::ios::binary);
                f << std::string_view(text.as_string_view()) << '\n';
            }
            string where(path);
            if (!std::strcmp(op, "load")) {
                ns = timed(seconds, count, [&] { sink += json::load(where)->size(); });
            } else {
                json tree = json::parse(text).value();
                ns = timed(seconds, count, [&] { sink += tree.save(where).has_value(); });
            }
            std::remove(path.c_str());
        } else if (!std::strcmp(op, "fields")) {
            json tree = json::parse(text).value();
            const string none("-");
            ns = timed(seconds, count, [&] {
                uint64_t n = 0;
                for (const json& s : tree["statuses"].elements()) {
                    n += uint64_t(s["retweet_count"].as_int(0)) + uint64_t(s["user"]["followers_count"].as_int(0));
                    n += s["id"].as_uint(0) & 0xff;
                    n += s["favorited"].as_bool(false);
                        const auto& text = s["text"];
                    n += (text.is_string() ? text.as_string() : none).size();
                    n += uint64_t(s["user"]["utc_offset"].as_double(0));
                }
                sink += n;
            });
        } else if (!std::strcmp(op, "walk")) {
            json tree = json::parse(text).value();
            ns = timed(seconds, count, [&] {
                uint64_t n = 0;
                std::vector<const json*> stack{&tree};
                while (!stack.empty()) {
                    const json& v = *stack.back();
                    stack.pop_back();
                    switch (v.type()) {
                        case json::kind::number: n += uint64_t(v.as_int(0)) + uint64_t(v.as_double(0)); break;
                        case json::kind::string: n += v.as_string().size(); break;
                        case json::kind::boolean: n += v.as_bool(false); break;
                        case json::kind::array:
                            for (const json& e : v.elements()) {
                                stack.push_back(&e);
                            }
                            break;
                        case json::kind::object:
                            for (const auto& m : v.members()) {
                                n += m.key.size();
                                stack.push_back(&m.value);
                            }
                            break;
                        default: break;
                    }
                }
                sink += n;
            });
        } else if (!std::strcmp(op, "tokens")) {
            ns = timed(seconds, count, [&] {
                json::reader r(text);
                size_t n = 0;
                while (auto t = r.next()) {
                    n += t->text().size();
                }
                sink += n;
            });
        } else {
            ns = timed(seconds, count, [&] {
                json::reader r(text);
                sink += r.skip();
            });
        }
    } else if (!std::strcmp(op, "letgo")) {
        return let_go(corpus, argc > 4 ? size_t(std::atol(argv[4])) : 200);
    } else if (!std::strcmp(op, "qpencode") || !std::strcmp(op, "qpdecode")) {
        const size_t kib = size_t(std::atol(corpus));
        const std::string text = qp_text(kib ? kib : 1024);
        constexpr size_t Piece = 8192;
        if (!std::strcmp(op, "qpencode")) {
            bytes = text.size();
            ns = timed(seconds, count, [&] {
                io::buffer out;
                auto e = encoding::quoted_printable::standard.encoder_to(io::writer(out));
                for (size_t at = 0; at < text.size(); at += Piece) {
                    const size_t k = std::min(Piece, text.size() - at);
                    (void)e.write(span<const byte>(reinterpret_cast<const byte*>(text.data()) + at, k));
                }
                (void)e.close();
                sink += out.size();
            });
        } else {
            const string encoded(encoding::quoted_printable::standard.encode(std::string_view(text)));
            bytes = text.size();
            std::vector<byte> buf(Piece);
            ns = timed(seconds, count, [&] {
                tracked_ptr<PieceReader> in(make_tracked<PieceReader>(PieceReader{encoded.data(), encoded.size(), Piece}));
                auto d = encoding::quoted_printable::standard.decoder_from(io::reader(in));
                size_t got = 0;
                for (;;) {
                    auto r = d.read(span<byte>(buf.data(), buf.size()));
                    if (!r || !*r) {
                        break;
                    }
                    got += *r;
                }
                if (got != text.size()) {
                    std::fprintf(stderr, "json: qpdecode read %zu bytes of %zu\n", got, text.size());
                    std::exit(1);
                }
                sink += got;
            });
        }
    } else if (!std::strcmp(op, "tokenwrite")) {
        size_t n = size_t(std::atol(corpus));
        auto rs = records(n ? n : 10000);
        bytes = encoding::json::stringify(rs)->size() + 1;   // the writer's line ending after the value
        const string id("id"), name("name"), email("email"), score("score"), active("active"), tags("tags");
        ns = timed(seconds, count, [&] {
            io::buffer out;
            json::writer w{io::writer(out)};
            w.begin_array();
            for (const record& r : rs) {
                w.begin_object().key(id).value(r.id).key(name).value(r.name).key(email).value(r.email);
                w.key(score).value(r.score).key(active).value(r.active).key(tags).begin_array();
                for (const string& t : r.tags) {
                    w.value(t);
                }
                w.end_array().end_object();
            }
            w.end_array();
            (void)w.flush();
            sink += out.size();
        });
    } else if (!std::strcmp(op, "typed") || !std::strcmp(op, "stringify")) {
        size_t n = size_t(std::atol(corpus));
        auto rs = records(n ? n : 10000);
        string text = encoding::json::stringify(rs).value();
        bytes = text.size();
        if (!std::strcmp(op, "typed")) {
            ns = timed(seconds, count, [&] { sink += encoding::json::parse<vector<record>>(text)->size(); });
        } else {
            ns = timed(seconds, count, [&] { sink += encoding::json::stringify(rs)->size(); });
        }
    } else if (!std::strcmp(op, "typeddeep") || !std::strcmp(op, "stringifydeep") || !std::strcmp(op, "asdeep")) {
        const size_t n = size_t(std::atol(corpus)) ? size_t(std::atol(corpus)) : 250;
        tracked_ptr<deep_link> l = deep_links(n);
        const string text = encoding::json::stringify(*l).value();
        bytes = text.size();
        // the case's input has its depth: n records, each inside the one above
        size_t depth = 0;
        for (auto r = encoding::json::parse<deep_link>(text); r && depth == 0;) {
            depth = 1;
            for (const deep_link* p = &*r; !p->next.empty(); p = p->next[0].get()) {
                ++depth;
            }
        }
        if (depth != n) {
            std::fprintf(stderr, "json: %s read %zu levels of %zu\n", op, depth, n);
            std::exit(1);
        }
        if (!std::strcmp(op, "typeddeep")) {
            ns = timed(seconds, count, [&] { sink += size_t(encoding::json::parse<deep_link>(text)->value); });
        } else if (!std::strcmp(op, "stringifydeep")) {
            ns = timed(seconds, count, [&] { sink += encoding::json::stringify(*l)->size(); });
        } else {
            const json dom = json::parse(text).value();
            ns = timed(seconds, count, [&] { sink += size_t(dom.as<deep_link>()->value); });
        }
    } else if (!std::strcmp(op, "stringifyrows")) {
        const size_t n = size_t(std::atol(corpus)) ? size_t(std::atol(corpus)) : 10000;
        vector<row_record> rs;
        for (const record& r : records(n)) {
            rs.push_back(row_record{r.id, r.name, r.email, r.score, r.active});
        }
        const string text = encoding::json::stringify(rs).value();
        bytes = text.size();
        // the case's input has its property: n records of five members
        auto back = encoding::json::parse(text.as_string_view()).value();
        if (back.size() != n || back[0].size() != 5) {
            std::fprintf(stderr, "json: stringifyrows wrote %zu records\n", size_t(back.size()));
            std::exit(1);
        }
        ns = timed(seconds, count, [&] { sink += encoding::json::stringify(rs)->size(); });
    } else if (!std::strcmp(op, "stringifynames") || !std::strcmp(op, "stringifynamesview")) {
        const size_t n = size_t(std::atol(corpus)) ? size_t(std::atol(corpus)) : 1000;
        names_bag b;
        for (size_t i = 0; i < n; ++i) {
            b.names.push_back("name-of-the-element-" + std::to_string(1000000 + i));
        }
        const bool view = !std::strcmp(op, "stringifynamesview");
        const mapper_view<std::string> sized([](const std::string& s) { return int64_t(s.size()); });
        const mapper_view<names_bag> by = view ? mapper_view<names_bag>({{"names", &names_bag::names, sized}}) : mapper_view<names_bag>({{"names", &names_bag::names}});
        const string text = encoding::json::stringify(b, by).value();
        bytes = text.size();
        // the case's input has its property: n names, written as lengths or texts
        auto back = encoding::json::parse(text.as_string_view()).value();
        if (back["names"].size() != n || back["names"][0].is_string() == view) {
            std::fprintf(stderr, "json: %s wrote %zu names\n", op, size_t(back["names"].size()));
            std::exit(1);
        }
        ns = timed(seconds, count, [&] { sink += encoding::json::stringify(b, by)->size(); });
    } else if (!std::strcmp(op, "stringifypairs")) {
        const size_t n = size_t(std::atol(corpus)) ? size_t(std::atol(corpus)) : 1000;
        pairs_bag b;
        for (size_t i = 0; i < n; ++i) {
            b.pairs.emplace_back("name-of-the-element-" + std::to_string(1000000 + i), int64_t(i));
        }
        const mapper_view<pairs_bag> by({{"pairs", &pairs_bag::pairs}});
        const string text = encoding::json::stringify(b, by).value();
        bytes = text.size();
        // the case's input has its property: n pairs, each a name and its number
        auto back = encoding::json::parse(text.as_string_view()).value();
        if (back["pairs"].size() != n || back["pairs"][1].size() != 2 || back["pairs"][1][1].as_int(0) != 1) {
            std::fprintf(stderr, "json: stringifypairs wrote %zu pairs\n", size_t(back["pairs"].size()));
            std::exit(1);
        }
        ns = timed(seconds, count, [&] { sink += encoding::json::stringify(b, by)->size(); });
    } else if (!std::strcmp(op, "stringifynumbers") || !std::strcmp(op, "stringifynumbersview")) {
        const size_t n = size_t(std::atol(corpus)) ? size_t(std::atol(corpus)) : 1000;
        numbers_bag b;
        for (size_t i = 0; i < n; ++i) {
            b.numbers.push_back(int64_t(1000000 + i * 7919));
        }
        const bool view = !std::strcmp(op, "stringifynumbersview");
        const mapper_view<int64_t> next([](const int64_t& v) { return v + 1; });
        const mapper_view<numbers_bag> by = view ? mapper_view<numbers_bag>({{"numbers", &numbers_bag::numbers, next}}) : mapper_view<numbers_bag>({{"numbers", &numbers_bag::numbers}});
        const string text = encoding::json::stringify(b, by).value();
        bytes = text.size();
        // the case's input has its property: n numbers, each one more under the view
        auto back = encoding::json::parse(text.as_string_view()).value();
        if (back["numbers"].size() != n || back["numbers"][0].as_int(0) != (view ? 1000001 : 1000000)) {
            std::fprintf(stderr, "json: %s wrote %zu numbers\n", op, size_t(back["numbers"].size()));
            std::exit(1);
        }
        ns = timed(seconds, count, [&] { sink += encoding::json::stringify(b, by)->size(); });
    } else if (!std::strcmp(op, "stringifymap")) {
        const size_t n = size_t(std::atol(corpus)) ? size_t(std::atol(corpus)) : 1000;
        const map<string, int64_t> m = key_map(n);
        const string text = encoding::json::stringify(m).value();
        bytes = text.size();
        // the case's input has its property: n entries, written sorted
        auto back = encoding::json::parse(text.as_string_view()).value();
        if (m.size() != n || back.size() != n) {
            std::fprintf(stderr, "json: stringifymap wrote %zu entries of %zu\n", size_t(back.size()), n);
            std::exit(1);
        }
        ns = timed(seconds, count, [&] { sink += encoding::json::stringify(m)->size(); });
    } else if (!std::strcmp(op, "stringifymapcode")) {
        const size_t n = size_t(std::atol(corpus)) ? size_t(std::atol(corpus)) : 1000;
        const auto m = code_key_map(n);
        const string text = encoding::json::stringify(m).value();
        bytes = text.size();
        // the case's input has its property: n entries, written sorted, the
        // text stringifymap's
        auto back = encoding::json::parse(text.as_string_view()).value();
        if (m.size() != n || back.size() != n || text != encoding::json::stringify(key_map(n)).value()) {
            std::fprintf(stderr, "json: stringifymapcode wrote %zu entries of %zu, or not stringifymap's text\n", size_t(back.size()), n);
            std::exit(1);
        }
        ns = timed(seconds, count, [&] { sink += encoding::json::stringify(m)->size(); });
    } else if (!std::strcmp(op, "typedseq")) {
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
            const string text = encoding::json::stringify(*head).value();
            bytes = text.size();
            // the case's input has its property: 20 links, the innermost
            // holding the 1000 records
            auto back = encoding::json::parse<seq_link<C>>(text.as_string_view()).value();
            size_t links = 1;
            const seq_link<C>* q = &back;
            for (; q->next; q = q->next.get()) {
                ++links;
            }
            if (links != Links || q->items.size() != 1000) {
                std::fprintf(stderr, "json: typedseq read %zu links and %zu records\n", links, size_t(q->items.size()));
                std::exit(1);
            }
            ns = timed(seconds, count, [&] { sink += size_t(bool(encoding::json::parse<seq_link<C>>(text.as_string_view())->next)); });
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
            std::fprintf(stderr, "json: typedseq of no kind called %s\n", corpus);
            return 2;
        }
    } else if (!std::strcmp(op, "typedmap")) {
        const size_t n = size_t(std::atol(corpus)) ? size_t(std::atol(corpus)) : 10000;
        std::string t = "[";
        for (size_t i = 0; i < n; ++i) {
            t += i ? ",{" : "{";
            for (int k = 0; k < 8; ++k) {
                t += (k ? ",\"k" : "\"k") + std::to_string(k) + "\":" + std::to_string(i + size_t(k));
            }
            t += "}";
        }
        t += "]";
        const string text(t);
        bytes = text.size();
        ns = timed(seconds, count, [&] { sink += encoding::json::parse<vector<map<string, int64_t>>>(text)->size(); });
    } else if (!std::strcmp(op, "typedmixed")) {
        const size_t n = size_t(std::atol(corpus)) ? size_t(std::atol(corpus)) : 10000;
        const string text = encoding::json::stringify(mixed_records(n)).value();
        bytes = text.size();
        // the case's input has its property: n records, each with four ids,
        // four attributes and four kids
        auto back = encoding::json::parse<vector<mixed_record>>(text).value();
        if (back.size() != n || back[n - 1].ids.size() != 4 || back[n - 1].attrs.size() != 4 || back[n - 1].kids.size() != 4 || !back[n - 1].kids[3]) {
            std::fprintf(stderr, "json: typedmixed read %zu records, not %zu of four ids, attributes and kids\n", size_t(back.size()), n);
            std::exit(1);
        }
        ns = timed(seconds, count, [&] { sink += encoding::json::parse<vector<mixed_record>>(text)->size(); });
    } else if (!std::strcmp(op, "csv") || !std::strcmp(op, "csvwrite") || !std::strcmp(op, "csvtyped") || !std::strcmp(op, "csvstream")) {
        size_t n = size_t(std::atol(corpus));
        // the records die in this block, as Go's do: the cases measure the
        // reading and the writing, not 10 000 records held to the end
        // (2.2 MB of managed memory in csvstream's peak, DESIGN 878, 879)
        vector<vector<string>> rows;
        string text = [&] {
            auto rs = records(n ? n : 10000);
            std::string t = "id,name,email,score,active\n";
            for (auto& r : rs) {
                t += std::to_string(r.id) + "," + std::string(r.name.as_string_view()) + "," + std::string(r.email.as_string_view()) + "," + std::string(encoding::json(r.score).to_string().as_string_view()) + "," + (r.active ? "true" : "false") + "\n";
            }
            if (!std::strcmp(op, "csvwrite")) {
                for (auto& r : rs) {
                    rows.push_back({to_string(r.id), r.name, r.email, encoding::json(r.score).to_string(), string(r.active ? "true" : "false")});
                }
            }
            return string(t);
        }();
        bytes = text.size();
        if (!std::strcmp(op, "csv")) {
            ns = timed(seconds, count, [&] {
                encoding::csv::reader r(text);
                size_t fields = 0;
                while (auto row = r.next()) {
                    fields += row->size();
                }
                sink += fields;
            });
        } else if (!std::strcmp(op, "csvstream")) {
            ns = timed(seconds, count, [&] {
                tracked_ptr<PieceReader> in(make_tracked<PieceReader>(PieceReader{text.data(), text.size(), 4096}));
                encoding::csv::reader r{io::reader(in)};
                size_t fields = 0;
                while (auto row = r.next()) {
                    fields += row->size();
                }
                sink += fields;
            });
        } else if (!std::strcmp(op, "csvtyped")) {
            ns = timed(seconds, count, [&] {
                encoding::csv::reader r(text);
                size_t k = 0;
                while (auto row = r.read<row_record>()) {
                    k += size_t(row->id);
                }
                sink += k;
            });
        } else {
            ns = timed(seconds, count, [&] {
                io::buffer out;
                io::writer w = out;
                encoding::csv::writer cw(w);
                for (auto& r : rows) {
                    cw.write(r);
                }
                (void)cw.flush();
                sink += out.size();
            });
        }
    } else {
        std::fprintf(stderr, "json: no op called %s\n", op);
        return 2;
    }
    std::printf("%s op=%s corpus=%s count=%ld ns/op=%.0f MB/s=%.0f\n", variant, op, corpus, count, ns, double(bytes) / ns * 1e3);
    return 0;
}
