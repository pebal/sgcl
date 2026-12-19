//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// cbor::decode of a program's object graph on any bytes, and the tools over
// describe on what it reads. The first byte picks the type (a graph of
// nodes with shared objects and cycles through tags 28 and 29, or a record
// of every kind of field) and the options; the rest is the input, read from
// a buffer of exactly its size (ASan sees a read past it). What must hold: a
// value refused is refused at an offset within the input; a value read
// encodes, the bytes decode to a value deep_equal to it with the same
// deep_hash (a hash set's or map's elements may come back in another order:
// a cycle entered elsewhere), and encode again to the same bytes; clone
// gives a value deep_equal to it with the same deep_hash, no field
// differing (diff_fields empty) and the same debug_string; validate and
// json_schema::of run without a fault. And the walks below their first 32
// levels, by frames (package 1493): the read by calls for the first 32
// levels and the read by frames from the first (the hook of
// encoding/detail/typed_walks.h) give the same value or the same failure
// (its code, place, path and words), and so do the two writes; with the
// mode's bit 16 the input lies under 40 records of the type, so that its
// value is read 80 levels down by frames either way. How many such inputs
// reached the frames, read past the 40 records or refused inside the
// input, is printed at the run's end, and a run of 1000 of them or more
// reaching none fails. The graph tools' walks of lists, sets and maps by
// calls and by kept places from the first level (the hook of
// encoding/detail/graph.h, package 1504) give the same debug_string,
// deep_hash, deep_equal, diff_fields, validate and cbor::encode. With the
// mode's bit 32 the rest of the input is a case of the generator of walks
// (tests/encoding/graph_generated.h, package 1504 round 5): its first 32 bytes
// the tool, the getter, the moment and the change, the rest the shape; the
// property holds (a strict case throws the tool's std::logic_error, no case
// reads a destroyed object); how many such cases fired and how many were
// strict is printed at the run's end, and a run of 1000 of them or more with
// none strict fails. A case's two values are built with the memory meter
// paused (their size follows the case's budget, not the input's length); the
// walks over them are metered under the row of tests/fuzz/memory_bounds.txt.
// And a view of the call of named entries over kinds' pair (a value that is
// no record, DESIGN 1528): the read under it by calls and by frames gives
// the same value or the same failure, and a value read so encodes under it
// to a map of the entries that decodes to a value deep_equal to it, which
// encodes again to as many bytes.
// And the tools under value forms over a number and over a text (DESIGN
// 1653): a number read by its half, a text by its length, over the value and
// a copy whose numbers and texts are changed to others of the same form:
// deep_equal, the same deep_hash, diff_fields empty; then one number to
// another form: not deep_equal and diff_fields not empty. Everywhere
// diff_fields is empty exactly where deep_equal answers true, and
// deep_equal's true means one deep_hash; by calls and by kept places. With
// the mode's bit 64 (and not 32) the value is built from the bytes
// themselves, so that every such input reaches these checks.
// Built with libFuzzer (tests/fuzz/run.sh tests/encoding/fuzz/graph_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/core/sorted_set.h>
#include <sgcl/encoding/detail/typed_walks.h>
#include <sgcl/encoding/detail/graph.h>
#include <sgcl/encoding/encoding.h>
#include <tests/encoding/graph_generated.h>
#include <tests/fuzz/input.h>
#include <tests/fuzz/memory.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <type_traits>

namespace {
    using namespace sgcl;
    using namespace sgcl::encoding;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    struct node;

    // A set ordered by what its pointers lead to: clone must fill an
    // element's object before the set takes it
    struct by_name {
        bool operator()(const tracked_ptr<node>& a, const tracked_ptr<node>& b) const noexcept;
    };

    struct node {
        string name;
        int64_t n = 0;
        vector<tracked_ptr<node>> next;
        tracked_ptr<node> back;
        map<string, tracked_ptr<node>> named;
        set<tracked_ptr<node>> linked;   // a set of pointers: deep_equal's tentative matches, clone's staged sets
        sorted_set<tracked_ptr<node>, by_name> ordered;

