//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The tools over describe and the object graph in CBOR, against Go's
// standard library where it does the same work (benchmarks/go/describe, the
// same tree).
//   describe sgcl [op=equal] [people=1000] [count] [shape=tree]
//
//   equal         deep_equal of two equal trees made apart (Go:
//                 reflect.DeepEqual)
//   hash          deep_hash of the tree (no reference)
//   debug_string  debug_string of the tree (no reference: Go's %+v prints
//                 a pointer's address, not what it points to)
//   clone         clone of the tree (no reference)
//   diff          diff_fields of the tree and a copy with one field changed
//   diff_added    diff_fields of no tree and the tree: one change that
//                 writes it whole
//   diff_each     diff_fields of the tree and a copy with every age changed
//                 (no reference)
//   validate      validate of the tree, every constraint met (no reference)
//   equal_aside, hash_aside, debug_string_aside, diff_aside,
//   validate_aside  the same tools under a view of the call whose value form
//                 stands over a type the value does not hold (std::string):
//                 what asking for a view costs a value it leaves alone
//                 (DESIGN 1653)
//   cbor_encode   cbor::encode of the tree (Go: encoding/gob's Encode of the
//                 same structs into a new Encoder, the type sent each time)
//   cbor_decode   cbor::decode of those bytes (Go: gob's Decode of its own)
//
// The tree: a root with ten managers, each with people / 10 reports; a
// person has a name, an age, a salary, three skills and the pointers to its
// reports. Prints nanoseconds per tree. The other shapes (diff of two
// equal values):
//   one   a single person, no reports (a small value: the fixed cost of a call)
//   map   a record holding a map of `people` records by value, keyed by text
//   set   a record holding a set of `people` pointers to persons
//   shared  a person whose reports are `people` persons, each of them also
//           reporting the next one (every object reached twice, no cycle)
//   ring    `people` persons in a cycle, each the only report of the one
//           before (deep_hash's second pass)
//   chain   `people` persons, each the only report of the one before: three
//           levels a person (its record, its reports, the pointer), so 166
//           are 498 levels, within cbor::decode's max_depth (the walks
//           below their first 32 levels by frames)
//   codes   a record holding a vector of `people` records by value, each
//           with leaves of a type of its own JSON (its to_json the program's
//           code): one alone, a vector of three, an optional one
//   nest    `people` records nested by value, each the only element of the
//           vector of the one before, each with a leaf of a type of its own
//           JSON: every test past the depth of 20 reads 20 open values (the
//           16 from the value and the 4 newest, four elements among them)
//   wrapnest the same through an optional, a variant and an optional
//           between the elements: the 4 newest hold one element, so every
//           test also reads one value more, down to the element pair
//   keyed   a record holding a sorted map of `people` entries whose keys
//           are of a type of its own text and JSON: the walks in the keys'
//           order take the keys' texts entry by entry, a test after each
//   nlst, nmap  a vector of `people` records, each holding a list (nlst) or a
//           sorted map (nmap) of one or two plain records: many small
//           containers, each walked with its own decision of which walk it
//           takes (package 1560's graph_walk_code)
//   stdlst, stdvec  a record holding a std::list (stdlst) or a std::vector
//           (stdvec) of `people` short strings (2 to 4 characters, kept
//           inside the string); stdlstn, stdvecn the same of names of 27
//           characters (past the 22 libc++ keeps inside): op debug_string by the
//           default views (core's walk, nothing of the program's code), op
//           debug_string_form, diff_form, equal_form and hash_form through a
//           view of std::string whose value form (the program's code) gives
//           its size: the list's
//           elements copied first (package 1560, review O6), the vector's by
//           index, the control
//   stdmapp, stdmapc  a record holding a std::map of `people` short strings
//           under the program's order (stdmapp: gathered in its own order
//           since package 1567, the checked walk before) or of pairs of short
//           strings (stdmapc: each composite value copied before its parts
//           are read); nstdlst a vector of `people` records, each holding a
//           std::list of two short strings (many small std containers, each
//           one decided): ops debug_string, debug_string_form and diff_form,
//           the form a view of std::string of the call; json_form,
//           cbor_form, protobuf_form (stdmapp alone), pbjson_form (stdmapp
//           alone) the writers through the same form, json_plain,
//           cbor_plain, protobuf_plain, pbjson_plain with no view: a std
//           map's entries copied first (package 1576)
//   vec, deq, lst, sset, hset, smap, hmap   a record holding `people`
//           records of plain members in one container (a vector, a deque, a
//           list, a sorted set, a hash set, a sorted map, a hash map): clone
//           of each kind, by the default views (op clone) or through a mapper
//           whose getter of each element's id runs and does nothing (op
//           clone_getter; hash_getter, equal_getter, debug_string_getter,
//           diff_getter, validate_getter, cbor_encode_getter the same for the
//           other tools: their reads run the program's code); the writers
//           over the shape's container alone, through a view of numbered
//           entries with no getter (W_plain) or with the getter of the id
//           (W_getter), W one of json, cbor, protobuf, pbjson
//           (protobuf::to_json), avro, xml (no map: lst, sset, hset, vec,
//           deq): a list's, a set's or a map's of the library's elements
//           held by their nodes where the getter runs (package 1576)
//   enums   a record holding a vector of `people` records by value, each
//           with enumerations of an unsigned 8-bit, a signed 32-bit and an
//           unsigned 64-bit type, the last under 2^63 (the common path), and
//           a number: clone and debug_string take each enumeration as it is
//           (DESIGN 1565, round 4)
//   ownseq, stdseq  a record holding a range of the program's own over a
//           std::vector (ownseq) or a std::vector (stdseq, the control) of
//           `people` numbers: the program's range walked by core's checked
//           iteration, its begin() and its end() each followed by the walk's
//           test (DESIGN 1624), std's by its own
//   valseq, refseq, libseq  a record holding `people` records of one number:
//           in a range of the program's own whose iterator gives each by
//           value (valseq: equal and diff keep the copies core makes of it,
//           DESIGN 1624, round 2), the same range giving references (refseq)
//           and a library vector (libseq), the controls (a range of numbers
//           by value does not compile: a number made at each step is no
//           const object core's iteration can bind)
//   ownmap, ownstep, stdmapn, libmapn  a record holding `people` numbers by
//           text keys in a map of the program's own over a sorted std::vector
//           whose iterators are pointers (ownmap) or of its own (ownstep),
//           its begin(), end() and find each followed by the walk's test
//           (DESIGN 1650), its steps by none (DESIGN 1651), in a std::map
//           (stdmapn) and in a library sorted_map (libmapn), the controls
//   rannum, ranstr  a record holding a sgcl::range over a forward iterator of
//           the program's, over `people` numbers (rannum) or short strings
//           (ranstr): walked as a range of the program's own, under a view of
//           std::string too (DESIGN 1653): ops debug_string, json_plain,
//           cbor_plain, ranstr's debug_string_form, diff_form, json_form,
//           cbor_form too
//   links, round, whole  `people` objects of a number, each with a set of
//           pointers to others of them: two at random (links: one graph a
//           run, of a fixed seed), the next two of a ring (round), all the
//           others (whole); linksd, roundd, wholed the same against one whose
//           last object's number differs: ops equal and hash. The objects
//           lead back to one another, where comparing pair by pair costs many
//           pairs an object (DESIGN 1656)
//   laps    `people` objects in one ring of pointers against a ring of
//           people + 1: each pair of them met, pair by pair
//   leaves  a tree of `people` objects, each holding the next four in a set
//           of pointers, the last levels' numbers apart; leaves8  the next
//           eight, the most tried one by one
//   dchain, dapart, drings, dstar, dtext, dhub, dnest  two graphs of objects
//           that differ, where pairs of unequal objects, the paths or the
//           texts of their changes are many (DESIGN 1657; op diff): a chain of
//           `people` objects each of which differs; two random graphs of two
//           links an object; rings of n and n + 1 objects, one apart; one
//           object against n, small, with a text of 100 000 characters, or
//           with n numbers; two objects that lead to each other, one with n
//           numbers, against a chain of 2 n
//   setmet  a vector of `people` sets of two pointers, one to a small object
//           and one to an object all lead to, whose set of nine records holds
//           `people` numbers, put in in the other order in the second value
//           (ops equal and diff)
//   badvec, badchain  `people` records in a vector or objects in a chain,
//           each of which fails its constraint (op validate)
//   loop, fork  `people` objects of a number and two pointers, in one ring of
//           the first pointer (loop) or a binary tree (fork), against an equal
//           one. These two, laps, leaves and leaves8 also under
//           equal_getter, hash_getter and diff_getter: the pointers of each
//           object (the last three: the one pointer, not the set) given by a
//           getter
//   staff, bosses  a team of `people` members, each with a pointer to a
//           boss, against one of another name: each his own boss, but the
//           last two one, which in the second value are two equal ones
//           (staff); one boss for all against ten equal ones (bosses): op
//           diff, and where a getter gives beside each member an object it
//           makes, of his name and a pointer to his boss (diff_getter), or a
//           record of two numbers (diff_record)
//   vshared, vtexts, pshared, ptexts (with the length of a list after the
//           name)  `people` lists of objects of a class with a virtual
//           destructor (v), or of the same class without one (p), read by a
//           view of the call that names its members by pointers: one list
//           against as many equal ones (shared; ops diff and equal), or
//           against none (texts; op diff)
//   ownmaps, valmaps  a vector of `people` records, each with a map of the
//           program's without find of three records of a number and a
//           pointer; ownmapsn, valmapsn  of three numbers. The iterator gives
//           a reference to the map's entry (own) or an entry by value (val)
//   keyed3, keyed8  a vector of `people` records, each with a hash map of
//           three or eight numbers by a key type of the program, its text its
//           own (ops hash, equal); keyed3s, keyed8s the records in a hash set,
//           the second value's filled in the other order (equal: each found
//           by its hash); keyed1  one such map of `people` entries
//   patterned  a record holding a vector of `people` records by value, each
//           with a text field checked against a pattern and a number with a
//           minimum (op validate: the pattern found in the thread's cache
//           by its text, once a record)
#include <benchmarks/common.h>
#include <sgcl/core/deque.h>
#include <sgcl/core/list.h>
#include <sgcl/core/map.h>
#include <sgcl/core/range.h>
#include <sgcl/core/set.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/sorted_set.h>
#include <sgcl/encoding/avro.h>
#include <sgcl/encoding/cbor.h>
#include <sgcl/encoding/graph.h>
#include <sgcl/encoding/json.h>
#include <sgcl/encoding/protobuf.h>
#include <sgcl/encoding/xml.h>

