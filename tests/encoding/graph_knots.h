//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Graphs of objects one address of which is several objects: a knot is
// reached by pointers to it and to its base, and a crate by pointers to it
// and to its first member, a knot; the first member of a knot's base is a
// set of pointers, so a set lies at the object's own address too. Built from
// bytes (the harness graph_knots_fuzz, the tests of graph_knots.cpp): shared
// objects, cycles, sets inside the objects, of pointers, of values that hold
// one and of values that hold such sets; a second value from the same
// bytes with a few of them changed. What the graph tools must answer about
// them, whatever the bytes (DESIGN 1653).
#pragma once

#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <tests/encoding/passing_map.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <stdexcept>
#include <string>
#include <tuple>
#include <typeinfo>
#include <utility>
#include <variant>
#include <vector>

namespace graph_knots {
    using namespace sgcl;
    using namespace sgcl::encoding;

    struct knot;

    // A value that holds pointers, an element of a set. alive: until its
    // destructor runs; a view's getter that finds it ended read an element
    // the set no longer has
    struct tag {
        tracked_ptr<knot> to;
        int mark = 0;
        set<tracked_ptr<knot>> in;
        int alive = Alive;

        static constexpr int Alive = 0x5461;

        tag() = default;
        tag(const tracked_ptr<knot>& t, int m)
            : to(t)
            , mark(m) {}
        tag(const tag&) = default;
        tag& operator=(const tag&) = default;
        ~tag() {
            *static_cast<volatile int*>(&alive) = 0;
        }

        bool operator==(const tag& o) const {
            return to == o.to && mark == o.mark && in == o.in;
        }

        struct hash {
            size_t operator()(const tag& t) const noexcept {
                return std::hash<const void*>()(t.to.get()) * 31 + size_t(t.mark);
            }
        };

        void describe(field_list& f) {
            f.add("to", to).number(1);   // before mark: an object found equal, then the value's difference
            f.add("mark", mark).number(2);
            f.add("in", in).number(3);
        }
    };

    // A value that holds a set of those
    struct row {
        set<tag, tag::hash> tags;
        int mark = 0;

        bool operator==(const row& o) const {
            return tags == o.tags && mark == o.mark;
        }

        struct hash {
            size_t operator()(const row& r) const noexcept {
                return r.tags.size() * 31 + size_t(r.mark);
            }
        };

        void describe(field_list& f) {
            f.add("tags", tags).number(1);
            f.add("mark", mark).number(2);
        }
    };

    struct tied {
        set<tracked_ptr<knot>> links;
        int id = 0;

        void describe(field_list& f) {
            f.add("links", links).number(1);
            f.add("id", id).number(2);
        }
    };

    struct knot : tied {
        int v = 0;
        tracked_ptr<knot> next;
        tracked_ptr<tied> tie;   // a knot's base, or the one it is
        vector<tracked_ptr<knot>> all;
        set<tag, tag::hash> tags;
        set<row, row::hash> rows;

        void describe(field_list& f) {
            f.add("links", links).number(1);
            f.add("id", id).number(2);
            f.add("v", v).number(3).max(MaxV);
            f.add("next", next).number(4);
            f.add("tie", tie).number(5);
            f.add("all", all).number(6);
            f.add("tags", tags).number(7);
            f.add("rows", rows).number(8);
        }

        static constexpr int MaxV = 7;
    };

    struct crate {
        knot first;
        int w = 0;

        void describe(field_list& f) {
            f.add("first", first).number(1);
            f.add("w", w).number(2);
        }
    };

    // The fields diff_fields compares whole, and three it walks through
    struct drawing {
        vector<pair<tracked_ptr<tied>, int>> ties;
        vector<pair<tracked_ptr<knot>, int>> knots;
        vector<pair<tracked_ptr<crate>, int>> crates;
        set<tracked_ptr<tied>> some_ties;
        set<tracked_ptr<knot>> some_knots;
        set<tracked_ptr<crate>> some_crates;
        tracked_ptr<tied> tie;
        tracked_ptr<knot> one;
        tracked_ptr<crate> box;

        void describe(field_list& f) {
            f.add("ties", ties).number(1);
            f.add("knots", knots).number(2);
            f.add("crates", crates).number(3);
            f.add("some_ties", some_ties).number(4);
            f.add("some_knots", some_knots).number(5);
            f.add("some_crates", some_crates).number(6);
            f.add("tie", tie).number(7);
            f.add("one", one).number(8);
            f.add("box", box).number(9);
        }
    };

    // The bytes: the first the number of the objects, then each one's; the
    // end of them is as many noughts. A place in them may be changed: the
    // second value's
    struct bytes {
        const uint8_t* data = nullptr;
        size_t size = 0;
        size_t at = 0;
        size_t changed = SIZE_MAX;   // the byte read by another value, by its low bits
        uint8_t by = 0;
        bool other_ids = false;      // every object's id is the other one: no two of the two values are alike

        uint8_t next() {
            const size_t i = at++;
            const uint8_t b = i < size ? data[i] : uint8_t(0);
            return i == changed ? uint8_t(b ^ by) : b;
        }
    };

    struct made {
        drawing d;
        drawing other;        // of the same objects
        size_t objects = 0;
        size_t links = 0;   // the pointers of the objects and of the fields
    };

    // At most so many knots: what the first byte can say (DESIGN 1656: the
    // work of deep_equal over sets in cycles is linear, and no longer a
    // reason for a cap)
    constexpr size_t MostObjects = 128;