        void describe(field_list& f) {
            f.add("name", name).number(1).length(0, 8);
            f.add("n", n).number(2).min(-5).max(5);
            f.add("next", next).number(3);
            f.add("back", back).number(4);
            f.add("named", named).number(5);
            f.add("linked", linked).number(6);
            f.add("ordered", ordered).number(7);
        }
    };

    bool by_name::operator()(const tracked_ptr<node>& a, const tracked_ptr<node>& b) const noexcept {
        if (!a || !b) {
            return !a && b;
        }
        return a->name.as_string_view() < b->name.as_string_view();
    }

    enum class color { red, green, blue };

    struct kinds {
        bool flag = false;
        int32_t small = 0;
        uint64_t big = 0;
        double real = 0;
        float single = 0;
        vector<byte> raw;
        map<int64_t, string> by_number;
        pair<int32_t, string> both;
        optional<int32_t> maybe;
        variant<int32_t, string> plain;
        optional<variant<string, int32_t>> pick;
        color c = color::red;
        set<string> tags;
        tracked_ptr<kinds> inner;

        void describe(field_list& f) {
            f.add("flag", flag).number(1);
            f.add("small", small).number(2);
            f.add("big", big).number(3);
            f.add("real", real).number(4);
            f.add("single", single).number(5);
            f.add("raw", raw).number(6);
            f.add("by_number", by_number).number(7);
            f.add("both", both).number(8);
            f.add("maybe", maybe).number(9);
            f.add("plain", plain).number(10);
            f.add("pick", pick).number(11).oneof({"name", "num"}, {20, 21});
            f.add("c", c).number(12).names({"red", "green", "blue"});
            f.add("tags", tags).number(13);
            f.add("inner", inner).number(14);
        }
    };

    // The inputs under 40 records (mode bit 16), and those of them whose
    // read reached the frames below the 32 levels of calls: past the 40
    // records' bytes, read or refused inside the input
    struct Reach {
        size_t wrapped = 0, reached = 0;
    };
    Reach reach;
    constexpr size_t ReachInputs = 1000;

    void report_reach() {
        std::fprintf(stderr, "graph_fuzz: %zu inputs under 40 records, %zu of them read by frames past the records\n", reach.wrapped, reach.reached);
        if (reach.wrapped >= ReachInputs && reach.reached == 0) {
            __builtin_trap();
        }
    }

    // The generator's cases (mode bit 32): how many, fired, strict
    struct Generated {
        size_t cases = 0, fired = 0, strict = 0;
    };
    Generated generated;

    void report_generated() {
        std::fprintf(stderr, "graph_fuzz: %zu generated walks, %zu fired, %zu strict\n", generated.cases, generated.fired, generated.strict);
        if (generated.cases >= ReachInputs && generated.strict == 0) {
            __builtin_trap();
        }
    }

    // One case of the generator on the input's bytes (no copy: the source
    // reads them where they lie)
    void generated_walk(const uint8_t* data, size_t size) {
        static const bool reported = std::atexit(report_generated) == 0;
        (void)reported;
        // the two values a case builds follow its budget, not the input's
        // length: built unmetered, walked metered
        graph_generated::building = [](bool on) { sgcl_fuzz_memory_pause(on); };
        // GRAPH_GENERATED_TRACE=1: the case's lines on stderr (a crash's
        // input replayed names its case)
        static const bool traced = graph_generated::trace_cases = std::getenv("GRAPH_GENERATED_TRACE") != nullptr;
        (void)traced;
        graph_generated::source src = graph_generated::source::of(data, size);
        const graph_generated::outcome o = graph_generated::run_case(src);
        ++generated.cases;
        generated.fired += o.d.cls != graph_generated::c_not_fired;
        generated.strict += o.d.cls == graph_generated::c_strict;
        if (o.violation) {
            std::fprintf(stderr, "graph_fuzz: %s: %s\n", graph_generated::describe_case(o).c_str(), o.why.c_str());
            __builtin_trap();
        }
    }

    template<class T>
    std::string outcome(const expected<T, cbor::error>& r) {
        if (!r) {
            return "error " + std::to_string(int(r.error().code())) + " at " + std::to_string(r.error().offset()) + " " + std::string(r.error().path().as_string_view()) + ": "
                   + std::string(r.error().message().as_string_view());
        }
        auto b = cbor::encode(*r);
        if (!b) {
            return "unwritable " + std::string(b.error().message().as_string_view());
        }
        return std::string(reinterpret_cast<const char*>(b->data()), b->size());
    }