#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iterator>
#include <list>
#include <map>
#include <random>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

using namespace sgcl;
using namespace sgcl::encoding;

namespace {
    volatile size_t sink = 0;

    struct person {
        string name;
        int32_t age = 0;
        double salary = 0;
        vector<string> skills;
        vector<tracked_ptr<person>> reports;

        void describe(field_list& f) {
            f.add("name", name).number(1).length(1, 64);
            f.add("age", age).number(2).min(16).max(100);
            f.add("salary", salary).number(3).min(0);
            f.add("skills", skills).number(4);
            f.add("reports", reports).number(5);
        }
    };

    struct card {
        string title;
        int32_t n = 0;
        double weight = 0;
        vector<string> tags;

        void describe(field_list& f) {
            f.add("title", title).length(1, 64);
            f.add("n", n).min(0);
            f.add("weight", weight);
            f.add("tags", tags);
        }
    };

    enum class shade : uint8_t {};
    enum class rank : int32_t {};
    enum class serial : uint64_t {};

    struct marked {
        shade s{};
        rank r{};
        serial n{};
        int32_t id = 0;

        void describe(field_list& f) {
            f.add("s", s);
            f.add("r", r);
            f.add("n", n);
            f.add("id", id);
        }
    };

    struct marks {
        vector<marked> items;

        void describe(field_list& f) {
            f.add("items", items);
        }
    };

    struct catalog {
        map<string, card> cards;

        void describe(field_list& f) {
            f.add("cards", cards);
        }
    };

    struct circle {
        set<tracked_ptr<person>> members;

        void describe(field_list& f) {
            f.add("members", members);
        }
    };

    // An object with a set of pointers to its like
    struct joint {
        int32_t v = 0;
        set<tracked_ptr<joint>> to;
        tracked_ptr<joint> next;

        void describe(field_list& f) {
            f.add("v", v);
            f.add("to", to);
            f.add("next", next);
        }
    };

    // An object with two pointers to its like
    struct twig {
        int32_t v = 0;
        tracked_ptr<twig> next;
        tracked_ptr<twig> side;

        void describe(field_list& f) {
            f.add("v", v);
            f.add("next", next);
            f.add("side", side);
        }
    };

    // The shapes loop and fork
    tracked_ptr<twig> make_twigs(bool fork, int n) {
        vector<tracked_ptr<twig>> a;
        for (int i = 0; i < n; ++i) {
            a.push_back(make_tracked<twig>());
        }
        for (int i = 0; i < n; ++i) {
            if (!fork) {
                a[i]->next = a[(i + 1) % n];
            } else {
                if (2 * i + 1 < n) {
                    a[i]->next = a[2 * i + 1];
                }
                if (2 * i + 2 < n) {
                    a[i]->side = a[2 * i + 2];
                }
            }
        }
        return a[0];
    }

    // The shapes links, round, whole, laps, leaves and leaves8; other: their d forms
    tracked_ptr<joint> make_joints(const char* shape, int n, bool other) {
        vector<tracked_ptr<joint>> a;
        for (int i = 0; i < n; ++i) {
            a.push_back(make_tracked<joint>());
        }
        std::mt19937 r(1);
        for (int i = 0; i < n; ++i) {
            joint& x = *a[i];
            if (!std::strncmp(shape, "links", 5)) {
                x.to.insert(a[r() % unsigned(n)]);
                x.to.insert(a[r() % unsigned(n)]);
            } else if (!std::strncmp(shape, "round", 5)) {
                x.to.insert(a[(i + 1) % n]);
                x.to.insert(a[(i + 2) % n]);
            } else if (!std::strncmp(shape, "whole", 5)) {
                for (int j = 0; j < n; ++j) {
                    if (i != j) {
                        x.to.insert(a[j]);
                    }
                }
            } else if (!std::strcmp(shape, "laps")) {
                x.next = a[(i + 1) % n];
            } else {
                const int w = !std::strcmp(shape, "leaves8") ? 8 : 4;
                x.v = w * i + 1 < n ? 0 : i;
                for (int j = w * i + 1; j < std::min(w * i + w + 1, n); ++j) {
                    x.to.insert(a[j]);
                }
            }
        }
        a[n - 1]->v += other;
        return a[0];
    }

    // The shapes staff and bosses
    struct member {
        string name;
        int32_t age = 0;
        tracked_ptr<member> boss;

        void describe(field_list& f) {
            f.add("name", name);
            f.add("age", age);
            f.add("boss", boss);
        }
    };

    struct team {
        string name;
        vector<tracked_ptr<member>> who;

        void describe(field_list& f) {
            f.add("name", name);
            f.add("who", who);
        }
    };

    struct pass {
        string title;
        tracked_ptr<member> of;

        void describe(field_list& f) {
            f.add("title", title);
            f.add("of", of);
        }
    };

    struct grade {
        int32_t step = 0;
        int32_t since = 0;

        void describe(field_list& f) {
            f.add("step", step);
            f.add("since", since);
        }
    };

    tracked_ptr<member> make_member(const std::string& name, int32_t age, const tracked_ptr<member>& boss) {
        tracked_ptr<member> m = make_tracked<member>();
        m->name = string(name);
        m->age = age;
        m->boss = boss;
        return m;
    }

    tracked_ptr<team> make_team(bool ten, int n, bool other) {
        tracked_ptr<team> t = make_tracked<team>();
        t->name = other ? "others" : "team";
        vector<tracked_ptr<member>> bosses;
        for (int i = 0; i < (ten ? 10 : n); ++i) {
            // (the last two of staff: of one name, one object in the first value)
            bosses.push_back(make_member("boss" + std::to_string(ten ? 0 : std::min(i, n - 2)), 50, nullptr));
        }
        for (int i = 0; i < n; ++i) {
            const int boss = ten ? (other ? i % 10 : 0) : other ? i : std::min(i, n - 2);
            t->who.push_back(make_member("member" + std::to_string(i), 20, bosses[boss]));
        }
        return t;
    }

    // A key of the program's, its text its own
    struct badge {
        string name;

        bool operator==(const badge&) const = default;

        string to_text() const {
            return name;
        }
        static optional<badge> from_text(const string& s) {
            return badge{s};
        }

        struct hash {
            size_t operator()(const badge& b) const noexcept {
                return b.name.hash();
            }
        };
    };

    struct keyed_row {
        int32_t id = 0;
        map<badge, int32_t, badge::hash> by;

        bool operator==(const keyed_row& o) const {
            return id == o.id && by == o.by;
        }

        void describe(field_list& f) {
            f.add("id", id);
            f.add("by", by);
        }

        struct hash {
            size_t operator()(const keyed_row& r) const noexcept {
                return size_t(uint32_t(r.id)) * 0x9E3779B97F4A7C15ull;
            }
        };
    };

    struct keyed_rows {
        vector<keyed_row> rows;
        set<keyed_row, keyed_row::hash> held;

        void describe(field_list& f) {
            f.add("rows", rows);
            f.add("held", held);
        }
    };

    // The shapes keyed1, keyed3, keyed8; keyed3s, keyed8s (sets)
    tracked_ptr<keyed_rows> make_keyed(int rows, int entries, bool in_set, bool turned) {
        vector<badge> keys;
        for (int i = 0; i < entries; ++i) {
            keys.push_back(badge{string("key" + std::to_string(i))});
        }
        tracked_ptr<keyed_rows> k = make_tracked<keyed_rows>();
        for (int i = 0; i < rows; ++i) {
            keyed_row r;
            r.id = turned ? rows - 1 - i : i;
            for (int e = 0; e < entries; ++e) {
                r.by[keys[e]] = r.id + e;
            }
            if (in_set) {
                k->held.insert(r);
            } else {
                k->rows.push_back(r);
            }
        }
        return k;
    }

    // A type of its own JSON: every walk reads it through the program's code
    struct code {
        int64_t v = 0;

        json to_json() const {
            return json(v);
        }

        static optional<code> from_json(const json& j) {
            return code{j.as_int(0)};
        }
    };