    // The objects from the first byte on, each with its links. With its high
    // bit the second half are twins of the first: each one's bytes are its
    // twin's, its links lead where the twin's do or to the twins of those, as
    // a byte of its own says, and that byte alone makes it differ; so pairs
    // equal but for something far are frequent, the two values' fields
    // (d, other) leading to one and to its twin. The second byte may make the
    // twins levels: each with the same kind of values that lead to the next
    // level's two, and with links of its own only where it says so. largest:
    // at most so many objects
    inline made build(bytes in, size_t largest = MostObjects) {
        made m;
        vector<tracked_ptr<knot>> all;
        vector<tracked_ptr<crate>> crates;
        const uint8_t head = in.next();
        const uint8_t shape = in.next();
        const bool levels = (shape & 3) == 3;
        const bool twins = levels || (head & 128) != 0;
        const size_t most = (head & 64) != 0 ? largest / 4 : twins ? largest / 2 : largest;   // small ones as often
        const size_t half = 1 + (head & 63) % most;
        const size_t n = twins ? 2 * half : half;
        std::vector<uint8_t> own;   // an object's byte, and a twin's own
        for (size_t i = 0; i < half; ++i) {
            own.push_back(in.next());
        }
        for (size_t i = half; i < n; ++i) {
            own.push_back(in.next());
        }
        for (size_t i = 0; i < n; ++i) {
            const uint8_t b = own[i % half];
            tracked_ptr<knot> k;
            if (b & 1) {
                tracked_ptr<crate> c = make_tracked<crate>();
                c->w = (b >> 6) & 1;
                crates.push_back(c);
                k = tracked_ptr<knot>(&c->first);
            } else {
                k = make_tracked<knot>();
            }
            k->v = (b >> 1) & 1;
            k->id = ((b >> 2) & 1) ^ int(in.other_ids);
            if (i >= half && own[i] >= 0xe0) {
                k->v ^= 1;
            }
            all.push_back(k);
        }
        // the object a byte leads to, its high bit the twins' half; side: 1
        // for the other half
        auto to = [&](uint8_t x, size_t side) {
            ++m.links;
            return all[x % half + (twins ? ((x >> 7) ^ (side & 1)) * half : 0)];
        };
        for (size_t i = 0; i < half && (!levels || (shape & 4) != 0); ++i) {
            const uint8_t b = in.next();
            std::vector<uint8_t> links;
            // a pointer back, small sets (one of them of an object and its
            // twin), a set and a pointer, any, a hub
            struct {
                int count;
                bool next, tie;
                int more;
            } has[] = {{0, true, false, 0}, {1, false, false, 0}, {2, false, false, 0}, {2, false, false, 0}, {1, true, false, 0}, {2, false, true, 0},
                       {(b >> 3) & 3, (b & 32) != 0, (b & 64) != 0, b >> 7}, {0, true, false, 3}};
            const auto [count, next_too, tie_too, least] = has[b & 7];
            const int more = (b & 7) == 7 ? least + (in.next() & 31) : least;
            const int in_all = count + next_too + tie_too + more;
            for (int j = 0; j < in_all; ++j) {
                links.push_back((b & 7) == 3 && j == 1 ? uint8_t(links[0] ^ 128) : in.next());
            }
            for (size_t at = i; at < n; at += half) {
                const tracked_ptr<knot>& k = all[at];
                size_t side = at == i ? 0 : own[at];
                size_t j = 0;
                auto next = [&] {
                    const auto p = to(links[j], side >> (j % 5));
                    ++j;
                    return p;
                };
                for (int l = 0; l < count; ++l) {
                    k->links.insert(next());
                }
                if (next_too) {
                    k->next = next();
                }
                if (tie_too) {
                    const auto p = next();
                    k->tie = p;
                }
                for (int l = 0; l < more; ++l) {
                    k->all.push_back(next());
                }
            }
        }
        // the values that hold pointers, led by a distance: 0 to the next
        // object, the last's to the first. Two marked apart to an object and
        // its twin: where every object has them and is equal to its twin, a
        // value fails by its mark after its object was found equal
        for (size_t i = 0; i < half; ++i) {
            const uint8_t b = levels ? shape >> 3 : in.next();
            const int kind = b & 7;
            if (!kind) {
                continue;
            }
            const uint8_t x = levels ? 0 : in.next();
            for (size_t at = i; at < n; at += half) {
                const size_t side = at == i ? 0 : 1;
                auto far = [&](size_t by, size_t other) {
                    return to(uint8_t((i + 1 + (x & 127) + by) % half) | uint8_t(other << 7), side);
                };
                auto two = [&](size_t by) {
                    set<tag, tag::hash> s;
                    s.insert(tag(far(by, 0), 0));
                    s.insert(tag(far(by, 1), (b >> 3) & 1 ? 0 : 1));
                    return s;
                };
                switch (kind) {
                    case 1:
                    case 2:
                    case 3:
                        all[at]->tags = two(0);
                        break;
                    case 4: {
                        tag t(far(0, 0), 0);
                        t.in.insert(far(1, 0));
                        t.in.insert(far(1, 1));
                        all[at]->tags = two(0);
                        all[at]->tags.insert(t);
                        break;
                    }
                    case 7:
                        // five to objects alike, one of them marked apart by
                        // a twin: that one is left without a candidate
                        for (size_t j = 0; j < 5; ++j) {
                            all[at]->tags.insert(tag(far(j, 0), j == 4 && side ? 1 : 0));
                        }
                        break;
                    default: {
                        row r{two(0), 0}, q{two(size_t(kind - 5)), 1};
                        all[at]->rows.insert(r);
                        all[at]->rows.insert(q);
                        break;
                    }
                }
            }
        }
        // the fields, and as many of the same kinds over the same objects
        const size_t fields = 1 + in.next() % 24;
        std::vector<uint8_t> kinds, targets;
        for (size_t i = 0; i < fields; ++i) {
            kinds.push_back(in.next() % 6);
            targets.push_back(in.next());
        }
        m.links += fields;
        const size_t links = m.links;
        for (drawing* d : {&m.d, &m.other}) {
            const bool first = d == &m.d;
            int at = 0;
            auto place = [&] {
                return to(first || twins ? targets[size_t(at)] : in.next(), first ? 0 : 1);
            };
            for (const uint8_t kind : kinds) {
                switch (kind) {
                    case 0:
                        d->ties.push_back({place(), at});
                        break;
                    case 1:
                        d->knots.push_back({place(), at});
                        break;
                    case 2:
                        if (!crates.empty()) {
                            d->crates.push_back({crates[in.next() % crates.size()], at});
                        }
                        break;
                    case 3:
                        d->some_ties.insert(place());
                        break;
                    case 4:
                        d->some_knots.insert(place());
                        break;
                    default:
                        if (!crates.empty()) {
                            d->some_crates.insert(crates[in.next() % crates.size()]);
                        }
                        break;
                }
                ++at;
            }
            d->tie = to(in.next(), 0);
            d->one = to(in.next(), 0);
            if (!crates.empty()) {
                d->box = crates[in.next() % crates.size()];
            }
        }
        m.objects = n;
        m.links = links;
        return m;
    }

