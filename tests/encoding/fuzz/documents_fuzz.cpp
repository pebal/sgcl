//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// JSON and XML documents on any bytes, written and read again, without an
// oracle. The first byte picks the format and the style. What must hold:
//   - a JSON text that parses is written (compact, pretty, with HTML
//     escaped) to a text that parses to an equal value, and writes again
//     to the same text; the writing of one text twice in a row is the
//     same (the block lent by the thread is emptied between calls);
//   - a typed value read from it (a record of a number, a text, a list,
//     a hashed set and a map) is written compact to the text its pretty
//     writing compacts to: a hashed set sorted and written once (compact)
//     and one sorted and written again (pretty) hold the same elements in
//     the same order;
//   - every node meets the invariants of the family of documents
//     (document_invariants.h, DESIGN 785) and a number's as_string() reads
//     back as the same number;
//   - an XML document that parses is written (compact, pretty) to a text
//     that parses to an equal document, and writes again to the same text;
//   - the reader of a JSON stream reads what the text reads, or fails as
//     well, from a source in pieces with a synchronous read or with
//     async_read alone (bit 6 of the first byte; DESIGN 836);
//   - a typed value of records nesting through every kind of container,
//     read from the text and from its document and written again, reads
//     and writes by frames (encoding/detail/typed_walks.h's hook) what it
//     reads and writes by calls, or fails as well: the code, the place, the
//     path and the words, by its description and through a mapper of
//     setters, a getter, a constraint, a value form and representations
//     (DESIGN 1480);
//   - the same of XML: a typed value of records nesting through every kind
//     of level XML has (a vector, a list, a dynamic_array, a set, a fixed
//     array, an optional, a pointer; an attribute, a text, an enum's
//     names), read from the text and from its document and written again,
//     reads and writes by frames what it reads and writes by calls, or
//     fails as well, by its description and through a mapper of a setter
//     that refuses, a getter, a value form and representations (DESIGN
//     1501);
//   - a view of the call of named entries over nest's pair (a value that is
//     no record): the read under it by calls and by frames gives the same
//     outcome, and a value read so is written under it as an object of the
//     entries that reads back to a value written the same (DESIGN 1528);
//   - a record in an optional whose name's constraint check calls a text
//     type's to_text that empties that optional (where the text begins
//     with '!'): by calls and by frames, parse and as, the same outcome,
//     the gone holder's std::logic_error where it fired, and no setter
//     given the destroyed record; how many inputs emptied the holder so is
//     printed at the run's end, a run of 1000 inputs or more with none
//     failing (DESIGN 1543).
// Built with libFuzzer (tests/fuzz/run.sh tests/encoding/fuzz/documents_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <tests/encoding/fuzz/document_invariants.h>
#include <sgcl/concurrent/sorted_set.h>
#include <sgcl/core/dynamic_array.h>
#include <sgcl/core/list.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/variant.h>
#include <sgcl/encoding/detail/typed_walks.h>
#include <sgcl/encoding/encoding.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace {
    using namespace sgcl;
    using namespace sgcl::encoding;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    struct record {
        int64_t n = 0;
        string s;
        vector<double> list;
        set<string> tags;
        map<string, int64_t> counts;

        void describe(field_list& f) {
            f.add("n", n);
            f.add("s", s);
            f.add("list", list);
            f.add("tags", tags);
            f.add("counts", counts);
        }
    };

    // Records inside one another through every kind of level the typed
    // walks have, as deep as the text nests them
    struct nest;

    struct nest_leaf {
        int64_t x = 0;
        void describe(field_list& f) {
            f.add("x", x);
        }
    };

    struct nest_branch {
        tracked_ptr<nest> t;
        void describe(field_list& f);
    };

    // A record a mapper reads and writes as the nest it points to (a value
    // form), described plainly as an object of that pointer
    struct nest_ref {
        tracked_ptr<nest> t;
        void describe(field_list& f);
    };

    struct nest {
        int64_t v = 0;
        vector<tracked_ptr<nest>> kids;
        map<string, tracked_ptr<nest>> named;
        map<int32_t, tracked_ptr<nest>> numbered;
        dynamic_array<tracked_ptr<nest>> made;
        set<string> tags;
        std::array<int32_t, 2> two{};
        std::pair<int32_t, tracked_ptr<nest>> pair;
        optional<int32_t> maybe;
        tracked_ptr<nest> next;
        variant<nest_leaf, nest_branch> alt;
        nest_ref ref;
        double len = 0;
        tracked_ptr<concurrent::sorted_set<int32_t>> cset;   // a concurrent set cannot be moved: by a pointer

        void describe(field_list& f) {
            f.add("v", v);
            f.add("kids", kids);
            f.add("named", named);
            f.add("numbered", numbered);
            f.add("made", made);
            f.add("tags", tags);
            f.add("two", two);
            f.add("pair", pair);
            f.add("maybe", maybe);
            f.add("next", next);
            f.add("alt", alt).tagged("kind", {"leaf", "branch"});
            f.add("ref", ref);
            f.add("len", len);
            f.add("cset", cset);
        }
    };

    void nest_branch::describe(field_list& f) {
        f.add("t", t);
    }

    void nest_ref::describe(field_list& f) {
        f.add("t", t);
    }

    // nest through a mapper: a constraint on v, next through a setter (it
    // refuses a nest of v 7) and a getter giving its value, ref through
    // its value form, len through its representations ({"pt": x} or
    // {"in": x})
    mapper<nest> nest_mapper() {
        auto as_ref = mapper<nest_ref>([](nest_ref& r, const tracked_ptr<nest>& t) { r.t = t; }, [](const nest_ref& r) { return r.t; });
        auto length = mapper<double>({{"pt", [](double& v, double x) { v = x; }, [](double v) { return v; }}, {"in", [](double& v, double x) { v = x * 72; }}});
        return mapper<nest>({
            {"v", &nest::v, &nest::v, {.min = -1000, .max = 1000}},
            {"kids", &nest::kids, &nest::kids},
            {"named", &nest::named, &nest::named},
            {"numbered", &nest::numbered, &nest::numbered},
            {"made", &nest::made, &nest::made},
            {"tags", &nest::tags, &nest::tags},
            {"two", &nest::two, &nest::two},
            {"pair", &nest::pair, &nest::pair},
            {"maybe", &nest::maybe, &nest::maybe},
            {"next",
             [](nest& n, const tracked_ptr<nest>& v) -> expected<void, string> {
                 if (v && v->v == 7) {
                     return unexpected(string("a next of 7"));
                 }
                 n.next = v;
                 return {};
             },
             [](const nest& n) { return n.next; }},
            {"alt", &nest::alt, &nest::alt, {.names = {"leaf", "branch"}, .tag = "kind"}},
            {"ref", &nest::ref, &nest::ref, as_ref},
            {"len", &nest::len, &nest::len, length},
            {"cset", &nest::cset, &nest::cset},
        });
    }

    std::string outcome(const expected<string, json::error>& w) {
        if (!w) {
            return "error " + std::to_string(int(w.error().code())) + " at " + std::to_string(w.error().offset()) + " " + std::string(w.error().path().as_string_view()) + ": " + std::string(w.error().message().as_string_view());
        }
        return std::string(w->as_string_view());
    }

    std::string outcome(const expected<nest, json::error>& r, const mapper<nest>* m = nullptr) {
        if (!r) {
            return "error " + std::to_string(int(r.error().code())) + " at " + std::to_string(r.error().offset()) + " " + std::string(r.error().path().as_string_view()) + ": " + std::string(r.error().message().as_string_view());
        }
        return outcome(m ? json::stringify(*r, *m) : json::stringify(*r));
    }

    // The walks of a nest by calls for their first levels, and by frames
    // from the first: the same outcome, by the description and through a
    // mapper (a handle: made on the stack, an input's)
    void typed_both_ways(std::string_view in, const expected<json, json::error>& dom) {
        const mapper<nest> m = nest_mapper();
        bool& hook = sgcl::encoding::detail::typed_walks_by_frames;
        hook = false;
        const std::string calls = outcome(json::parse<nest>(in));
        const std::string as_calls = dom ? outcome(dom->as<nest>()) : std::string();
        const std::string mapped = outcome(json::parse(in, m), &m);
        const std::string as_mapped = dom ? outcome(dom->as(m), &m) : std::string();
        hook = true;
        const std::string frames = outcome(json::parse<nest>(in));
        const std::string as_frames = dom ? outcome(dom->as<nest>()) : std::string();
        const std::string mapped_frames = outcome(json::parse(in, m), &m);
        const std::string as_mapped_frames = dom ? outcome(dom->as(m), &m) : std::string();
        hook = false;
        check(calls == frames);
        check(as_calls == as_frames);
        check(mapped == mapped_frames);
        check(as_mapped == as_mapped_frames);
    }

    // A read-write view of named entries over nest's pair, a value that is
    // no record: written as an object of its entries, read back from one
    // (an array read as the pair plainly), the same by calls and by frames
    using nest_pair = decltype(nest::pair);

    void viewed_both_ways(std::string_view in, const expected<json, json::error>& dom) {
        const mapper<nest_pair> pv({{"n", &nest_pair::first, &nest_pair::first}, {"t", &nest_pair::second, &nest_pair::second}});
        auto text = [&](const expected<nest, json::error>& r) {
            if (!r) {
                return "error " + std::to_string(int(r.error().code())) + " at " + std::to_string(r.error().offset()) + " " + std::string(r.error().path().as_string_view()) + ": " + std::string(r.error().message().as_string_view());
            }
            return outcome(json::stringify(*r, pv));
        };
        bool& hook = sgcl::encoding::detail::typed_walks_by_frames;
        hook = false;
        const std::string calls = text(json::parse<nest>(in, pv));
        const std::string as_calls = dom ? text(dom->as<nest>(pv)) : std::string();
        hook = true;
        const std::string frames = text(json::parse<nest>(in, pv));
        const std::string as_frames = dom ? text(dom->as<nest>(pv)) : std::string();
        hook = false;
        check(calls == frames);
        check(as_calls == as_frames);
        auto r = json::parse<nest>(in, pv);
        if (r) {
            auto w = json::stringify(*r, pv);
            if (w) {
                auto back = json::parse<nest>(w->as_string_view(), pv);
                check(back.has_value());
                auto again = json::stringify(*back, pv);
                check(again.has_value() && *again == *w);
            }
        }
    }

    // A record in an optional, its name through a setter under a length
    // and a pattern, over a text whose to_text empties that optional where
    // it begins with '!': the field's constraint check calls it, the
    // program's code (DESIGN 1543). By calls and by frames, parse and as
    // give the same outcome (the gone holder's std::logic_error, a failure
    // or the value), and no setter is given the destroyed record. How many
    // inputs emptied the holder so is printed at the run's end
    struct holder_state {
        void* root = nullptr;
        bool armed = false;
        size_t dead = 0;      // setter calls on a destroyed record
        size_t fired = 0;     // in this input
        size_t inputs = 0;
        size_t reached = 0;   // inputs whose check emptied the holder
    };
    holder_state hstate;

    constexpr uint64_t HolderAlive = 0xA11CEA11CEull;

    struct hroot;

    struct htext {
        string v;

        string to_text() const;

        static optional<htext> from_text(const string& s) {
            return htext{s};
        }
    };

    struct hnode {
        uint64_t magic = HolderAlive;
        htext name;
        int64_t tail = 0;

        hnode() = default;
        hnode(const hnode&) = default;
        hnode& operator=(const hnode&) = default;
        ~hnode() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }
    };

    struct hroot {
        int64_t tag = 0;
        std::optional<hnode> o;
    };

    string htext::to_text() const {
        string s = v;
        const std::string_view t = s.as_string_view();
        if (hstate.armed && hstate.root && !t.empty() && t[0] == '!') {
            hstate.armed = false;
            ++hstate.fired;
            static_cast<hroot*>(hstate.root)->o.reset();
        }
        return s;
    }

    mapper<hroot> holder_mapper() {
        const mapper<hnode> node({{"name",
                                   [](hnode& n, htext t) {
                                       if (n.magic != HolderAlive) {
                                           ++hstate.dead;
                                           return;
                                       }
                                       n.name = std::move(t);
                                   },
                                   [](const hnode& n) { return n.name; }, {.min_length = 1, .max_length = 8, .pattern = string(".")}},
                                  {"tail", &hnode::tail, &hnode::tail}});
        return mapper<hroot>({{"tag",
                               [](hroot& r, int64_t t) {
                                   r.tag = t;
                                   hstate.root = &r;
                               },
                               [](const hroot& r) { return r.tag; }},
                              {"o", &hroot::o, &hroot::o, node}});
    }

    void report_holders() {
        std::fprintf(stderr, "documents_fuzz: %zu inputs read as a holder, %zu emptied it in a constraint's check\n", hstate.inputs, hstate.reached);
        if (hstate.inputs >= 1000 && hstate.reached == 0) {
            __builtin_trap();
        }
    }

    void holder_both_ways(std::string_view in, const expected<json, json::error>& dom) {
        static const bool reported = std::atexit(report_holders) == 0;
        (void)reported;
        const mapper<hroot> m = holder_mapper();
        auto run = [&](bool as) -> std::string {
            hstate.root = nullptr;
            hstate.armed = true;
            std::string out;
            try {
                auto r = as ? dom->as(m) : json::parse(in, m);
                if (!r) {
                    out = "error " + std::to_string(int(r.error().code())) + " at " + std::to_string(r.error().offset()) + " " + std::string(r.error().path().as_string_view()) + ": " + std::string(r.error().message().as_string_view());
                } else {
                    out = "ok " + std::to_string(r->tag) + " " + (r->o ? std::string(r->o->name.v.as_string_view()) + " " + std::to_string(r->o->tail) : std::string("none"));
                }
            } catch (const std::logic_error& x) {
                out = std::string("gone ") + x.what();
            }
            hstate.armed = false;
            hstate.root = nullptr;
            return out;
        };
        hstate.fired = 0;
        bool& hook = sgcl::encoding::detail::typed_walks_by_frames;
        hook = false;
        const std::string calls = run(false);
        const std::string as_calls = dom ? run(true) : std::string();
        hook = true;
        const std::string frames = run(false);
        const std::string as_frames = dom ? run(true) : std::string();
        hook = false;
        check(calls == frames);
        check(as_calls == as_frames);
        check(hstate.dead == 0);
        ++hstate.inputs;
        hstate.reached += hstate.fired != 0;
    }

    void number_texts(const json& top, size_t budget) {
        vector<json> stack;
        stack.push_back(top);
        for (size_t seen = 0; !stack.empty() && seen < budget; ++seen) {
            json n = stack.back();
            stack.pop_back();
            if (n.type() == json::kind::number) {
                auto back = json::parse(n.as_string());
                check(back && *back == n);
            }
            for (const auto& e : n.elements()) {
                stack.push_back(e);
            }
            for (const auto& m : n.members()) {
                stack.push_back(m.value);
            }
        }
    }

    // The bytes of the input in pieces: from a source with a synchronous
    // read, or with async_read alone, whose read is io's bounce (a block of
    // the request's size a read), which the reader of a stream reads around
    // (DESIGN 836)
    class dribble final : public io::mixin::reader<dribble> {
    public:
        using families = sgcl::families<io::family::reader>;

        dribble(std::string_view in, size_t piece) : _p(in.data()), _n(in.size()), _piece(piece) {}

        expected<size_t, io::error> read(span<byte> out) {
            size_t k = std::min({out.size(), _piece, _n - _at});
            if (k) {
                std::memcpy(out.data(), _p + _at, k);
            }
            _at += k;
            return k;
        }

        async::task<expected<size_t, io::error>> async_read(slice<byte> out) {
            co_return read(out);
        }

    private:
        const char* _p;   // the input, which outlives every read of the call
        size_t _n;
        size_t _piece;
        size_t _at = 0;
    };

    struct async_dribble {
        using families = sgcl::families<io::family::reader>;

        const char* p;   // the same
        size_t n;
        size_t piece;
        size_t at = 0;

        async::task<expected<size_t, io::error>> async_read(slice<byte> out) {
            size_t k = std::min({out.size(), piece, n - at});
            if (k) {
                std::memcpy(out.data(), p + at, k);
            }
            at += k;
            co_return k;
        }
    };

    void json_text(uint8_t mode, std::string_view in) {
        auto v = json::parse(in);
        typed_both_ways(in, v);
        viewed_both_ways(in, v);
        holder_both_ways(in, v);
        // the reader of a stream reads what the text reads, or fails as
        // well: pieces of 1 to 8 bytes from a synchronous source, or of 64
        // to 512 from one with async_read alone (bit 6: a task's frame a
        // piece, which the memory bound of the input counts)
        {
            const size_t k = (mode >> 3) & 7;
            io::reader stream = (mode & 0x40) ? io::reader(make_tracked<async_dribble>(async_dribble{in.data(), in.size(), size_t(64) << (k & 3)})) : io::reader(make_tracked<dribble>(in, 1 + k));
            auto s = json::parse(stream);
            check(bool(s) == bool(v));
            if (v) {
                check(*s == *v);
            }
        }
        if (!v) {
            return;
        }
        // the family's invariants on every node (DESIGN 785), and a
        // number's text (its shortest form, or its literal kept) reads
        // back as the same number
        sgcl_fuzz_documents::document_conversions(*v, in.size() + 16);
        number_texts(*v, in.size() + 16);
        json::style styles[3] = {json::compact, json::pretty, json::compact};
        styles[2].escape_html = true;
        const auto& s = styles[mode % 3];
        string once = v->to_string(s);
        check(once == v->to_string(s));
        auto back = json::parse(once);
        check(back.has_value());
        check(*back == *v);
        check(back->to_string(s) == once);
        // typed: sorted once (compact) and again (pretty) agree
        auto r = json::parse<record>(in);
        if (r) {
            auto compact = json::stringify(*r);
            auto pretty = json::stringify(*r, json::pretty);
            check(compact.has_value() && pretty.has_value());
            auto p = json::parse(*pretty);
            check(p.has_value());
            check(p->to_string() == *compact);
        }
    }

    // Records inside one another through every kind of level XML's typed
    // walks have, as deep as the text nests them
    enum class xshade { red, green, blue };

    struct xnest;

    // A record a mapper reads and writes as the xnest it points to (a value
    // form), described plainly as the element of that pointer
    struct xnest_ref {
        tracked_ptr<xnest> t;
        void describe(field_list& f);
    };

    struct xnest {
        int64_t v = 0;
        string note;
        vector<tracked_ptr<xnest>> kids;
        list<tracked_ptr<xnest>> items;
        dynamic_array<tracked_ptr<xnest>> made;
        set<string> tags;
        std::array<int32_t, 2> two{};
        optional<int32_t> maybe;
        tracked_ptr<xnest> next;
        xnest_ref ref;
        double len = 0;
        xshade tone = xshade::red;

        void describe(field_list& f) {
            f.add("v", v).attribute();
            f.add("note", note).text();
            f.add("kid", kids);
            f.add("item", items);
            f.add("made", made);
            f.add("tag", tags);
            f.add("two", two);
            f.add("maybe", maybe);
            f.add("next", next);
            f.add("ref", ref);
            f.add("len", len);
            f.add("tone", tone).names({"red", "green", "blue"});
        }
    };

    void xnest_ref::describe(field_list& f) {
        f.add("t", t);
    }

    // xnest through a mapper: next through a setter (it refuses an xnest of
    // v 7) and a getter giving its value, ref through its value form, len
    // through its representations (<pt>x</pt> or <in>x</in>)
    mapper<xnest> xnest_mapper() {
        auto as_ref = mapper<xnest_ref>([](xnest_ref& r, const tracked_ptr<xnest>& t) { r.t = t; }, [](const xnest_ref& r) { return r.t; });
        auto length = mapper<double>({{"pt", [](double& v, double x) { v = x; }, [](double v) { return v; }}, {"in", [](double& v, double x) { v = x * 72; }}});
        return mapper<xnest>({
            {"v", &xnest::v, &xnest::v, {.attribute = true}},
            {"note", &xnest::note, &xnest::note, {.text = true}},
            {"kid", &xnest::kids, &xnest::kids},
            {"item", &xnest::items, &xnest::items},
            {"made", &xnest::made, &xnest::made},
            {"tag", &xnest::tags, &xnest::tags},
            {"two", &xnest::two, &xnest::two},
            {"maybe", &xnest::maybe, &xnest::maybe},
            {"next",
             [](xnest& n, const tracked_ptr<xnest>& v) -> expected<void, string> {
                 if (v && v->v == 7) {
                     return unexpected(string("a next of 7"));
                 }
                 n.next = v;
                 return {};
             },
             [](const xnest& n) { return n.next; }},
            {"ref", &xnest::ref, &xnest::ref, as_ref},
            {"len", &xnest::len, &xnest::len, length},
            {"tone", &xnest::tone, &xnest::tone, {.names = {"red", "green", "blue"}}},
        });
    }

    std::string xoutcome(const expected<string, xml::error>& w) {
        if (!w) {
            return "error " + std::to_string(int(w.error().code())) + " at " + std::to_string(w.error().offset()) + " " + std::string(w.error().path().as_string_view()) + ": " + std::string(w.error().message().as_string_view());
        }
        return std::string(w->as_string_view());
    }

    std::string xoutcome(const expected<xnest, xml::error>& r, const mapper<xnest>* m = nullptr) {
        if (!r) {
            return "error " + std::to_string(int(r.error().code())) + " at " + std::to_string(r.error().offset()) + " " + std::string(r.error().path().as_string_view()) + ": " + std::string(r.error().message().as_string_view());
        }
        return xoutcome(m ? xml::stringify("n", *r, *m) : xml::stringify("n", *r));
    }

    // The walks of an xnest by calls for their first levels, and by frames
    // from the first: the same outcome, by the description and through a
    // mapper, read and written again
    void xml_typed_both_ways(std::string_view in, const expected<xml, xml::error>& doc) {
        const mapper<xnest> m = xnest_mapper();
        bool& hook = sgcl::encoding::detail::typed_walks_by_frames;
        hook = false;
        const std::string calls = xoutcome(xml::parse<xnest>(in));
        const std::string as_calls = doc ? xoutcome(doc->as<xnest>()) : std::string();
        const std::string mapped = xoutcome(xml::parse(in, m), &m);
        const std::string as_mapped = doc ? xoutcome(doc->as(m), &m) : std::string();
        hook = true;
        const std::string frames = xoutcome(xml::parse<xnest>(in));
        const std::string as_frames = doc ? xoutcome(doc->as<xnest>()) : std::string();
        const std::string mapped_frames = xoutcome(xml::parse(in, m), &m);
        const std::string as_mapped_frames = doc ? xoutcome(doc->as(m), &m) : std::string();
        hook = false;
        check(calls == frames);
        check(as_calls == as_frames);
        check(mapped == mapped_frames);
        check(as_mapped == as_mapped_frames);
    }

    void xml_text(uint8_t mode, std::string_view in) {
        auto d = xml::parse(in);
        xml_typed_both_ways(in, d);
        if (!d) {
            return;
        }
        const auto& s = mode & 1 ? xml::pretty : xml::compact;
        string once = d->to_string(s);
        check(once == d->to_string(s));
        auto back = xml::parse(once);
        check(back.has_value());
        if (!(mode & 1)) {
            check(*back == *d);   // pretty adds white space between elements
        }
        check(back->to_string(s) == once);
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1 || size > (size_t(1) << 20)) {   // inputs up to 1 MiB (DESIGN 566 point 3: SGCL_FUZZ_MAX_LEN reaches them)
        return 0;
    }
    uint8_t mode = data[0];
    std::string_view in(reinterpret_cast<const char*>(data + 1), size - 1);
    if (mode & 0x80) {
        xml_text(mode, in);
    } else {
        json_text(mode, in);
    }
    return 0;
}