    struct entry {
        code id;
        int32_t n = 0;
        vector<code> codes;
        optional<code> spare;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("n", n);
            f.add("codes", codes);
            f.add("spare", spare);
        }
    };

    struct ledger {
        vector<entry> entries;

        void describe(field_list& f) {
            f.add("entries", entries);
        }
    };

    // nest: a level nested by value in the vector of the one before
    struct level {
        code c;
        vector<level> next;

        void describe(field_list& f) {
            f.add("c", c);
            f.add("next", next);
        }
    };

    tracked_ptr<level> make_nest(int people) {
        tracked_ptr<level> top = make_tracked<level>();
        level* at = top.get();   // the top keeps every level reachable
        for (int i = 0; i < people; ++i) {
            at->c = code{i};
            if (i + 1 < people) {
                at->next.push_back(level{});
                at = &at->next.back();
            }
        }
        return top;
    }

    // wrapnest: between two levels' elements an optional, a variant and an
    // optional, each open while the walk is in it
    struct wlevel;

    struct wtail {
        vector<wlevel> v;

        void describe(field_list& f) {
            f.add("v", v);
        }
    };

    struct wmid2 {
        optional<wtail> o;

        void describe(field_list& f) {
            f.add("o", o);
        }
    };

    struct wmid {
        variant<int64_t, wmid2> v;

        void describe(field_list& f) {
            f.add("v", v);
        }
    };

    struct wlevel {
        code c;
        optional<wmid> next;

        void describe(field_list& f) {
            f.add("c", c);
            f.add("next", next);
        }
    };

    tracked_ptr<wlevel> make_wrapnest(int people) {
        tracked_ptr<wlevel> top = make_tracked<wlevel>();
        wlevel* at = top.get();   // the top keeps every level reachable
        for (int i = 0; i < people; ++i) {
            at->c = code{i};
            if (i + 1 < people) {
                at->next.emplace();
                wmid2& m = at->next->v.emplace<1>();
                m.o.emplace();
                m.o->v.push_back(wlevel{});
                at = &m.o->v.back();
            }
        }
        return top;
    }

    // keyed: keys of a type of its own text (and JSON)
    struct tag {
        int64_t v = 0;

        string to_text() const {
            return string("tag " + std::to_string(v));
        }

        static optional<tag> from_text(const string& s) {
            return tag{std::stoll(std::string(s.as_string_view().substr(4)))};
        }

        json to_json() const {
            return json(v);
        }

        static optional<tag> from_json(const json& j) {
            return tag{j.as_int(0)};
        }

        bool operator<(const tag& o) const noexcept {
            return v < o.v;
        }

        friend bool operator==(const tag& a, const tag& b) noexcept {
            return a.v == b.v;
        }
    };

    struct keyed {
        sorted_map<tag, int64_t> entries;

        void describe(field_list& f) {
            f.add("entries", entries);
        }
    };

    tracked_ptr<keyed> make_keyed(int people) {
        tracked_ptr<keyed> k = make_tracked<keyed>();
        for (int i = 0; i < people; ++i) {
            k->entries.try_emplace(tag{i}, int64_t(i));
        }
        return k;
    }

    // vec ... hmap: records of plain members in one container of each kind
    struct slot {
        int64_t id = 0;
        int32_t n = 0;
        double w = 0;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("n", n);
            f.add("w", w);
        }

        friend bool operator==(const slot& a, const slot& b) noexcept {
            return a.id == b.id;
        }

        friend bool operator<(const slot& a, const slot& b) noexcept {
            return a.id < b.id;
        }
    };

    struct slot_hash {
        size_t operator()(const slot& s) const noexcept {
            return std::hash<int64_t>()(s.id);
        }
    };

    struct slots {
        vector<slot> v;
        deque<slot> d;
        list<slot> l;
        sorted_set<slot> ss;
        set<slot, slot_hash> hs;
        sorted_map<int64_t, slot> sm;
        map<int64_t, slot> hm;

        void describe(field_list& f) {
            f.add("v", v);
            f.add("d", d);
            f.add("l", l);
            f.add("ss", ss);
            f.add("hs", hs);
            f.add("sm", sm);
            f.add("hm", hm);
        }

        // the elements of the shape's container
        size_t count(const char* shape) const {
            if (!std::strcmp(shape, "vec")) {
                return v.size();
            }
            if (!std::strcmp(shape, "deq")) {
                return d.size();
            }
            if (!std::strcmp(shape, "lst")) {
                return l.size();
            }
            if (!std::strcmp(shape, "sset")) {
                return ss.size();
            }
            if (!std::strcmp(shape, "hset")) {
                return hs.size();
            }
            if (!std::strcmp(shape, "smap")) {
                return sm.size();
            }
            return hm.size();
        }
    };

    // nlst, nmap: many small containers of plain records
    struct nest_list {
        int64_t id = 0;
        list<slot> l;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("l", l);
        }
    };

    struct nest_map {
        int64_t id = 0;
        sorted_map<int64_t, slot> m;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("m", m);
        }
    };

    struct nests {
        vector<nest_list> lists;
        vector<nest_map> maps;

        void describe(field_list& f) {
            f.add("lists", lists);
            f.add("maps", maps);
        }

        // the small containers of the shape
        size_t count(bool maps_shape) const {
            size_t n = 0;
            if (maps_shape) {
                for (const nest_map& r : maps) {
                    n += r.m.size() ? 1 : 0;
                }
            } else {
                for (const nest_list& r : lists) {
                    n += r.l.size() ? 1 : 0;
                }
            }
            return n;
        }
    };

    tracked_ptr<nests> make_nests(bool maps_shape, int people) {
        tracked_ptr<nests> s = make_tracked<nests>();
        for (int i = 0; i < people; ++i) {
            if (maps_shape) {
                nest_map r;
                r.id = i;
                for (int k = 0; k <= i % 2; ++k) {
                    r.m.try_emplace(int64_t(k), slot{i * 2 + k, k, 0.5});
                }
                s->maps.push_back(r);
            } else {
                nest_list r;
                r.id = i;
                for (int k = 0; k <= i % 2; ++k) {
                    r.l.push_back(slot{i * 2 + k, k, 0.5});
                }
                s->lists.push_back(r);
            }
        }
        return s;
    }

    // ownseq: a range of the program's own over a std::vector, its begin(),
    // end() and size() the program's code (DESIGN 1624)
    struct own_numbers {
        using value_type = int64_t;
        std::vector<int64_t> v;

        const int64_t* begin() const {
            return v.data();
        }
        const int64_t* end() const {
            return v.data() + v.size();
        }
        size_t size() const {
            return v.size();
        }
        void push_back(int64_t x) {
            v.push_back(x);
        }
        void clear() {
            v.clear();
        }
    };

    // valseq, refseq, libseq: a record of one number, made from it
    struct one_number {
        int64_t n = 0;

        one_number() = default;
        one_number(int64_t v) noexcept : n(v) {}

        void describe(field_list& f) {
            f.add("n", n);
        }
    };

    // valseq (ByValue): a range of the program's own over a std::vector of
    // those records, its iterator giving each as a const object made at
    // each step, so a walk keeping places keeps copies; refseq: the same
    // range giving references
    template<bool ByValue>
    struct own_records {
        using value_type = one_number;
        std::vector<one_number> v;

        struct iterator {
            using value_type = one_number;
            using difference_type = std::ptrdiff_t;
            using iterator_category = std::forward_iterator_tag;

            const one_number* p = nullptr;

            std::conditional_t<ByValue, const one_number, const one_number&> operator*() const {
                return *p;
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

        iterator begin() const {
            return iterator{v.data()};
        }
        iterator end() const {
            return iterator{v.data() + v.size()};
        }
        size_t size() const {
            return v.size();
        }
        void push_back(const one_number& x) {
            v.push_back(x);
        }
        void clear() {
            v.clear();
        }
    };

    // A map of the program's own over a sorted std::vector of entries: its
    // begin(), end(), size() and find are the program's code; its iterators
    // pointers, or (OwnSteps) an iterator of its own, whose steps no test
    // follows (DESIGN 1651)
    template<bool OwnSteps>
    struct own_entries {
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

    // ownseq, stdseq, valseq, refseq, libseq, ownmap, ownstep, stdmapn,
    // libmapn: a record holding that range, vector or map
    template<class C>
    struct seq_of {
        C xs;

        void describe(field_list& f) {
            f.add("xs", xs);
        }
    };

    template<class C>
    tracked_ptr<seq_of<C>> make_seq(int people) {
        tracked_ptr<seq_of<C>> s = make_tracked<seq_of<C>>();
        for (int i = 0; i < people; ++i) {
            s->xs.push_back(int64_t(i) * 3);
        }
        return s;
    }

    // number i times 3 under the key "k" and i in seven digits, in the keys' order
    template<class C>
    tracked_ptr<seq_of<C>> make_map(int people) {
        tracked_ptr<seq_of<C>> s = make_tracked<seq_of<C>>();
        if constexpr (requires { s->xs.v.reserve(1); }) {
            s->xs.v.reserve(size_t(people));
        }
        for (int i = 0; i < people; ++i) {
            char key[16];
            std::snprintf(key, sizeof key, "k%07d", i);
            if constexpr (requires { s->xs.v.emplace_back(key, 0); }) {
                s->xs.v.emplace_back(key, int64_t(i) * 3);
            } else {
                s->xs.emplace(key, int64_t(i) * 3);
            }
        }
        return s;
    }

    // stdlst, stdvec: std's containers of short strings; stdlstn, stdvecn of names of 27 characters
    template<class C>
    struct std_strings {
        using l_type = C;

        C l;

        void describe(field_list& f) {
            f.add("l", l).number(1);   // protobuf's field number (its writers' cases)
        }
    };

    template<class C>
    tracked_ptr<std_strings<C>> make_std_strings(int people, bool names) {
        tracked_ptr<std_strings<C>> s = make_tracked<std_strings<C>>();
        for (int i = 0; i < people; ++i) {
            if (names) {
                std::string n = std::to_string(i);
                s->l.push_back("person-name-" + std::string(15 - n.size(), '0') + n);   // 27 characters
            } else {
                s->l.push_back("s" + std::to_string(i % 1000));
            }
        }
        return s;
    }

    // each string read through its value form: its size
    template<class C>
    mapper_view<std_strings<C>> std_strings_view() {
        const mapper_view<std::string> sv([](const std::string& s) { return int64_t(s.size()); });
        return mapper_view<std_strings<C>>({{"l", &std_strings<C>::l, sv}});
    }

    template<class C>
    double run_std_strings(const char* op, const tracked_ptr<std_strings<C>>& a, const tracked_ptr<std_strings<C>>& b, long count);

    // stdmapp, stdmapc, nstdlst: every string read through its value form, a
    // view of the call. stdmapp: a std::map of `people` short strings under
    // the program's order (gathered in its own order since package 1567, the
    // checked walk before); stdmapc: a std::map of pairs of short strings (a
    // composite value, copied before its parts are read, in its keys'
    // order); nstdlst: a vector of `people` records, each holding a
    // std::list of two short strings (many small std containers, each one
    // decided)
    struct programs_less {
        bool operator()(const std::string& a, const std::string& b) const noexcept {
            return a < b;
        }
    };

    using std_map_p = std::map<std::string, std::string, programs_less>;
    using std_map_c = std::map<std::string, std::pair<std::string, std::string>>;

    template<class C>
    tracked_ptr<std_strings<C>> make_std_map(int people) {
        tracked_ptr<std_strings<C>> s = make_tracked<std_strings<C>>();
        for (int i = 0; i < people; ++i) {
            std::string k = std::to_string(i);
            k = "k" + std::string(6 - k.size(), '0') + k;
            if constexpr (std::is_same_v<typename C::mapped_type, std::string>) {
                s->l.emplace(k, "s" + std::to_string(i % 1000));
            } else {
                s->l.emplace(k, typename C::mapped_type("a" + std::to_string(i % 1000), "b" + std::to_string(i % 1000)));
            }
        }
        return s;
    }

    // rannum, ranstr: a sgcl::range over a forward iterator of the program's
    template<class E>
    struct step_iterator {
        using iterator_category = std::forward_iterator_tag;
        using value_type = E;
        using difference_type = std::ptrdiff_t;
        using pointer = const E*;
        using reference = const E&;

        const E* p = nullptr;

        step_iterator() = default;
        explicit step_iterator(const E* q) : p(q) {}
        template<class M>
        step_iterator(std::move_iterator<M> m) : p(std::addressof(*m.base())) {}   // core's reading forms ask it of a range

        const E& operator*() const {
            return *p;
        }
        step_iterator& operator++() {
            ++p;
            return *this;
        }
        step_iterator operator++(int) {
            step_iterator t = *this;
            ++p;
            return t;
        }
        bool operator==(const step_iterator&) const = default;
    };

    template<class E>
    using range_of = std_strings<range<step_iterator<E>>>;

    // a range over the elements, which outlive it
    template<class E>
    tracked_ptr<range_of<E>> make_range(const std::vector<E>& v) {
        tracked_ptr<range_of<E>> s = make_tracked<range_of<E>>();
        s->l = range<step_iterator<E>>(step_iterator<E>(v.data()), step_iterator<E>(v.data() + v.size()));
        return s;
    }

    struct small_list {
        std::list<std::string> l;

        void describe(field_list& f) {
            f.add("l", l);
        }
    };

    struct small_lists {
        sgcl::vector<small_list> v;

        void describe(field_list& f) {
            f.add("v", v);
        }
    };

    tracked_ptr<small_lists> make_small_lists(int people) {
        tracked_ptr<small_lists> s = make_tracked<small_lists>();
        for (int i = 0; i < people; ++i) {
            small_list r;
            r.l.push_back("s" + std::to_string(i % 1000));
            r.l.push_back("t" + std::to_string(i % 1000));
            s->v.push_back(r);
        }
        return s;
    }


    bool is_kind(const char* shape) {
        for (const char* k : {"vec", "deq", "lst", "sset", "hset", "smap", "hmap"}) {
            if (!std::strcmp(shape, k)) {
                return true;
            }
        }
        return false;
    }

    tracked_ptr<slots> make_slots(const char* shape, int people) {
        tracked_ptr<slots> s = make_tracked<slots>();
        for (int i = 0; i < people; ++i) {
            const slot e{i, i % 100, i * 0.25};
            if (!std::strcmp(shape, "vec")) {
                s->v.push_back(e);
            } else if (!std::strcmp(shape, "deq")) {
                s->d.push_back(e);
            } else if (!std::strcmp(shape, "lst")) {
                s->l.push_back(e);
            } else if (!std::strcmp(shape, "sset")) {
                s->ss.insert(e);
            } else if (!std::strcmp(shape, "hset")) {
                s->hs.insert(e);
            } else if (!std::strcmp(shape, "smap")) {
                s->sm.try_emplace(int64_t(i), e);
            } else {
                s->hm.try_emplace(int64_t(i), e);
            }
        }
        return s;
    }

    // every element's id read through a getter that does nothing more
    mapper<slots> slots_mapper() {
        const mapper<slot> m({
            {"id", &slot::id, [](const slot& e) { return e.id; }},
            {"n", &slot::n, &slot::n},
            {"w", &slot::w, &slot::w},
        });
        return mapper<slots>({
            {"v", &slots::v, &slots::v, m},
            {"d", &slots::d, &slots::d, m},
            {"l", &slots::l, &slots::l, m},
            {"ss", &slots::ss, &slots::ss, m},
            {"hs", &slots::hs, &slots::hs, m},
            {"sm", &slots::sm, &slots::sm, m},
            {"hm", &slots::hm, &slots::hm, m},
        });
    }

    // The shape's container alone, its entries numbered, through the getter
    // of each element's id (getter) or its member
    mapper_view<slots> slots_writer_view(const char* shape, bool getter) {
        const mapper_view<slot> m = getter ? mapper_view<slot>({
                                                 {"id", [](const slot& e) { return e.id; }, {.number = 1}},
                                                 {"n", &slot::n, {.number = 2}},
                                                 {"w", &slot::w, {.number = 3}},
                                             })
                                           : mapper_view<slot>({
                                                 {"id", &slot::id, {.number = 1}},
                                                 {"n", &slot::n, {.number = 2}},
                                                 {"w", &slot::w, {.number = 3}},
                                             });
        if (!std::strcmp(shape, "vec")) {
            return mapper_view<slots>({{"v", &slots::v, m, {.number = 1}}});
        }
        if (!std::strcmp(shape, "deq")) {
            return mapper_view<slots>({{"d", &slots::d, m, {.number = 1}}});
        }
        if (!std::strcmp(shape, "lst")) {
            return mapper_view<slots>({{"l", &slots::l, m, {.number = 1}}});
        }
        if (!std::strcmp(shape, "sset")) {
            return mapper_view<slots>({{"ss", &slots::ss, m, {.number = 1}}});
        }
        if (!std::strcmp(shape, "hset")) {
            return mapper_view<slots>({{"hs", &slots::hs, m, {.number = 1}}});
        }
        if (!std::strcmp(shape, "smap")) {
            return mapper_view<slots>({{"sm", &slots::sm, m, {.number = 1}}});
        }
        return mapper_view<slots>({{"hm", &slots::hm, m, {.number = 1}}});
    }

    // A writer op over the slots (W_plain, W_getter): its writer and
    // whether through the getter; false: not such an op
    bool writer_op(const char* op, const char*& writer, bool& getter) {
        static const char* const writers[] = {"json", "cbor", "protobuf", "pbjson", "avro", "xml"};
        for (const char* w : writers) {
            const size_t n = std::strlen(w);
            if (!std::strncmp(op, w, n) && (!std::strcmp(op + n, "_plain") || !std::strcmp(op + n, "_getter"))) {
                writer = w;
                getter = !std::strcmp(op + n, "_getter");
                return true;
            }
        }
        return false;
    }

    // the levels of a nest, the input's own depth
    size_t nest_depth(const tracked_ptr<level>& top) {
        size_t n = 0;
        for (const level* l = top.get(); l; l = l->next.empty() ? nullptr : &l->next[0]) {
            ++n;
        }
        return n;
    }

    size_t wrapnest_depth(const tracked_ptr<wlevel>& top) {
        size_t n = 0;
        for (const wlevel* l = top.get(); l;) {
            ++n;
            const wtail* t = l->next && l->next->v.index() == 1 && get<1>(l->next->v).o ? &*get<1>(l->next->v).o : nullptr;
            l = t && !t->v.empty() ? &t->v[0] : nullptr;
        }
        return n;
    }

    struct coded {
        string code;
        int32_t n = 0;

        void describe(field_list& f) {
            f.add("code", code).pattern("^[A-Z]{3}-[0-9]+$");
            f.add("n", n).min(0);
        }
    };

    struct codebook {
        vector<coded> entries;

        void describe(field_list& f) {
            f.add("entries", entries);
        }
    };

    // dchain ... dnest, badchain: an object of the graphs that differ
    struct part {
        int32_t v = 0;
        string s;
        tracked_ptr<part> next;
        vector<int32_t> e;
        vector<tracked_ptr<part>> l;

        void describe(field_list& f) {
            f.add("v", v).min(0);
            f.add("s", s);
            f.add("next", next);
            f.add("e", e);
            f.add("l", l);
        }
    };

    vector<tracked_ptr<part>> make_parts(size_t n, int32_t v = 0) {
        vector<tracked_ptr<part>> all;
        for (size_t i = 0; i < n; ++i) {
            all.push_back(make_tracked<part>());
            all[i]->v = v;
        }
        return all;
    }

    tracked_ptr<part> part_chain(size_t n, int32_t v) {
        const vector<tracked_ptr<part>> all = make_parts(n, v);
        for (size_t i = 0; i + 1 < n; ++i) {
            all[i]->next = all[i + 1];
        }
        return all[0];
    }

    // The first value of a shape that differs, or the second
    tracked_ptr<part> make_apart(const char* shape, size_t n, bool second) {
        if (!std::strcmp(shape, "dchain")) {
            return part_chain(n, second);
        }
        if (!std::strcmp(shape, "dapart")) {
            const vector<tracked_ptr<part>> all = make_parts(n);
            std::mt19937 r(second ? 5 : 6);
            for (const auto& x : all) {
                x->l.push_back(all[r() % n]);
                x->l.push_back(all[r() % n]);
            }
            all[n - 1]->v = second;
            return all[0];
        }
        if (!std::strcmp(shape, "drings")) {
            const vector<tracked_ptr<part>> all = make_parts(n + second);
            for (size_t i = 0; i < all.size(); ++i) {
                all[i]->next = all[(i + 1) % all.size()];
            }
            all[all.size() - 1]->v = second;
            return all[0];
        }
        if (!std::strcmp(shape, "dnest")) {
            if (second) {
                return part_chain(2 * n, 0);
            }
            const vector<tracked_ptr<part>> all = make_parts(2);
            all[0]->next = all[1];
            all[1]->next = all[0];
            for (size_t i = 0; i < n; ++i) {
                all[0]->e.push_back(int32_t(i));
            }
            return all[0];
        }
        // dstar, dtext, dhub: one object n times, and n objects
        const tracked_ptr<part> top = make_tracked<part>();
        const tracked_ptr<part> one = make_tracked<part>();
        if (!std::strcmp(shape, "dtext")) {
            one->s = string(std::string(100'000, 'x'));
        }
        for (size_t i = 0; i < n; ++i) {
            if (!std::strcmp(shape, "dhub")) {
                one->e.push_back(int32_t(i));
            }
            top->l.push_back(second ? make_tracked<part>() : one);
            if (second) {
                top->l[i]->v = int32_t(i) + 1;
            }
        }
        return top;
    }

    // setmet: an object with a set of records of numbers
    struct grain {
        int32_t id = 0;
        vector<int32_t> e;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("e", e);
        }

        friend bool operator==(const grain& a, const grain& b) noexcept {
            return a.id == b.id;
        }
    };

    struct grain_hash {
        size_t operator()(const grain& g) const noexcept {
            return std::hash<int32_t>()(g.id);
        }
    };

    struct bag {
        set<grain, grain_hash> in;

        void describe(field_list& f) {
            f.add("in", in);
        }
    };

    struct bags {
        vector<set<tracked_ptr<bag>>> v;

        void describe(field_list& f) {
            f.add("v", v);
        }
    };

    tracked_ptr<bags> make_bags(size_t n, bool second) {
        const tracked_ptr<bags> all = make_tracked<bags>();
        auto filled = [](size_t numbers, int32_t last) {
            const tracked_ptr<bag> b = make_tracked<bag>();
            for (int32_t i = 0; i < 9; ++i) {
                grain one;
                one.id = i;
                for (size_t k = 0; k < (numbers + 8) / 9; ++k) {
                    one.e.push_back(int32_t(k) * 9 + i);
                }
                one.e.push_back(last);
                b->in.insert(one);
            }
            return b;
        };
        const tracked_ptr<bag> shared = filled(n, -1);
        for (size_t i = 0; i < n; ++i) {
            const tracked_ptr<bag> small = filled(1, int32_t(i));
            set<tracked_ptr<bag>> s;
            s.insert(second ? shared : small);
            s.insert(second ? small : shared);
            all->v.push_back(s);
        }
        return all;
    }

    tracked_ptr<codebook> make_bad_codebook(int people) {
        tracked_ptr<codebook> c = make_tracked<codebook>();
        for (int i = 0; i < people; ++i) {
            c->entries.push_back(coded{string("abc-" + std::to_string(i)), i});
        }
        return c;
    }

    tracked_ptr<codebook> make_codebook(int people) {
        tracked_ptr<codebook> c = make_tracked<codebook>();
        for (int i = 0; i < people; ++i) {
            c->entries.push_back(coded{string("ABC-" + std::to_string(i)), i});
        }
        return c;
    }

    tracked_ptr<ledger> make_ledger(int people) {
        tracked_ptr<ledger> l = make_tracked<ledger>();
        for (int i = 0; i < people; ++i) {
            entry e;
            e.id = code{i};
            e.n = i;
            e.codes = {code{3 * i}, code{3 * i + 1}, code{3 * i + 2}};
            e.spare = code{-i};
            l->entries.push_back(e);
        }
        return l;
    }

    tracked_ptr<person> make(int i) {
        tracked_ptr<person> p = make_tracked<person>();
        const std::string n = std::to_string(i);
        p->name = string("Person number " + n);
        p->age = 20 + i % 60;
        p->salary = 3000 + i * 1.5;
        p->skills = {string("c++"), string("skill " + n), string("go")};
        return p;
    }

    tracked_ptr<marks> make_marks(int people) {
        tracked_ptr<marks> m = make_tracked<marks>();
        for (int i = 0; i < people; ++i) {
            marked e;
            e.s = shade(uint8_t(i));
            e.r = rank(i - people / 2);
            e.n = serial(uint64_t(i) * 1000003u);
            e.id = i;
            m->items.push_back(e);
        }
        return m;
    }

    tracked_ptr<catalog> make_catalog(int people) {
        tracked_ptr<catalog> c = make_tracked<catalog>();
        for (int i = 0; i < people; ++i) {
            card k;
            k.title = string("Card number " + std::to_string(i));
            k.n = i;
            k.weight = i * 0.5;
            k.tags = {string("a"), string("b")};
            c->cards.insert_or_assign(string("key " + std::to_string(i)), k);
        }
        return c;
    }

    tracked_ptr<circle> make_circle(int people) {
        tracked_ptr<circle> c = make_tracked<circle>();
        for (int i = 0; i < people; ++i) {
            c->members.insert(make(i));
        }
        return c;
    }

    // shared, or ring (the last report of the last one the first)
    tracked_ptr<person> chained(int people, bool ring) {
        tracked_ptr<person> root = make(0);
        for (int i = 0; i < people; ++i) {
            root->reports.push_back(make(i + 1));
        }
        for (int i = 0; i + 1 < people; ++i) {
            root->reports[size_t(i)]->reports.push_back(root->reports[size_t(i) + 1]);
        }
        if (ring && people) {
            root->reports[size_t(people) - 1]->reports.push_back(root->reports[0]);
            return root->reports[0];
        }
        return root;
    }

    tracked_ptr<person> chain(int people) {
        tracked_ptr<person> head;
        for (int i = people; i-- > 0;) {
            tracked_ptr<person> p = make(i);
            if (head) {
                p->reports.push_back(head);
            }
            head = p;
        }
        return head;
    }

    // The persons of a chain, each the only report of the one before
    size_t chain_length(const tracked_ptr<person>& head) {
        size_t n = 0;
        for (const person* p = head.get(); p; p = p->reports.empty() ? nullptr : p->reports[0].get()) {
            ++n;
        }
        return n;
    }

    tracked_ptr<person> tree(int people) {
        tracked_ptr<person> root = make(0);
        int i = 1;
        for (int m = 0; m < 10; ++m) {
            tracked_ptr<person> boss = make(i++);
            for (int r = 0; r < people / 10; ++r) {
                boss->reports.push_back(make(i++));
            }
            root->reports.push_back(boss);
        }
        return root;
    }

    template<class F>
    double timed(long count, F&& f);

    // The ops but cbor_decode over two equal values of a shape
    template<class T>
    double run_shape(const char* op, const tracked_ptr<T>& a, const tracked_ptr<T>& b, long count);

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
}

namespace {
    // The writers over the shape's container (W_plain, W_getter)
    double run_writer(const char* op, const char* shape, const tracked_ptr<slots>& a, long count) {
        const char* w = nullptr;
        bool getter = false;
        (void)writer_op(op, w, getter);
        const mapper_view<slots> v = slots_writer_view(shape, getter);
        if (!std::strcmp(w, "json")) {
            return timed(count, [&] { sink += json::stringify(*a, v)->size(); });
        }
        if (!std::strcmp(w, "cbor")) {
            return timed(count, [&] { sink += cbor::encode(*a, v)->size(); });
        }
        if (!std::strcmp(w, "protobuf")) {
            return timed(count, [&] { sink += protobuf::encode(*a, v).size(); });
        }
        if (!std::strcmp(w, "pbjson")) {
            return timed(count, [&] { sink += protobuf::to_json(*a, v).size(); });
        }
        if (!std::strcmp(w, "avro")) {
            const avro_schema s = avro_schema::of<slots>(v, "slots");
            return timed(count, [&] { sink += avro::encode(*a, s, v).size(); });
        }
        if (!std::strcmp(shape + 1, "map")) {
            std::fprintf(stderr, "describe: a map has no form in XML\n");
            std::exit(2);
        }
        return timed(count, [&] { sink += xml::stringify("slots", *a, v)->size(); });
    }

    // vshared, vtexts, pshared, ptexts
    struct no_base {};

    struct virtual_base {
        virtual ~virtual_base() = default;
    };

    template<class Base>
    struct link : Base {
        int32_t v = 0;
        int32_t w = 0;
        tracked_ptr<link> next;
        tracked_ptr<link> side;
    };

    template<class Base>
    double run_links(const char* op, bool texts, int lists, int length, long count) {
        using T = link<Base>;
        const mapper_view<T> view{{"v", &T::v}, {"w", &T::w}, {"next", &T::next}, {"side", &T::side}};
        const auto list = [&](int32_t from) {
            tracked_ptr<T> at;
            for (int i = 0; i < length; ++i) {
                const tracked_ptr<T> x = make_tracked<T>();
                x->v = from + i;
                x->next = at;
                at = x;
            }
            return at;
        };
        vector<tracked_ptr<T>> a, b;
        const tracked_ptr<T> one = list(0);
        for (int i = 0; i < lists; ++i) {
            a.push_back(texts ? list(i) : one);
            if (!texts) {
                b.push_back(list(0));
            }
        }
        if (diff_fields(a, b, view).size() != (texts ? size_t(lists) : 0)) {
            std::fprintf(stderr, "describe: the lists of %d differ in another number of places\n", length);
            std::exit(1);
        }
        if (!std::strcmp(op, "diff")) {
            return timed(count, [&] { sink += diff_fields(a, b, view).size(); });
        }
        if (!std::strcmp(op, "equal") && !texts) {
            return timed(count, [&] { sink += deep_equal(a, b, view); });
        }
        std::fprintf(stderr, "describe: no %s for this shape\n", op);
        std::exit(2);
    }

    // ownmaps, valmaps, ownmapsn, valmapsn: a map without find
    template<class V, bool ByValue>
    struct plain_map {
        using key_type = string;
        using mapped_type = V;
        using value_type = pair<string, V>;

        struct const_iterator {
            using value_type = plain_map::value_type;
            using difference_type = std::ptrdiff_t;
            using iterator_category = std::forward_iterator_tag;

            const value_type* at = nullptr;

            std::conditional_t<ByValue, const value_type, const value_type&> operator*() const {
                return *at;
            }
            const_iterator& operator++() {
                ++at;
                return *this;
            }
            const_iterator operator++(int) {
                return const_iterator{at++};
            }
            bool operator==(const const_iterator&) const = default;
        };

        vector<value_type> v;

        const_iterator begin() const {
            return const_iterator{v.data()};
        }
        const_iterator end() const {
            return const_iterator{v.data() + v.size()};
        }
        size_t size() const {
            return v.size();
        }
        V& operator[](const string& k) {
            v.push_back(value_type{k, V{}});   // (no key twice)
            return v.back().second;
        }
        void clear() {
            v.clear();
        }
    };

    struct held_number {
        int32_t n = 0;
        tracked_ptr<grade> to;

        void describe(field_list& f) {
            f.add("n", n);
            f.add("to", to);
        }
    };

    template<class M>
    struct with_map {
        int32_t id = 0;
        M m;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("m", m);
        }
    };

    template<class M>
    double run_maps(const char* op, int people, long count) {
        using record = with_map<M>;
        const auto made = [&] {
            const tracked_ptr<seq_of<vector<record>>> s = make_tracked<seq_of<vector<record>>>();
            for (int i = 0; i < people; ++i) {
                record r;
                r.id = i;
                for (const char* k : {"c", "a", "b"}) {
                    typename M::mapped_type v{};
                    if constexpr (std::is_same_v<typename M::mapped_type, held_number>) {
                        v.n = i;
                        v.to = make_tracked<grade>();
                        v.to->step = i;
                    } else {
                        v = i;
                    }
                    r.m[k] = v;
                }
                s->xs.push_back(r);
            }
            return s;
        };
        const auto a = made(), b = made();
        if (a->xs.size() != size_t(people) || a->xs[0].m.size() != 3 || !deep_equal(a, b)) {
            std::fprintf(stderr, "describe: the maps are not the equal ones the case names\n");
            std::exit(1);
        }
        return run_shape(op, a, b, count);
    }

    double run_team(const char* op, const tracked_ptr<team>& a, const tracked_ptr<team>& b, long count) {
        if (!std::strcmp(op, "diff")) {
            return timed(count, [&] { sink += diff_fields(a, b).size(); });
        }
        if (!std::strcmp(op, "diff_getter")) {
            const mapper_view<member> v({{"name", &member::name}, {"age", &member::age}, {"pass", [](const member& m) {
                                                                                             tracked_ptr<pass> p = make_tracked<pass>();
                                                                                             p->title = m.name;
                                                                                             p->of = m.boss;
                                                                                             return p;
                                                                                         }}});
            return timed(count, [&] { sink += diff_fields(a, b, v).size(); });
        }
        if (!std::strcmp(op, "diff_record")) {
            const mapper_view<member> v({{"name", &member::name}, {"age", &member::age}, {"boss", &member::boss}, {"grade", [](const member& m) { return grade{m.age, 1}; }}});
            return timed(count, [&] { sink += diff_fields(a, b, v).size(); });
        }
        std::fprintf(stderr, "describe: no %s for this shape\n", op);
        std::exit(2);
    }

    template<class T>
    double run_aside(const char* op, const tracked_ptr<T>& a, const tracked_ptr<T>& b, long count) {
        const mapper_view<std::string> v([](const std::string& s) { return int64_t(s.size()); });
        if (!std::strcmp(op, "equal_aside")) {
            return timed(count, [&] { sink += deep_equal(a, b, v); });
        }
        if (!std::strcmp(op, "hash_aside")) {
            return timed(count, [&] { sink += deep_hash(a, v); });
        }
        if (!std::strcmp(op, "debug_string_aside")) {
            return timed(count, [&] { sink += debug_string(a, v).size(); });
        }
        if (!std::strcmp(op, "diff_aside")) {
            return timed(count, [&] { sink += diff_fields(a, b, v).size(); });
        }
        return timed(count, [&] { sink += validate(a, v).size(); });
    }

    template<class T>
    double run_shape(const char* op, const tracked_ptr<T>& a, const tracked_ptr<T>& b, long count) {
        if (std::strstr(op, "_aside")) {
            return run_aside(op, a, b, count);
        }
        if (!std::strcmp(op, "equal")) {
            return timed(count, [&] { sink += deep_equal(a, b); });
        }
        if (!std::strcmp(op, "hash")) {
            return timed(count, [&] { sink += deep_hash(a); });
        }
        if (!std::strcmp(op, "debug_string")) {
            return timed(count, [&] { sink += debug_string(a).size(); });
        }
        if (!std::strcmp(op, "clone")) {
            return timed(count, [&] { sink += bool(clone(a)); });
        }
        if constexpr (std::is_same_v<T, slots>) {
            // through the mapper whose getter of each element's id runs:
            // the elements' reads run the program's code (package 1560's
            // cases of the held walks' price)
            const mapper<slots> m = slots_mapper();
            if (!std::strcmp(op, "clone_getter")) {
                return timed(count, [&] { sink += clone(*a, m).hm.size(); });
            }
            if (!std::strcmp(op, "hash_getter")) {
                return timed(count, [&] { sink += deep_hash(*a, m); });
            }
            if (!std::strcmp(op, "equal_getter")) {
                return timed(count, [&] { sink += deep_equal(*a, *b, m); });
            }
            if (!std::strcmp(op, "debug_string_getter")) {
                return timed(count, [&] { sink += debug_string(*a, m).size(); });
            }
            if (!std::strcmp(op, "diff_getter")) {
                return timed(count, [&] { sink += diff_fields(*a, *b, m).size(); });
            }
            if (!std::strcmp(op, "validate_getter")) {
                return timed(count, [&] { sink += validate(*a, m).size(); });
            }
            if (!std::strcmp(op, "cbor_encode_getter")) {
                return timed(count, [&] { sink += cbor::encode(*a, m)->size(); });
            }
        }
        if constexpr (std::is_same_v<T, twig> || std::is_same_v<T, joint>) {
            // the values' own pointers, given by getters
            const mapper_view<T> m = [] {
                if constexpr (std::is_same_v<T, twig>) {
                    return mapper_view<twig>({{"v", &twig::v}, {"next", [](const twig& t) { return t.next; }}, {"side", [](const twig& t) { return t.side; }}});
                } else {
                    return mapper_view<joint>({{"v", &joint::v}, {"to", &joint::to}, {"next", [](const joint& j) { return j.next; }}});
                }
            }();
            if (!std::strcmp(op, "equal_getter")) {
                return timed(count, [&] { sink += deep_equal(a, b, m); });
            }
            if (!std::strcmp(op, "hash_getter")) {
                return timed(count, [&] { sink += deep_hash(a, m); });
            }
            if (!std::strcmp(op, "diff_getter")) {
                return timed(count, [&] { sink += diff_fields(a, b, m).size(); });
            }
        }
        if (!std::strcmp(op, "diff")) {
            return timed(count, [&] { sink += diff_fields(a, b).size(); });
        }
        if (!std::strcmp(op, "validate")) {
            return timed(count, [&] { sink += validate(a).size(); });
        }
        if (!std::strcmp(op, "cbor_encode")) {
            return timed(count, [&] { sink += cbor::encode(a)->size(); });
        }
        if (!std::strcmp(op, "cbor_decode")) {
            const vector<byte> bytes = cbor::encode(a).value();
            if (!cbor::decode<tracked_ptr<T>>(bytes)) {
                std::fprintf(stderr, "describe: the shape's bytes do not decode\n");
                std::exit(2);
            }
            return timed(count, [&] { sink += bool(*cbor::decode<tracked_ptr<T>>(bytes)); });
        }
        std::fprintf(stderr, "describe: no %s for this shape\n", op);
        std::exit(2);
    }

    template<class C>
    double run_std_strings(const char* op, const tracked_ptr<std_strings<C>>& a, const tracked_ptr<std_strings<C>>& b, long count) {
        if (!std::strcmp(op, "debug_string")) {
            return timed(count, [&] { sink += debug_string(*a).size(); });
        }
        const mapper_view<std_strings<C>> v = std_strings_view<C>();
        if (!std::strcmp(op, "debug_string_form")) {
            return timed(count, [&] { sink += debug_string(*a, v).size(); });
        }
        if (!std::strcmp(op, "diff_form")) {
            return timed(count, [&] { sink += diff_fields(*a, *b, v).size(); });
        }
        if (!std::strcmp(op, "equal_form")) {
            return timed(count, [&] { sink += deep_equal(*a, *b, v); });
        }
        if (!std::strcmp(op, "hash_form")) {
            return timed(count, [&] { sink += deep_hash(*a, v); });
        }
        std::fprintf(stderr, "describe: no %s for this shape\n", op);
        std::exit(2);
    }

    // every string of the value read through its value form, a view of the call
    template<class T>
    double run_call_view(const char* op, const tracked_ptr<T>& a, const tracked_ptr<T>& b, long count) {
        if (!std::strcmp(op, "debug_string")) {
            return timed(count, [&] { sink += debug_string(*a).size(); });
        }
        const mapper_view<std::string> v([](const std::string& s) { return int64_t(s.size()); });
        if (!std::strcmp(op, "debug_string_form")) {
            return timed(count, [&] { sink += debug_string(*a, v).size(); });
        }
        if (!std::strcmp(op, "diff_form")) {
            return timed(count, [&] { sink += diff_fields(*a, *b, v).size(); });
        }
        if (!std::strcmp(op, "equal_form")) {
            return timed(count, [&] { sink += deep_equal(*a, *b, v); });
        }
        if (!std::strcmp(op, "hash_form")) {
            return timed(count, [&] { sink += deep_hash(*a, v); });
        }
        // the writers through the form (W_form, the view of the call) or
        // with no view (W_plain)
        if constexpr (requires { typename T::l_type::value_type; }) {
            using M = typename T::l_type;
            const bool plain = std::strstr(op, "_plain") != nullptr;
            if (!std::strncmp(op, "json_", 5)) {
                return plain ? timed(count, [&] { sink += json::stringify(*a)->size(); }) : timed(count, [&] { sink += json::stringify(*a, v)->size(); });
            }
            if (!std::strncmp(op, "cbor_", 5)) {
                return plain ? timed(count, [&] { sink += cbor::encode(*a)->size(); }) : timed(count, [&] { sink += cbor::encode(*a, v)->size(); });
            }
            if constexpr (requires { requires std::is_same_v<typename M::mapped_type, std::string>; }) {
                // protobuf's writers take a view of the message: the form an
                // entry's view over the map's values
                const mapper_view<T> f({{"l", &T::l, v, {.number = 1}}});
                if (!std::strncmp(op, "protobuf_", 9)) {
                    return plain ? timed(count, [&] { sink += protobuf::encode(*a).size(); }) : timed(count, [&] { sink += protobuf::encode(*a, f).size(); });
                }
                if (!std::strncmp(op, "pbjson_", 7)) {
                    return plain ? timed(count, [&] { sink += protobuf::to_json(*a).size(); }) : timed(count, [&] { sink += protobuf::to_json(*a, f).size(); });
                }
            }
        }
        std::fprintf(stderr, "describe: no %s for this shape\n", op);
        std::exit(2);
    }
}

int main(int argc, char** argv) {
    const char* variant = argc > 1 ? argv[1] : "sgcl";
    const char* op = argc > 2 ? argv[2] : "equal";
    if (!bench::has_variant(variant, {"sgcl"}) ||
        !bench::has_variant(op, {"equal", "hash", "debug_string", "clone", "clone_getter", "diff", "validate", "cbor_encode", "cbor_decode", "hash_getter", "equal_getter", "debug_string_getter", "diff_getter", "validate_getter", "cbor_encode_getter", "debug_string_form", "diff_form", "equal_form", "hash_form", "diff_added", "diff_each", "diff_record",
                                 "equal_aside", "hash_aside", "debug_string_aside", "diff_aside", "validate_aside",
                                 "json_plain", "json_getter", "cbor_plain", "cbor_getter", "protobuf_plain", "protobuf_getter", "pbjson_plain", "pbjson_getter", "avro_plain", "avro_getter", "xml_plain", "xml_getter",
                                 "json_form", "cbor_form", "protobuf_form", "pbjson_form"})) {
        std::fprintf(stderr, "usage: describe sgcl [equal|hash|debug_string|clone|clone_getter|diff|validate|cbor_encode|cbor_decode|hash_getter|equal_getter|debug_string_getter|diff_getter|validate_getter|cbor_encode_getter|debug_string_form|diff_form|equal_form|hash_form|diff_added|diff_each|diff_record|equal_aside|hash_aside|debug_string_aside|diff_aside|validate_aside|W_plain|W_getter|W_form] [people] [count] [shape]\n");
        return 2;
    }
    const int people = argc > 3 ? std::atoi(argv[3]) : 1000;
    long count = argc > 4 ? std::atol(argv[4]) : long(2'000'000 / (people ? people : 1)) + 1;
    const char* shape = argc > 5 ? argv[5] : "tree";
    if (std::strcmp(shape, "tree")) {
        double ns = 0;
        if (!std::strcmp(shape, "one")) {
            ns = run_shape(op, make(1), make(1), count);
        } else if (!std::strcmp(shape, "map")) {
            ns = run_shape(op, make_catalog(people), make_catalog(people), count);
        } else if (!std::strcmp(shape, "enums")) {
            ns = run_shape(op, make_marks(people), make_marks(people), count);
        } else if (!std::strcmp(shape, "set")) {
            ns = run_shape(op, make_circle(people), make_circle(people), count);
        } else if (!std::strcmp(shape, "shared") || !std::strcmp(shape, "ring")) {
            const bool ring = !std::strcmp(shape, "ring");
            ns = run_shape(op, chained(people, ring), chained(people, ring), count);
        } else if (!std::strcmp(shape, "links") || !std::strcmp(shape, "linksd") || !std::strcmp(shape, "round") || !std::strcmp(shape, "roundd") ||
                   !std::strcmp(shape, "whole") || !std::strcmp(shape, "wholed") || !std::strcmp(shape, "laps") || !std::strcmp(shape, "leaves") ||
                   !std::strcmp(shape, "leaves8")) {
            const bool other = !std::strcmp(shape, "linksd") || !std::strcmp(shape, "roundd") || !std::strcmp(shape, "wholed");
            const tracked_ptr<joint> a = make_joints(shape, people, false);
            const tracked_ptr<joint> b = make_joints(shape, people + !std::strcmp(shape, "laps"), other);
            ns = run_shape(op, a, b, count);
        } else if (!std::strcmp(shape, "dchain") || !std::strcmp(shape, "dapart") || !std::strcmp(shape, "drings") || !std::strcmp(shape, "dstar") ||
                   !std::strcmp(shape, "dtext") || !std::strcmp(shape, "dhub") || !std::strcmp(shape, "dnest")) {
            ns = run_shape(op, make_apart(shape, size_t(people), false), make_apart(shape, size_t(people), true), count);
        } else if (!std::strcmp(shape, "setmet")) {
            ns = run_shape(op, make_bags(size_t(people), false), make_bags(size_t(people), true), count);
        } else if (!std::strcmp(shape, "badvec") || !std::strcmp(shape, "badchain")) {
            // the case's input fails its constraint in every record
            const bool chained_parts = !std::strcmp(shape, "badchain");
            const tracked_ptr<codebook> a = make_bad_codebook(people);
            const tracked_ptr<part> c = part_chain(size_t(people), -1);
            if ((chained_parts ? validate(c).size() : validate(a).size()) != size_t(people)) {
                std::fprintf(stderr, "describe: not every record of the %s fails\n", shape);
                return 1;
            }
            ns = chained_parts ? run_shape(op, c, c, count) : run_shape(op, a, a, count);
        } else if (!std::strcmp(shape, "loop") || !std::strcmp(shape, "fork")) {
            const bool fork = shape[0] == 'f';
            ns = run_shape(op, make_twigs(fork, people), make_twigs(fork, people), count);
        } else if (!std::strcmp(shape, "staff") || !std::strcmp(shape, "bosses")) {
            // the case's values differ in the team's name alone
            const bool ten = shape[0] == 'b';
            const tracked_ptr<team> a = make_team(ten, people, false), b = make_team(ten, people, true);
            if (people < 2 || diff_fields(a, b).size() != 1) {
                std::fprintf(stderr, "describe: the %s of %d differ in more than a name\n", shape, people);
                return 1;
            }
            ns = run_team(op, a, b, count);
        } else if (!std::strncmp(shape, "vshared", 7) || !std::strncmp(shape, "pshared", 7) || !std::strncmp(shape, "vtexts", 6) || !std::strncmp(shape, "ptexts", 6)) {
            const bool texts = shape[1] == 't';
            const int length = std::atoi(shape + (texts ? 6 : 7));
            if (length < 1) {
                std::fprintf(stderr, "describe: %s wants the length of a list after its name\n", shape);
                return 2;
            }
            ns = shape[0] == 'v' ? run_links<virtual_base>(op, texts, people, length, count) : run_links<no_base>(op, texts, people, length, count);
        } else if (!std::strcmp(shape, "ownmaps")) {
            ns = run_maps<plain_map<held_number, false>>(op, people, count);
        } else if (!std::strcmp(shape, "valmaps")) {
            ns = run_maps<plain_map<held_number, true>>(op, people, count);
        } else if (!std::strcmp(shape, "ownmapsn")) {
            ns = run_maps<plain_map<int32_t, false>>(op, people, count);
        } else if (!std::strcmp(shape, "valmapsn")) {
            ns = run_maps<plain_map<int32_t, true>>(op, people, count);
        } else if (!std::strcmp(shape, "keyed1")) {
            ns = run_shape(op, make_keyed(1, people, false, false), make_keyed(1, people, false, false), count);
        } else if (!std::strcmp(shape, "keyed3") || !std::strcmp(shape, "keyed8") || !std::strcmp(shape, "keyed3s") || !std::strcmp(shape, "keyed8s")) {
            const bool in_set = shape[6] == 's';
            const int entries = shape[5] - '0';
            ns = run_shape(op, make_keyed(people, entries, in_set, false), make_keyed(people, entries, in_set, in_set), count);
        } else if (!std::strcmp(shape, "patterned")) {
            // the case's input meets its pattern in every record
            const tracked_ptr<codebook> a = make_codebook(people);
            if (a->entries.size() != size_t(people) || !validate(a).empty()) {
                std::fprintf(stderr, "describe: the codebook has %zu records of %d, or one fails its pattern\n", size_t(a->entries.size()), people);
                return 1;
            }
            ns = run_shape(op, a, make_codebook(people), count);
        } else if (!std::strcmp(shape, "codes")) {
            ns = run_shape(op, make_ledger(people), make_ledger(people), count);
        } else if (!std::strcmp(shape, "nest")) {
            const tracked_ptr<level> a = make_nest(people);
            if (nest_depth(a) != size_t(people)) {
                std::fprintf(stderr, "describe: the nest has %zu levels of %d\n", nest_depth(a), people);
                return 1;
            }
            ns = run_shape(op, a, make_nest(people), count);
        } else if (!std::strcmp(shape, "wrapnest")) {
            const tracked_ptr<wlevel> a = make_wrapnest(people);
            if (wrapnest_depth(a) != size_t(people)) {
                std::fprintf(stderr, "describe: the wrapped nest has %zu levels of %d\n", wrapnest_depth(a), people);
                return 1;
            }
            ns = run_shape(op, a, make_wrapnest(people), count);
        } else if (!std::strcmp(shape, "nlst") || !std::strcmp(shape, "nmap")) {
            // the case's input has `people` small containers, one or two records each
            const bool maps_shape = !std::strcmp(shape, "nmap");
            const tracked_ptr<nests> a = make_nests(maps_shape, people);
            if (a->count(maps_shape) != size_t(people)) {
                std::fprintf(stderr, "describe: the %s has %zu containers of %d\n", shape, a->count(maps_shape), people);
                return 1;
            }
            ns = run_shape(op, a, make_nests(maps_shape, people), count);
        } else if (!std::strcmp(shape, "valseq") || !std::strcmp(shape, "refseq") || !std::strcmp(shape, "libseq")) {
            // the case's input has its size in the range
            size_t made = 0;
            if (shape[0] == 'v') {
                const tracked_ptr<seq_of<own_records<true>>> a = make_seq<own_records<true>>(people);
                made = a->xs.size();
                ns = run_shape(op, a, make_seq<own_records<true>>(people), count);
            } else if (shape[0] == 'r') {
                const tracked_ptr<seq_of<own_records<false>>> a = make_seq<own_records<false>>(people);
                made = a->xs.size();
                ns = run_shape(op, a, make_seq<own_records<false>>(people), count);
            } else {
                const tracked_ptr<seq_of<vector<one_number>>> a = make_seq<vector<one_number>>(people);
                made = size_t(a->xs.size());
                ns = run_shape(op, a, make_seq<vector<one_number>>(people), count);
            }
            if (made != size_t(people)) {
                std::fprintf(stderr, "describe: the %s has %zu records of %d\n", shape, made, people);
                return 1;
            }
        } else if (!std::strcmp(shape, "ownmap") || !std::strcmp(shape, "ownstep") || !std::strcmp(shape, "stdmapn") || !std::strcmp(shape, "libmapn")) {
            // the case's input has its size in the map
            size_t made = 0;
            const auto run_map = [&]<class C>(std::type_identity<C>) {
                const tracked_ptr<seq_of<C>> a = make_map<C>(people);
                made = size_t(a->xs.size());
                return run_shape(op, a, make_map<C>(people), count);
            };
            ns = !std::strcmp(shape, "ownmap") ? run_map(std::type_identity<own_entries<false>>())
                : !std::strcmp(shape, "ownstep") ? run_map(std::type_identity<own_entries<true>>())
                : shape[0] == 's' ? run_map(std::type_identity<std::map<std::string, int64_t>>())
                                  : run_map(std::type_identity<sorted_map<string, int64_t>>());
            if (made != size_t(people)) {
                std::fprintf(stderr, "describe: the %s has %zu entries of %d\n", shape, made, people);
                return 1;
            }
        } else if (!std::strcmp(shape, "ownseq") || !std::strcmp(shape, "stdseq")) {
            // the case's input has its size in the range
            if (shape[0] == 'o') {
                const tracked_ptr<seq_of<own_numbers>> a = make_seq<own_numbers>(people);
                if (a->xs.size() != size_t(people)) {
                    std::fprintf(stderr, "describe: the %s has %zu numbers of %d\n", shape, a->xs.size(), people);
                    return 1;
                }
                ns = run_shape(op, a, make_seq<own_numbers>(people), count);
            } else {
                const tracked_ptr<seq_of<std::vector<int64_t>>> a = make_seq<std::vector<int64_t>>(people);
                if (a->xs.size() != size_t(people)) {
                    std::fprintf(stderr, "describe: the %s has %zu numbers of %d\n", shape, a->xs.size(), people);
                    return 1;
                }
                ns = run_shape(op, a, make_seq<std::vector<int64_t>>(people), count);
            }
        } else if (!std::strcmp(shape, "keyed")) {
            const tracked_ptr<keyed> a = make_keyed(people);
            if (a->entries.size() != size_t(people)) {
                std::fprintf(stderr, "describe: the map has %zu entries of %d\n", size_t(a->entries.size()), people);
                return 1;
            }
            ns = run_shape(op, a, make_keyed(people), count);
        } else if (!std::strcmp(shape, "stdlst") || !std::strcmp(shape, "stdvec") || !std::strcmp(shape, "stdlstn") || !std::strcmp(shape, "stdvecn")) {
            // the case's input has its size in the std container, and its names 27 characters where asked
            const bool names = shape[6] == 'n';
            const size_t length = names ? 27 : 0;
            if (!std::strncmp(shape, "stdlst", 6)) {
                const tracked_ptr<std_strings<std::list<std::string>>> a = make_std_strings<std::list<std::string>>(people, names);
                if (a->l.size() != size_t(people) || (names && a->l.front().size() != length)) {
                    std::fprintf(stderr, "describe: the %s has %zu strings of %d\n", shape, a->l.size(), people);
                    return 1;
                }
                ns = run_std_strings(op, a, make_std_strings<std::list<std::string>>(people, names), count);
            } else {
                const tracked_ptr<std_strings<std::vector<std::string>>> a = make_std_strings<std::vector<std::string>>(people, names);
                if (a->l.size() != size_t(people) || (names && a->l.front().size() != length)) {
                    std::fprintf(stderr, "describe: the %s has %zu strings of %d\n", shape, a->l.size(), people);
                    return 1;
                }
                ns = run_std_strings(op, a, make_std_strings<std::vector<std::string>>(people, names), count);
            }
        } else if (!std::strcmp(shape, "stdmapp") || !std::strcmp(shape, "stdmapc")) {
            // the case's input has its size in the std map
            if (shape[6] == 'p') {
                const tracked_ptr<std_strings<std_map_p>> a = make_std_map<std_map_p>(people);
                if (a->l.size() != size_t(people)) {
                    std::fprintf(stderr, "describe: the %s has %zu entries of %d\n", shape, a->l.size(), people);
                    return 1;
                }
                ns = run_call_view(op, a, make_std_map<std_map_p>(people), count);
            } else {
                const tracked_ptr<std_strings<std_map_c>> a = make_std_map<std_map_c>(people);
                if (a->l.size() != size_t(people)) {
                    std::fprintf(stderr, "describe: the %s has %zu entries of %d\n", shape, a->l.size(), people);
                    return 1;
                }
                ns = run_call_view(op, a, make_std_map<std_map_c>(people), count);
            }
        } else if (!std::strcmp(shape, "nstdlst")) {
            // the case's input has its size in the records, each with a std::list of two strings
            const tracked_ptr<small_lists> a = make_small_lists(people);
            if (a->v.size() != size_t(people) || a->v[0].l.size() != 2) {
                std::fprintf(stderr, "describe: the %s has %zu records of %d\n", shape, size_t(a->v.size()), people);
                return 1;
            }
            ns = run_call_view(op, a, make_small_lists(people), count);
        } else if (!std::strcmp(shape, "rannum") || !std::strcmp(shape, "ranstr")) {
            // the case's input has its size in the range
            const auto run_range = [&]<class E>(const std::vector<E>& v) {
                const tracked_ptr<range_of<E>> a = make_range(v);
                if (a->l.size() != size_t(people)) {
                    std::fprintf(stderr, "describe: the %s has %zu elements of %d\n", shape, size_t(a->l.size()), people);
                    std::exit(1);
                }
                return run_call_view(op, a, make_range(v), count);
            };
            if (shape[3] == 'n') {
                std::vector<int64_t> v;
                for (int i = 0; i < people; ++i) {
                    v.push_back(i);
                }
                ns = run_range(v);
            } else {
                std::vector<std::string> v;
                for (int i = 0; i < people; ++i) {
                    v.push_back("s" + std::to_string(i % 1000));
                }
                ns = run_range(v);
            }
        } else if (is_kind(shape)) {
            // the case's input has its size in the shape's container
            const tracked_ptr<slots> a = make_slots(shape, people);
            if (a->count(shape) != size_t(people)) {
                std::fprintf(stderr, "describe: the %s has %zu elements of %d\n", shape, a->count(shape), people);
                return 1;
            }
            const char* w = nullptr;
            bool getter = false;
            ns = writer_op(op, w, getter) ? run_writer(op, shape, a, count) : run_shape(op, a, make_slots(shape, people), count);
        } else if (!std::strcmp(shape, "chain")) {
            // the case's input has its depth: people persons, each the only
            // report of the one before, and so do the bytes cbor_decode reads
            const tracked_ptr<person> a = chain(people);
            size_t got = chain_length(a);
            if (got == size_t(people) && !std::strcmp(op, "cbor_decode")) {
                auto back = cbor::decode<tracked_ptr<person>>(cbor::encode(a).value());
                got = back ? chain_length(*back) : 0;
            }
            if (got != size_t(people)) {
                std::fprintf(stderr, "describe: the chain has %zu persons of %d\n", got, people);
                return 1;
            }
            ns = run_shape(op, a, chain(people), count);
        } else {
            std::fprintf(stderr, "describe: no shape %s (tree, one, map, enums, set, shared, ring, links, linksd, round, roundd, whole, wholed, laps, leaves, leaves8, dchain, dapart, drings, dstar, dtext, dhub, dnest, setmet, badvec, badchain, loop, fork, staff, bosses, vsharedN, vtextsN, psharedN, ptextsN, ownmaps, valmaps, ownmapsn, valmapsn, keyed1, keyed3, keyed8, keyed3s, keyed8s, chain, codes, patterned, nest, wrapnest, keyed, nlst, nmap, ownseq, stdseq, valseq, refseq, libseq, ownmap, ownstep, stdmapn, libmapn, stdlst, stdvec, stdlstn, stdvecn, stdmapp, stdmapc, nstdlst, rannum, ranstr, vec, deq, lst, sset, hset, smap, hmap)\n", shape);
            return 2;
        }
        std::printf("%s op=%s shape=%s people=%d count=%ld ns/op=%.0f ns=%.0f\n", variant, op, shape, people, count, ns, ns);
        return 0;
    }
    const tracked_ptr<person> a = tree(people);
    const tracked_ptr<person> b = tree(people);
    double ns;
    if (!std::strcmp(op, "equal")) {
        ns = timed(count, [&] { sink += deep_equal(a, b); });
    } else if (!std::strcmp(op, "hash")) {
        ns = timed(count, [&] { sink += deep_hash(a); });
    } else if (!std::strcmp(op, "debug_string")) {
        ns = timed(count, [&] { sink += debug_string(a).size(); });
    } else if (!std::strcmp(op, "clone")) {
        ns = timed(count, [&] { sink += clone(a)->reports.size(); });
    } else if (!std::strcmp(op, "diff")) {
        b->reports[9]->reports.back()->age = 99;
        ns = timed(count, [&] { sink += diff_fields(a, b).size(); });
    } else if (!std::strcmp(op, "diff_added")) {
        const tracked_ptr<person> none;
        ns = timed(count, [&] { sink += diff_fields(none, a).size(); });
    } else if (!std::strcmp(op, "diff_each")) {
        vector<tracked_ptr<person>> todo{b};
        while (!todo.empty()) {
            const tracked_ptr<person> p = todo.back();
            todo.pop_back();
            p->age += 100;
            for (const auto& r : p->reports) {
                todo.push_back(r);
            }
        }
        ns = timed(count, [&] { sink += diff_fields(a, b).size(); });
    } else if (!std::strcmp(op, "validate")) {
        ns = timed(count, [&] { sink += validate(a).size(); });
    } else if (!std::strcmp(op, "cbor_encode")) {
        ns = timed(count, [&] { sink += cbor::encode(a)->size(); });
    } else if (!std::strcmp(op, "cbor_decode")) {
        const vector<byte> bytes = cbor::encode(a).value();
        ns = timed(count, [&] { sink += (*cbor::decode<tracked_ptr<person>>(bytes))->reports.size(); });
    } else if (std::strstr(op, "_aside")) {
        ns = run_aside(op, a, b, count);
    } else {
        std::fprintf(stderr, "describe: no %s for the tree\n", op);
        return 2;
    }
    std::printf("%s op=%s people=%d count=%ld ns/op=%.0f ns=%.0f\n", variant, op, people, count, ns, ns);
    return 0;
}