    // The read and the write by calls for their first levels and by frames
    // from the first: the same failure, or values deep_equal (a set of
    // pointers orders its elements by their objects' addresses, which two
    // reads give apart: the bytes of two reads may differ in that order
    // alone); and the same value written the same bytes both ways
    template<class T>
    void both_ways(span<const byte> in, const cbor::options& o, const expected<T, cbor::error>& by_calls) {
        bool& hook = sgcl::encoding::detail::typed_walks_by_frames;
        hook = true;
        auto by_frames = cbor::decode<T>(in, o);
        std::string frames_w;
        if (by_calls) {
            auto w = cbor::encode(*by_calls);
            frames_w = w ? std::string(reinterpret_cast<const char*>(w->data()), w->size()) : std::string("unwritable");
        }
        hook = false;
        check(bool(by_frames) == bool(by_calls));
        if (!by_calls) {
            check(outcome(by_frames) == outcome(by_calls));
            return;
        }
        check(deep_equal(*by_frames, *by_calls));
        auto w = cbor::encode(*by_calls);
        check(frames_w == (w ? std::string(reinterpret_cast<const char*>(w->data()), w->size()) : std::string("unwritable")));
    }

    // kinds' pair through a read-write view of named entries: a map of
    // them read and written, an array read as the pair plainly
    using kinds_pair = decltype(kinds::both);

    void viewed(span<const byte> in) {
        const mapper<kinds_pair> pv({{"n", &kinds_pair::first, &kinds_pair::first}, {"s", &kinds_pair::second, &kinds_pair::second}});
        bool& hook = sgcl::encoding::detail::typed_walks_by_frames;
        hook = false;
        auto by_calls = cbor::decode<kinds>(in, pv);   // the default options: no form of a view with options
        hook = true;
        auto by_frames = cbor::decode<kinds>(in, pv);
        hook = false;
        check(bool(by_calls) == bool(by_frames));
        if (!by_calls) {
            check(outcome(by_calls) == outcome(by_frames));
            check(by_calls.error().offset() <= in.size());
            return;
        }
        check(deep_equal(*by_calls, *by_frames));
        auto b = cbor::encode(*by_calls, pv);
        check(bool(b));
        sgcl_fuzz::exact copy(b->data(), b->size());
        auto back = cbor::decode<kinds>(copy.bytes(), pv);
        check(bool(back) && deep_equal(*back, *by_calls));
        auto b2 = cbor::encode(*back, pv);
        check(bool(b2) && b2->size() == b->size());
    }

    // What the graph tools give over v (and its clone c), as one text
    template<class T>
    std::string tools_text(const T& v, const T& c) {
        std::string s = std::string(debug_string(v).as_string_view()) + "\n" + std::to_string(deep_hash(v)) + "\n" + std::to_string(deep_equal(c, v)) + "\n";
        for (const field_change& f : diff_fields(v, c)) {
            s += std::string(f.path.as_string_view()) + "\n";
        }
        for (const error& e : validate(v)) {
            s += std::string(e.path().as_string_view()) + " " + std::string(e.message().as_string_view()) + "\n";
        }
        auto w = cbor::encode(v);
        s += w ? std::string(reinterpret_cast<const char*>(w->data()), w->size()) : std::string("unwritable");
        return s;
    }

    // The forms: a number by its half, a text by its length
    int32_t half_of(const int32_t& n) {
        return n >> 1;
    }
    int64_t wide_half_of(const int64_t& n) {
        return n >> 1;
    }
    size_t length_of(const string& s) {
        return s.size();
    }

    // The views, made once: handles, so in a managed object under a root
    struct form_views {
        mapper_view<string> text{length_of};
        mapper_view<int64_t> wide{wide_half_of};
        mapper_view<int32_t> half{half_of};
        mapper_view<node> of_node{{"name", &node::name, text}, {"n", &node::n, wide}, {"next", &node::next}, {"back", &node::back},
                                  {"named", &node::named}, {"linked", &node::linked}, {"ordered", &node::ordered}};
        mapper_view<kinds> of_kinds{{"flag", &kinds::flag}, {"small", &kinds::small, half}, {"by_number", &kinds::by_number, text}, {"both", &kinds::both},
                                    {"maybe", &kinds::maybe, half}, {"plain", &kinds::plain}, {"pick", &kinds::pick}, {"tags", &kinds::tags, text},
                                    {"inner", &kinds::inner}};
    };

