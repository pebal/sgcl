//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What detail::ValueOps gives a walk that keeps an element across the
// program's code (DESIGN 1511), on any sequence of operations over the node
// containers and an immutable map, against a model. Every element carries an
// id of its own and a canary its destructor overwrites, so that a read of a
// destroyed element is told (the element of a list and a set, a map's mapped
// value); the model is the set of ids in each container. The input's bytes
// are operations: insert, erase (by key or by position), clear, a sort of the
// lists (nodes relinked, not erased), a map's entry taken out into a node
// handle and put back or dropped, a snapshot of node words (for_each_held /
// for_each_held_entry; the immutable map: the version's words), and a walk
// in key order (for_each_entry_in, sorted) whose callback runs further
// operations between entries. What must hold:
//   - held_in of every node word kept is true exactly while the model holds
//     the id it was taken with, and then the element under it is alive and
//     still has that id; the immutable map's places stay alive with their
//     ids while the version's words are kept, whatever is assigned since;
//   - a walk in key order gives the keys in their texts' order, each entry
//     the model held when the walk began and still held when it was given,
//     alive, and none added meanwhile; the immutable map's walk gives the
//     version it began on, whole;
//   - a walk with EntryOrder::sorted_plain and one with sorted give the same
//     entries while nothing changes the map;
//   - a walk with a test of the caller's (for_each_entry_checked, DESIGN
//     1562), in key order and in the map's own order (the node maps' nodes
//     held), whose callback erases the entry it stands on and others ahead,
//     and whose test says no or throws at a call the input chooses: each
//     entry given at most once, alive, one the model held when the walk
//     began and still holds, none added; a walk that the test ended leaves
//     the map as the model says;
//   - a program's block of bytes whose resize leaves fewer bytes than asked
//     or whose data() shrinks it, set and read through the checked byte
//     entries with a test that says no or throws at a call the input
//     chooses: a refused or stopped set writes nothing past the block, a set
//     that answers true holds the bytes given, a read gives the block's
//     place and its count after the program's last call;
//   - a map's entry put back from its node handle under another key
//     (DESIGN 1563): a walk in key order that began before passes it over,
//     or, where its new characters lie where the gathered ones lay with the
//     same size (the stated limit), gives it under its current key, which
//     the map holds; nothing freed is read, and a walk in the map's own
//     order gives it under the key it has then;
//   - a list, a forward_list, a set and a vector walked by the checked form
//     of a sequence's and a set's entries (for_each_checked, DESIGN 1563),
//     whose callback erases, adds, clears and sorts, and whose test says no
//     or throws at a call the input chooses: each element given at most
//     once, alive, one the model held when the walk began and still holds;
//     a node container's in the order the walk began with and none added,
//     a vector's at the index it stands on (an appended one may be given);
//   - a program's own sequence filled by take_checked, whose push_back may
//     clear it, drop its holder or throw at a call the input chooses: the
//     test after its clear and after each element added, no push_back after
//     the holder went, the elements not added still staged;
//   - a program's container core builds apart and then assigns (a
//     persistent list whose push_front gives a new list, a range made by its
//     constructor from two iterators), filled by take_checked, whose code
//     drops its holder at an add the input chooses, in its default
//     constructor or in the destructor of what core moved into the target:
//     no add and no assignment after the holder went, the container as it
//     was and the elements not added still staged, and the take answers
//     true only where the test stood after the last of the program's code;
//   - the same containers and a program's container with a clear whose
//     push_back gives a new one, filled by read_elements with the reader's
//     test (DESIGN 1568: built apart or gathered), the holder dropped as
//     above, the reader's more() throwing once it went: no add and no
//     assignment after the holder went, the container as it was, and the
//     read answers true only where the test stood after the last of the
//     program's code;
//   - the checked walks give each element of a node container with the node
//     core holds it by, null for a vector's (DESIGN 1568): held_in of it
//     true when the element is given, and after the callback's operations
//     true exactly while the model holds the element's id.
// The containers are kept below 512 elements and the snapshot below 256
// words, so that the checks cost at most a fixed amount an operation.
//
// The run reports at its exit (atexit) how many inputs reached each
// container, and in how many a walk passed over an entry erased ahead of it,
// a walk went past the 16 entries of its frame, a kept word answered held_in
// false, a node handle was put back, a checked walk's test ended it, a
// checked set of bytes was refused, and a checked take stopped where the
// holder went, of a program's sequence and of a container built apart, a
// read_elements stopped where the holder went, and a node given with an
// element the callback then erased; after ReachInputs inputs it fails when
// any of them never happened.
// Built with libFuzzer (tests/fuzz/run.sh tests/core/fuzz/value_ops_holds_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/core.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/immutable/map.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace {
    using namespace sgcl;
    using detail::EntryOrder;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    constexpr size_t MaxSize = 512;
    constexpr size_t MaxHeld = 256;

    constexpr int64_t Alive = 0x5a5a5a5a5a5a5a5a;
    constexpr int64_t Dead = -0x2b2b2b2b2b2b2b2c;

    // An element: its id, and a canary its destructor overwrites (by a
    // volatile store, which no optimisation removes)
    struct Elem {
        int64_t id = 0;
        int64_t canary = Alive;

        Elem() = default;
        explicit Elem(int64_t i) : id(i) {}
        Elem(const Elem& o) : id(o.id) {}

        Elem& operator=(const Elem& o) {
            id = o.id;
            return *this;
        }

        ~Elem() {
            *static_cast<volatile int64_t*>(&canary) = Dead;
        }

        bool alive() const noexcept {
            return *static_cast<const volatile int64_t*>(&canary) == Alive;
        }

        void describe(field_list& f) {
            f.add("id", id);
        }
    };

    struct ElemHash {
        size_t operator()(const Elem& e) const noexcept {
            return size_t(e.id) * 0x9e3779b97f4a7c15ull;
        }
    };

    struct ElemEq {
        bool operator()(const Elem& a, const Elem& b) const noexcept {
            return a.id == b.id;
        }
    };

    // The containers, by their index in the reach counts
    enum Kind { KList, KForward, KSet, KHashed, KOrdered, KSorted, KImmutable, KBytes, KVector, KTake, KCount };
    const char* const KindName[KCount] = {"list", "forward_list", "set", "map", "ordered_map", "sorted_map", "immutable::map", "a program's bytes", "vector", "a program's take"};

    // Inputs of the run, and those that reached each container and each
    // deep path
    struct Reach {
        size_t inputs = 0;
        size_t kind[KCount] = {};
        size_t passed_over = 0;
        size_t big_walk = 0;
        size_t held_false = 0;
        size_t handle_back = 0;
        size_t test_ended = 0;
        size_t bytes_refused = 0;
        size_t rekeyed = 0;
        size_t each_passed_over = 0;
        size_t take_stopped = 0;
        size_t take_built_stopped = 0;
        size_t read_stopped = 0;
        size_t node_erased = 0;
    };
    Reach reach;
    struct Reached {
        bool kind[KCount] = {};
        bool passed_over = false;
        bool big_walk = false;
        bool held_false = false;
        bool handle_back = false;
        bool test_ended = false;
        bool bytes_refused = false;
        bool rekeyed = false;
        bool each_passed_over = false;
        bool take_stopped = false;
        bool take_built_stopped = false;
        bool read_stopped = false;
        bool node_erased = false;
    };
    Reached reached;
    constexpr size_t ReachInputs = 1000;

    void report_reach() {
        std::fprintf(stderr, "value_ops_holds_fuzz: of %zu inputs, a walk passed over an erased entry in %zu, "
                             "went past 16 entries in %zu, a kept word answered false in %zu, a node handle was put back in %zu, "
                             "a checked walk's test ended it in %zu, a checked set of bytes was refused in %zu, "
                             "an entry was put back under another key during a walk in %zu, a checked walk of elements passed over an erased one in %zu, "
                             "a checked take stopped where the holder went in %zu, a checked take of a container built apart in %zu, "
                             "a read_elements stopped where the holder went in %zu, a node given with an element then erased in %zu; "
                             "inputs a container reached:",
                     reach.inputs, reach.passed_over, reach.big_walk, reach.held_false, reach.handle_back, reach.test_ended, reach.bytes_refused,
                     reach.rekeyed, reach.each_passed_over, reach.take_stopped, reach.take_built_stopped, reach.read_stopped, reach.node_erased);
        bool lost = reach.inputs >= ReachInputs && (!reach.passed_over || !reach.big_walk || !reach.held_false || !reach.handle_back || !reach.test_ended || !reach.bytes_refused ||
                                                    !reach.rekeyed || !reach.each_passed_over || !reach.take_stopped || !reach.take_built_stopped ||
                                                    !reach.read_stopped || !reach.node_erased);
        for (int k = 0; k < KCount; ++k) {
            std::fprintf(stderr, " %s %zu", KindName[k], reach.kind[k]);
            lost |= reach.inputs >= ReachInputs && !reach.kind[k];
        }
        std::fprintf(stderr, "\n");
        if (lost) {
            std::fprintf(stderr, "value_ops_holds_fuzz: a container or a deep path was never reached: the run fails\n");
        }
        check(!lost);
    }

    // The input read a byte at a time; past its end, zeros
    struct Input {
        const uint8_t* p;
        const uint8_t* end;

        bool more() const noexcept {
            return p < end;
        }

        uint8_t byte() noexcept {
            return p < end ? *p++ : 0;
        }
    };

    std::string key_text(unsigned k) {
        char b[8];
        std::snprintf(b, sizeof b, "%u", k);   // "10" sorts before "9": the texts' order, not the numbers'
        return b;
    }

    // The id an element had when its node's word was taken, and the
    // element's place (the word, at the same index of Case::words, keeps it)
    struct Held {
        const Elem* place = nullptr;
        int64_t id = 0;
    };

    // One container of each node kind, its model, and the words kept
    template<class C>
    struct Case {
        C c;
        std::set<int64_t> ids;   // the model
        vector<tracked_ptr<const void>> words;
        std::vector<Held> held;   // their ids and places, by the words' indexes

        void snapshot() {
            const detail::ValueOps* o = detail::value_ops<C>();
            words.clear();
            held.clear();
            auto take = [this](const tracked_ptr<const void>& owner, const void* e) {
                if (held.size() < MaxHeld) {
                    const Elem* el = static_cast<const Elem*>(e);
                    check(el->alive());
                    words.push_back(owner);
                    held.push_back(Held{el, el->id});
                }
            };
            if (o->for_each_held) {
                o->for_each_held(&c, &take, [](void* ctx, const void* e, const tracked_ptr<const void>& owner) {
                    (*static_cast<decltype(take)*>(ctx))(owner, e);
                    return true;
                });
            } else {
                o->for_each_held_entry(&c, &take, [](void* ctx, const void*, const void* v, const tracked_ptr<const void>& owner) {
                    (*static_cast<decltype(take)*>(ctx))(owner, v);
                    return true;
                });
            }
            check(held.size() == std::min(ids.size(), MaxHeld));
        }

        void verify() const {
            const detail::ValueOps* o = detail::value_ops<C>();
            for (size_t i = 0; i < held.size(); ++i) {
                const Held& h = held[i];
                const bool in = o->held_in(&c, words[i].get());
                check(in == (ids.count(h.id) != 0));
                reached.held_false |= !in;
                if (in) {
                    check(h.place->alive());
                    check(h.place->id == h.id);
                }
            }
        }
    };

    int64_t next_id = 1;

    // The lists: push at either end (forward_list: the front), erase at a
    // position, clear, sort by id descending (every node relinked)
    template<class L>
    void list_apply(Case<L>& k, uint8_t op, uint8_t arg) {
        if (op <= 2 && k.ids.size() < MaxSize) {
            const int64_t id = next_id++;
            if constexpr (requires { k.c.push_back(Elem(id)); }) {
                if (op == 1) {
                    k.c.push_back(Elem(id));
                } else {
                    k.c.push_front(Elem(id));
                }
            } else {
                k.c.push_front(Elem(id));
            }
            k.ids.insert(id);
        } else if (op <= 4 && !k.ids.empty()) {
            size_t at = arg % k.ids.size();
            if constexpr (requires { k.c.erase(k.c.begin()); }) {
                auto it = k.c.begin();
                std::advance(it, at);
                k.ids.erase(it->id);
                k.c.erase(it);
            } else {
                auto prev = k.c.before_begin();
                std::advance(prev, at);
                k.ids.erase(std::next(prev)->id);
                k.c.erase_after(prev);
            }
        } else if (op == 5 && arg < 8) {
            k.c.clear();
            k.ids.clear();
        } else if (op == 6) {
            k.c.sort([](const Elem& a, const Elem& b) { return a.id > b.id; });
        }
    }

    // The set: insert an id, erase one of the ids it holds, clear
    using ElemSet = set<Elem, ElemHash, ElemEq>;

    void set_apply(Case<ElemSet>& k, uint8_t op, uint8_t arg) {
        if (op <= 3 && k.ids.size() < MaxSize) {
            const int64_t id = next_id++;
            k.c.insert(Elem(id));
            k.ids.insert(id);
        } else if (op <= 5 && !k.ids.empty()) {
            auto it = k.ids.begin();
            std::advance(it, arg % k.ids.size());
            const int64_t id = *it;
            k.c.erase(Elem(id));
            k.ids.erase(it);
        } else if (op == 6 && arg < 8) {
            k.c.clear();
            k.ids.clear();
        }
    }

    // A vector of the library: append, erase at a position, drop the last,
    // clear (no insert before the end: the checked walk's index form gives
    // the element it stands on again after one, its stated limit)
    struct VectorCase {
        vector<Elem> c;
        std::set<int64_t> ids;

        void verify() const {
            check(c.size() == ids.size());
            for (const Elem& e : c) {
                check(e.alive());
                check(ids.count(e.id) != 0);
            }
        }
    };

    void vector_apply(VectorCase& k, uint8_t op, uint8_t arg) {
        if (op % 4 == 0 && k.ids.size() < MaxSize) {
            const int64_t id = next_id++;
            k.c.push_back(Elem(id));   // a growth moves the buffer
            k.ids.insert(id);
        } else if (op % 4 == 1 && !k.ids.empty()) {
            auto it = k.c.begin() + std::ptrdiff_t(arg % k.c.size());
            k.ids.erase(it->id);
            k.c.erase(it);
        } else if (op % 4 == 2 && !k.ids.empty()) {
            k.ids.erase(k.c.back().id);
            k.c.pop_back();
        } else if (op % 4 == 3 && arg < 16) {
            k.c.clear();
            k.ids.clear();
        }
    }

    // A checked walk of a sequence's or a set's elements (for_each_checked,
    // DESIGN 1563), the callback's operations read from the input, the test
    // saying no or throwing at a call the input chooses
    struct StopThrown {};

    struct Stop {
        int calls = 0;
        int at = 0;
        bool throws = false;

        static bool call(void* c) {
            auto& s = *static_cast<Stop*>(c);
            if (++s.calls == s.at) {
                reached.test_ended = true;
                if (s.throws) {
                    throw StopThrown{};
                }
                return false;
            }
            return true;
        }
    };

    template<class K>
    struct EachWalk {
        K* k;
        Input* in;
        void (*apply)(K&, uint8_t, uint8_t);
        bool node;                     // a node container: in the start's order, none added
        std::vector<int64_t> start;    // the elements in the walk's order when it began
        std::set<int64_t> seen;
        size_t pos = 0;                // where in start the next one given lies at or past
        int ops = 0;
        int given = 0;
        const void* container = nullptr;
        const detail::ValueOps* o = nullptr;
    };

    template<class K>
    bool each_element(void* ctx, const void* e, const void* node) {
        auto& w = *static_cast<EachWalk<K>*>(ctx);
        const Elem* el = static_cast<const Elem*>(e);
        check(el->alive());
        check(w.k->ids.count(el->id) != 0);   // still held
        check(w.seen.insert(el->id).second);  // once
        // a node container's element with its node, held in it; a vector's
        // with none (DESIGN 1568)
        check((node != nullptr) == w.node);
        check(!node || w.o->held_in(w.container, node));
        const int64_t id = el->id;   // the operations below may destroy it
        if (w.node) {
            auto it = std::find(w.start.begin() + std::ptrdiff_t(w.pos), w.start.end(), el->id);
            check(it != w.start.end());   // one of the start, in its order
            w.pos = size_t(it - w.start.begin()) + 1;
        }
        ++w.given;
        if (w.in->more() && w.ops < 3) {
            const uint8_t n = w.in->byte() % 4;
            for (uint8_t i = 0; i < n && w.in->more(); ++i, ++w.ops) {
                const uint8_t op = w.in->byte();
                w.apply(*w.k, op % 7, w.in->byte());
            }
        }
        if (node) {
            const bool held = w.k->ids.count(id) != 0;
            check(w.o->held_in(w.container, node) == held);
            reached.node_erased |= !held;
        }
        return true;
    }

    template<class C, class K>
    void each_checked(K& k, Input& in, void (*apply)(K&, uint8_t, uint8_t), bool node) {
        const detail::ValueOps* o = detail::value_ops<C>();
        check(o->for_each_checked != nullptr);
        const uint8_t s = in.byte();
        Stop stop{0, s % 4 == 0 ? 0 : s % 32, (s & 0x80) != 0};
        EachWalk<K> w{&k, &in, apply, node, {}, {}, 0, 0, 0, &k.c, o};
        for (const Elem& e : k.c) {
            w.start.push_back(e.id);
        }
        bool done = false;
        try {
            done = o->for_each_checked(&k.c, &w, &each_element<K>, &Stop::call, &stop);
        } catch (const StopThrown&) {
            check(stop.throws);
        }
        check(stop.calls == w.given);   // one test after each fn
        reached.big_walk |= w.start.size() > 16;
        if (done && node) {
            // every element of the start still held was given
            size_t left = 0;
            for (int64_t id : w.start) {
                if (k.ids.count(id)) {
                    check(w.seen.count(id) != 0);
                    ++left;
                }
            }
            reached.each_passed_over |= left < w.start.size() && w.given > 0;
        }
        k.verify();
    }

    // The lists: the operations above, a snapshot, a checked walk
    template<class L>
    void list_op(Case<L>& k, Input& in) {
        const uint8_t op = in.byte() % 9;
        const uint8_t arg = in.byte();
        if (op == 7) {
            k.verify();
            k.snapshot();
        } else if (op == 8) {
            each_checked<L>(k, in, &list_apply<L>, true);
        } else {
            list_apply(k, op, arg);
        }
    }

    void set_op(Case<ElemSet>& k, Input& in) {
        const uint8_t op = in.byte() % 9;
        const uint8_t arg = in.byte();
        if (op == 8) {
            each_checked<ElemSet>(k, in, &set_apply, true);
        } else if (op == 7 || (op == 6 && arg >= 8)) {
            k.verify();
            k.snapshot();
        } else {
            set_apply(k, op, arg);
        }
    }

    void vector_op(VectorCase& k, Input& in) {
        const uint8_t op = in.byte() % 5;
        const uint8_t arg = in.byte();
        if (op == 4) {
            each_checked<vector<Elem>>(k, in, &vector_apply, false);
        } else {
            vector_apply(k, op, arg);
        }
    }

    // A map's entry taken out into a node handle, at most one a map: its
    // key, and the id it carried
    template<class M>
    struct Pending {
        typename M::node_type handle;
        std::string key;
        int64_t id = 0;
        bool held = false;
    };

    // The maps: insert a key (its value a new id; a key there already keeps
    // its entry), erase a key, clear, take an entry out into the handle or
    // put the handle back (dropped, its element destroyed, when its key came
    // back meanwhile; given another key first, one the map does not hold,
    // when the input says so). Each key removed from the model goes into
    // `removed`, and each key an entry is put back under in place of its own
    // into `rekeyed` with the entry's id, when a walk runs
    template<class M>
    void map_op(Case<M>& k, Pending<M>& p, std::map<std::string, int64_t>& model, uint8_t op, uint8_t arg, std::set<std::string>* removed,
                std::map<std::string, int64_t>* rekeyed = nullptr) {
        const std::string t = key_text(arg % 64 + (op & 1) * 64);
        if (op % 8 <= 2 && model.size() < MaxSize) {
            const int64_t id = next_id++;
            if (k.c.emplace(string(t), Elem(id)).second) {
                model.emplace(t, id);
                k.ids.insert(id);
            }
        } else if (op % 8 <= 4) {
            auto it = model.find(t);
            if (it != model.end()) {
                k.ids.erase(it->second);
                model.erase(it);
                if (removed) {
                    removed->insert(t);
                }
            }
            k.c.erase(string(t));
        } else if (op % 8 == 5) {
            if (!p.held) {
                auto it = model.find(t);
                if (it != model.end()) {
                    p.handle = k.c.extract(string(t));
                    check(!p.handle.empty());
                    p.key = t;
                    p.id = it->second;
                    p.held = true;
                    k.ids.erase(it->second);
                    model.erase(it);
                    if (removed) {
                        removed->insert(t);
                    }
                }
            } else if ((arg & 0x40) && t != p.key && !model.count(t) && !model.count(p.key)) {
                // another key through the node handle, then put back (DESIGN 1563)
                p.handle.key() = string(t);
                auto r = k.c.insert(std::move(p.handle));
                check(r.inserted);
                model.emplace(t, p.id);
                k.ids.insert(p.id);
                p.held = false;
                if (rekeyed) {
                    (*rekeyed)[t] = p.id;
                    reached.rekeyed = true;
                }
            } else if (model.count(p.key)) {
                p.handle = typename M::node_type();   // its element destroyed
                p.held = false;
            } else {
                auto r = k.c.insert(std::move(p.handle));
                check(r.inserted);
                model.emplace(p.key, p.id);
                k.ids.insert(p.id);
                p.held = false;
                reached.handle_back = true;
            }
        } else if (arg == 0) {
            if (removed) {
                for (auto& [key, id] : model) {
                    removed->insert(key);
                }
            }
            k.c.clear();
            model.clear();
            k.ids.clear();
        }
    }

    template<class M>
    struct Walk {
        Case<M>* k;
        Pending<M>* p;
        std::map<std::string, int64_t>* model;
        std::map<std::string, int64_t> start;   // the entries when the walk began
        Input* in;
        std::vector<std::string> given;
        std::set<std::string> removed;   // keys the walk's callback took out of the model
        int ops = 0;
        std::map<std::string, int64_t> rekeyed;   // keys an entry was put back under, with its id
    };

    // An entry put back under another key during the walk, given under the
    // key it has now (the map's own order; the key order where its new
    // characters lie where the gathered ones lay with the same size): the
    // map holds it, its element alive, given once
    bool rekeyed_given(const std::map<std::string, int64_t>& rekeyed, const std::map<std::string, int64_t>& model, std::set<int64_t>& once, const std::string& k,
                       const void* value) {
        auto r = rekeyed.find(k);
        const Elem* e = static_cast<const Elem*>(value);
        if (r == rekeyed.end() || r->second != e->id) {
            return false;
        }
        check(e->alive());
        auto m = model.find(k);
        check(m != model.end() && m->second == e->id);
        check(once.insert(e->id).second);
        return true;
    }

    template<class M>
    bool walk_entry(void* ctx, std::string_view key, const void* value) {
        auto& w = *static_cast<Walk<M>*>(ctx);
        const std::string k(key);
        std::set<int64_t> once;
        if (!rekeyed_given(w.rekeyed, *w.model, once, k, value)) {
            auto s = w.start.find(k);
            check(s != w.start.end());   // never one added meanwhile
            auto m = w.model->find(k);
            check(m != w.model->end() && m->second == s->second);   // still there, the same entry
            const Elem* e = static_cast<const Elem*>(value);
            check(e->alive());
            check(e->id == s->second);
            check(w.given.empty() || w.given.back() < k);   // the texts' order (std::string compares as unsigned)
            w.given.push_back(k);
        }
        // the program's code between entries: up to three operations
        if (w.in->more() && w.ops < 3) {
            const uint8_t n = w.in->byte() % 4;
            for (uint8_t i = 0; i < n && w.in->more(); ++i, ++w.ops) {
                const uint8_t op = w.in->byte();
                map_op(*w.k, *w.p, *w.model, op, w.in->byte(), &w.removed, &w.rekeyed);
            }
        }
        return true;
    }

    template<class M>
    struct CheckedWalk {
        Case<M>* k;
        Pending<M>* p;
        std::map<std::string, int64_t>* model;
        std::map<std::string, int64_t> start;
        Input* in;
        bool in_order;
        std::vector<std::string> given;
        std::set<std::string> seen;
        std::set<std::string> removed;
        int ops = 0;
        std::map<std::string, int64_t> rekeyed;
        std::set<int64_t> rekeyed_once;
    };

    // An entry of a checked walk: once, alive, of the start and still in the
    // model; then up to three operations, the erase of the entry walked
    // among them
    // Whether the model holds the id under some key
    inline bool model_holds(const std::map<std::string, int64_t>& model, int64_t id) {
        for (const auto& [key, v] : model) {
            if (v == id) {
                return true;
            }
        }
        return false;
    }

    template<class M>
    bool checked_entry(void* ctx, std::string_view key, const void* value, const void* node) {
        auto& w = *static_cast<CheckedWalk<M>*>(ctx);
        const detail::ValueOps* o = detail::value_ops<M>();
        // an entry a held form gives comes with its node, held in the map
        // (DESIGN 1568)
        check(!node || o->held_in(&w.k->c, node));
        const int64_t id = static_cast<const Elem*>(value)->id;   // the operations below may destroy it
        const std::string k(key);
        if (!rekeyed_given(w.rekeyed, *w.model, w.rekeyed_once, k, value)) {
            auto s = w.start.find(k);
            check(s != w.start.end());
            auto m = w.model->find(k);
            check(m != w.model->end() && m->second == s->second);
            const Elem* e = static_cast<const Elem*>(value);
            check(e->alive());
            check(e->id == s->second);
            check(w.seen.insert(k).second);
            check(!w.in_order || w.given.empty() || w.given.back() < k);
            w.given.push_back(k);
        }
        if (w.in->more() && w.ops < 3) {
            const uint8_t n = w.in->byte() % 4;
            for (uint8_t i = 0; i < n && w.in->more(); ++i, ++w.ops) {
                const uint8_t op = w.in->byte();
                if (op % 8 == 7) {
                    // the entry the walk stands on
                    auto it = w.model->find(k);
                    if (it != w.model->end()) {
                        w.k->ids.erase(it->second);
                        w.model->erase(it);
                        w.removed.insert(k);
                        w.k->c.erase(string(k));
                    }
                } else {
                    map_op(*w.k, *w.p, *w.model, op, w.in->byte(), &w.removed, &w.rekeyed);
                }
            }
        }
        if (node) {
            const bool held = model_holds(*w.model, id);
            check(o->held_in(&w.k->c, node) == held);
            reached.node_erased |= !held;
        }
        return true;
    }

    template<class M>
    void checked_walk(Case<M>& k, Pending<M>& p, std::map<std::string, int64_t>& model, Input& in, EntryOrder order) {
        const uint8_t s = in.byte();
        Stop stop{0, s % 4 == 0 ? 0 : s % 32, (s & 0x80) != 0};
        CheckedWalk<M> w{&k, &p, &model, model, &in, order == EntryOrder::sorted, {}, {}, {}, 0};
        bool done = false;
        try {
            done = detail::value_ops<M>()->for_each_entry_checked(&k.c, &w, &checked_entry<M>, order, &Stop::call, &stop);
        } catch (const StopThrown&) {
            check(stop.throws);
        }
        reached.passed_over |= done && w.given.size() < w.start.size();
        reached.big_walk |= w.start.size() > 16;
        if (done) {
            for (auto& [key, id] : w.start) {
                if (!w.removed.count(key)) {
                    check(w.seen.count(key) != 0);
                }
            }
        }
        check(k.c.size() == model.size());
        k.verify();
    }

    template<class M>
    void map_step(Case<M>& k, Pending<M>& p, std::map<std::string, int64_t>& model, Input& in) {
        const uint8_t op = in.byte();
        const uint8_t arg = in.byte();
        if (op % 16 == 15) {
            k.verify();
            k.snapshot();
        } else if (op % 16 == 14) {
            // a walk whose callback runs operations; then the entries it
            // must have given: those of the start never taken out of the model
            Walk<M> w{&k, &p, &model, model, &in, {}, {}, 0};
            detail::value_ops<M>()->for_each_entry_in(&k.c, &w, &walk_entry<M>, EntryOrder::sorted);
            reached.passed_over |= w.given.size() < w.start.size();
            reached.big_walk |= w.start.size() > 16;
            for (auto& [key, id] : w.start) {
                if (!w.removed.count(key)) {
                    check(std::binary_search(w.given.begin(), w.given.end(), key));
                }
            }
            k.verify();
        } else if (op % 16 == 12 || op % 16 == 11) {
            checked_walk(k, p, model, in, op % 16 == 12 ? EntryOrder::unsorted : EntryOrder::sorted);
        } else if (op % 16 == 13) {
            // nothing changes the map: the plain form and the held form agree
            struct Plain {
                std::vector<std::pair<std::string, int64_t>> got;
            } a, b;
            auto collect = [](void* ctx, std::string_view key, const void* value) {
                const Elem* e = static_cast<const Elem*>(value);
                check(e->alive());
                static_cast<Plain*>(ctx)->got.emplace_back(std::string(key), e->id);
                return true;
            };
            detail::value_ops<M>()->for_each_entry_in(&k.c, &a, collect, EntryOrder::sorted_plain);
            detail::value_ops<M>()->for_each_entry_in(&k.c, &b, collect, EntryOrder::sorted);
            check(a.got == b.got);
            check(a.got.size() == model.size());
            size_t i = 0;
            for (auto& [key, id] : model) {
                check(a.got[i].first == key && a.got[i].second == id);
                ++i;
            }
        } else {
            map_op(k, p, model, op, arg, nullptr);
        }
    }

    // The immutable map: each change a new version assigned to the case; a
    // snapshot keeps the version's words and its entries' places, which stay
    // alive with their ids whatever is assigned since
    using IMap = immutable::map<string, Elem>;

    struct ImmutableCase {
        IMap m;
        std::map<std::string, int64_t> model;
        tracked_ptr<const void> words[detail::VersionWords];
        std::vector<Held> held;

        void snapshot() {
            for (auto& w : words) {
                w = nullptr;
            }
            (void)detail::value_ops<IMap>()->hold_version(&m, words);
            held.clear();
            for (const auto& [key, e] : m) {
                if (held.size() == MaxHeld) {
                    break;
                }
                check(e.alive());
                held.push_back(Held{&e, e.id});
            }
        }

        void verify() const {
            for (const Held& h : held) {
                check(h.place->alive());
                check(h.place->id == h.id);
            }
        }

        void op(uint8_t op, uint8_t arg) {
            const std::string t = key_text(arg % 64 + (op & 1) * 64);
            if (op % 4 <= 1 && model.size() < MaxSize) {
                const int64_t id = next_id++;
                m = m.set(string(t), Elem(id));
                model[t] = id;
            } else if (op % 4 == 2) {
                m = m.erase(string(t));
                model.erase(t);
            } else if (arg == 0) {
                m = IMap();
                model.clear();
            }
        }
    };

    struct ImmutableWalk {
        ImmutableCase* k;
        std::map<std::string, int64_t> start;
        Input* in;
        std::vector<std::pair<std::string, int64_t>> given;
        int ops = 0;
    };

    bool immutable_entry(void* ctx, std::string_view key, const void* value) {
        auto& w = *static_cast<ImmutableWalk*>(ctx);
        const Elem* e = static_cast<const Elem*>(value);
        check(e->alive());
        w.given.emplace_back(std::string(key), e->id);
        if (w.in->more() && w.ops < 3) {
            const uint8_t n = w.in->byte() % 4;
            for (uint8_t i = 0; i < n && w.in->more(); ++i, ++w.ops) {
                const uint8_t op = w.in->byte();
                w.k->op(op, w.in->byte());
            }
        }
        return true;
    }

    void immutable_step(ImmutableCase& k, Input& in) {
        const uint8_t op = in.byte();
        const uint8_t arg = in.byte();
        if (op % 16 == 15) {
            k.verify();
            k.snapshot();
        } else if (op % 16 == 14) {
            // the version the walk began on, whole, whatever its callback
            // assigns
            ImmutableWalk w{&k, k.model, &in, {}, 0};
            detail::value_ops<IMap>()->for_each_entry_in(&k.m, &w, &immutable_entry, EntryOrder::sorted);
            check(w.given.size() == w.start.size());
            size_t i = 0;
            for (auto& [key, id] : w.start) {
                check(w.given[i].first == key && w.given[i].second == id);
                ++i;
            }
            reached.big_walk |= w.start.size() > 16;
            k.verify();
        } else {
            k.op(op, arg);
        }
    }

    // A program's block of bytes whose resize may leave fewer than asked and
    // whose data() may halve it, set and read through the checked entries
    struct PBytes {
        using value_type = std::byte;
        using iterator = std::byte*;
        using const_iterator = const std::byte*;
        std::vector<std::byte> v;
        size_t short_by = 0;
        bool shrink_in_data = false;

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
            if (shrink_in_data) {
                const_cast<PBytes*>(this)->v.resize(v.size() / 2);
            }
            return v.data();
        }
        size_t size() const {
            return v.size();
        }
        void resize(size_t n) {
            v.resize(n > short_by ? n - short_by : 0);
        }
        void push_back(std::byte b) {
            v.push_back(b);
        }
        void clear() {
            v.clear();
        }
    };

    void bytes_step(PBytes& b, Input& in) {
        const detail::ValueOps* o = detail::value_ops<PBytes>();
        check(o->assign_bytes_checked && o->byte_data_checked);
        const uint8_t op = in.byte();
        const uint8_t arg = in.byte();
        const uint8_t s = in.byte();
        Stop stop{0, s % 4 == 0 ? 0 : s % 4, (s & 0x80) != 0};
        if (op % 2 == 0) {
            uint8_t src[80];
            const size_t n = arg % 80;
            for (size_t i = 0; i < n; ++i) {
                src[i] = uint8_t(i * 7 + op);
            }
            b.short_by = op % 8 == 2 ? (op >> 3) % 8 : 0;
            b.shrink_in_data = false;
            bool ok = false;
            bool threw = false;
            try {
                ok = o->assign_bytes_checked(&b, src, n, &stop, &Stop::call);
            } catch (const StopThrown&) {
                threw = true;
            }
            check(b.v.size() <= n);
            if (ok) {
                check(b.v.size() == n);
                for (size_t i = 0; i < n; ++i) {
                    check(b.v[i] == std::byte(src[i]));
                }
            } else if (!threw && stop.calls != stop.at) {
                check(b.v.size() < n);   // refused: the resize left fewer
                reached.bytes_refused = true;
            }
        } else {
            b.shrink_in_data = op % 4 == 1;
            size_t n = SIZE_MAX;
            const std::byte* d = nullptr;
            bool threw = false;
            try {
                d = o->byte_data_checked(&b, &n, &stop, &Stop::call);
            } catch (const StopThrown&) {
                threw = true;
            }
            if (d) {
                check(n == b.v.size());
                check(n == 0 || d == b.v.data());
            } else {
                check(threw || stop.calls == stop.at);
            }
            b.shrink_in_data = false;
        }
    }

    // A program's own sequence filled by take_checked (DESIGN 1563): its
    // push_back may clear it, drop its holder or throw at a call the input
    // chooses
    struct PSeq {
        using value_type = Elem;
        std::vector<Elem> items;
        int pushes = 0;
        int clear_at = 0;   // 0: never
        int gone_at = 0;
        int throw_at = 0;
        bool* gone = nullptr;
        int after_gone = 0;

        auto begin() const {
            return items.begin();
        }
        auto end() const {
            return items.end();
        }
        size_t size() const {
            return items.size();
        }
        void clear() {
            items.clear();
        }
        void push_back(Elem e) {
            ++pushes;
            if (*gone) {
                ++after_gone;   // a push_back into a container whose holder went
            }
            if (pushes == throw_at) {
                throw StopThrown{};
            }
            items.push_back(e);
            if (pushes == clear_at) {
                items.clear();
            }
            if (pushes == gone_at) {
                *gone = true;
            }
        }
    };

    struct Holder {
        bool gone = false;
        int calls = 0;

        static bool call(void* c) {
            auto& h = *static_cast<Holder*>(c);
            ++h.calls;
            return !h.gone;
        }
    };

    void take_seq_step(Input& in) {
        const detail::ValueOps* o = detail::value_ops<PSeq>();
        check(o->take_checked != nullptr);
        const size_t n = in.byte() % 40;
        Holder h;
        PSeq c;
        c.gone = &h.gone;
        c.items.push_back(Elem(-1));
        c.clear_at = in.byte() % 16;
        c.gone_at = in.byte() % 48;
        const uint8_t t = in.byte();
        c.throw_at = t & 0x80 ? t % 48 : 0;
        tracked_ptr<const void> owner;
        Elem* staged = static_cast<Elem*>(o->stage(n, owner));
        for (size_t i = 0; i < n; ++i) {
            staged[i] = Elem(int64_t(i) + 1);
        }
        bool ok = false;
        bool threw = false;
        try {
            ok = o->take_checked(&c, staged, n, &h, &Holder::call);
        } catch (const StopThrown&) {
            threw = true;
        }
        check(c.after_gone == 0);   // never a push_back after the holder went
        // what the program's code left: the elements added after its last clear
        std::vector<int64_t> expect;
        int pushes = 0;
        for (size_t i = 0; i < n; ++i) {
            if (h.gone && pushes == c.gone_at) {
                break;
            }
            ++pushes;
            if (pushes == c.throw_at) {
                break;
            }
            expect.push_back(int64_t(i) + 1);
            if (pushes == c.clear_at) {
                expect.clear();
            }
        }
        check(c.pushes == pushes);
        check(c.items.size() == expect.size());
        for (size_t i = 0; i < expect.size(); ++i) {
            check(c.items[i].alive() && c.items[i].id == expect[i]);
        }
        if (threw) {
            check(c.pushes == c.throw_at);
            check(h.calls == c.pushes);   // the clear's, then one after each element added before the throw
        } else {
            check(h.calls == c.pushes + 1);   // the clear's, one after each element added
            check(ok == !h.gone);
            reached.take_stopped |= h.gone && size_t(c.pushes) < n;
        }
        for (size_t i = size_t(c.pushes); i < n; ++i) {
            check(staged[i].alive() && staged[i].id == int64_t(i) + 1);   // not taken: still staged
        }
    }

    // What a program's container core builds apart shares with the step:
    // the holder gone at the program's call gone_at, the calls and the
    // assignments of the target core made after it went
    struct BuiltWatch {
        bool gone = false;
        int calls = 0;
        int gone_at = 0;   // 0: never
        bool drop_in_default = false;   // the program's default constructor drops the holder
        bool drop_in_donor = false;     // the destructor of what core moved into the target drops it
        bool gone_by_donor = false;
        int after_gone = 0;
        int assigned_after_gone = 0;
        const void* target = nullptr;

        void call() {
            if (gone) {
                ++after_gone;   // the program's add core ran after the holder went
            }
            if (++calls == gone_at) {
                gone = true;
            }
        }
        void assigned(const void* to) {
            if (gone && to == target) {
                ++assigned_after_gone;   // core's assignment of a container whose holder went
            }
        }
        static bool test(void* c) {
            return !static_cast<BuiltWatch*>(c)->gone;
        }
    };
    BuiltWatch* built_watch = nullptr;   // set for one take, null again after it

    // A program's container core assigns, each assignment told to the watch
    template<class D>
    struct PAssigned {
        std::vector<Elem> items;
        bool donor = false;   // moved into the watch's target

        PAssigned() {
            if (built_watch && built_watch->drop_in_default) {
                built_watch->gone = true;
            }
        }
        PAssigned(const PAssigned&) = default;
        PAssigned(PAssigned&&) = default;
        ~PAssigned() {
            if (donor && built_watch && built_watch->drop_in_donor && !built_watch->gone) {
                built_watch->gone = true;
                built_watch->gone_by_donor = true;
            }
        }
        PAssigned& operator=(const PAssigned& o) {
            note();
            items = o.items;
            return *this;
        }
        PAssigned& operator=(PAssigned&& o) {
            note();
            if (built_watch && static_cast<const void*>(this) == built_watch->target) {
                o.donor = true;
            }
            items = std::move(o.items);
            return *this;
        }
        void note() {
            if (built_watch) {
                built_watch->assigned(this);
            }
        }
        auto begin() const {
            return items.begin();
        }
        auto end() const {
            return items.end();
        }
        size_t size() const {
            return items.size();
        }
    };

    // a persistent list: push_front gives a new list
    struct PList : PAssigned<PList> {
        using value_type = Elem;
        PList push_front(Elem&& e) const {
            PList r;
            r.items.reserve(items.size() + 1);
            r.items.push_back(e);
            r.items.insert(r.items.end(), items.begin(), items.end());
            if (built_watch) {
                built_watch->call();
            }
            return r;
        }
    };

    // a range made by its constructor from two iterators
    struct PBuilt : PAssigned<PBuilt> {
        using value_type = Elem;
        PBuilt() = default;
        template<class It>
        PBuilt(It a, It b) {
            for (; a != b; ++a) {
                items.push_back(*a);
            }
            if (built_watch) {
                built_watch->call();
            }
        }
    };

    template<class C>
    void take_built_step(Input& in, bool one_call) {
        const detail::ValueOps* o = detail::value_ops<C>();
        check(o->take_checked != nullptr);
        const size_t n = in.byte() % 40;
        BuiltWatch w;
        w.gone_at = in.byte() % (one_call ? 2 : 48);
        // where else the program's code drops the holder: its default
        // constructor (the persistent list alone: the range's two-iterator
        // constructor runs it too, before its own add), the destructor of
        // what core moved into the target
        const uint8_t where = in.byte() % 4;
        w.drop_in_default = where == 1 && !one_call;
        w.drop_in_donor = where == 2;
        C c;
        c.items.push_back(Elem(-1));
        w.target = &c;
        tracked_ptr<const void> owner;
        Elem* staged = static_cast<Elem*>(o->stage(n, owner));
        for (size_t i = 0; i < n; ++i) {
            staged[i] = Elem(int64_t(i) + 1);
        }
        built_watch = &w;
        const bool ok = o->take_checked(&c, staged, n, &w, &BuiltWatch::test);
        built_watch = nullptr;
        check(w.after_gone == 0);            // no add after the holder went
        check(w.assigned_after_gone == 0);   // nor core's assignment
        check(ok == !w.gone);                // true only with the test after the last of the program's code
        const int calls = one_call ? 1 : int(n);
        if (w.gone_by_donor) {
            // gone in the destructor after the assignment: the container
            // taken whole, the take answered false
            check(w.calls == calls && c.items.size() == n);
            for (size_t i = 0; i < n; ++i) {
                check(c.items[i].alive() && c.items[i].id == int64_t(i) + 1);
            }
            reached.take_built_stopped = true;
        } else if (w.gone) {
            check(w.drop_in_default ? w.calls == 0 : w.calls == w.gone_at);
            check(c.items.size() == 1 && c.items[0].alive() && c.items[0].id == -1);   // as it was
            // the elements not added still staged: a persistent list takes
            // them from the last, a constructor all at once
            const size_t left = one_call ? 0 : n - size_t(w.calls);
            for (size_t i = 0; i < left; ++i) {
                check(staged[i].alive() && staged[i].id == int64_t(i) + 1);
            }
            reached.take_built_stopped = true;
        } else {
            check(w.calls == calls);
            check(c.items.size() == n);
            for (size_t i = 0; i < n; ++i) {
                check(c.items[i].alive() && c.items[i].id == int64_t(i) + 1);
            }
        }
    }

    // a program's container with a clear whose push_back gives a new one:
    // read_elements builds it apart (DESIGN 1568, its a2 form)
    struct PApart : PAssigned<PApart> {
        using value_type = Elem;
        void clear() {
            items.clear();
        }
        PApart push_back(Elem&& e) const {
            PApart r;
            r.items = items;
            r.items.push_back(e);
            if (built_watch) {
                built_watch->call();
            }
            return r;
        }
    };

    struct ReadGone {};

    // read_elements of n elements into a program's container core builds
    // apart or gathers, with the reader's test (DESIGN 1568); the holder
    // dropped as take_built_step drops it, the reader's more() throwing once
    // it went (as the readers' do)
    template<class C>
    void read_built_step(Input& in, bool one_call) {
        const detail::ValueOps* o = detail::value_ops<C>();
        const size_t n = in.byte() % 40;
        BuiltWatch w;
        w.gone_at = in.byte() % (one_call ? 2 : 48);
        const uint8_t where = in.byte() % 4;
        w.drop_in_default = where == 1 && !one_call;
        w.drop_in_donor = where == 2;
        C c;
        c.items.push_back(Elem(-1));
        w.target = &c;
        struct Feed {
            BuiltWatch* w;
            size_t i;
            size_t n;
        } f{&w, 0, n};
        built_watch = &w;
        bool ok = false;
        bool thrown = false;
        try {
            ok = o->read_elements(&c, &f, [](void* x) {
                auto& g = *static_cast<Feed*>(x);
                if (g.w->gone) {
                    throw ReadGone{};
                }
                return g.i < g.n;
            }, [](void* x, void* e) {
                auto& g = *static_cast<Feed*>(x);
                *static_cast<Elem*>(e) = Elem(int64_t(++g.i));
                return true;
            }, [](void* x) {
                return !static_cast<Feed*>(x)->w->gone;
            });
        } catch (const ReadGone&) {
            thrown = true;
        }
        built_watch = nullptr;
        check(w.after_gone == 0);            // no add after the holder went
        check(w.assigned_after_gone == 0);   // nor core's assignment
        check(!thrown || w.gone);
        check(ok == !w.gone);                // true only with the test after the last of the program's code
        const int calls = one_call ? 1 : int(n);
        if (w.gone_by_donor) {
            check(w.calls == calls && c.items.size() == n);
            for (size_t i = 0; i < n; ++i) {
                check(c.items[i].alive() && c.items[i].id == int64_t(i) + 1);
            }
            reached.read_stopped = true;
        } else if (w.gone) {
            check(c.items.size() == 1 && c.items[0].alive() && c.items[0].id == -1);   // as it was
            reached.read_stopped = true;
        } else {
            check(w.calls == calls);
            check(c.items.size() == n);
            for (size_t i = 0; i < n; ++i) {
                check(c.items[i].alive() && c.items[i].id == int64_t(i) + 1);
            }
        }
    }

    void take_step(Input& in) {
        switch (in.byte() % 6) {
            case 0: take_seq_step(in); break;
            case 1: take_built_step<PList>(in, false); break;
            case 2: take_built_step<PBuilt>(in, true); break;
            case 3: read_built_step<PList>(in, false); break;
            case 4: read_built_step<PBuilt>(in, true); break;
            default: read_built_step<PApart>(in, false); break;
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    static const bool reported = std::atexit(report_reach) == 0;
    (void)reported;
    reached = Reached{};
    Input in{data, data + size};
    Case<list<Elem>> l;
    Case<forward_list<Elem>> f;
    Case<ElemSet> s;
    Case<map<string, Elem>> hm;
    Case<ordered_map<string, Elem>> om;
    Case<sorted_map<string, Elem>> sm;
    Pending<map<string, Elem>> ph;
    Pending<ordered_map<string, Elem>> po;
    Pending<sorted_map<string, Elem>> ps;
    ImmutableCase im;
    PBytes pb;
    VectorCase vc;
    std::map<std::string, int64_t> mh, mo, ms;
    while (in.more()) {
        const int kind = in.byte() % KCount;
        reached.kind[kind] = true;
        switch (kind) {
            case KList: list_op(l, in); break;
            case KForward: list_op(f, in); break;
            case KSet: set_op(s, in); break;
            case KHashed: map_step(hm, ph, mh, in); break;
            case KOrdered: map_step(om, po, mo, in); break;
            case KSorted: map_step(sm, ps, ms, in); break;
            case KImmutable: immutable_step(im, in); break;
            case KBytes: bytes_step(pb, in); break;
            case KVector: vector_op(vc, in); break;
            default: take_step(in); break;
        }
    }
    l.verify();
    f.verify();
    s.verify();
    hm.verify();
    om.verify();
    sm.verify();
    im.verify();
    vc.verify();
    ++reach.inputs;
    for (int k = 0; k < KCount; ++k) {
        reach.kind[k] += reached.kind[k];
    }
    reach.passed_over += reached.passed_over;
    reach.big_walk += reached.big_walk;
    reach.held_false += reached.held_false;
    reach.handle_back += reached.handle_back;
    reach.test_ended += reached.test_ended;
    reach.bytes_refused += reached.bytes_refused;
    reach.rekeyed += reached.rekeyed;
    reach.each_passed_over += reached.each_passed_over;
    reach.take_stopped += reached.take_stopped;
    reach.take_built_stopped += reached.take_built_stopped;
    reach.read_stopped += reached.read_stopped;
    reach.node_erased += reached.node_erased;
    return 0;
}