    // The objects read by a tool (a getter of the view over a knot's and a
    // tied's id counts them, and ends a tool that reads more than allowed)
    inline size_t reads = 0, reads_allowed = SIZE_MAX;

    inline int read(int id) {
        if (++reads > reads_allowed) {
            throw std::runtime_error("more objects read than allowed");
        }
        return id;
    }

    // A number in an object made at each call: the address is a new one, so
    // no pair of these is met twice
    struct lone {
        int id = 0;

        void describe(field_list& f) {
            f.add("id", id);
        }
    };

    inline tracked_ptr<lone> lone_of(int id) {
        tracked_ptr<lone> l = make_tracked<lone>();
        l->id = read(id);
        return l;
    }

    struct counted {
        mapper_view<tied> of_tied{{"links", &tied::links}, {"id", [](const tied& t) { return read(t.id); }}};
        mapper_view<knot> of_knot{{"links", &knot::links}, {"id", [](const knot& k) { return read(k.id); }}, {"v", &knot::v}, {"next", &knot::next},
                                  {"tie", &knot::tie, of_tied}, {"all", &knot::all}, {"tags", &knot::tags}, {"rows", &knot::rows}};
        // the id read by a getter that makes an object of it at each call
        mapper_view<knot> anew{{"links", &knot::links}, {"id", [](const knot& k) { return lone_of(k.id); }}, {"v", &knot::v}, {"next", &knot::next},
                               {"tie", &knot::tie, of_tied}, {"all", &knot::all}, {"tags", &knot::tags}, {"rows", &knot::rows}};
    };

    // What a value by value in an object leads to, made at each call
    // (DESIGN 1657, round 1): a tag's object in one of its own, a row as one,
    // and beside a knot's fields a pair of an object with a long text and the
    // knot's id, each the same where the knots are
    struct led {
        tracked_ptr<knot> to;
        int mark = 0;

        void describe(field_list& f) {
            f.add("to", to);
            f.add("mark", mark);
        }
    };

    struct rowed {
        set<tag, tag::hash> tags;
        int mark = 0;

        void describe(field_list& f) {
            f.add("tags", tags);
            f.add("mark", mark);
        }
    };

    struct noted {
        string text;

        static constexpr size_t Long = 4000;

        void describe(field_list& f) {
            f.add("text", text);
        }
    };

    struct made_anew {
        string text;
        mapper_view<tag> of_tag{{"to", [](const tag& t) {
                                     tracked_ptr<led> l = make_tracked<led>();
                                     l->to = t.to;
                                     l->mark = t.mark;
                                     return l;
                                 }},
                                {"mark", &tag::mark}, {"in", &tag::in}};
        mapper_view<row> of_row{[](const row& r) {
            tracked_ptr<rowed> w = make_tracked<rowed>();
            w->tags = r.tags;
            w->mark = r.mark;
            return w;
        }};
        mapper_view<knot> of_knot{{"links", &knot::links}, {"id", &knot::id}, {"v", &knot::v},
                                  {"note", [text = text](const knot& k) {
                                       tracked_ptr<noted> n = make_tracked<noted>();
                                       n->text = text;
                                       return pair<tracked_ptr<noted>, int>(n, k.id);
                                   }},
                                  {"next", &knot::next}, {"tie", &knot::tie}, {"all", &knot::all}, {"tags", &knot::tags, of_tag}, {"rows", &knot::rows, of_row}};

        explicit made_anew(size_t characters)
            : text(std::string(characters, 'n')) {}
    };

    inline size_t characters_of(const vector<field_change>& d, size_t side) {
        size_t n = 0;
        for (const field_change& c : d) {
            n += side ? c.after.size() : c.before.size();
        }
        return n;
    }