    const form_views& views_made() {
        static const root_ptr<form_views> views = make_tracked<form_views>();
        return *views;
    }

    const mapper_view<string>& text_form() {
        return views_made().text;
    }

    const mapper_view<node>& forms_of(const tracked_ptr<node>*) {
        return views_made().of_node;
    }

    const mapper_view<kinds>& forms_of(const kinds*) {
        return views_made().of_kinds;
    }

    // Another text of the same length: each character by its pair (so two
    // texts stay two)
    string other_text(const string& s) {
        std::string t(s.as_string_view());
        for (char& c : t) {
            c = char(c ^ 1);
        }
        return string(t);
    }

    // Every number and text a view of forms_of reads by its form (but a
    // node's name, which orders a set) by another of the same form; each
    // object once
    void same_forms(tracked_ptr<node>& v) {
        set<tracked_ptr<node>> seen;
        vector<tracked_ptr<node>> todo;
        auto reach = [&](const tracked_ptr<node>& n) {
            if (n && seen.insert(n).second) {
                todo.push_back(n);
            }
        };
        reach(v);
        while (!todo.empty()) {
            const tracked_ptr<node> n = todo.back();
            todo.pop_back();
            n->n ^= 1;
            for (const auto& e : n->next) {
                reach(e);
            }
            reach(n->back);
            for (const auto& e : n->named) {
                reach(e.second);
            }
            for (const auto& e : n->linked) {
                reach(e);
            }
            for (const auto& e : n->ordered) {
                reach(e);
            }
        }
    }

    void same_forms(kinds& v) {
        set<tracked_ptr<kinds>> seen;
        for (kinds* k = &v; k; k = k->inner && seen.insert(k->inner).second ? k->inner.get() : nullptr) {
            k->small ^= 1;
            for (auto&& e : k->by_number) {
                e.second = other_text(e.second);
            }
            if (k->maybe) {
                *k->maybe ^= 1;
            }
            set<string> tags;
            for (const string& t : k->tags) {
                tags.insert(other_text(t));
            }
            k->tags = std::move(tags);
        }
    }

    bool another_form(tracked_ptr<node>& v) {
        if (!v) {
            return false;
        }
        v->n ^= 2;
        return true;
    }

    bool another_form(kinds& v) {
        v.small ^= 2;
        return true;
    }

    // deep_equal, deep_hash and diff_fields of one pair under one view
    // agree; what deep_equal says
    template<class T, class V>
    bool agree(const T& a, const T& b, const V& view) {
        const bool same = deep_equal(a, b, view);
        check(diff_fields(a, b, view).empty() == same);
        check(!same || deep_hash(a, view) == deep_hash(b, view));
        return same;
    }

    // The pairs compared under the forms, those of them that the forms
    // alone make equal (some number or text of the copy is another), and the
    // values whose texts went past the characters diff_fields writes again
    struct Formed {
        size_t pairs = 0, apart = 0, referred = 0;
    };
    Formed formed;

    void report_formed() {
        std::fprintf(stderr, "graph_fuzz: %zu pairs under value forms, %zu of them equal by the forms alone; %zu values with texts by references\n", formed.pairs,
                     formed.apart, formed.referred);
        if (formed.pairs >= ReachInputs && formed.apart == 0) {
            __builtin_trap();
        }
    }

    void formed_reported() {
        static const bool reported = std::atexit(report_formed) == 0;
        (void)reported;
    }

    // diff_fields' texts of v (DESIGN 1655): debug_string's of it; under
    // many changes at once whole in each while the objects written again are
    // few, then references, each to an earlier change of which the text
    // holds the object whole
    template<class T, class V>
    void texts_of(const T& v, const V& view) {
        constexpr size_t Changes = 24;
        const string whole = debug_string(v, view);
        vector<T> many;
        for (size_t i = 0; i < Changes; ++i) {
            many.push_back(v);
        }
        const auto d = diff_fields(vector<T>(), many, view);
        check(d.size() == Changes && d[0].after == whole);
        bool referred = false;
        size_t sum = 0;
        for (size_t i = 0; i < d.size(); ++i) {
            const std::string_view t = d[i].after.as_string_view();
            sum += t.size();
            if (t == whole.as_string_view()) {
                continue;
            }
            referred = true;
            check(t.find("#(/") != t.npos);
            if constexpr (std::is_same_v<T, tracked_ptr<node>>) {
                check(t == "#(/0)#");   // one object, whole in the first text
            }
        }
        if (std::is_same_v<T, tracked_ptr<node>>) {
            check(sum <= 2 * whole.size() + 65536 + Changes * 6);
        }
        check(whole.size() * Changes > 65536 || !referred);
        formed.referred += referred;
    }

    // c: v's clone, changed here. Not metered: some twenty walks one after
    // the other, each holding what its forms gave to its end, so their
    // garbage together is no figure of one walk; a walk's own is held by
    // GraphForms.MemoryOfAWalkUnderAForm (tests/encoding/graph_forms.cpp)
    template<class T>
    void under_forms(const T& v, T& c) {
        const sgcl_fuzz::unmetered off;
        formed_reported();
        const auto& forms = forms_of(&v);
        bool& by_places = sgcl::encoding::detail::graph_walks_by_places;
        same_forms(c);
        ++formed.pairs;
        formed.apart += !deep_equal(v, c);
        for (bool places : {false, true}) {
            by_places = places;
            check(agree(v, c, forms));
            (void)agree(v, c, text_form());
            (void)validate(v, forms);
            texts_of(v, forms);
            by_places = false;
        }
        const string text = debug_string(v, forms);
        by_places = true;
        check(text == debug_string(v, forms));
        by_places = false;
        check(text.size() == debug_string(c, forms).size());   // a hash set's elements may come in another order
        if (another_form(c)) {
            for (bool places : {false, true}) {
                by_places = places;
                check(!agree(v, c, forms));
                by_places = false;
            }
        }
    }

    // A value built from the input's bytes: each step takes what it needs,
    // the end of the input ends it, and no byte is refused
    struct taken {
        span<const byte> in;
        size_t at = 0;

        bool more() const {
            return at < in.size();
        }
        uint8_t next() {
            return more() ? uint8_t(in[at++]) : uint8_t(0);
        }
        string text() {
            std::string t;
            for (int n = next() & 7; n > 0; --n) {
                t += char('a' + (next() & 15));
            }
            return string(t);
        }
    };

    void built(taken& t, kinds& v) {
        kinds* k = &v;
        for (size_t objects = 0; t.more() && objects < 64; ++objects) {
            k->small = int32_t(int8_t(t.next()));
            k->flag = (t.next() & 1) != 0;
            for (int n = t.next() & 15; n > 0; --n) {
                k->by_number[int64_t(t.next())] = t.text();
            }
            for (int n = t.next() & 15; n > 0; --n) {
                k->tags.insert(t.text());
            }
            if (t.next() & 1) {
                k->maybe = int32_t(int8_t(t.next()));
            }
            k->both = {int32_t(t.next()), t.text()};
            k->inner = make_tracked<kinds>();
            k = k->inner.get();
        }
    }

    void built(taken& t, tracked_ptr<node>& v) {
        vector<tracked_ptr<node>> all;
        for (int n = 1 + (t.next() & 31); n > 0; --n) {
            tracked_ptr<node> e = make_tracked<node>();
            e->name = t.text();
            e->n = int8_t(t.next());
            all.push_back(e);
        }
        auto any = [&] { return all[t.next() % all.size()]; };
        for (const tracked_ptr<node>& e : all) {
            for (int n = t.next() & 3; n > 0; --n) {
                e->next.push_back(any());   // shared, and cycles
            }
            switch (t.next() & 3) {
                case 0:
                    e->back = any();
                    break;
                case 1:
                    e->named[t.text()] = any();
                    break;
                case 2:
                    e->linked.insert(any());
                    break;
                default:
                    e->ordered.insert(any());
                    break;
            }
        }
        v = all[0];
    }