    // What is wrong with diff_fields through it ("": nothing): the result is
    // empty exactly where the values are equal, by both comparisons, and the
    // long texts are written no more often than diff_fields.md allows: that of
    // each knot once and, where the first text wrote it, once more, as many
    // again and 65536, and one text, at most all knots'; beside them
    // what the same changes hold where the long text is none (none: the view
    // without it), an object perhaps a reference in its place. changes: how
    // many there were
    inline std::string anew_is_wrong(const made& a, const drawing& b, const made_anew& view, const made_anew& none, size_t& changes) {
        const bool same = deep_equal(a.d, b);
        if (deep_equal(a.d, b, view.of_knot) != same) {
            return "deep_equal through objects made anew: " + std::to_string(!same);
        }
        const auto d = diff_fields(a.d, b, view.of_knot);
        changes += d.size();
        if (d.empty() != same) {
            return "through objects made anew: deep_equal " + std::to_string(same) + ", " + std::to_string(d.size()) + " changes";
        }
        const auto bare = diff_fields(a.d, b, none.of_knot);
        for (const size_t side : {0, 1}) {
            const size_t sum = characters_of(d, side);
            const size_t most = (2 * 2 + 1) * a.objects * (noted::Long + 20) + 65536 + 3 * characters_of(bare, side) + 140 * d.size();
            if (sum > most) {
                return std::to_string(sum) + " characters of texts of " + std::to_string(d.size()) + " changes, " + std::to_string(most) + " allowed for " + std::to_string(a.objects) + " objects";
            }
        }
        return "";
    }

    // Maps of the program's own without find over a value's knots, given in
    // one of the ways of passing_map.h (DESIGN 1657, round 2): of pointers,
    // of numbers and, but by kept places, of records
    struct held_knot {
        tracked_ptr<knot> to;
        int mark = 0;

        void describe(field_list& f) {
            f.add("to", to);
            f.add("mark", mark);
        }
    };