    template<class T>
    void run_built(span<const byte> in) {
        taken t{in};
        T v{};
        built(t, v);
        T c = clone(v);
        under_forms(v, c);
    }

    template<class T>
    void run(span<const byte> in, const cbor::options& o) {
        auto v = cbor::decode<T>(in, o);
        both_ways(in, o, v);
        if (!v) {
            check(v.error().offset() <= in.size());
            return;
        }
        auto b = cbor::encode(*v);
        check(bool(b));
        sgcl_fuzz::exact copy(b->data(), b->size());
        cbor::options wide = o;   // invalid UTF-8 read again when it was read
        wide.max_depth = 4096;
        auto back = cbor::decode<T>(copy.bytes(), wide);
        check(bool(back));
        check(deep_equal(*back, *v));
        check(deep_hash(*back) == deep_hash(*v));
        // written again: as many bytes (a hash set's or map's elements may
        // come in another order), which read back to the same value
        auto b2 = cbor::encode(*back);
        check(bool(b2) && b2->size() == b->size());
        sgcl_fuzz::exact copy2(b2->data(), b2->size());
        auto again = cbor::decode<T>(copy2.bytes(), wide);
        check(bool(again) && deep_equal(*again, *v));
        // the tools over describe
        T c = clone(*v);
        check(deep_equal(c, *v));
        check(deep_hash(c) == deep_hash(*v));
        check(diff_fields(*v, c).empty());
        check(debug_string(c).size() == debug_string(*v).size());
        (void)validate(*v);
        // the walks of lists, sets and maps by kept places from the first
        // level: the same answers as by calls
        {
            const std::string calls = tools_text(*v, c);
            bool& by_places = sgcl::encoding::detail::graph_walks_by_places;
            by_places = true;
            const std::string places = tools_text(*v, c);
            by_places = false;
            check(calls == places);
        }
        under_forms(*v, c);
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1 || size > (size_t(1) << 20)) {   // inputs up to 1 MiB (DESIGN 566 point 3: SGCL_FUZZ_MAX_LEN reaches them)
        return 0;
    }
    const uint8_t mode = data[0];
    if (mode & 32) {
        generated_walk(data + 1, size - 1);
        return 0;
    }
    // the rest ends where the input ends: libFuzzer's buffer, no copy
    const span<const byte> in(reinterpret_cast<const byte*>(data) + 1, size - 1);
    if (mode & 64) {
        if (mode & 1) {
            run_built<kinds>(in);
        } else {
            run_built<tracked_ptr<node>>(in);
        }
        return 0;
    }
    cbor::options o;
    o.allow_duplicate_keys = (mode & 2) != 0;
    o.allow_invalid_utf8 = (mode & 4) != 0;
    o.max_depth = (mode & 8) ? 16 : 512;
    if (mode & 16) {
        // the input as the value of the 40th record's pointer (node's back,
        // 4; kinds' inner, 14), 80 levels down: a buffer of exactly its size
        static const bool reported = std::atexit(report_reach) == 0;
        (void)reported;
        std::string deep;
        for (int i = 0; i < 40; ++i) {
            deep += char(0xa1);
            deep += char((mode & 1) ? 14 : 4);
        }
        const size_t prefix = deep.size();
        deep.append(reinterpret_cast<const char*>(data) + 1, size - 1);
        sgcl_fuzz::exact copy(deep.data(), deep.size());
        o.max_depth = 512;
        ++reach.wrapped;
        auto deep_in = copy.bytes();
        if (mode & 1) {
            auto r = cbor::decode<kinds>(deep_in, o);
            reach.reached += r || r.error().offset() >= prefix;
            both_ways(deep_in, o, r);
        } else {
            auto r = cbor::decode<tracked_ptr<node>>(deep_in, o);
            reach.reached += r || r.error().offset() >= prefix;
            both_ways(deep_in, o, r);
        }
    } else if (mode & 1) {
        run<kinds>(in, o);
        viewed(in);
    } else {
        run<tracked_ptr<node>>(in, o);
    }
    static bool schemas = [] {
        (void)json_schema::of<node>();
        (void)json_schema::of<kinds>();
        return true;
    }();
    (void)schemas;
    return 0;
}