    template<passing::entries Given>
    struct mapped {
        int id = 0;
        passing::program_map<tracked_ptr<knot>, Given> links;
        passing::program_map<int, Given> numbers;
        passing::program_map<held_knot, Given> records;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("links", links);
            f.add("numbers", numbers);
            f.add("records", records);
        }
    };

    template<passing::entries Given>
    tracked_ptr<mapped<Given>> maps_of(const drawing& d, bool records) {
        const tracked_ptr<mapped<Given>> m = make_tracked<mapped<Given>>();
        for (size_t i = d.knots.size(); i-- > 0;) {
            const string key(std::to_string(i * 7 % 11) + "-" + std::to_string(i));   // in no order of the keys
            m->links[key] = d.knots[i].first;
            m->numbers[key] = d.knots[i].first->id;
            if (records) {
                m->records[key] = held_knot{d.knots[i].first, d.knots[i].second};
            }
        }
        return m;
    }

    // What the tools say of two such values: equal, hashes, texts, changes,
    // and the changes of four objects of one against none
    template<passing::entries Given>
    std::string said_of_maps(const drawing& a, const drawing& b, bool records) {
        const auto x = maps_of<Given>(a, records), y = maps_of<Given>(b, records);
        std::string s = std::to_string(deep_equal(x, y)) + std::to_string(deep_hash(x) == deep_hash(y)) + std::to_string(deep_equal(x, clone(x))) + std::to_string(validate(x).size());
        const vector<tracked_ptr<mapped<Given>>> four{x, y, x, y}, none;
        for (const auto& changes : {diff_fields(x, y), diff_fields(y, x), diff_fields(four, none), diff_fields(none, four)}) {
            s += "\n";
            for (const field_change& c : changes) {
                s += std::string(c.path.as_string_view()) + ": " + std::string(c.before.as_string_view()) + " -> " + std::string(c.after.as_string_view()) + "\n";
            }
        }
        return s;
    }

    inline std::string maps_are_wrong(const drawing& a, const drawing& b, bool records) {
        using passing::entries;
        const std::string own = said_of_maps<entries::own>(a, b, records);
        if (said_of_maps<entries::by_value>(a, b, records) != own) {
            return "maps whose entries are given by value are not the same of their own places";
        }
        if (said_of_maps<entries::in_iterator>(a, b, records) != own) {
            return "maps whose entries are given in the iterator are not the same of their own places";
        }
        return "";
    }

    // The most objects deep_equal may read over n of them, as many as sides of
    // pairs where an object may be met in both values: the pairs opened before
    // it turns to classes, two objects each, are weighed at 256 and then at
    // a quarter more, and turn it past 3 times the objects met; each
    // object read once for its class and at most twice to check it; and a
    // hash, at most five times, by the walk and by its second pass
    // (anew: through a view whose getter makes objects, beside them the pairs
    // until 256 of them met an object of the first value again, with their
    // hashes, and what the getter made counted as objects)
    inline size_t most_reads_of(size_t n, size_t sides, bool anew = false) {
        const size_t most = 2 * (4 * sides + 320) + 3 * n + 5 * n;
        return anew ? 2 * most + 2 * (n + 256) + 5 * n : most;
    }

    // The candidates of sets' elements looked at and the steps of the classes'
    // parting in f, 0 where the code has no such counters (before DESIGN 1656)
    struct looks {
        size_t candidates = 0, steps = 0;
    };

    template<class E = sgcl::encoding::detail::GraphEqual, class F>
    looks looked_in(const F& f) {
        if constexpr (requires { E::looked; E::parted; }) {
            auto& counting = sgcl::encoding::detail::GraphOpen::counting;
            counting = true;
            const size_t looked = E::looked, parted = E::parted;
            f();
            counting = false;
            return {E::looked - looked, E::parted - parted};
        } else {
            f();
            return {};
        }
    }

    // What deep_equal must answer, told apart from it: the largest relation
    // no difference refutes, by classes. Every object of both values, each
    // address once a type, is of one class at first; two part when their
    // values do, a pointer by the class it leads to, a set by its elements'
    // classes in order; until no more classes
    class model {
    public:
        model(const drawing& a, const drawing& b) {
            reach(a);
            reach(b);
            for (size_t i = 0; i < _objects.size(); ++i) {   // (grows while it is walked)
                std::visit([&](const auto* o) { links(*o); }, _objects[i].at);
            }
            for (size_t had = 0;;) {
                std::map<std::vector<size_t>, size_t> classes;
                std::vector<size_t> next;
                for (const object& o : _objects) {
                    const auto value = std::visit([&](const auto* x) { return signature(*x); }, o.at);
                    next.push_back(classes.emplace(value, classes.size()).first->second);
                }
                for (size_t i = 0; i < next.size(); ++i) {
                    _objects[i].of = next[i];
                }
                if (classes.size() == had) {
                    return;
                }
                had = classes.size();
            }
        }

        template<class T>
        bool equal(const pair<tracked_ptr<T>, int>& a, const pair<tracked_ptr<T>, int>& b) const {
            return a.second == b.second && of(a.first) == of(b.first);
        }

        template<class T>
        bool equal(const set<tracked_ptr<T>>& a, const set<tracked_ptr<T>>& b) const {
            return all(a) == all(b);
        }

        template<class T>
        bool equal(const tracked_ptr<T>& a, const tracked_ptr<T>& b) const {
            return of(a) == of(b);
        }

        // What comparisons over these objects, one or many in a call, may
        // read at most (most_reads_of)
        size_t most_reads(bool anew = false) const {
            return most_reads_of(_objects.size(), 2 * _objects.size(), anew);
        }

        bool two_types() const {
            for (auto i = _places.begin(); i != _places.end(); ++i) {
                if (auto n = std::next(i); n != _places.end() && n->first.first == i->first.first) {
                    return true;
                }
            }
            return false;
        }

    private:
        struct object {
            std::variant<const tied*, const knot*, const crate*> at;
            size_t of = 0;
        };

        template<class T>
        void meet(const tracked_ptr<T>& p) {
            if (p && _places.emplace(std::pair(static_cast<const void*>(p.get()), &typeid(T)), _objects.size()).second) {
                _objects.push_back(object{static_cast<const T*>(p.get())});
            }
        }

        void reach(const drawing& d) {
            for (const auto& e : d.ties) meet(e.first);
            for (const auto& e : d.knots) meet(e.first);
            for (const auto& e : d.crates) meet(e.first);
            for (const auto& e : d.some_ties) meet(e);
            for (const auto& e : d.some_knots) meet(e);
            for (const auto& e : d.some_crates) meet(e);
            meet(d.tie);
            meet(d.one);
            meet(d.box);
        }

        void links(const tied& t) {
            for (const auto& e : t.links) meet(e);
        }
        void links(const knot& k) {
            links(static_cast<const tied&>(k));
            meet(k.next);
            meet(k.tie);
            for (const auto& e : k.all) meet(e);
            links(k.tags);
            for (const row& r : k.rows) links(r.tags);
        }
        void links(const set<tag, tag::hash>& tags) {
            for (const tag& t : tags) {
                meet(t.to);
                for (const auto& e : t.in) meet(e);
            }
        }
        void links(const crate& c) {
            links(c.first);
        }

        template<class T>
        size_t of(const tracked_ptr<T>& p) const {
            return p ? _objects[_places.at(std::pair(static_cast<const void*>(p.get()), &typeid(T)))].of + 1 : 0;
        }

        template<class T>
        std::vector<size_t> all(const set<tracked_ptr<T>>& s) const {
            std::vector<size_t> v;
            for (const auto& e : s) v.push_back(of(e));
            std::sort(v.begin(), v.end());
            return v;
        }

        // The values of a set in an order of their own, each with its length
        static void put(std::vector<size_t>& to, const std::vector<std::vector<size_t>>& all) {
            to.push_back(all.size());
            for (const auto& v : all) {
                to.push_back(v.size());
                to.insert(to.end(), v.begin(), v.end());
            }
        }

        std::vector<std::vector<size_t>> values(const set<tag, tag::hash>& tags) const {
            std::vector<std::vector<size_t>> v;
            for (const tag& t : tags) {
                v.push_back({of(t.to), size_t(t.mark)});
                const auto in = all(t.in);
                v.back().insert(v.back().end(), in.begin(), in.end());
            }
            std::sort(v.begin(), v.end());
            return v;
        }

        std::vector<size_t> signature(const tied& t) const {
            auto v = all(t.links);
            v.insert(v.begin(), {0, size_t(t.id), v.size()});
            return v;
        }
        std::vector<size_t> signature(const knot& k) const {
            auto v = signature(static_cast<const tied&>(k));
            v[0] = 1;
            v.insert(v.end(), {size_t(k.v), of(k.next), of(k.tie)});
            v.push_back(k.all.size());
            for (const auto& e : k.all) v.push_back(of(e));
            put(v, values(k.tags));
            std::vector<std::vector<size_t>> rows;
            for (const row& r : k.rows) {
                rows.push_back({size_t(r.mark)});
                put(rows.back(), values(r.tags));
            }
            std::sort(rows.begin(), rows.end());
            put(v, rows);
            return v;
        }
        std::vector<size_t> signature(const crate& c) const {
            auto v = signature(c.first);
            v[0] = 2;
            v.push_back(size_t(c.w));
            return v;
        }

        std::vector<object> _objects;
        std::map<std::pair<const void*, const std::type_info*>, size_t> _places;
    };

    // Whether an object of the value is reached as objects of two types
    inline bool two_types(const drawing& d) {
        return model(d, d).two_types();
    }

    // What is wrong with the answers over a and b ("": nothing): deep_equal
    // of each field and element alone is the model's, and one that
    // diff_fields compares whole is a change exactly where it differs
    inline std::string diff_is_wrong(const drawing& a, const drawing& b) {
        const model truth(a, b);
        std::string expected, wrong;
        auto whole = [&](const auto& x, const auto& y, const std::string& path) {
            const bool same = deep_equal(x, y);
            if (same != truth.equal(x, y)) {
                wrong += "deep_equal of " + path + " alone: " + std::to_string(same) + "\n";
            }
            if (!same) {
                expected += path + "\n";
            }
        };
        auto list = [&](const auto& x, const auto& y, const std::string& path) {
            for (size_t i = 0; i < std::max(x.size(), y.size()); ++i) {
                const std::string at = path + "/" + std::to_string(i);
                if (i < x.size() && i < y.size()) {
                    whole(x[i], y[i], at);
                } else {
                    expected += at + "\n";
                }
            }
        };
        list(a.ties, b.ties, "/ties");
        list(a.knots, b.knots, "/knots");
        list(a.crates, b.crates, "/crates");
        whole(a.some_ties, b.some_ties, "/some_ties");
        whole(a.some_knots, b.some_knots, "/some_knots");
        whole(a.some_crates, b.some_crates, "/some_crates");
        std::string got;
        const auto changes = diff_fields(a, b);
        for (const field_change& c : changes) {
            const std::string_view p = c.path.as_string_view();
            if (!p.starts_with("/tie/") && !p.starts_with("/one/") && !p.starts_with("/box/") && p != "/box") {
                got += std::string(p) + "\n";
            }
        }
        if (!wrong.empty()) {
            return wrong;
        }
        if (got != expected) {
            return "diff_fields:\n" + got + "deep_equal of each alone:\n" + expected;
        }
        const bool same = deep_equal(a, b);
        if (same != (expected.empty() && truth.equal(a.tie, b.tie) && truth.equal(a.one, b.one) && truth.equal(a.box, b.box))) {
            return "deep_equal of the whole: " + std::to_string(same);
        }
        if (changes.empty() != same) {
            return "deep_equal " + std::to_string(same) + ", " + std::to_string(changes.size()) + " changes";
        }
        return "";
    }

    // The same for the other tools over one value: its clone is equal to it
    // and differs nowhere, and so does what cbor writes of it, read back;
    // validate reports a knot's v past its limit, and nothing where there is
    // none
    inline std::string value_is_wrong(const drawing& a) {
        const drawing c = clone(a);
        if (!deep_equal(a, c) || !deep_equal(c, a) || !diff_fields(a, c).empty() || deep_hash(a) != deep_hash(c)) {
            return "clone(x) != x: " + std::string(debug_string(a).as_string_view()) + "\n" + std::string(debug_string(c).as_string_view());
        }
        // (a graph of many objects may go deeper than cbor writes, 1000
        // levels, or reads, 512)
        auto past_limit = [](const auto& e) { return std::string(e.message().as_string_view()).find("deeper than ") != std::string::npos; };
        const auto bytes = cbor::encode(a);
        if (!bytes) {
            return past_limit(bytes.error()) ? "" : "cbor::encode: " + std::string(bytes.error().message().as_string_view());
        }
        const auto back = cbor::decode<drawing>(*bytes);
        if (!back) {
            return past_limit(back.error()) ? "" : "cbor::decode: " + std::string(back.error().message().as_string_view());
        }
        if (!deep_equal(a, *back)) {
            return "cbor: " + std::string(debug_string(a).as_string_view()) + "\n" + std::string(debug_string(*back).as_string_view());
        }
        return "";
    }

    // Whether validate finds a v past its limit in the object (a derived
    // field's) whatever pointers lead to its base before
    inline std::string limit_is_wrong(const drawing& a, const tracked_ptr<knot>& k) {
        if (!validate(a).empty()) {
            return "validate: a failure where there is none";
        }
        const int was = std::exchange(k->v, knot::MaxV + 1);
        const bool reached = std::string(debug_string(a).as_string_view()).find("v: " + std::to_string(knot::MaxV + 1)) != std::string::npos;
        const size_t failures = validate(a).size();
        k->v = was;
        return (failures != 0) == reached ? "" : "validate: " + std::to_string(failures) + " failures, the value past its limit " + (reached ? "reached" : "not reached");
    }

    // The knots read by diff_fields' comparisons of the values compared
    // whole (the lasting comparison itself, without the texts), and the most
    // that deep_equal of one of them alone reads
    struct work {
        size_t whole = 0, most = 0;
    };

    inline work whole_reads(const drawing& a, const drawing& b, const mapper_view<knot>& view) {
        work w;
        auto alone = [&](const auto& x, const auto& y) {
            reads = 0;
            (void)deep_equal(x, y, view);
            w.most = std::max(w.most, reads);
        };
        auto each = [&](const auto& x, const auto& y) {
            for (size_t i = 0; i < std::min(x.size(), y.size()); ++i) {
                alone(x[i], y[i]);
            }
        };
        each(a.ties, b.ties);
        each(a.knots, b.knots);
        each(a.crates, b.crates);
        alone(a.some_ties, b.some_ties);
        alone(a.some_knots, b.some_knots);
        alone(a.some_crates, b.some_crates);
        reads = 0;
        sgcl::encoding::detail::GraphEqual e;
        [&](auto& x) {
            if constexpr (requires { x.lasting(); }) {   // (the code before package 1656)
                x.lasting();
            } else {
                x.lasting(&a, &b, sgcl::detail::value_ops<drawing>());
            }
        }(e);
        e.views.use(sgcl::encoding::detail::MapperAccess::call(view));
        auto list = [&](const auto& x, const auto& y) {
            for (size_t i = 0; i < std::min(x.size(), y.size()); ++i) {
                (void)e.same(&x[i], &y[i], sgcl::detail::value_ops<std::remove_cvref_t<decltype(x[i])>>());
            }
        };
        list(a.ties, b.ties);
        list(a.knots, b.knots);
        list(a.crates, b.crates);
        (void)e.same(&a.some_ties, &b.some_ties, sgcl::detail::value_ops<set<tracked_ptr<tied>>>());
        (void)e.same(&a.some_knots, &b.some_knots, sgcl::detail::value_ops<set<tracked_ptr<knot>>>());
        (void)e.same(&a.some_crates, &b.some_crates, sgcl::detail::value_ops<set<tracked_ptr<crate>>>());
        w.whole = reads;
        return w;
    }

    // What is wrong with that work ("": nothing). One value alone, and all of
    // them together, read no more than the objects allow (model::most_reads).
    // A pair settled under one
    // value is not compared again under the next, so all of them together
    // read little more than one alone and the objects themselves: at most
    // 1.2 times their sum over 300 000 inputs of the harness, three times
    // allowed (a comparison under every value anew reads up to their count
    // times it). worst: the most times met, which the harness prints
    inline double worst = 0;

    inline std::string work_is_wrong(const made& a, const drawing& b, const counted& view, bool anew = false) {
        work w;
        reads_allowed = model(a.d, b).most_reads(anew);
        try {
            w = whole_reads(a.d, b, anew ? view.anew : view.of_knot);
        } catch (const std::runtime_error&) {
            const size_t bound = std::exchange(reads_allowed, SIZE_MAX);
            return std::string(anew ? "(the ids in objects made at each call) " : "") + "more than the " + std::to_string(bound) + " knots read that their number allows: " + std::to_string(a.objects) + " objects of " + std::to_string(a.links) + " links";
        }
        reads_allowed = SIZE_MAX;
        if (anew) {
            return "";
        }
        const size_t once = w.most + a.objects + a.links, allowed = 3 * once;
        worst = std::max(worst, double(w.whole) / double(once));
        return w.whole <= allowed ? "" : std::to_string(w.whole) + " knots read, " + std::to_string(allowed) + " allowed: " + std::to_string(a.objects) + " objects of "
                                             + std::to_string(a.links) + " links, the most of one value alone " + std::to_string(w.most);
    }

    // A set changed while deep_equal walks it, its count kept: at one of the
    // reads (moment, of 256 from the first to the last), an element goes and
    // another comes, a pointer or a value (by_value), in a set of one of the
    // first value's eight knots read last (which), so of one under way or
    // near it. The comparison answers or refuses; it reads no element the set
    // no longer has (tag::alive)
    struct changing {
        size_t at = SIZE_MAX, which = 0, read = 0, dead = 0;
        vector<tracked_ptr<knot>> all;   // the first value's
        vector<tracked_ptr<knot>> last;
        bool by_value = false;

        void met(const knot& k) {
            for (const tracked_ptr<knot>& x : all) {
                if (x.get() == &k) {
                    last.push_back(x);
                    return;
                }
            }
        }

        void step() {
            if (++read != at || last.empty()) {
                return;
            }
            const tracked_ptr<knot> victim = last[last.size() - 1 - which % std::min(last.size(), size_t(8))];
            const tracked_ptr<knot> other = all[which % all.size()];
            if (!by_value) {
                if (!victim->links.empty() && !victim->links.contains(other)) {
                    victim->links.erase(victim->links.begin());
                    victim->links.insert(other);
                }
            } else if (!victim->tags.empty()) {
                const tag came(other, 2);
                if (!victim->tags.contains(came)) {
                    victim->tags.erase(victim->tags.begin());
                    victim->tags.insert(came);
                }
            }
        }
    };

    // A key two numbers of which are one text
    struct label {
        int i = 0;

        bool operator==(const label&) const = default;

        string to_text() const {
            return string(std::to_string(i / 2));
        }
        static optional<label> from_text(const string&) {
            return label{};
        }

        struct hash {
            size_t operator()(const label& l) const noexcept {
                return size_t(l.i) * 0x9E3779B97F4A7C15ull;
            }
        };
    };

    struct amount {
        int n = 0;

        bool operator==(const amount&) const = default;

        void describe(field_list& f) {
            f.add("n", n);
        }
    };

    // A value with no object in it: nothing but itself tells it from another
    // whose hash is the same
    struct plain {
        int mark = 0;
        map<label, amount, label::hash> m;
        map<label, int, label::hash> flat;

        bool operator==(const plain& o) const {
            return mark == o.mark && m == o.m && flat == o.flat;
        }

        struct hash {
            size_t operator()(const plain& p) const noexcept {
                return size_t(p.mark) * 31 + p.m.size();
            }
        };

        void describe(field_list& f) {
            f.add("mark", mark);
            f.add("m", m);
            f.add("flat", flat);
        }
    };

    struct plains {
        tracked_ptr<knot> ring;   // of objects, and of one more: pairs past the bound of a comparison by pairs
        set<plain, plain::hash> values;
        tracked_ptr<plain> one;

        void describe(field_list& f) {
            f.add("ring", ring);
            f.add("values", values);
            f.add("one", one);
        }
    };

    // At most 48 of them from the bytes; other: in the other order, their
    // maps filled so too and of another capacity
    inline plains build_plains(bytes in, bool other) {
        plains p;
        const size_t objects = in.next() % 2 ? 40 + size_t(other) : 1;
        for (size_t i = 0; i < objects; ++i) {
            const tracked_ptr<knot> k = make_tracked<knot>();
            k->next = p.ring;
            p.ring = k;
        }
        tracked_ptr<knot> last = p.ring;
        while (last->next) {
            last = last->next;
        }
        last->next = p.ring;
        vector<plain> all;
        for (size_t n = 1 + in.next() % 48; n; --n) {
            const uint8_t b = in.next();
            plain x;
            x.mark = b & 3;
            x.m.reserve(other ? 8u << ((b >> 5) & 3) : 0);
            x.flat.reserve(other ? 8u << ((b >> 5) & 3) : 0);
            std::vector<std::pair<int, int>> entries;
            for (int i = (b >> 2) & 7; i; --i) {
                const uint8_t e = in.next();
                entries.push_back({e & 15, (e >> 4) == 15});   // (mostly one value, so that maps of two orders are often equal)
            }
            if (other) {
                std::reverse(entries.begin(), entries.end());
            }
            for (const auto& [key, v] : entries) {
                (b & 128 ? x.flat[label{key}] : x.m[label{key}].n) += v;   // (one sum in either order)
            }
            all.push_back(x);
        }
        if (other) {
            std::reverse(all.begin(), all.end());
        }
        for (const plain& x : all) {
            p.values.insert(x);
        }
        p.one = make_tracked<plain>(other ? all.back() : all.front());
        return p;
    }

    // What is wrong with the answers over two of those ("": nothing): told by
    // the values themselves, a map's entries of one text in the map's order,
    // a set's in any. equal: the truth
    inline std::string plains_are_wrong(const plains& a, const plains& b, bool& equal) {
        using entries = std::map<int, std::vector<int>>;
        using value = std::tuple<int, entries, entries>;
        auto of = [](const plain& x) {
            entries m, flat;
            for (const auto& [key, v] : x.m) {
                m[key.i / 2].push_back(v.n);
            }
            for (const auto& [key, n] : x.flat) {
                flat[key.i / 2].push_back(n);
            }
            return value(x.mark, m, flat);
        };
        auto all = [&](const plains& p) {
            std::vector<value> v;
            for (const plain& x : p.values) {
                v.push_back(of(x));
            }
            std::sort(v.begin(), v.end());
            return v;
        };
        const bool values = all(a) == all(b), one = of(*a.one) == of(*b.one);
        equal = values && one;
        if (deep_equal(a, b) != equal || deep_equal(b, a) != equal) {
            return "deep_equal of values in a set: " + std::to_string(!equal) + "\n" + std::string(debug_string(a).as_string_view()) + "\n" + std::string(debug_string(b).as_string_view());
        }
        if (deep_equal(a.values, b.values) != values || diff_fields(a, b).empty() != equal) {
            return "values in a set: deep_equal of it, or diff_fields\n" + std::string(debug_string(a).as_string_view()) + "\n" + std::string(debug_string(b).as_string_view());
        }
        if (values && deep_hash(a.values) != deep_hash(b.values)) {
            return "deep_hash of equal values in a set";
        }
        return "";
    }

    enum class outcome { answered, refused };

    inline std::string change_is_wrong(const drawing& a, const drawing& b, uint8_t moment, size_t which, bool by_value, outcome& what) {
        const drawing c = clone(a);
        const tracked_ptr<changing> state = make_tracked<changing>();
        changing& s = *state;
        s.by_value = by_value;
        s.which = which;
        vector<tracked_ptr<knot>>& all = s.all;
        auto meet = [&](const tracked_ptr<knot>& k) {
            if (k && std::find(all.begin(), all.end(), k) == all.end()) {
                all.push_back(k);
            }
        };
        meet(c.one);
        for (const auto& e : c.knots) meet(e.first);
        for (const auto& e : c.some_knots) meet(e);
        for (size_t i = 0; i < all.size(); ++i) {   // (grows while it is walked)
            const tracked_ptr<knot> k = all[i];
            for (const auto& e : k->links) meet(e);
            for (const auto& e : k->all) meet(e);
            for (const tag& t : k->tags) meet(t.to);
            meet(k->next);
        }
        const mapper_view<tag> of_tag{{"to", &tag::to}, {"mark", [&s](const tag& t) {
                                           s.dead += *static_cast<const volatile int*>(&t.alive) != tag::Alive;
                                           s.step();
                                           return t.mark;
                                       }},
                                      {"in", &tag::in}};
        const mapper_view<knot> view{{"links", &knot::links}, {"id", [&s](const knot& k) { s.met(k); s.step(); return k.id; }}, {"v", &knot::v}, {"next", &knot::next},
                                     {"all", &knot::all}, {"tags", &knot::tags, of_tag}};
        what = outcome::answered;
        try {
            (void)deep_equal(c, b, view);   // the reads counted
            s.at = 1 + std::exchange(s.read, 0) * moment / 256;
            s.last.clear();
            (void)deep_equal(c, b, view);
        } catch (const std::logic_error&) {
            what = outcome::refused;
        }
        return s.dead ? std::to_string(s.dead) + " reads of a value its set no longer has" : "";
    }
}
