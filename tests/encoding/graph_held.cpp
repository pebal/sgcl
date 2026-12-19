//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What the graph tools' walks hold while the program's code runs (package
// 1504): the objects a pointer leads them to, from the first meeting to the
// call's end, the count pass before debug_string's and cbor::encode's walks
// included (GraphCount); the elements of a list, a set and a map walked
// inside the container's own iteration; an address a tool keeps in its memo
// never given to a new object while the call runs; an open element, an
// optional's value or a variant's alternative the program's code moves:
// std::logic_error (DESIGN 1514), a leaf of a type's own JSON among them,
// of either value, and diff_fields' element of one value alone. The walks
// past the thread's stack, by kept places, and the open values' cost:
// graph_kept.cpp.
#include <tests/encoding/common.h>
#include <tests/common/small_stack.h>
#include <tests/encoding/held_while_written.h>
#include <tests/common/memory_meter.h>
#include <sgcl/concurrent/sorted_set.h>
#include <sgcl/core/list.h>
#include <sgcl/core/map.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/sorted_set.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <stdexcept>
#include <string>
#include <iterator>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

using namespace sgcl::encoding;

namespace graph_held_more {
    using namespace held_while_written;

    std::string hexs(const sgcl::vector<byte>& v) {
        static constexpr char Hex[] = "0123456789abcdef";
        std::string s;
        for (byte b : v) {
            s += Hex[uint8_t(b) >> 4];
            s += Hex[uint8_t(b) & 15];
        }
        return s;
    }

    // held_while_written's run() with the trigger's first call armed: the
    // call of the count pass where a tool runs one (debug_string's,
    // cbor::encode's), else the walk's first
    template<class Write>
    SGCL_NOINLINE outcome run_first(trigger k, Write write) {
        outcome o;
        off_frame([&] {
            tracked_ptr<held_link> head = chain();
            collector::clear_stack();
            state.kind = k;
            state.armed = false;
            state.calls = 0;
            o.unchanged = write(*head);
            const int calls = state.calls;
            state.fire_at = calls > 0 ? 1 : 0;
            state.calls = 0;
            state.seen_dead = -1;
            state.dead_before = victims_dead.load();
            state.armed = state.fire_at > 0;
            o.written = write(*head);
            o.fired = state.fire_at > 0 && !state.armed;
            o.seen_dead = state.seen_dead;
            state.armed = false;
        });
        collector::force_collect(true);
        o.dead_after = victims_dead.load() - state.dead_before;
        state.drop_from = nullptr;
        return o;
    }

    // A chain like held_while_written's, nothing watched: the other side
    SGCL_NOINLINE tracked_ptr<held_link> twin_chain() {
        tracked_ptr<held_link> head;
        for (int64_t i = Links; i-- > 0;) {
            tracked_ptr<held_link> l = make_tracked<held_link>();
            l->id = i;
            l->st.id = i;
            l->mk.id = i;
            l->tail = 1000 + i;
            l->next = head;
            head = l;
        }
        return head;
    }

    std::string diffs(const sgcl::vector<field_change>& d) {
        std::string s = std::to_string(d.size());
        for (const field_change& c : d) {
            s += " " + std::string(c.path.as_string_view());
        }
        return s;
    }
}

// The object a pointer leads a tool to, held while its parts are visited
// (held_while_written.h): a getter, a value form or a to_json of a link
// below it lets go of the program's last pointer to it and collects, the
// victim's frame past the eight a walk keeps on its stack. Nothing of the
// victim dies while the walk owes its parts, the result is the chain's as
// it stood when the walk began, and the victim dies once the walk ends
// (package 1502's test, commit 412607505)
TEST(GraphHeld_Tests, WalksHoldWhatTheProgramLetsGoOf) {
    using namespace graph_held_more;
    const sgcl::mapper_view<held_link> view = link_view();
    tracked_ptr<held_link> other = twin_chain();
    auto check = [](const char* name, auto walk) {
        for (trigger k : {trigger::getter, trigger::value_form, trigger::to_json}) {
            const outcome o = run(k, walk);
            if (!o.fired) {
                std::printf("%s trigger %d: the program's code of this kind not run\n", name, int(k));
                continue;
            }
            EXPECT_EQ(o.seen_dead, 0) << name << " " << int(k) << ": the victim died while the walk owed its parts";
            EXPECT_EQ(o.written, o.unchanged) << name << " " << int(k);
            EXPECT_EQ(o.dead_after, 1) << name << " " << int(k);
        }
    };
    check("debug_string", [&](const held_link& l) { return std::string(debug_string(l, view).as_string_view()); });
    check("deep_hash", [&](const held_link& l) { return std::to_string(deep_hash(l, view)); });
    check("deep_equal", [&](const held_link& l) { return std::to_string(deep_equal(l, *other, view)); });
    check("diff_fields", [&](const held_link& l) { return diffs(diff_fields(l, *other, view)); });
    check("validate", [&](const held_link& l) { return std::to_string(validate(l, view).size()); });
}

// The count pass (GraphCount) calls the getters and the value forms before
// the walk does: debug_string's and cbor::encode's; the trigger's first call
// lets go of the victim there, while the pass still owes the victim's parts
// (its stamp's value form), past the 32 the pass keeps on its stack. Nothing
// of the victim dies while a pass owes its parts; the others' first call is
// their walk's, where the same holds
TEST(GraphHeld_Tests, CountPassAndFirstCallsHoldWhatTheProgramLetsGoOf) {
    using namespace graph_held_more;
    const sgcl::mapper_view<held_link> view = link_view();
    tracked_ptr<held_link> other = twin_chain();
    auto check = [](const char* name, auto walk, std::initializer_list<trigger> kinds) {
        for (trigger k : kinds) {
            const outcome o = run_first(k, walk);
            ASSERT_TRUE(o.fired) << name << " " << int(k);
            EXPECT_EQ(o.seen_dead, 0) << name << " " << int(k) << ": the victim died while a pass owed its parts";
            EXPECT_EQ(o.dead_after, 1) << name << " " << int(k);
        }
    };
    check("cbor::encode", [&](const held_link& l) {
        auto w = cbor::encode(l, view);
        return w ? hexs(*w) : "error " + std::string(w.error().message().as_string_view());
    }, {trigger::getter, trigger::value_form});
    check("debug_string", [&](const held_link& l) { return std::string(debug_string(l, view).as_string_view()); },
          {trigger::getter, trigger::value_form, trigger::to_json});
    check("deep_hash", [&](const held_link& l) { return std::to_string(deep_hash(l, view)); },
          {trigger::getter, trigger::value_form, trigger::to_json});
    check("deep_equal", [&](const held_link& l) { return std::to_string(deep_equal(l, *other, view)); },
          {trigger::getter, trigger::value_form, trigger::to_json});
    check("diff_fields", [&](const held_link& l) { return diffs(diff_fields(l, *other, view)); },
          {trigger::getter, trigger::value_form, trigger::to_json});
    check("validate", [&](const held_link& l) { return std::to_string(validate(l, view).size()); },
          {trigger::getter, trigger::value_form});
}

// clone through a mapper reads the source through its getters: a getter of
// a link below the victim lets go of the program's last pointer to the
// victim (a link of the source whose fields are still to copy) and collects
namespace graph_held_more {
    inline mapper<held_link> reading_mapper() {
        return mapper<held_link>({
            {"id", [](held_link& l, int64_t v) { l.id = v; }, [](const held_link& l) {
                 const auto read_first = l.id;   // read first: the code below may destroy it (DESIGN 1667)
                 fire(trigger::getter, l.id);
                 return read_first;
             }},
            {"next", &held_link::next, &held_link::next},
            {"tail", &held_link::tail, &held_link::tail},
        });
    }

    std::string clone_shape(const held_link& l) {
        std::string s;
        for (const held_link* p = &l; p; p = p->next.get()) {
            s += std::to_string(p->id) + ":" + std::to_string(p->tail) + " ";
        }
        return s;
    }
}

TEST(GraphHeld_Tests, CloneHoldsTheSourceAGetterLetsGoOf) {
    using namespace graph_held_more;
    const sgcl::mapper<held_link> m = reading_mapper();
    auto copy = [&](const held_link& l) {
        const held_link c = clone(l, m);
        return clone_shape(c);
    };
    for (bool first : {true, false}) {
        const outcome o = first ? run_first(trigger::getter, copy) : run(trigger::getter, copy);
        ASSERT_TRUE(o.fired) << first;
        EXPECT_EQ(o.seen_dead, 0) << first << ": the source's link died while clone owed its fields";
        EXPECT_EQ(o.dead_after, 1) << first;
    }
}

// ---------------------------------------------------------------- a memo's address given to a new object

namespace graph_memo {
    std::atomic<int> a_dead{0};
    int current_run = 0;   // the run whose watched object is counted (an earlier run's dies in a later collection)

    struct gp {
        int32_t age = 0;
        tracked_ptr<gp> more;   // a pointer field: deep_hash remembers the object (one without pointers it hashes in place)
        int watched = 0;        // the run that watches it (0: none)

        gp() = default;
        gp(const gp&) = default;
        gp& operator=(const gp&) = default;
        ~gp() {
            if (watched && watched == current_run) {
                a_dead.fetch_add(1, std::memory_order_relaxed);
            }
        }

        void describe(field_list& f) {
            f.add("age", age).min(0);
            f.add("more", more);
        }
    };

    struct groot;

    // reached after the links' objects: its trigger's getter lets go of
    // every link's object, collects, makes new objects of their type until
    // one lies in a swept slot (where the allocator gives it) and puts it in
    // z, which the walk visits next
    struct gc {
        int64_t trig = 0;
        tracked_ptr<gp> z;

        void describe(field_list& f) {
            f.add("trig", trig);
            f.add("z", z);
        }
    };

    // a link of the chain, deep enough that the frames and the parts of
    // most links lay past what a walk keeps on its stack; its x the object
    // met first
    struct gw {
        tracked_ptr<gw> w;
        tracked_ptr<gp> x;

        void describe(field_list& f) {
            f.add("w", w);
            f.add("x", x);
        }
    };

    struct groot {
        tracked_ptr<gw> chain;
        tracked_ptr<gc> c;

        void describe(field_list& f) {
            f.add("chain", chain);
            f.add("c", c);
        }
    };

    constexpr int Links = 200;

    struct memo_state {
        groot* root = nullptr;
        bool armed = false;
        int dead_when_fired = -1;
        bool reused = false;      // the new object took a swept object's address
        std::vector<const void*> old;   // the links' objects' addresses, sorted (plain memory: kept by nothing)
    };
    memo_state ms;

    // the links' objects let go of, the addresses noted in plain memory;
    // a frame of its own, so that no word of the trigger's keeps one
    SGCL_NOINLINE void let_go() {
        ms.old.clear();
        for (gw* at = ms.root->chain.get(); at; at = at->w.get()) {
            ms.old.push_back(at->x.get());
            at->x.reset();
        }
        std::sort(ms.old.begin(), ms.old.end());
    }

    void trig_fires() {
        if (!ms.armed) {
            return;
        }
        ms.armed = false;
        const int before = a_dead.load();
        let_go();
        collector::clear_stack();
        collector::force_collect(true);
        collector::force_collect(true);
        ms.dead_when_fired = a_dead.load() - before;
        // objects of x's type made until one takes a swept slot (where it
        // was swept), the others kept until then
        auto swept = [](const gp* p) { return std::binary_search(ms.old.begin(), ms.old.end(), static_cast<const void*>(p)); };
        sgcl::vector<tracked_ptr<gp>> others;
        tracked_ptr<gp> fresh = make_tracked<gp>();
        for (int k = 0; k < 20000 && !swept(fresh.get()); ++k) {
            others.push_back(fresh);
            fresh = make_tracked<gp>();
        }
        fresh->age = -5;   // a failure of min(0) at /c/z/age
        ms.reused = swept(fresh.get());
        ms.root->c->z = fresh;
    }

    sgcl::mapper_view<gc> c_view() {
        return sgcl::mapper_view<gc>({
            {"trig", [](const gc& c) {
                 const auto read_first = c.trig;   // read first: the code below may destroy it (DESIGN 1667)
                 trig_fires();
                 return read_first;
             }},
            {"z", &gc::z},
        });
    }

    // The value: a chain of Links links, each with a valid object (age 1);
    // made in a frame of its own, dead when the walk runs, so that no word
    // of the stack keeps a link's object
    SGCL_NOINLINE tracked_ptr<groot> build() {
        tracked_ptr<groot> r = make_tracked<groot>();
        r->chain = make_tracked<gw>();
        gw* at = r->chain.get();
        for (int i = 0; i < Links; ++i) {
            if (i) {
                at->w = make_tracked<gw>();
                at = at->w.get();
            }
            at->x = make_tracked<gp>();
            at->x->age = 1;
            at->x->watched = current_run;
        }
        r->c = make_tracked<gc>();
        return r;
    }

    // One run: the links' objects walked and noted first, then c's trigger;
    // what the walk gives
    template<class Walk>
    SGCL_NOINLINE std::string run(Walk walk) {
        std::string out;
        ++current_run;
        off_frame([&] {
            tracked_ptr<groot> r = build();
            collector::clear_stack();
            ms.root = r.get();
            ms.armed = true;
            ms.dead_when_fired = -1;
            ms.reused = false;
            out = walk(*r);
            ms.armed = false;
            ms.root = nullptr;
        });
        return out;
    }
}

// Every tool keys the objects it met by their addresses for the whole call
// (validate's seen objects, deep_hash's memo): an object let go of mid-call
// and swept, and a new object made in its slot, would be taken for the one
// met before. validate would skip the new object's constraints. The objects
// met are held to the call's end, so none dies while the memo names its
// address, and the new object is checked
TEST(GraphHeld_Tests, AnAddressInAMemoIsNeverAnotherObjects) {
    using namespace graph_memo;
    const sgcl::mapper_view<gc> view = c_view();
    const std::string v = run([&](const groot& r) {
        std::string s;
        for (const error& e : validate(r, view)) {
            s += std::string(e.path().as_string_view()) + " ";
        }
        return s;
    });
    std::printf("validate: %d of %d objects died; the new object %s a swept one's address\n", ms.dead_when_fired, Links, ms.reused ? "took" : "did not take");
    EXPECT_EQ(ms.dead_when_fired, 0) << "the links' objects died while validate's seen set named them";
    EXPECT_NE(v.find("/c/z/age"), std::string::npos) << "the new object's constraint skipped: " << v;
    // deep_hash: the objects its memo names live to the call's end
    const std::string h = run([&](const groot& r) { return std::to_string(deep_hash(r, view)); });
    std::printf("deep_hash: %d of %d objects died; the new object %s a swept one's address\n", ms.dead_when_fired, Links, ms.reused ? "took" : "did not take");
    EXPECT_EQ(ms.dead_when_fired, 0) << "the links' objects died while deep_hash's memo named them";
}

// ---------------------------------------------------------------- containers' elements (DESIGN 1480's form)

namespace graph_containers {
    struct gdeep {
        tracked_ptr<gdeep> next;
        int64_t x = 0;

        void describe(field_list& f) {
            f.add("next", next);
            f.add("x", x);
        }
    };

    struct gitem {
        tracked_ptr<gdeep> sub;
        int64_t id = 0;
        int64_t tail = 0;

        void describe(field_list& f) {
            f.add("sub", sub);
            f.add("id", id);
            f.add("tail", tail);
        }

        friend bool operator==(const gitem& a, const gitem& b) noexcept {
            return a.id == b.id;
        }
        friend bool operator<(const gitem& a, const gitem& b) noexcept {
            return a.id < b.id;
        }
    };

    struct gbag {
        tracked_ptr<gbag> next;
        sgcl::concurrent::sorted_set<gitem> s;
        sgcl::sorted_map<int32_t, gitem> m;
        sgcl::list<gitem> l;

        void describe(field_list& f) {
            f.add("next", next);
            f.add("s", s);
            f.add("m", m);
            f.add("l", l);
        }
    };

    enum class holder : uint8_t { set, map, list };

    // The container whose other elements the item of id `trigger` (the
    // first or the last in the container's order) erases while its fields
    // are visited (its id's getter), once, with two collections after and the
    // memory given out again; the places of the erased elements, noted
    // before the walk, tell an element met after its erasure without reading
    // it. The first element's erasure meets a walk in the container's order,
    // the last's one in the reverse order (the count pass's stack)
    struct erase_state {
        gbag* from = nullptr;
        holder kind = holder::set;
        int64_t trigger = 1000;
        bool done = false;
        std::vector<const void*> erased;
        int met_erased = 0;
    };
    erase_state es;

    bool was_erased(const void* p) {
        return es.done && std::find(es.erased.begin(), es.erased.end(), p) != es.erased.end();
    }

    void erase_others(const gitem& i) {
        if (i.id != es.trigger || !es.from) {
            return;
        }
        gbag* b = es.from;
        es.from = nullptr;
        for (int64_t k = 0; k < 64; ++k) {
            if (1000 + k == es.trigger) {
                continue;
            }
            gitem key;
            key.id = 1000 + k;
            if (es.kind == holder::set) {
                b->s.erase(key);
            } else if (es.kind == holder::map) {
                b->m.erase(int32_t(1000 + k));
            }
        }
        if (es.kind == holder::list) {
            const int64_t keep = es.trigger;
            b->l.remove_if([keep](const gitem& e) noexcept { return e.id != keep; });
        }
        es.done = true;
        collector::force_collect(true);
        collector::force_collect(true);
        sgcl::vector<tracked_ptr<gdeep>> fill;
        for (int64_t k = 0; k < 4000; ++k) {
            tracked_ptr<gdeep> f = make_tracked<gdeep>();
            f->x = 777000 + k;
            fill.push_back(f);
        }
    }

    sgcl::mapper_view<gbag> bag_view() {
        const sgcl::mapper_view<gitem> item({
            {"sub", &gitem::sub},
            {"id", [](const gitem& i) {
                 if (was_erased(&i)) {
                     ++es.met_erased;
                     return int64_t(-1);
                 }
                 const auto read_first = i.id;   // read first: the code below may destroy it (DESIGN 1667)
                 erase_others(i);
                 return read_first;
             }},
            {"tail", &gitem::tail},
        });
        return sgcl::mapper_view<gbag>({
            {"next", &gbag::next},
            {"s", &gbag::s, item},
            {"m", &gbag::m, item},
            {"l", &gbag::l, item},
        });
    }

    // a chain of `levels` bags, the deepest's container of ids 1000 to 1063,
    // each item's sub two objects deep
    SGCL_NOINLINE tracked_ptr<gbag> bags(holder kind, size_t levels, gbag** deepest) {
        tracked_ptr<gbag> head = make_tracked<gbag>();
        tracked_ptr<gbag> at = head;
        for (size_t i = 1; i < levels; ++i) {
            at->next = make_tracked<gbag>();
            at = at->next;
        }
        for (int64_t i = 0; i < 64; ++i) {
            gitem e;
            e.sub = make_tracked<gdeep>();
            e.sub->next = make_tracked<gdeep>();
            e.id = 1000 + i;
            e.tail = 5000 + i;
            if (kind == holder::set) {
                at->s.insert(e);
            } else if (kind == holder::map) {
                at->m.try_emplace(int32_t(1000 + i), e);
            } else {
                at->l.push_back(e);
            }
        }
        *deepest = at.get();
        return head;
    }

    struct erase_outcome {
        std::string out;
        int met_erased = 0;
        bool erased = false;
    };

    // `walk(a, b, view)` with a's deepest container changed under it; b a
    // bag of the same shape, never changed
    template<class Walk>
    SGCL_NOINLINE erase_outcome walk_erasing(holder kind, size_t levels, int64_t trigger, Walk walk) {
        erase_outcome o;
        off_frame([&] {
            gbag* da = nullptr;
            gbag* db = nullptr;
            tracked_ptr<gbag> a = bags(kind, levels, &da);
            tracked_ptr<gbag> b = bags(kind, levels, &db);
            es = erase_state{};
            if (kind == holder::set) {
                for (const gitem& e : da->s) {
                    if (e.id != trigger) {
                        es.erased.push_back(&e);
                    }
                }
            } else if (kind == holder::map) {
                for (const auto& [k, e] : da->m) {
                    if (e.id != trigger) {
                        es.erased.push_back(&e);
                    }
                }
            } else {
                for (const gitem& e : da->l) {
                    if (e.id != trigger) {
                        es.erased.push_back(&e);
                    }
                }
            }
            es.from = da;
            es.kind = kind;
            es.trigger = trigger;
            o.out = walk(*a, *b, bag_view());
            o.met_erased = es.met_erased;
            o.erased = es.done;
            es = erase_state{};
        });
        return o;
    }
}

// A container's element erased while the container is walked (a concurrent
// set's by what another thread may do at any moment, a map's and a list's
// other elements by the program's getter, collected after) is never met
// from its erased place: the old walks kept the places of a set's, a map's
// and a list's elements past the container's iteration (DESIGN 1480's
// finding in json's writer, 1502's in protobuf's). The elements are now
// visited inside the iteration, which no longer meets the erased; for
// deep_equal and diff_fields that is the first value's side (the second's
// is the stated limit, its probe apart). A map that debug_string, validate
// and diff_fields walk in key order is the other stated limit (core's
// sorted iteration gathers the entries' places): left out here, in the probe
TEST(GraphHeld_Tests, WalksKeepNoPlaceOfAContainersElement) {
    using namespace graph_containers;
    using W = std::string (*)(const gbag&, const gbag&, const sgcl::mapper_view<gbag>&);
    struct tool {
        const char* name;
        W walk;
    };
    const tool tools[] = {
        {"debug_string", [](const gbag& a, const gbag&, const sgcl::mapper_view<gbag>& v) { return std::string(debug_string(a, v).as_string_view()); }},
        {"deep_hash", [](const gbag& a, const gbag&, const sgcl::mapper_view<gbag>& v) { return std::to_string(deep_hash(a, v)); }},
        {"validate", [](const gbag& a, const gbag&, const sgcl::mapper_view<gbag>& v) { return std::to_string(validate(a, v).size()); }},
        {"deep_equal", [](const gbag& a, const gbag& b, const sgcl::mapper_view<gbag>& v) { return std::to_string(deep_equal(a, b, v)); }},
        {"diff_fields", [](const gbag& a, const gbag& b, const sgcl::mapper_view<gbag>& v) {
             return std::to_string(diff_fields(a, b, v).size());
         }},
        {"cbor::encode", [](const gbag& a, const gbag&, const sgcl::mapper_view<gbag>& v) {
             auto w = cbor::encode(a, v);
             return w ? std::string("ok") : std::string(w.error().message().as_string_view());
         }},
    };
    for (const tool& t : tools) {
        for (holder kind : {holder::set, holder::map, holder::list}) {
            const std::string name(t.name);
            if (kind == holder::map && (name == "debug_string" || name == "validate" || name == "diff_fields")) {
                continue;   // a map walked in key order: core's sorted iteration keeps the places (the stated limit; its probe)
            }
            for (size_t levels : {size_t(1), size_t(12)}) {
                for (int64_t trigger : {int64_t(1000), int64_t(1063)}) {
                    const erase_outcome o = walk_erasing(kind, levels, trigger, t.walk);
                    ASSERT_TRUE(o.erased) << t.name << " " << int(kind) << " " << levels << " " << trigger;
                    EXPECT_EQ(o.met_erased, 0) << t.name << " " << int(kind) << " " << levels << " " << trigger << ": erased elements met";
                    if (std::string(t.name) == "debug_string") {
                        const int64_t other = trigger == 1000 ? 1063 : 1000;
                        EXPECT_NE(o.out.find("id: " + std::to_string(trigger)), std::string::npos) << o.out.substr(0, 300);
                        EXPECT_EQ(o.out.find("id: " + std::to_string(other)), std::string::npos) << int(kind) << " " << levels << " " << trigger;
                    }
                }
            }
        }
    }
}

// ---------------------------------------------------------------- an open element the program's code moves (DESIGN 1514)

namespace graph_open {
    using namespace sgcl;
    constexpr uint64_t Alive = 0xA11CEA11CEull;

    inline std::atomic<int> deep_made{0};
    inline std::atomic<int> deep_dead{0};
    inline std::atomic<int> bags_live{0};

    struct odeep {
        tracked_ptr<odeep> next;
        int64_t x = 0;

        odeep() noexcept {
            ++deep_made;
        }
        odeep(const odeep&) = delete;
        odeep& operator=(const odeep&) = delete;
        ~odeep() {
            ++deep_dead;
        }

        void describe(field_list& f) {
            f.add("next", next);
            f.add("x", x);
        }
    };

    // A record by value inside the element, its destructor marking it
    struct oinner {
        int64_t v = 0;
        uint64_t magic = Alive;

        oinner() = default;
        oinner(const oinner&) = default;
        oinner(oinner&&) = default;
        oinner& operator=(const oinner&) = default;
        oinner& operator=(oinner&&) = default;
        ~oinner() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }
    };

    struct oitem {
        int64_t id = 0;
        tracked_ptr<odeep> sub;
        oinner in;
        int64_t tail = 0;
        int side = 0;   // not in the view: which value it lies in
        uint64_t magic = Alive;

        oitem() = default;
        oitem(const oitem&) = default;
        oitem(oitem&&) = default;
        oitem& operator=(const oitem&) = default;
        oitem& operator=(oitem&&) = default;
        ~oitem() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }
    };

    struct vitem;
    template<class I>
    void act(const I& i);

    // A variant's alternative read by its describe, the program's code (an
    // entry's view does not reach into a variant): it acts as oitem's
    // getter does, and marks what it is given destroyed
    struct vinner {
        int64_t v = 0;
        uint64_t magic = Alive;

        vinner() = default;
        vinner(const vinner&) = default;
        vinner& operator=(const vinner&) = default;
        ~vinner() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }

        void describe(field_list& f);
    };

    struct vitem {
        int64_t id = 0;
        vinner in;
        int64_t tail = 0;
        int side = 0;
        uint64_t magic = Alive;

        vitem() = default;
        vitem(const vitem&) = default;
        vitem& operator=(const vitem&) = default;
        ~vitem() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }

        void describe(field_list& f) {
            act(*this);
            f.add("id", id);
            f.add("in", in);
            f.add("tail", tail);
        }
    };

    struct obag {
        int64_t tag = 0;
        sgcl::vector<oitem> l;
        sgcl::deque<oitem> d;
        sgcl::optional<oitem> o;
        sgcl::variant<int64_t, vitem> va;

        obag() noexcept {
            ++bags_live;
        }
        obag(const obag& x) : tag(x.tag), l(x.l), d(x.d), o(x.o), va(x.va) {
            ++bags_live;
        }
        obag& operator=(const obag&) = default;
        ~obag() {
            --bags_live;
        }
    };

    struct oholder {
        sgcl::list<obag> bags;
    };

    // What the open element's own getter does: grows the vector (its
    // buffer moves), erases one before it (the later ones shift), grows the
    // deque (nothing moves, the count changes), erases one before it in the
    // deque, resets the optional, gives the variant another alternative
    enum class how : uint8_t { vgrow, verase, dgrow, derase, oreset, vswitch };

    struct st_t {
        obag* target[2] = {nullptr, nullptr};   // per side, alive for the walk (the test's frame holds them)
        int side = 0;
        int64_t at_id = 0;
        int fire_at = 1;
        int calls = 0;
        how mode = how::vgrow;
        bool armed = false;
        bool fired = false;
        bool drop = false;    // also let go of every element's object (the walk's holds the last)
        int dead_tail = 0;    // later getters given a destroyed element
        int dead_in = 0;      // ... a destroyed record inside it
        int dead_id = 0;
    };
    inline st_t st;

    inline void drop_subs(obag& b) {
        for (oitem& e : b.l) {
            e.sub = nullptr;
        }
        for (oitem& e : b.d) {
            e.sub = nullptr;
        }
    }

    template<class I>
    void act(const I& i) {
        if (i.magic != Alive) {
            ++st.dead_id;
            return;
        }
        if (!st.armed || i.side != st.side || i.id != st.at_id) {
            return;
        }
        if (++st.calls != st.fire_at) {
            return;
        }
        st.armed = false;
        st.fired = true;
        obag* b = st.target[st.side];
        if (st.drop) {
            drop_subs(*b);
        }
        oitem extra;
        extra.id = 9;
        extra.side = 7;
        switch (st.mode) {
            case how::vgrow:
                for (int k = 0; k < 4096; ++k) {
                    b->l.push_back(extra);
                }
                break;
            case how::verase:
                b->l.erase(b->l.begin());
                break;
            case how::dgrow:
                for (int k = 0; k < 4096; ++k) {
                    b->d.push_back(extra);
                }
                break;
            case how::derase:
                b->d.erase(b->d.end() - 2);
                break;
            case how::oreset:
                b->o.reset();
                break;
            case how::vswitch:
                b->va = int64_t(7);
                break;
        }
        collector::force_collect(true);
        collector::force_collect(true);
    }

    inline void vinner::describe(field_list& f) {
        if (magic != Alive) {
            ++st.dead_in;
        }
        f.add("v", v);
    }

    inline sgcl::mapper_view<obag> bag_view() {
        const sgcl::mapper_view<oinner> inner({
            {"v", [](const oinner& p) {
                 if (p.magic != Alive) {
                     ++st.dead_in;
                 }
                 return p.v;
             }},
        });
        const sgcl::mapper_view<oitem> item({
            {"id", [](const oitem& i) {
                 const int64_t id = i.id;   // read first: act may destroy the element (DESIGN 1667)
                 act(i);
                 return id;
             }},
            {"sub", &oitem::sub},
            {"in", &oitem::in, inner},
            {"tail", [](const oitem& i) {
                 if (i.magic != Alive) {
                     ++st.dead_tail;
                 }
                 return i.tail;
             }},
        });
        return sgcl::mapper_view<obag>({
            {"tag", &obag::tag},
            {"l", &obag::l, item},
            {"d", &obag::d, item},
            {"o", &obag::o, item},
            {"va", &obag::va},
        });
    }

    inline sgcl::mapper_view<oholder> holder_view() {
        return sgcl::mapper_view<oholder>({
            {"bags", &oholder::bags, bag_view()},
        });
    }

    inline oitem item_of(int64_t id, int side) {
        oitem e;
        e.id = id;
        e.sub = make_tracked<odeep>();
        e.sub->next = make_tracked<odeep>();
        e.in.v = id + 2000;
        e.tail = id + 4000;
        e.side = side;
        return e;
    }

    // 64 elements in the vector or the deque, or one in the optional or
    // the variant
    inline void fill(obag& b, how mode, int side) {
        switch (mode) {
            case how::oreset:
                b.o = item_of(4000, side);
                return;
            case how::vswitch: {
                vitem e;
                e.id = 4000;
                e.in.v = 6000;
                e.tail = 8000;
                e.side = side;
                b.va = e;
                return;
            }
            default:
                break;
        }
        const bool deque = mode == how::dgrow || mode == how::derase;
        for (int64_t i = 0; i < 64; ++i) {
            if (deque) {
                b.d.push_back(item_of(2000 + i, side));
            } else {
                b.l.push_back(item_of(1000 + i, side));
            }
        }
    }

    // The element whose getter acts: the sixth for a growth, the last for
    // an erase before it, the optional's or the variant's one
    inline int64_t trigger_of(how mode) {
        switch (mode) {
            case how::vgrow:
                return 1005;
            case how::verase:
                return 1063;
            case how::dgrow:
                return 2005;
            case how::derase:
                return 2063;
            default:
                return 4000;
        }
    }

    using Walk = std::string (*)(const oholder&, const oholder&, bool nested);

    struct tool {
        const char* name;
        bool two;          // reads two values (deep_equal, diff_fields)
        int fires;         // the calls of the getter that are this package's walks (cbor::encode: its count pass; its writer is cbor's own)
        Walk walk;
    };

    inline const tool tools[] = {
        {"debug_string", false, 2, [](const oholder& a, const oholder&, bool nested) {
             return nested ? std::to_string(debug_string(a, holder_view()).size()) : std::to_string(debug_string(*a.bags.begin(), bag_view()).size());
         }},
        {"deep_hash", false, 3, [](const oholder& a, const oholder&, bool nested) {
             return nested ? std::to_string(deep_hash(a, holder_view())) : std::to_string(deep_hash(*a.bags.begin(), bag_view()));
         }},
        {"validate", false, 3, [](const oholder& a, const oholder&, bool nested) {
             return nested ? std::to_string(validate(a, holder_view()).size()) : std::to_string(validate(*a.bags.begin(), bag_view()).size());
         }},
        {"deep_equal", true, 3, [](const oholder& a, const oholder& b, bool nested) {
             return nested ? std::to_string(deep_equal(a, b, holder_view())) : std::to_string(deep_equal(*a.bags.begin(), *b.bags.begin(), bag_view()));
         }},
        {"diff_fields", true, 3, [](const oholder& a, const oholder& b, bool nested) {
             return nested ? std::to_string(diff_fields(a, b, holder_view()).size()) : std::to_string(diff_fields(*a.bags.begin(), *b.bags.begin(), bag_view()).size());
         }},
        {"cbor::encode", false, 1, [](const oholder& a, const oholder&, bool nested) {
             auto w = nested ? cbor::encode(a, holder_view()) : cbor::encode(*a.bags.begin(), bag_view());
             return w ? std::string("ok") : std::string(w.error().message().as_string_view());
         }},
    };

    struct run_t {
        st_t st;
        bool threw = false;
        std::string what;
    };

    SGCL_NOINLINE inline run_t run(const tool& t, bool hook, bool nested, how mode, int side, int fire_at, bool drop) {
        run_t r;
        off_frame([&] {
            tracked_ptr<oholder> a = make_tracked<oholder>();
            tracked_ptr<oholder> b = make_tracked<oholder>();
            a->bags.emplace_back();
            b->bags.emplace_back();
            fill(*a->bags.begin(), mode, 0);
            fill(*b->bags.begin(), mode, 1);
            st = st_t{};
            st.target[0] = &*a->bags.begin();
            st.target[1] = &*b->bags.begin();
            st.side = side;
            st.mode = mode;
            st.at_id = trigger_of(mode);
            st.fire_at = fire_at;
            st.drop = drop;
            st.armed = true;
            sgcl::encoding::detail::graph_walks_by_places = hook;
            try {
                (void)t.walk(*a, *b, nested);
            } catch (const std::logic_error& e) {
                r.threw = true;
                r.what = e.what();
            }
            sgcl::encoding::detail::graph_walks_by_places = false;
            st.armed = false;
            st.target[0] = st.target[1] = nullptr;
            r.st = st;
            st = st_t{};
        });
        return r;
    }
}

// The open element's own getter (the first field's) moves it, shifts it,
// changes its container's count, resets its optional or switches its
// variant: the walk throws std::logic_error naming the tool, and no getter
// is given a destroyed element or a destroyed record inside it (the
// review's Rv1504.OpenElementByIndexMovedByAGetter, made the tree's own:
// on the old code the later getters read the destroyed elements). The
// container at the top and inside a list's element, walked by calls and by
// kept places; for deep_equal and diff_fields the getter of either value;
// at each call of the getter that is one of the package's walks
TEST(GraphHeld_Tests, AnOpenElementTheProgramMovesThrows) {
    using namespace graph_open;
    const char* names[] = {"vector grown", "vector, erase before", "deque grown", "deque, erase before", "optional reset", "variant switched"};
    int fired = 0;
    for (const tool& t : tools) {
        for (bool hook : {false, true}) {
            for (bool nested : {false, true}) {
                for (how mode : {how::vgrow, how::verase, how::dgrow, how::derase, how::oreset, how::vswitch}) {
                    for (int side : {0, 1}) {
                        if (side == 1 && !t.two) {
                            continue;
                        }
                        for (int fire_at = 1; fire_at <= t.fires; ++fire_at) {
                            const run_t r = run(t, hook, nested, mode, side, fire_at, false);
                            collector::force_collect(true);
                            if (!r.st.fired) {
                                continue;
                            }
                            ++fired;
                            const std::string where = std::string(t.name) + " hook " + std::to_string(hook) + " nested " + std::to_string(nested) + " " +
                                                      names[int(mode)] + " side " + std::to_string(side) + " call " + std::to_string(fire_at);
                            EXPECT_TRUE(r.threw) << where;
                            EXPECT_EQ(r.what, std::string(t.name) + ": a container was changed by the program's code while it was walked") << where;
                            EXPECT_EQ(r.st.dead_tail + r.st.dead_in + r.st.dead_id, 0) << where << ": dead tail " << r.st.dead_tail << " in " << r.st.dead_in
                                                                                      << " id " << r.st.dead_id;
                        }
                    }
                }
            }
        }
    }
    // every tool's every case fires at least once: 6 kinds, 4 ways, both
    // sides for two tools (the count of calls that fire, from the walks'
    // order: printed by the run)
    std::printf("fired %d\n", fired);
    EXPECT_GE(fired, 6 * 6 * 4);
}

namespace graph_alt {
    using namespace sgcl;
    constexpr uint64_t Alive = 0xA11CEA11CEull;

    // Whose code grows the vector: the element's variant alternative's
    // describe(), the getter of the element's first field, or the describe()
    // of an object a pointer of the element leads to (held; the element
    // stays open under it)
    enum class from : uint8_t { alternative, getter, object };

    struct st_t {
        void* bag = nullptr;
        int64_t target = -1;
        from source = from::alternative;
        bool armed = false;
        bool fired = false;
        int dead = 0;   // describe() or a getter given a destroyed object
    };
    inline st_t st;

    void fire();

    inline void meet(uint64_t magic, from source, int64_t id) {
        if (magic != Alive) {
            ++st.dead;
        } else if (st.armed && st.source == source && id == st.target) {
            fire();
        }
    }

    // A variant's alternative described object by object (a virtual
    // destructor: no table from a probe holds for it), its describe() the
    // program's code
    struct apoly {
        int64_t id = 0;
        int64_t x = 0;
        uint64_t magic = Alive;

        apoly() = default;
        apoly(const apoly&) = default;
        apoly& operator=(const apoly&) = default;
        virtual ~apoly() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }

        void describe(field_list& f) {
            meet(magic, from::alternative, id);
            f.add("id", id);
            f.add("x", x);
        }
    };

    // An object a pointer of the element leads to, described object by
    // object
    struct aobj {
        int64_t id = 0;
        uint64_t magic = Alive;

        aobj() = default;
        aobj(const aobj&) = delete;
        aobj& operator=(const aobj&) = delete;
        virtual ~aobj() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }

        void describe(field_list& f) {
            meet(magic, from::object, id);
            f.add("id", id);
        }
    };

    // A record by value inside the element, described object by object:
    // its describe() counts a destroyed one (a destroyed variant reads as
    // its first alternative, so the variant alone would not tell)
    struct atail {
        int64_t v = 0;
        uint64_t magic = Alive;

        atail() = default;
        atail(const atail&) = default;
        atail& operator=(const atail&) = default;
        virtual ~atail() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }

        void describe(field_list& f) {
            if (magic != Alive) {
                ++st.dead;
            }
            f.add("v", v);
        }
    };

    // The element: two pointers to objects of its id, one before its
    // variant and its record and one after them, so that a walk taking the
    // fields in order and one taking the last pushed first (a count pass)
    // both meet an object before them
    struct arec {
        int64_t id = 0;
        tracked_ptr<aobj> first;
        sgcl::variant<int64_t, apoly> v;
        atail tail;
        tracked_ptr<aobj> last;
        uint64_t magic = Alive;

        arec() = default;
        arec(const arec&) = default;
        arec& operator=(const arec&) = default;
        ~arec() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }

        void describe(field_list& f) {
            f.add("id", id);
            f.add("first", first);
            f.add("v", v);
            f.add("tail", tail);
            f.add("last", last);
        }
    };

    struct abag {
        sgcl::vector<arec> l;

        void describe(field_list& f) {
            f.add("l", l);
        }
    };

    inline void fire() {
        st.armed = false;
        st.fired = true;
        auto& b = *static_cast<abag*>(st.bag);
        for (int k = 0; k < 4096; ++k) {
            b.l.push_back(arec{});
        }
        collector::force_collect(true);
        collector::force_collect(true);
    }

    // The same record read through a view whose getters of the element's
    // first and fourth fields are the program's code (the fourth gives the
    // record's number)
    inline mapper_view<abag> getter_view() {
        const mapper_view<arec> rec({
            {"id", [](const arec& r) {
                 const auto read_first = r.id;   // read first: the code below may destroy it (DESIGN 1667)
                 meet(r.magic, from::getter, r.id);
                 return read_first;
             }},
            {"first", &arec::first},
            {"v", &arec::v},
            {"tail", [](const arec& r) {
                 meet(r.magic, from::getter, -1);
                 return r.tail.v;
             }},
            {"last", &arec::last},
        });
        return mapper_view<abag>({{"l", &abag::l, rec}});
    }

    using Walk = void (*)(const abag&, const abag&, bool view);

    struct tool {
        const char* name;
        bool objects_after;   // compares the objects pointers lead to after the value's own walk (deep_equal outside a set)
        Walk walk;
    };

    inline const tool tools[] = {
        {"debug_string", false, [](const abag& a, const abag&, bool view) { (void)(view ? debug_string(a, getter_view()) : debug_string(a)); }},
        {"deep_hash", false, [](const abag& a, const abag&, bool view) { (void)(view ? deep_hash(a, getter_view()) : deep_hash(a)); }},
        {"validate", false, [](const abag& a, const abag&, bool view) { (void)(view ? validate(a, getter_view()) : validate(a)); }},
        {"deep_equal", true, [](const abag& a, const abag& b, bool view) { (void)(view ? deep_equal(a, b, getter_view()) : deep_equal(a, b)); }},
        {"diff_fields", false, [](const abag& a, const abag& b, bool view) { (void)(view ? diff_fields(a, b, getter_view()) : diff_fields(a, b)); }},
        {"cbor::encode", false, [](const abag& a, const abag&, bool view) { (void)(view ? cbor::encode(a, getter_view()) : cbor::encode(a)); }},
    };

    struct run_t {
        st_t st;
        bool threw = false;
        std::string what;
    };

    SGCL_NOINLINE inline run_t run(const tool& t, bool hook, bool view, from source, int64_t target) {
        run_t r;
        off_frame([&] {
            tracked_ptr<abag> b = make_tracked<abag>();
            tracked_ptr<abag> c = make_tracked<abag>();   // the second value of deep_equal and diff_fields: objects of its own
            for (abag* x : {&*b, &*c}) {
                for (int64_t i = 0; i < 64; ++i) {
                    arec e;
                    e.id = i;
                    e.first = make_tracked<aobj>();
                    e.first->id = i;
                    apoly q;
                    q.id = i;
                    q.x = 100 + i;
                    e.v = q;
                    e.tail.v = 200 + i;
                    e.last = make_tracked<aobj>();
                    e.last->id = i;
                    x->l.push_back(e);
                }
            }
            st = st_t{};
            st.bag = &*b;
            st.target = target;
            st.source = source;
            st.armed = true;
            sgcl::encoding::detail::graph_walks_by_places = hook;
            try {
                t.walk(*b, *c, view);
            } catch (const std::logic_error& e) {
                r.threw = true;
                r.what = e.what();
            }
            sgcl::encoding::detail::graph_walks_by_places = false;
            st.armed = false;
            st.bag = nullptr;
            r.st = st;
            st = st_t{};
        });
        return r;
    }
}

// The finding N1 of the review of package 1507: cbor's count pass kept the
// places of a vector's by-value elements across the describe() of a variant
// alternative described object by object (and across a getter), so the
// elements after the one whose code grew the vector were described from
// their destroyed places (31 calls with the target at element 31, 0 at
// element 0: a last-in-first-out stack). Every walk of the package, the
// count pass of debug_string and of cbor::encode included, throws
// std::logic_error and gives no describe() or getter a destroyed object:
// the code of the element's variant alternative, of a view's getter, and of
// an object a pointer of the element leads to (the element open under the
// held object), walked by calls and by kept places. deep_equal compares
// the objects pointers lead to after the value's own walk (outside a set):
// the vector is grown while none of its elements is open, which throws
// nothing (the page's case), and nothing destroyed is read
TEST(GraphHeld_Tests, AVariantAlternativesDescribeThatMovesItsElementThrows) {
    using namespace graph_alt;
    ASSERT_TRUE(sgcl::detail::value_ops<apoly>()->per_object);
    ASSERT_TRUE(sgcl::detail::value_ops<aobj>()->per_object);
    ASSERT_TRUE(sgcl::detail::value_ops<atail>()->per_object);
    const char* names[] = {"alternative's describe", "getter", "object's describe"};
    int fired = 0;
    for (const tool& t : tools) {
        for (bool hook : {false, true}) {
            for (from source : {from::alternative, from::getter, from::object}) {
                for (int64_t target : {int64_t(0), int64_t(31), int64_t(63)}) {
                    const bool view = source == from::getter;
                    const run_t r = run(t, hook, view, source, target);
                    collector::force_collect(true);
                    const std::string where = std::string(t.name) + " hook " + std::to_string(hook) + " " + names[int(source)] + " element " +
                                              std::to_string(target);
                    ASSERT_TRUE(r.st.fired) << where;
                    ++fired;
                    if (t.objects_after && source == from::object) {
                        EXPECT_FALSE(r.threw) << where << ": " << r.what;
                    } else {
                        EXPECT_TRUE(r.threw) << where;
                        EXPECT_EQ(r.what, std::string(t.name) + ": a container was changed by the program's code while it was walked") << where;
                    }
                    EXPECT_EQ(r.st.dead, 0) << where << ": calls given a destroyed object";
                }
            }
        }
    }
    EXPECT_EQ(fired, 6 * 2 * 3 * 3);
}

// A walk that throws lets go of all it held by unwinding: the getter of the
// sixth element lets go of every element's object (the walk's holds are the
// last pointers to the first five's) and grows the vector; the walk throws,
// and once the program lets go of its values and a collection runs, every
// object and both values are dead (nothing of the walk is alive)
TEST(GraphHeld_Tests, AWalkThatThrowsLeavesNothingAlive) {
    using namespace graph_open;
    for (const tool& t : tools) {
        for (bool nested : {false, true}) {
            settle_heap();
            const int made = deep_made.load();
            const int dead = deep_dead.load();
            const int bags = bags_live.load();
            const run_t r = run(t, false, nested, how::vgrow, 0, 1, true);
            settle_heap();
            ASSERT_TRUE(r.st.fired) << t.name;
            EXPECT_TRUE(r.threw) << t.name;
            EXPECT_EQ(deep_dead.load() - dead, deep_made.load() - made) << t.name << " nested " << nested << ": objects alive after the throw";
            EXPECT_EQ(bags_live.load(), bags) << t.name << " nested " << nested << ": a value alive after the throw";
        }
    }
}

// ---------------------------------------------------------------- an open element moved by a leaf's own to_json

namespace graph_leaf {
    using namespace sgcl;
    constexpr uint64_t Alive = 0xA11CEA11CEull;

    struct lbag;

    // Whose leaf acts (ids: the record's own m 7000 + k, the tuple's first
    // 8000 + k, the vector's first 9000 + k, the list's first 6000 + k, the
    // map's value 3000 + k), and what it does to the first value's vector:
    // grows it (its buffer moves) or erases its first element (the later
    // ones shift, by move assignment: the shifted element's list and map
    // give up their nodes)
    enum class at : uint8_t { m, tuple, vector, list, map };
    enum class act : uint8_t { grow, erase };

    struct st_t {
        lbag* target = nullptr;
        int64_t id = 0;
        int fire_at = 1;
        act what = act::grow;
        int calls = 0;
        bool fired = false;
        int dead = 0;   // a leaf's to_json or a getter given a destroyed object
    };
    inline st_t st;

    void fire(int64_t id);

    // A type of its own JSON: its to_json the program's code
    struct lmark {
        int64_t id = 0;
        uint64_t magic = Alive;

        lmark() = default;
        explicit lmark(int64_t i) : id(i) {}
        lmark(const lmark&) = default;
        lmark(lmark&&) = default;
        lmark& operator=(const lmark&) = default;
        lmark& operator=(lmark&&) = default;
        ~lmark() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }

        encoding::json to_json() const {
            if (magic != Alive) {
                ++st.dead;
                return encoding::json(int64_t(-1));
            }
            const int64_t own = id;   // read first: the code below may destroy this object (DESIGN 1667)
            fire(id);
            return encoding::json(own);
        }

        static optional<lmark> from_json(const encoding::json& j) {
            return lmark(j.as_int(0));
        }

        friend bool operator==(const lmark& a, const lmark& b) noexcept {
            return a.id == b.id;
        }
    };

    struct litem {
        int64_t id = 0;
        lmark m;
        std::tuple<lmark, lmark> tp;
        sgcl::vector<lmark> vs;
        sgcl::list<lmark> ls;
        sgcl::map<string, lmark> mp;
        int64_t tail = 0;
        uint64_t magic = Alive;

        litem() = default;
        litem(const litem&) = default;
        litem(litem&&) = default;
        litem& operator=(const litem&) = default;
        litem& operator=(litem&&) = default;
        ~litem() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }
    };

    struct lbag {
        sgcl::vector<litem> l;
    };

    inline void fire(int64_t id) {
        if (!st.target || id != st.id || ++st.calls != st.fire_at) {
            return;
        }
        lbag* b = st.target;
        st.target = nullptr;
        st.fired = true;
        if (st.what == act::grow) {
            const litem extra;
            for (int k = 0; k < 4096; ++k) {
                b->l.push_back(extra);
            }
        } else {
            b->l.erase(b->l.begin());
        }
        collector::force_collect(true);
        collector::force_collect(true);
    }

    inline mapper_view<lbag> view() {
        const mapper_view<litem> item({
            {"id", &litem::id},
            {"m", &litem::m},
            {"tp", &litem::tp},
            {"vs", &litem::vs},
            {"ls", &litem::ls},
            {"mp", &litem::mp},
            {"tail", [](const litem& i) {
                 if (i.magic != Alive) {
                     ++st.dead;
                 }
                 return i.tail;
             }},
        });
        return mapper_view<lbag>({{"l", &lbag::l, item}});
    }

    using Walk = void (*)(const lbag&, const lbag&);

    struct tool {
        const char* name;
        Walk walk;
    };

    // The first value is the one the leaf changes; "(b)" walks the other
    // first, so the first value's leaf compared or written first is the
    // other value's and it moves the second value's element
    inline const tool tools[] = {
        {"debug_string", [](const lbag& a, const lbag&) { (void)debug_string(a, view()); }},
        {"deep_hash", [](const lbag& a, const lbag&) { (void)deep_hash(a, view()); }},
        {"validate", [](const lbag& a, const lbag&) { (void)validate(a, view()); }},
        {"deep_equal", [](const lbag& a, const lbag& b) { (void)deep_equal(a, b, view()); }},
        {"deep_equal(b)", [](const lbag& a, const lbag& b) { (void)deep_equal(b, a, view()); }},
        {"diff_fields", [](const lbag& a, const lbag& b) { (void)diff_fields(a, b, view()); }},
        {"diff_fields(b)", [](const lbag& a, const lbag& b) { (void)diff_fields(b, a, view()); }},
    };

    struct run_t {
        st_t st;
        bool threw = false;
        std::string what;
    };

    SGCL_NOINLINE inline run_t run(const tool& t, bool hook, at where, act what, int fire_at) {
        run_t r;
        off_frame([&] {
            tracked_ptr<lbag> a = make_tracked<lbag>();
            tracked_ptr<lbag> b = make_tracked<lbag>();
            for (int64_t i = 0; i < 64; ++i) {
                litem e;
                e.id = i;
                e.m.id = 7000 + i;
                std::get<0>(e.tp).id = 8000 + i;
                std::get<1>(e.tp).id = 8500 + i;
                e.vs.push_back(lmark(9000 + i));
                e.vs.push_back(lmark(9500 + i));
                e.ls.push_back(lmark(6000 + i));
                e.ls.push_back(lmark(6500 + i));
                e.mp.insert({string("k"), lmark(3000 + i)});
                e.tail = 5000 + i;
                a->l.push_back(e);
                b->l.push_back(e);
            }
            st = st_t{};
            st.target = &*a;
            const int64_t base[] = {7000, 8000, 9000, 6000, 3000};
            st.id = base[int(where)] + 5;
            st.fire_at = fire_at;
            st.what = what;
            sgcl::encoding::detail::graph_walks_by_places = hook;
            try {
                t.walk(*a, *b);
            } catch (const std::logic_error& e) {
                r.threw = true;
                r.what = e.what();
            }
            sgcl::encoding::detail::graph_walks_by_places = false;
            st.target = nullptr;
            r.st = st;
            st = st_t{};
        });
        return r;
    }
}

// The re-review of round 1 (its R1-1, the probe
// Rv1504R1.OpenElementMovedByALeafsOwnJson made the tree's own): a leaf's
// own to_json is the program's code. The leaf of element 5 (a record's
// field, a tuple's first element, a vector's, a list's, a map's value)
// grows the first value's vector or erases its first element, at the
// first, second or third call of its to_json; for deep_equal and
// diff_fields with the first value on either side. Every walk throws
// std::logic_error and gives no to_json or getter a destroyed object: two
// values' leaves are read apart with the check between, a tuple's parts
// and a list's or a map's leaves each after a check. cbor::encode is left
// out: its count pass runs no to_json, and its writer (cbor's own code)
// reads by index without the check, as its page says
TEST(GraphHeld_Tests, AnOpenElementMovedByALeafsOwnJsonThrows) {
    using namespace graph_leaf;
    const char* wheres[] = {"m", "tuple's first", "vector's first", "list's first", "map's value"};
    int fired = 0;
    for (const tool& t : tools) {
        for (bool hook : {false, true}) {
            for (at where : {at::m, at::tuple, at::vector, at::list, at::map}) {
                for (act what : {act::grow, act::erase}) {
                    for (int fire_at : {1, 2, 3}) {
                        const run_t r = run(t, hook, where, what, fire_at);
                        collector::force_collect(true);
                        if (!r.st.fired) {
                            continue;
                        }
                        ++fired;
                        const std::string w = std::string(t.name) + " hook " + std::to_string(hook) + " " + wheres[int(where)] +
                                              (what == act::grow ? " grows" : " erases") + " call " + std::to_string(fire_at);
                        EXPECT_TRUE(r.threw) << w;
                        if (r.threw) {
                            std::string name = t.name;
                            name = name.substr(0, name.find('('));
                            EXPECT_EQ(r.what, name + ": a container was changed by the program's code while it was walked") << w;
                        }
                        EXPECT_EQ(r.st.dead, 0) << w << ": calls given a destroyed object";
                    }
                }
            }
        }
    }
    // every tool but validate (which runs no to_json) fires in every kind
    // and way at its first call at least
    std::printf("fired %d\n", fired);
    EXPECT_GE(fired, 6 * 2 * 5 * 2);
}


// ---------------------------------------------------------------- a leaf's own holder, of either value (round 3)

namespace graph_r2 {
    using namespace sgcl;
    constexpr uint64_t Alive = 0xA11CEA11CEull;

    // The re-review of round 2 (its R2-1): the first value's leaf changes
    // the holder of the second value's leaf (a vector of leaves grown, an
    // optional reset) at the same place
    struct dmark;
    struct st_t {
        sgcl::vector<dmark>* grow = nullptr;
        std::optional<dmark>* reset = nullptr;
        int64_t at = 0;
        bool fired = false;
        int dead = 0;
    };
    inline st_t st;
    void fire(int64_t id);

    struct dmark {
        int64_t id = 0;
        uint64_t magic = Alive;
        dmark() = default;
        dmark(int64_t i) : id(i) {}
        dmark(const dmark&) = default;
        dmark(dmark&&) = default;
        dmark& operator=(const dmark&) = default;
        dmark& operator=(dmark&&) = default;
        ~dmark() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }
        encoding::json to_json() const {
            if (magic != Alive) {
                ++st.dead;
                return encoding::json(int64_t(-1));
            }
            const int64_t own = id;   // read first: the code below may destroy this object (DESIGN 1667)
            fire(id);
            return encoding::json(own);
        }
        static optional<dmark> from_json(const encoding::json& j) {
            return dmark(j.as_int(0));
        }
    };

    inline void fire(int64_t id) {
        if (id != st.at || (!st.grow && !st.reset)) {
            return;
        }
        st.fired = true;
        if (st.grow) {
            sgcl::vector<dmark>* v = st.grow;
            st.grow = nullptr;
            for (int k = 0; k < 4096; ++k) {
                v->push_back(dmark(1));
            }
        } else {
            std::optional<dmark>* o = st.reset;
            st.reset = nullptr;
            o->reset();
        }
        collector::force_collect(true);
        collector::force_collect(true);
    }

    struct ditem {
        int64_t id = 0;
        sgcl::vector<dmark> vs;
        int64_t tail = 0;
    };

    struct dbag {
        sgcl::vector<ditem> l;
    };

    inline mapper_view<dbag> dview(bool getter) {
        if (getter) {
            const mapper_view<ditem> item({
                {"id", &ditem::id},
                {"vs", &ditem::vs},
                {"tail", [](const ditem& i) { return i.tail; }},
            });
            return mapper_view<dbag>({{"l", &dbag::l, item}});
        }
        const mapper_view<ditem> item({
            {"id", &ditem::id},
            {"vs", &ditem::vs},
            {"tail", &ditem::tail},
        });
        return mapper_view<dbag>({{"l", &dbag::l, item}});
    }

    struct eitem {
        int64_t id = 0;
        std::optional<dmark> o;
        int64_t tail = 0;
    };

    struct ebag {
        sgcl::vector<eitem> l;
    };

    inline mapper_view<ebag> eview() {
        const mapper_view<eitem> item({
            {"id", &eitem::id},
            {"o", &eitem::o},
            {"tail", [](const eitem& i) { return i.tail; }},
        });
        return mapper_view<ebag>({{"l", &ebag::l, item}});
    }
}

// The reviewer's Rv1504R2.SecondValuesLeafVectorGrownByTheFirstsLeaf, made
// the tree's own: the first value's leaf (in a vector of leaves) grows the
// second value's vector of leaves at the same place, at the vector's first
// or second leaf. The walk throws before it reads the second leaf (on
// 96bd2ca70 deep_equal read one destroyed leaf and answered false,
// diff_fields read two and gave 4097 changes)
TEST(GraphHeld_Tests, SecondValuesLeafVectorGrownByTheFirstsLeaf) {
    using namespace graph_r2;
    for (int tool : {0, 1}) {
        for (bool getter : {false, true}) {
            for (int which : {0, 1}) {
                st_t r;
                bool threw = false;
                std::string out;
                off_frame([&] {
                    dbag a;
                    dbag b;
                    for (int64_t i = 0; i < 8; ++i) {
                        ditem e;
                        e.id = i;
                        e.vs.push_back(dmark(9000 + i));
                        e.vs.push_back(dmark(9500 + i));
                        e.vs.push_back(dmark(9700 + i));
                        e.tail = i;
                        a.l.push_back(e);
                        b.l.push_back(e);
                    }
                    st = st_t{};
                    st.grow = &b.l[5].vs;
                    st.at = (which == 0 ? 9000 : 9500) + 5;
                    try {
                        out = tool == 0 ? std::to_string(deep_equal(a, b, dview(getter))) : std::to_string(diff_fields(a, b, dview(getter)).size());
                    } catch (const std::logic_error& x) {
                        threw = true;
                        out = x.what();
                    }
                    r = st;
                    st = st_t{};
                });
                collector::force_collect(true);
                const std::string w = std::string(tool == 0 ? "deep_equal" : "diff_fields") + " getter " + std::to_string(getter) + " leaf " + std::to_string(which);
                EXPECT_TRUE(r.fired) << w;
                EXPECT_TRUE(threw) << w << ": " << out;
                EXPECT_EQ(r.dead, 0) << w << ": leaves read destroyed";
            }
        }
    }
}

// The reviewer's Rv1504R2.SecondValuesOptionalLeafResetByTheFirstsLeaf: the
// first value's leaf (in an optional) resets the second value's optional at
// the same place (on 96bd2ca70 deep_equal read one destroyed leaf and
// answered false, diff_fields read two)
TEST(GraphHeld_Tests, SecondValuesOptionalLeafResetByTheFirstsLeaf) {
    using namespace graph_r2;
    for (int tool : {0, 1}) {
        st_t r;
        bool threw = false;
        std::string out;
        off_frame([&] {
            ebag a;
            ebag b;
            for (int64_t i = 0; i < 8; ++i) {
                eitem e;
                e.id = i;
                e.o = dmark(9000 + i);
                e.tail = i;
                a.l.push_back(e);
                b.l.push_back(e);
            }
            st = st_t{};
            st.reset = &b.l[5].o;
            st.at = 9005;
            try {
                out = tool == 0 ? std::to_string(deep_equal(a, b, eview())) : std::to_string(diff_fields(a, b, eview()).size());
            } catch (const std::logic_error& x) {
                threw = true;
                out = x.what();
            }
            r = st;
            st = st_t{};
        });
        collector::force_collect(true);
        const char* w = tool == 0 ? "deep_equal" : "diff_fields";
        EXPECT_TRUE(r.fired) << w;
        EXPECT_TRUE(threw) << w << ": " << out;
        EXPECT_EQ(r.dead, 0) << w << ": leaves read destroyed";
    }
}

namespace graph_holder {
    using namespace sgcl;
    constexpr uint64_t Alive = 0xA11CEA11CEull;

    struct hbag;

    // Where the acting leaf lies in element 5 (a vector of leaves' first,
    // an optional's, a variant's alternative, a tuple's first, an optional
    // tuple's first, a map's value), and what its to_json changes: the open
    // outer vector (grown) or the leaf's own holder (the vector of leaves
    // grown, the optional reset, the variant given its other alternative,
    // the optional tuple reset), of its own value or of the other value
    enum class where : uint8_t { vector, optional, variant, tuple, otuple, map };
    enum class target : uint8_t { outer_own, outer_other, holder_own, holder_other };

    struct st_t {
        hbag* bag[2] = {nullptr, nullptr};
        int side = 0;   // the value whose leaf acts: 0, which the walk gets first or second
        int64_t id = 0;
        int fire_at = 1;
        where at = where::vector;
        target what = target::outer_own;
        int calls = 0;
        bool armed = false;
        bool fired = false;
        int dead = 0;   // a to_json or a getter given a destroyed object
    };
    inline st_t st;

    void fire(int side, int64_t id);

    struct hmark {
        int64_t id = 0;
        int side = 0;   // not in its JSON: which value it lies in
        uint64_t magic = Alive;

        hmark() = default;
        hmark(int64_t i, int s) : id(i), side(s) {}
        hmark(const hmark&) = default;
        hmark(hmark&&) = default;
        hmark& operator=(const hmark&) = default;
        hmark& operator=(hmark&&) = default;
        ~hmark() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }

        encoding::json to_json() const {
            if (magic != Alive) {
                ++st.dead;
                return encoding::json(int64_t(-1));
            }
            const int64_t own = id;   // read first: the code below may destroy this object (DESIGN 1667)
            fire(side, id);
            return encoding::json(own);
        }

        static optional<hmark> from_json(const encoding::json& j) {
            return hmark(j.as_int(0), 0);
        }

        friend bool operator==(const hmark& a, const hmark& b) noexcept {
            return a.id == b.id;
        }
    };

    struct hitem {
        int64_t id = 0;
        sgcl::vector<hmark> vs;
        sgcl::optional<hmark> o;
        sgcl::variant<hmark, int64_t> va;
        std::tuple<hmark, hmark> tp;
        sgcl::optional<std::tuple<hmark, hmark>> ot;
        sgcl::map<string, hmark> mp;
        int64_t tail = 0;
        uint64_t magic = Alive;

        hitem() = default;
        hitem(const hitem&) = default;
        hitem(hitem&&) = default;
        hitem& operator=(const hitem&) = default;
        hitem& operator=(hitem&&) = default;
        ~hitem() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }
    };

    struct hbag {
        sgcl::vector<hitem> l;
    };

    constexpr int64_t Base[] = {1000, 2000, 3000, 4000, 5000, 6000};

    inline void fire(int side, int64_t id) {
        if (!st.armed || side != st.side || id != st.id || ++st.calls != st.fire_at) {
            return;
        }
        st.armed = false;
        st.fired = true;
        const bool own = st.what == target::outer_own || st.what == target::holder_own;
        hbag* b = st.bag[own ? st.side : 1 - st.side];
        if (st.what == target::outer_own || st.what == target::outer_other) {
            const hitem extra;
            for (int k = 0; k < 4096; ++k) {
                b->l.push_back(extra);
            }
        } else {
            hitem& e = b->l[5];
            switch (st.at) {
                case where::vector:
                    for (int k = 0; k < 4096; ++k) {
                        e.vs.push_back(hmark(1, 9));
                    }
                    break;
                case where::optional:
                    e.o.reset();
                    break;
                case where::variant:
                    e.va = int64_t(7);
                    break;
                case where::otuple:
                    e.ot.reset();
                    break;
                default:
                    break;
            }
        }
        collector::force_collect(true);
        collector::force_collect(true);
    }

    inline mapper_view<hbag> view(bool getter) {
        auto tail = [](const hitem& i) {
            if (i.magic != Alive) {
                ++st.dead;
            }
            return i.tail;
        };
        if (getter) {
            const mapper_view<hitem> item({
                {"id", &hitem::id},
                {"vs", &hitem::vs},
                {"o", &hitem::o},
                {"va", &hitem::va},
                {"tp", &hitem::tp},
                {"ot", &hitem::ot},
                {"mp", &hitem::mp},
                {"tail", tail},
            });
            return mapper_view<hbag>({{"l", &hbag::l, item}});
        }
        const mapper_view<hitem> item({
            {"id", &hitem::id},
            {"vs", &hitem::vs},
            {"o", &hitem::o},
            {"va", &hitem::va},
            {"tp", &hitem::tp},
            {"ot", &hitem::ot},
            {"mp", &hitem::mp},
            {"tail", &hitem::tail},
        });
        return mapper_view<hbag>({{"l", &hbag::l, item}});
    }

    inline void fill(hbag& b, int side) {
        for (int64_t i = 0; i < 16; ++i) {
            hitem e;
            e.id = i;
            e.vs.push_back(hmark(1000 + i, side));
            e.vs.push_back(hmark(1500 + i, side));
            e.o = hmark(2000 + i, side);
            e.va = hmark(3000 + i, side);
            e.tp = std::tuple<hmark, hmark>{hmark(4000 + i, side), hmark(4500 + i, side)};
            e.ot = std::tuple<hmark, hmark>{hmark(5000 + i, side), hmark(5500 + i, side)};
            e.mp.insert({string("k"), hmark(6000 + i, side)});
            e.tail = 7000 + i;
            b.l.push_back(e);
        }
    }

    // The bag under D levels of records by value, each the one element of
    // its parent's vector: a walk of two values opens two values a level,
    // one of one value, so the depth puts the bag's elements and the
    // leaves' holders within the 16 open values a test reads from the root
    // (GraphOpen::Guarded) or past them, among the newest (DESIGN 1504)
    template<int D>
    struct nest;
    template<int D>
    using level = std::conditional_t<D == 0, hbag, nest<D>>;
    template<int D>
    struct nest {
        sgcl::vector<level<D - 1>> v;
    };

    template<int D>
    mapper_view<level<D>> nview(bool getter) {
        if constexpr (D == 0) {
            return view(getter);
        } else {
            return mapper_view<nest<D>>({{"v", &nest<D>::v, nview<D - 1>(getter)}});
        }
    }

    // the bag at the bottom, each level given its one element first
    template<int D>
    hbag& inner(level<D>& x) {
        if constexpr (D == 0) {
            return x;
        } else {
            x.v.emplace_back();
            return inner<D - 1>(x.v[0]);
        }
    }

    struct tool {
        const char* name;
        bool two;   // reads two values
    };

    // "(b)": the value whose leaf acts given second
    inline const tool tools[] = {
        {"deep_equal", true},
        {"deep_equal(b)", true},
        {"diff_fields", true},
        {"diff_fields(b)", true},
        {"deep_hash", false},
    };

    template<int D>
    void walk_at(size_t t, const level<D>& a, const level<D>& b, bool getter) {
        const mapper_view<level<D>> v = nview<D>(getter);
        switch (t) {
            case 0:
                (void)deep_equal(a, b, v);
                break;
            case 1:
                (void)deep_equal(b, a, v);
                break;
            case 2:
                (void)diff_fields(a, b, v);
                break;
            case 3:
                (void)diff_fields(b, a, v);
                break;
            default:
                (void)deep_hash(a, v);
                break;
        }
    }

    // The depths where the depth decides: the pair within the 16 open
    // values read from the root and past them, the walks of two values at 2,
    // 8 (16 open values above the bag's pair) and 9 (18), deep_hash at 2
    // and 17 (17 above the bag's element)
    inline bool deep(const tool& t, int nesting) {
        return t.two ? nesting == 2 || nesting == 8 || nesting == 9 : nesting == 2 || nesting == 17;
    }

    // The cases that exist. In a walk of two values every place and every
    // change; the tuple's and the map's holder is the record (no change of
    // its own: the outer vector moves it). deep_hash reads one value: its
    // two reads around the program's code are a tuple's parts (and the
    // record's fields after a leaf); a leaf's own vector, optional or
    // variant changed after its one read throws nothing there (nothing
    // reads it again), so its cases are the outer vector and the optional
    // tuple
    inline bool exists(const tool& t, where at, target what) {
        const bool holder = what == target::holder_own || what == target::holder_other;
        if (holder && (at == where::tuple || at == where::map)) {
            return false;
        }
        if (!t.two) {
            return what == target::outer_own || (at == where::otuple && what == target::holder_own);
        }
        return true;
    }

    struct run_t {
        st_t st;
        bool threw = false;
        std::string what;
    };

    template<int D>
    SGCL_NOINLINE run_t run(size_t t, bool getter, where at, target what, int fire_at) {
        run_t r;
        off_frame([&] {
            tracked_ptr<level<D>> a = make_tracked<level<D>>();
            tracked_ptr<level<D>> b = make_tracked<level<D>>();
            hbag& ia = inner<D>(*a);
            hbag& ib = inner<D>(*b);
            fill(ia, 0);
            fill(ib, 1);
            st = st_t{};
            st.bag[0] = &ia;
            st.bag[1] = &ib;
            st.side = 0;
            st.id = Base[int(at)] + 5;
            st.fire_at = fire_at;
            st.at = at;
            st.what = what;
            st.armed = true;
            try {
                walk_at<D>(t, *a, *b, getter);
            } catch (const std::logic_error& e) {
                r.threw = true;
                r.what = e.what();
            }
            st.armed = false;
            st.bag[0] = st.bag[1] = nullptr;
            r.st = st;
            st = st_t{};
        });
        return r;
    }

    inline run_t run_at(int nesting, size_t t, bool getter, where at, target what, int fire_at) {
        switch (nesting) {
            case 2:
                return run<2>(t, getter, at, what, fire_at);
            case 8:
                return run<8>(t, getter, at, what, fire_at);
            case 9:
                return run<9>(t, getter, at, what, fire_at);
            default:
                return run<17>(t, getter, at, what, fire_at);
        }
    }
}

// A leaf's own to_json moves what holds the leaf, or the open outer vector,
// of its own value or of the other value; deep_equal and diff_fields with
// the acting value first and second, deep_hash's parts; the getter off and
// on; at the leaf's first, second and third to_json; the bag nested where
// the depth decides, so that the pair and what holds it lie within the 16
// open values read from the root and past them. Every case throws
// std::logic_error naming the tool, and no to_json or getter is given a
// destroyed object: a leaf of a type's own JSON is opened as a value by
// value is, both of the pair (DESIGN 1504, 1514). On 96bd2ca70 the cases of
// a leaf's own vector, optional and variant in the walks of two values
// read destroyed leaves or did not throw (the report names them). The
// product's size is asserted: a case dropped later is seen
TEST(GraphHeld_Tests, ALeafsOwnHolderMovedByAnyLeafThrows) {
    using namespace graph_holder;
    const char* wheres[] = {"vector's first", "optional", "variant", "tuple's first", "optional tuple's first", "map's value"};
    const char* whats[] = {"outer own", "outer other", "holder own", "holder other"};
    int cases = 0;
    int fired = 0;
    for (size_t ti = 0; ti < std::size(tools); ++ti) {
        const tool& t = tools[ti];
        for (int nesting : {2, 8, 9, 17}) {
            if (!deep(t, nesting)) {
                continue;
            }
            for (bool getter : {false, true}) {
                for (where at : {where::vector, where::optional, where::variant, where::tuple, where::otuple, where::map}) {
                    for (target what : {target::outer_own, target::outer_other, target::holder_own, target::holder_other}) {
                        if (!exists(t, at, what)) {
                            continue;
                        }
                        bool any = false;
                        for (int fire_at : {1, 2, 3}) {
                            const run_t r = run_at(nesting, ti, getter, at, what, fire_at);
                            collector::force_collect(true);
                            if (!r.st.fired) {
                                continue;
                            }
                            any = true;
                            ++fired;
                            const std::string w = std::string(t.name) + " nesting " + std::to_string(nesting) + " getter " + std::to_string(getter) + " " +
                                                  wheres[int(at)] + " " + whats[int(what)] + " call " + std::to_string(fire_at);
                            EXPECT_TRUE(r.threw) << w;
                            if (r.threw) {
                                std::string name = t.name;
                                name = name.substr(0, name.find('('));
                                EXPECT_EQ(r.what, name + ": a container was changed by the program's code while it was walked") << w;
                            }
                            EXPECT_EQ(r.st.dead, 0) << w << ": calls given a destroyed object";
                        }
                        EXPECT_TRUE(any) << t.name << " nesting " << nesting << " " << wheres[int(at)] << " " << whats[int(what)] << ": never fired";
                        cases += any;
                    }
                }
            }
        }
    }
    // two walks of two values, each in both orders: 6 places, 4 changes, the
    // tuple's and the map's holder none (20), at 3 depths; deep_hash 7 at 2
    // depths; getter off and on
    std::printf("cases %d fired %d\n", cases, fired);
    EXPECT_EQ(cases, (4 * 20 * 3 + 7 * 2) * 2);
}

// The re-review's probe of round 3 (R3-1, R3-2), made the tree's: a vector of
// leaves of a type's own to_json under D levels of records by value, each the
// one element of its parent's vector; a's first leaf erases a's later leaves
// in place, or grows b's vector of leaves. deep_equal and diff_fields open two
// values a level, so at D 8 and 9 the pair of leaves lies past the 16 open
// values a test reads from the root (16 and 18 above it). The test reads the
// newest open values too, the pair among them: every case throws, no leaf is
// read destroyed. On 7663312b7, at D 8 and 9: the erase, deep_equal one leaf
// read destroyed and false, no throw (c71cafbea: 0 destroyed, false at the
// count); the growth, deep_equal one destroyed and false, diff_fields two and
// 4097 changes (c71cafbea the same)
namespace graph_depth {
    using namespace sgcl;
    constexpr uint64_t Alive = 0xA11CEA11CEull;

    struct dmark;

    struct dst_t {
        sgcl::vector<dmark>* shrink = nullptr;   // elements 1.. erased in place
        sgcl::vector<dmark>* grow = nullptr;     // grown by 4096 (its buffer moves)
        void (*cut)() = nullptr;                 // another change (run_gap)
        int64_t at = 0;
        bool fired = false;
        int dead = 0;   // a to_json given a destroyed leaf
    };
    inline dst_t ds;

    void dfire(int64_t id);

    struct dmark {
        int64_t id = 0;
        uint64_t magic = Alive;

        dmark() = default;
        dmark(int64_t i) : id(i) {}
        dmark(const dmark&) = default;
        dmark(dmark&&) = default;
        dmark& operator=(const dmark&) = default;
        dmark& operator=(dmark&&) = default;
        ~dmark() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }

        encoding::json to_json() const {
            if (magic != Alive) {
                ++ds.dead;
                return encoding::json(int64_t(-1));
            }
            const int64_t own = id;   // read first: the code below may destroy this object (DESIGN 1667)
            dfire(id);
            return encoding::json(own);
        }

        static optional<dmark> from_json(const encoding::json& j) {
            return dmark(j.as_int(0));
        }
    };

    inline void dfire(int64_t id) {
        if (id != ds.at || ds.fired) {
            return;
        }
        ds.fired = true;
        if (ds.shrink) {
            ds.shrink->erase(ds.shrink->begin() + 1, ds.shrink->end());
        } else if (ds.grow) {
            for (int k = 0; k < 4096; ++k) {
                ds.grow->push_back(dmark(1));
            }
            collector::force_collect(true);
        } else if (ds.cut) {
            ds.cut();
        }
    }

    template<int D>
    struct lv {
        sgcl::vector<lv<D - 1>> v;
        void describe(field_list& f) {
            f.add("v", v);
        }
    };
    template<>
    struct lv<0> {
        int64_t id = 0;
        sgcl::vector<dmark> vs;
        void describe(field_list& f) {
            f.add("id", id);
            f.add("vs", vs);
        }
    };

    template<int D>
    sgcl::vector<dmark>& leaves(lv<D>& x) {
        if constexpr (D == 0) {
            return x.vs;
        } else {
            return leaves(x.v[0]);
        }
    }

    template<int D>
    void fill(lv<D>& x) {
        if constexpr (D == 0) {
            x.id = 1;
            x.vs.push_back(dmark(4000));
            x.vs.push_back(dmark(4001));
            x.vs.push_back(dmark(4002));
        } else {
            x.v.push_back(lv<D - 1>{});
            fill(x.v[0]);
        }
    }

    struct out_t {
        dst_t st;
        bool threw = false;
        std::string out;
    };

    // how 0: a's leaf erases a's own later leaves; 1: a's leaf grows b's
    template<int D>
    SGCL_NOINLINE out_t run(int how, int tool) {
        out_t r;
        off_frame([&] {
            lv<D> a;
            lv<D> b;
            fill(a);
            fill(b);
            ds = dst_t{};
            ds.at = 4000;
            if (how == 0) {
                ds.shrink = &leaves(a);
            } else {
                ds.grow = &leaves(b);
            }
            try {
                r.out = tool == 0 ? std::to_string(deep_equal(a, b)) : std::to_string(diff_fields(a, b).size());
            } catch (const std::logic_error& x) {
                r.threw = true;
                r.out = x.what();
            }
            r.st = ds;
            ds = dst_t{};
        });
        collector::force_collect(true);
        return r;
    }

    template<int D>
    void run_depth() {
        for (int how : {0, 1}) {
            for (int tool : {0, 1}) {
                const out_t r = run<D>(how, tool);
                const char* w = tool == 0 ? "deep_equal" : "diff_fields";
                std::printf("depth %d (%d open values above the pair) %s %s: fired %d threw %d dead %d -> %s\n", D, 2 * D,
                            how == 0 ? "a's leaf erases a's own later leaves" : "a's leaf grows b's leaves", w, int(r.st.fired), int(r.threw), r.st.dead,
                            r.out.c_str());
                EXPECT_TRUE(r.st.fired) << w << " depth " << D << " how " << how;
                EXPECT_TRUE(r.threw) << w << " depth " << D << " how " << how << ": " << r.out;
                EXPECT_EQ(r.st.dead, 0) << w << " depth " << D << " how " << how << ": leaves read destroyed";
            }
        }
    }
}

TEST(GraphHeld_Tests, LeafPairPastSixteenOpenValues) {
    using namespace graph_depth;
    run_depth<2>();
    run_depth<7>();
    run_depth<8>();
    run_depth<9>();
}

namespace graph_depth {
    // The vector K levels below the root (K 0: the root's own)
    template<int K, int D>
    auto& vec_at(lv<D>& x) {
        if constexpr (K == 0) {
            return x.v;
        } else {
            return vec_at<K - 1>(x.v[0]);
        }
    }

    inline sgcl::vector<lv<3>>* gap_cut = nullptr;

    // D 12: the walk of two values opens the 12 vectors' pairs (24 open
    // values) and the leaves' pair (25, 26). While it compares the leaves a
    // test reads the 16 from the root (the pairs of the vectors 0 to 7) and
    // the newest 4 (the vector 11's pair and the leaves'): the pairs of the
    // vectors 8 to 10 lie between. a's first leaf erases the elements after
    // the open one of a's vector 8 (in place: the open element does not
    // move, its count goes 3 -> 1). Nothing deeper is read from a moved
    // place; the walk finds the change only as it closes back: the test
    // made to read again when a value it left unread is among the newest
    // (GraphOpen::_gap) throws at vector 8's pair. Without it the walk reads
    // vector 8's count again in its own step and answers (deep_equal false,
    // diff_fields two changes), no throw
    SGCL_NOINLINE inline out_t run_gap(int tool) {
        out_t r;
        off_frame([&] {
            lv<12> a;
            lv<12> b;
            fill(a);
            fill(b);
            for (lv<12>* x : {&a, &b}) {
                vec_at<8>(*x).push_back(lv<3>{});
                vec_at<8>(*x).push_back(lv<3>{});
            }
            ds = dst_t{};
            ds.at = 4000;
            gap_cut = &vec_at<8>(a);
            ds.cut = [] { gap_cut->erase(gap_cut->begin() + 1, gap_cut->end()); };
            try {
                r.out = tool == 0 ? std::to_string(deep_equal(a, b)) : std::to_string(diff_fields(a, b).size());
            } catch (const std::logic_error& x) {
                r.threw = true;
                r.out = x.what();
            }
            gap_cut = nullptr;
            r.st = ds;
            ds = dst_t{};
        });
        collector::force_collect(true);
        return r;
    }
}

// A value between the 16 a test reads from the root and the newest 4,
// changed by the program's code while the walk is deeper, is read again
// once the walk closes back to it: the change throws (run_gap)
TEST(GraphHeld_Tests, ValueBetweenTheRangesChangedWhileDeeperThrowsOnTheWayBack) {
    using namespace graph_depth;
    for (int tool : {0, 1}) {
        const out_t r = run_gap(tool);
        const char* w = tool == 0 ? "deep_equal" : "diff_fields";
        std::printf("%s: fired %d threw %d dead %d -> %s\n", w, int(r.st.fired), int(r.threw), r.st.dead, r.out.c_str());
        EXPECT_TRUE(r.st.fired) << w;
        EXPECT_TRUE(r.threw) << w << ": " << r.out;
        if (r.threw) {
            EXPECT_EQ(r.out, std::string(w) + ": a container was changed by the program's code while it was walked") << w;
        }
        EXPECT_EQ(r.st.dead, 0) << w << ": leaves read destroyed";
    }
}

namespace graph_side {
    using namespace sgcl;
    constexpr uint64_t Alive = 0xA11CEA11CEull;

    struct sbag;

    struct st_t {
        sbag* bag[2] = {nullptr, nullptr};
        int side = 0;
        int64_t id = 0;
        bool armed = false;
        bool fired = false;
        int dead = 0;
    };
    inline st_t st;

    struct sitem {
        int64_t id = 0;
        int64_t tail = 0;
        int side = 0;   // not in the view
        uint64_t magic = Alive;

        sitem() = default;
        sitem(const sitem&) = default;
        sitem(sitem&&) = default;
        sitem& operator=(const sitem&) = default;
        sitem& operator=(sitem&&) = default;
        ~sitem() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }
    };

    struct sbag {
        sgcl::vector<sitem> l;
    };

    inline void act(const sitem& i) {
        if (i.magic != Alive) {
            ++st.dead;
            return;
        }
        if (!st.armed || i.side != st.side || i.id != st.id) {
            return;
        }
        st.armed = false;
        st.fired = true;
        sitem extra;
        extra.side = 7;
        for (int k = 0; k < 4096; ++k) {
            st.bag[st.side]->l.push_back(extra);
        }
        collector::force_collect(true);
        collector::force_collect(true);
    }

    inline mapper_view<sbag> view() {
        const mapper_view<sitem> item({
            {"id", [](const sitem& i) {
                 const int64_t id = i.id;   // read first: act may destroy the element (DESIGN 1667)
                 act(i);
                 return id;
             }},
            {"tail", [](const sitem& i) {
                 if (i.magic != Alive) {
                     ++st.dead;
                 }
                 return i.tail;
             }},
        });
        return mapper_view<sbag>({{"l", &sbag::l, item}});
    }
}

// diff_fields writes an element of one value only (past the other's count)
// as its text: the element's getters are the program's code, and the text
// walk reads the element again after each. The element is open while its
// text is made: the first getter growing its vector throws before the
// second reads it (on 96bd2ca70 the second getter was given the destroyed
// element, in both orders)
TEST(GraphHeld_Tests, DiffFieldsOneSidedElementMovedByItsGetterThrows) {
    using namespace graph_side;
    for (bool longer_first : {false, true}) {
        st_t r;
        bool threw = false;
        std::string what;
        off_frame([&] {
            tracked_ptr<sbag> a = make_tracked<sbag>();   // 4 elements
            tracked_ptr<sbag> b = make_tracked<sbag>();   // 8: the last 4 of one value only
            for (int64_t i = 0; i < 8; ++i) {
                sitem e;
                e.id = i;
                e.tail = 100 + i;
                if (i < 4) {
                    e.side = 0;
                    a->l.push_back(e);
                }
                e.side = 1;
                b->l.push_back(e);
            }
            st = st_t{};
            st.bag[0] = &*a;
            st.bag[1] = &*b;
            st.side = 1;
            st.id = 5;
            st.armed = true;
            try {
                (void)(longer_first ? diff_fields(*b, *a, view()) : diff_fields(*a, *b, view()));
            } catch (const std::logic_error& e) {
                threw = true;
                what = e.what();
            }
            st.armed = false;
            r = st;
            st = st_t{};
        });
        collector::force_collect(true);
        const std::string w = longer_first ? "the one-sided element first" : "the one-sided element second";
        EXPECT_TRUE(r.fired) << w;
        EXPECT_TRUE(threw) << w;
        EXPECT_EQ(what, "diff_fields: a container was changed by the program's code while it was walked") << w;
        EXPECT_EQ(r.dead, 0) << w << ": getters given a destroyed element";
    }
}

namespace graph_count_key {
    using namespace sgcl;
    constexpr uint64_t Alive = 0xA11CEA11CEull;

    struct kbag;

    struct st_t {
        kbag* bag = nullptr;
        int32_t at = 0;
        bool armed = false;
        bool fired = false;
        int after = 0;   // keys' texts asked after the one that acted
        int dead = 0;    // ... of a destroyed key
    };
    inline st_t st;

    void fire(int32_t v);

    // A map key of its own text: the count pass asks it while it iterates
    struct kkey {
        int32_t v = 0;
        uint64_t magic = Alive;

        kkey() = default;
        explicit kkey(int32_t x) : v(x) {}
        kkey(const kkey&) = default;
        kkey(kkey&&) = default;
        kkey& operator=(const kkey&) = default;
        kkey& operator=(kkey&&) = default;
        ~kkey() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }

        sgcl::string to_text() const {
            if (st.fired) {
                ++st.after;
                if (magic != Alive) {
                    ++st.dead;
                }
            }
            fire(v);
            return sgcl::string("k" + std::to_string(v));
        }

        static sgcl::optional<kkey> from_text(const sgcl::string& s) {
            return kkey(std::stoi(std::string(s.as_string_view().substr(1))));
        }

        bool operator<(const kkey& o) const noexcept {
            return v < o.v;
        }
    };

    struct kobj {
        int64_t x = 0;

        void describe(field_list& f) {
            f.add("x", x);
        }
    };

    struct kitem {
        int64_t id = 0;
        sgcl::sorted_map<kkey, tracked_ptr<kobj>> m;
        int64_t tail = 0;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("m", m);
            f.add("tail", tail);
        }
    };

    struct kbag {
        sgcl::vector<kitem> l;

        void describe(field_list& f) {
            f.add("l", l);
        }
    };

    inline void fire(int32_t v) {
        if (!st.armed || v != st.at) {
            return;
        }
        st.armed = false;
        st.fired = true;
        const kitem extra;
        for (int k = 0; k < 4096; ++k) {
            st.bag->l.push_back(extra);
        }
        collector::force_collect(true);
        collector::force_collect(true);
    }
}

// The count pass before debug_string's and cbor::encode's walks, past the
// thread's stack (the tests' hook) and by calls: a map key's text is the
// program's code; element 5's first key grows the vector the open element
// lies in. The pass throws before it reads the entry's value or asks
// another key (on 96bd2ca70, past the stack, it read the value with no
// check and went on through the moved map's later keys)
TEST(GraphHeld_Tests, CountPassKeyTextMovingTheOpenElementThrows) {
    using namespace graph_count_key;
    using Walk = void (*)(const kbag&);
    const std::pair<const char*, Walk> tools[] = {
        {"debug_string", [](const kbag& b) { (void)debug_string(b); }},
        {"cbor::encode", [](const kbag& b) { (void)cbor::encode(b); }},
    };
    for (const auto& [name, walk] : tools) {
        for (bool hook : {true, false}) {
            st_t r;
            bool threw = false;
            std::string what;
            off_frame([&] {
                tracked_ptr<kbag> b = make_tracked<kbag>();
                for (int64_t i = 0; i < 8; ++i) {
                    kitem e;
                    e.id = i;
                    for (int32_t k = 0; k < 4; ++k) {
                        e.m.insert({kkey(int32_t(100 * i + k)), make_tracked<kobj>()});
                    }
                    e.tail = i;
                    b->l.push_back(e);
                }
                st = st_t{};
                st.bag = &*b;
                st.at = 500;
                st.armed = true;
                sgcl::encoding::detail::graph_walks_by_places = hook;
                try {
                    walk(*b);
                } catch (const std::logic_error& e) {
                    threw = true;
                    what = e.what();
                }
                sgcl::encoding::detail::graph_walks_by_places = false;
                st.armed = false;
                st.bag = nullptr;
                r = st;
                st = st_t{};
            });
            collector::force_collect(true);
            const std::string w = std::string(name) + " hook " + std::to_string(hook);
            EXPECT_TRUE(r.fired) << w;
            EXPECT_TRUE(threw) << w;
            EXPECT_EQ(what, std::string(name) + ": a container was changed by the program's code while it was walked") << w;
            EXPECT_EQ(r.after, 0) << w << ": keys asked after the open element moved";
            EXPECT_EQ(r.dead, 0) << w << ": destroyed keys asked";
        }
    }
}

// The re-review's probes of round 4 (R4-1, R4-2), made the tree's (round 5).
// R4-1: a walk of one value 24 levels deep (deep_hash, debug_string), of two
// values 20 deep (diff_fields, deep_equal); the vector at level 18 (13 in the
// walks of two values: its pair between the 16 a test reads from the root
// and the newest) holds three elements, the rest one; the leaf 100's to_json
// erases the elements after the open one of that vector (in place: nothing
// below it moves, its count 3 -> 1). After the leaves, the record at the
// bottom points to an object of a vector of vectors (no code of the program
// inside): the walk enters it, opens and closes values there and comes back.
// The test must read the level it left unread when the walk closes back to
// it, the object between or not. On 507e010c6 the object made the walk drop
// what it had left unread: deep_hash and debug_string at depth 24 level 18
// and diff_fields at depth 20 level 13 threw nothing and answered over the
// shrunk vector (debug_string 201 characters, diff_fields 2 changes); without
// the object, and at level 2, every one threw
namespace graph_r5 {
    using namespace sgcl;
    constexpr uint64_t Alive = 0xA11CEA11CEull;

    struct st_t {
        void (*act)(void*) = nullptr;
        void* target = nullptr;
        int64_t at = 0;   // the leaf that acts
        bool fired = false;
        int dead = 0;     // a to_json given a destroyed leaf
    };
    inline st_t hs;

    inline void hfire(int64_t id) {
        if (hs.fired || !hs.act || id != hs.at) {
            return;
        }
        hs.fired = true;
        hs.act(hs.target);
    }

    struct hmark {
        int64_t id = 0;
        uint64_t magic = Alive;
        hmark() = default;
        hmark(int64_t i) : id(i) {}
        hmark(const hmark&) = default;
        hmark(hmark&&) = default;
        hmark& operator=(const hmark&) = default;
        hmark& operator=(hmark&&) = default;
        ~hmark() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }
        encoding::json to_json() const {
            if (magic != Alive) {
                ++hs.dead;
                return encoding::json(int64_t(-1));
            }
            const int64_t own = id;   // read first: the code below may destroy this object (DESIGN 1667)
            hfire(id);
            return encoding::json(own);
        }
        static optional<hmark> from_json(const encoding::json& j) {
            return hmark(j.as_int(0));
        }
        friend bool operator==(const hmark& a, const hmark& b) noexcept {
            return a.id == b.id;
        }
    };

    using inner_t = sgcl::vector<sgcl::vector<int64_t>>;

    template<int D>
    struct gp {
        sgcl::vector<gp<D - 1>> v;
        void describe(field_list& f) {
            f.add("v", v);
        }
    };
    inline int64_t next_id = 0;
    template<>
    struct gp<0> {
        int64_t id = 0;
        sgcl::vector<hmark> vs;
        tracked_ptr<inner_t> p;
        void describe(field_list& f) {
            f.add("id", id);
            f.add("vs", vs);
            f.add("p", p);
        }
    };

    template<int D>
    void pfill(gp<D>& x, int level, int target, bool mark, bool with_object) {
        const int k = level == target ? 3 : 1;
        for (int i = 0; i < k; ++i) {
            x.v.push_back(gp<D - 1>{});
            pfill(x.v.back(), level + 1, target, mark, with_object);
        }
        if (mark && level == target) {
            hs.target = &x.v;
            hs.act = [](void* q) {
                auto& v = *static_cast<sgcl::vector<gp<D - 1>>*>(q);
                v.erase(v.begin() + 1, v.end());
            };
        }
    }
    inline void pfill(gp<0>& x, int, int, bool, bool with_object) {
        x.id = ++next_id;
        x.vs.push_back(hmark(100 * x.id));
        x.vs.push_back(hmark(100 * x.id + 1));
        if (with_object) {
            x.p = make_tracked<inner_t>();
            sgcl::vector<int64_t> one;
            one.push_back(5);
            x.p->push_back(one);
        }
    }

    struct out_t {
        st_t st;
        bool threw = false;
        std::string out;
    };

    // tool 0 deep_hash, 1 debug_string, 2 deep_equal, 3 diff_fields
    template<int D>
    SGCL_NOINLINE out_t run_object(int tool, int target, bool with_object) {
        out_t r;
        off_frame([&] {
            gp<D> a;
            gp<D> b;
            hs = st_t{};
            next_id = 0;
            pfill(a, 0, target, true, with_object);
            next_id = 0;
            pfill(b, 0, target, false, with_object);
            hs.at = 100;
            try {
                switch (tool) {
                    case 0:
                        r.out = std::to_string(deep_hash(a));
                        break;
                    case 1:
                        r.out = std::to_string(debug_string(a).size());
                        break;
                    case 2:
                        r.out = std::to_string(deep_equal(a, b));
                        break;
                    default:
                        r.out = std::to_string(diff_fields(a, b).size());
                        break;
                }
            } catch (const std::logic_error& x) {
                r.threw = true;
                r.out = x.what();
            }
            r.st = hs;
            hs = st_t{};
        });
        collector::force_collect(true);
        return r;
    }

    template<int D>
    void check_object(int tool, int target, bool with_object) {
        static const char* const names[] = {"deep_hash", "debug_string", "deep_equal", "diff_fields"};
        const out_t r = run_object<D>(tool, target, with_object);
        const std::string w = std::string(names[tool]) + " depth " + std::to_string(D) + " level " + std::to_string(target) +
                              (with_object ? " an object after the leaves" : " no object");
        std::printf("%s: fired %d threw %d dead %d -> %.60s\n", w.c_str(), int(r.st.fired), int(r.threw), r.st.dead, r.out.c_str());
        EXPECT_TRUE(r.st.fired) << w;
        EXPECT_TRUE(r.threw) << w << ": " << r.out;
        if (r.threw) {
            EXPECT_EQ(r.out, std::string(names[tool]) + ": a container was changed by the program's code while it was walked") << w;
        }
        EXPECT_EQ(r.st.dead, 0) << w << ": leaves read destroyed";
    }
}

TEST(GraphHeld_Tests, GapKeptAcrossAnObjectAfterTheCode) {
    using namespace graph_r5;
    for (bool with_object : {false, true}) {
        for (int tool : {0, 1}) {
            check_object<24>(tool, 18, with_object);
            check_object<24>(tool, 2, with_object);
        }
        for (int tool : {2, 3}) {
            check_object<20>(tool, 13, with_object);
            check_object<20>(tool, 2, with_object);
        }
    }
}

// R4-2: a pair of leaves each in an optional of a variant in a vector, under
// D levels of records by value: the holders of a leaf are three open values a
// value, six a pair, so past depth 8 the newest 4 are the two wrappers' pairs
// and the vectors' element pair lies between the 16 a test reads from the
// root and the newest. a's leaf 7000 grows b's vector of wrapped leaves (its
// buffer moves). The test reads from the newest down to the nearest element
// pair: both tools throw, no leaf is read destroyed. On 507e010c6 at depth 8
// and 12 deep_equal read 1 destroyed leaf and diff_fields 2 before they threw
// on the way back; at depth 2 both threw with none
namespace graph_r5 {
    using wrapped = sgcl::optional<sgcl::variant<hmark, int64_t>>;

    template<int D>
    struct wv {
        sgcl::vector<wv<D - 1>> v;
        void describe(field_list& f) {
            f.add("v", v);
        }
    };
    template<>
    struct wv<0> {
        int64_t id = 0;
        sgcl::vector<wrapped> vs;
        void describe(field_list& f) {
            f.add("id", id);
            f.add("vs", vs);
        }
    };

    template<int D>
    void wfill(wv<D>& x) {
        if constexpr (D == 0) {
            x.id = 1;
            for (int64_t k = 0; k < 3; ++k) {
                x.vs.push_back(wrapped(sgcl::variant<hmark, int64_t>(hmark(7000 + k))));
            }
        } else {
            x.v.push_back(wv<D - 1>{});
            wfill(x.v.back());
        }
    }

    template<int D>
    sgcl::vector<wrapped>& wleaves(wv<D>& x) {
        if constexpr (D == 0) {
            return x.vs;
        } else {
            return wleaves(x.v[0]);
        }
    }

    inline void grow_wrapped(void* p) {
        auto& v = *static_cast<sgcl::vector<wrapped>*>(p);
        for (int k = 0; k < 4096; ++k) {
            v.push_back(wrapped(sgcl::variant<hmark, int64_t>(hmark(1))));
        }
    }

    template<int D>
    void run_wrapped() {
        for (int tool : {0, 1}) {
            out_t r;
            off_frame([&] {
                wv<D> a;
                wv<D> b;
                wfill(a);
                wfill(b);
                hs = st_t{};
                hs.act = &grow_wrapped;
                hs.target = &wleaves(b);
                hs.at = 7000;
                try {
                    r.out = tool == 0 ? std::to_string(deep_equal(a, b)) : std::to_string(diff_fields(a, b).size());
                } catch (const std::logic_error& x) {
                    r.threw = true;
                    r.out = x.what();
                }
                r.st = hs;
                hs = st_t{};
            });
            collector::force_collect(true);
            const char* w = tool == 0 ? "deep_equal" : "diff_fields";
            std::printf("wrapped depth %d: %s a's leaf grows b's vector of optional<variant<leaf>>: fired %d threw %d dead %d -> %.60s\n", D, w,
                        int(r.st.fired), int(r.threw), r.st.dead, r.out.c_str());
            EXPECT_TRUE(r.st.fired) << w << " depth " << D;
            EXPECT_TRUE(r.threw) << w << " depth " << D << ": " << r.out;
            EXPECT_EQ(r.st.dead, 0) << w << " depth " << D << ": leaves read destroyed";
        }
    }
}

TEST(GraphHeld_Tests, WrappedLeafPairPastTheNewestFour) {
    using namespace graph_r5;
    run_wrapped<2>();
    run_wrapped<8>();
    run_wrapped<12>();
}

// Round 5, found by the generator of walks (graph_generated.h): a map key of a
// type's own text and JSON (the kind of a type's own JSON; core reads its
// to_text for the key's text), in a sorted_map of a record held by value in a
// vector. The key's to_text empties that vector: the record, its map and the
// map's nodes are destroyed while the map's entries are walked. The walks in
// the keys' order (debug_string, validate, diff_fields, deep_equal's second
// value) took the entries from core's sorted iteration, which reads every
// key's text before it hands the first entry, so the iteration went on over
// the destroyed map: on 507e010c6 each of them ended the process (SIGSEGV;
// the generator's case 409 of seed 1504 in its round-5 form, debug_string).
// The tools now take such keys' texts entry by entry, a test after each: each
// throws its std::logic_error, nothing destroyed is read
namespace graph_r5 {
    struct kk {
        int64_t id = 0;
        uint64_t magic = Alive;
        kk() = default;
        kk(int64_t i) : id(i) {}
        kk(const kk&) = default;
        kk(kk&&) = default;
        kk& operator=(const kk&) = default;
        kk& operator=(kk&&) = default;
        ~kk() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }
        sgcl::string to_text() const {
            if (magic != Alive) {
                ++hs.dead;
                return sgcl::string("dead");
            }
            const int64_t own = id;   // read first: the code below may destroy this object (DESIGN 1667)
            hfire(id);
            return sgcl::string("k" + std::to_string(own));
        }
        static optional<kk> from_text(const sgcl::string& s) {
            return kk(std::stoll(std::string(s.as_string_view().substr(1))));
        }
        encoding::json to_json() const {
            return encoding::json(id);
        }
        static optional<kk> from_json(const encoding::json& j) {
            return kk(j.as_int(0));
        }
        bool operator<(const kk& o) const noexcept {
            return id < o.id;
        }
        friend bool operator==(const kk& a, const kk& b) noexcept {
            return a.id == b.id;
        }
    };

    struct keyed {
        sgcl::sorted_map<kk, int64_t> named;
        void describe(field_list& f) {
            f.add("named", named);
        }
    };

    struct keyed_top {
        sgcl::vector<keyed> v;
        void describe(field_list& f) {
            f.add("v", v);
        }
    };

    inline void kfill(keyed_top& t) {
        t.v.push_back(keyed{});
        for (int64_t k = 1; k <= 3; ++k) {
            t.v.back().named.try_emplace(kk(k), k * 10);
        }
    }

    inline void empty_keyed(void* p) {
        static_cast<sgcl::vector<keyed>*>(p)->clear();
    }
}

namespace graph_r5 {
    inline void keys_own_text_empty_their_holder() {
        static const char* const names[] = {"debug_string", "validate", "diff_fields", "deep_equal"};
        for (int tool = 0; tool < 4; ++tool) {
            // the key that acts: the first (its text read first), the last; a's
            // own (the walks of two values: b's too, deep_equal reads b's keys
            // in their order first)
            for (int64_t at : {int64_t(1), int64_t(3)}) {
                for (bool acts_on_b : {false, true}) {
                    if (acts_on_b && tool < 2) {
                        continue;
                    }
                    out_t r;
                    off_frame([&] {
                        keyed_top a;
                        keyed_top b;
                        kfill(a);
                        kfill(b);
                        hs = st_t{};
                        hs.act = &empty_keyed;
                        hs.target = acts_on_b ? &b.v : &a.v;
                        hs.at = at;
                        try {
                            switch (tool) {
                                case 0:
                                    r.out = std::string(debug_string(a).as_string_view());
                                    break;
                                case 1:
                                    r.out = std::to_string(validate(a).size());
                                    break;
                                case 2:
                                    r.out = std::to_string(diff_fields(a, b).size());
                                    break;
                                default:
                                    r.out = std::to_string(deep_equal(a, b));
                                    break;
                            }
                        } catch (const std::logic_error& x) {
                            r.threw = true;
                            r.out = x.what();
                        }
                        r.st = hs;
                        hs = st_t{};
                    });
                    collector::force_collect(true);
                    const std::string w = std::string(names[tool]) + " key " + std::to_string(at) + (acts_on_b ? " empties b's vector" : " empties a's vector");
                    std::printf("%s: fired %d threw %d dead %d -> %.60s\n", w.c_str(), int(r.st.fired), int(r.threw), r.st.dead, r.out.c_str());
                    if (!r.st.fired) {
                        continue;   // this tool reads no key's text of that value (deep_equal finds a's keys among b's by text)
                    }
                    EXPECT_TRUE(r.threw) << w << ": " << r.out;
                    if (r.threw) {
                        EXPECT_EQ(r.out, std::string(names[tool]) + ": a container was changed by the program's code while it was walked") << w;
                    }
                    EXPECT_EQ(r.st.dead, 0) << w << ": keys read destroyed";
                }
            }
        }
    }
}

// In a child process: on 507e010c6 the walk ended the process (SIGSEGV in
// core's sorted iteration), which is then a failure of this test alone
TEST(GraphHeld_Tests, SortedMapKeysOwnTextEmptiesItsHolder) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(([] {
                    graph_r5::keys_own_text_empty_their_holder();
                    std::fflush(stdout);
                    std::_Exit(::testing::Test::HasFailure() ? 1 : 0);
                }()),
                ::testing::ExitedWithCode(0), "");
}

// The walk in the keys' order of a map whose keys are the program's own text
// is core's (graph_for_each_entry: ValueOps::for_each_entry_checked, the
// open values' test after each key's text and each entry; DESIGN 1562), and
// a node map (this sorted_map) takes the held form: every node held (a word
// of a library vector, not counted here) and, in the call's own plain memory
// reserved at the map's count and freed before the call returns, 36 bytes an
// entry: the entry's place in its node (8; its key read for the text, its
// value given), its position in the order (4) and its key's text (a
// std::string holding a short text inside itself, 24). The graph tools' own
// list before it took 40 (a std::string and an index, 32, and the value's
// place, 8). Here under debug_string, whose own text grows a few bytes an
// entry (its string doubling): measured 73.7 B of peak and 86.0 B allocated
// an entry (Release, n = 4000 and 16000; 77.8 B and 90.1 B with the graph
// tools' list on 4445ffdc4, 69.6 B and 81.9 B before the hold, on
// 276ddcda6); the bounds lie some 15 % above
namespace graph_r5 {
    inline keyed_top keyed_of(size_t n) {
        keyed_top t;
        t.v.push_back(keyed{});
        for (size_t i = 0; i < n; ++i) {
            t.v.back().named.try_emplace(kk(int64_t(i) + 1), int64_t(i));
        }
        return t;
    }
}

TEST(GraphHeld_Tests, SortedKeysOwnTextListIsOneEntryAKey) {
    using namespace graph_r5;
    auto f = [](const keyed_top& t) { return debug_string(t).size(); };
    const memory_linearity::Result r =
        memory_linearity::measure(keyed_of, f, memory_linearity::Options{.n = 4000, .peak_per_unit = 85, .allocated_per_unit = 99, .which = memory_linearity::memory::unmanaged});
    if (r.skipped) {
        GTEST_SKIP() << r.reason;
    }
    std::printf("the keys' list under debug_string: %s\n", r.describe().c_str());
    EXPECT_TRUE(r.ok) << r.describe();
}

// deep_hash walks the same map in its own order (graph_entries_own: core's
// for_each_entry_checked, EntryOrder::unsorted), and a node map past the 16
// entries of the frame takes _own_held_big (DESIGN 1562): each node's word
// in a library vector (managed, not counted here) and, in the call's plain
// memory reserved at the map's count and freed before it returns, the
// entry's place in its node, 8 bytes an entry. Beside it deep_hash numbers
// the entries of one key text, which the keys' own texts may be, from the
// 17th on (GraphKeyTexts, DESIGN 1656): for each 32 bytes in a buffer that
// doubles, its text's 4 characters in another and 8 to 16 bytes of a table.
// Measured 61.4 B of peak and 65.5 B allocated an entry (Release and Debug,
// n = 4000 and 16000); the bounds lie under 5 above
TEST(GraphHeld_Tests, OwnOrderPlacesUnderDeepHash) {
    using namespace graph_r5;
    auto f = [](const keyed_top& t) { return deep_hash(t); };
    const memory_linearity::Result r =
        memory_linearity::measure(keyed_of, f, memory_linearity::Options{.n = 4000, .peak_per_unit = 66, .allocated_per_unit = 70, .which = memory_linearity::memory::unmanaged});
    if (r.skipped) {
        GTEST_SKIP() << r.reason;
    }
    std::printf("the own order's places under deep_hash: %s\n", r.describe().c_str());
    EXPECT_TRUE(r.ok) << r.describe();
}

// Round 5, found by the generator (seed 1504, case 741, on the first build of
// the round's fix and on 507e010c6; GraphGenerated_Tests.TupleObjectInDiffFields
// runs that case): diff_fields compares a tuple whole by a nested deep_equal,
// which compares the objects it meets after the value, diff_fields' own open
// values still open; with no barrier over them a test inside such an object
// read the 16 from diff_fields' root, not the 16 nearest the object the pages
// promise. Here 18 levels of vectors (36 open values of the pair) above a
// record holding a tuple of an integer and a pointer, the object 6 levels of
// vectors deep, leaves at its bottom; a's first leaf erases the elements of
// b's vector at the object's first level: that vector lies within the
// object's own 16, which a barrier over each pair of such objects now makes
// the test read, so it throws. (On 507e010c6 this shape threw too: the test
// read the newest values, inside the destroyed elements, and their vectors
// read as changed; the generator's case, whose destroyed values hold variants
// and fixed arrays, ended the process there)
namespace graph_r5 {
    template<int D>
    struct ob {
        sgcl::vector<ob<D - 1>> v;
        void describe(field_list& f) {
            f.add("v", v);
        }
    };
    template<>
    struct ob<0> {
        sgcl::vector<hmark> vs;
        void describe(field_list& f) {
            f.add("vs", vs);
        }
    };

    template<int D>
    struct tp {
        sgcl::vector<tp<D - 1>> v;
        void describe(field_list& f) {
            f.add("v", v);
        }
    };
    template<>
    struct tp<0> {
        std::tuple<int64_t, tracked_ptr<ob<6>>> t;
        void describe(field_list& f) {
            f.add("t", t);
        }
    };

    template<int D>
    void ofill(ob<D>& x) {
        if constexpr (D == 0) {
            x.vs.push_back(hmark(100));
            x.vs.push_back(hmark(101));
        } else {
            for (int k = 0; k < 2; ++k) {
                x.v.push_back(ob<D - 1>{});
                ofill(x.v.back());
            }
        }
    }

    template<int D>
    void tfill(tp<D>& x) {
        if constexpr (D == 0) {
            std::get<1>(x.t) = make_tracked<ob<6>>();
            ofill(*std::get<1>(x.t));
        } else {
            x.v.push_back(tp<D - 1>{});
            tfill(x.v.back());
        }
    }

    template<int D>
    ob<6>& object_of(tp<D>& x) {
        if constexpr (D == 0) {
            return *std::get<1>(x.t);
        } else {
            return object_of(x.v[0]);
        }
    }

    inline void erase_from_open(void* p) {
        auto& v = *static_cast<sgcl::vector<ob<5>>*>(p);
        v.erase(v.begin(), v.end());
    }
}

TEST(GraphHeld_Tests, ObjectOfAWholeTupleInDiffFieldsKeepsItsSixteen) {
    using namespace graph_r5;
    out_t r;
    off_frame([&] {
        tp<18> a;
        tp<18> b;
        tfill(a);
        tfill(b);
        hs = st_t{};
        hs.act = &erase_from_open;
        hs.target = &object_of(b).v;
        hs.at = 100;
        try {
            r.out = std::to_string(diff_fields(a, b).size());
        } catch (const std::logic_error& x) {
            r.threw = true;
            r.out = x.what();
        }
        r.st = hs;
        hs = st_t{};
    });
    collector::force_collect(true);
    std::printf("a tuple's object 18 levels down: fired %d threw %d dead %d -> %.60s\n", int(r.st.fired), int(r.threw), r.st.dead, r.out.c_str());
    EXPECT_TRUE(r.st.fired);
    EXPECT_TRUE(r.threw) << r.out;
    if (r.threw) {
        EXPECT_EQ(r.out, "diff_fields: a container was changed by the program's code while it was walked");
    }
    EXPECT_EQ(r.st.dead, 0);
}

namespace graph_count_check {
    using namespace sgcl;
    constexpr uint64_t Alive = 0xA11CEA11CEull;

    // The state of one run, plain data of the test's own
    struct st_t {
        void* bag = nullptr;
        int64_t target = -1;   // the record whose container's count grows the vector
        bool armed = false;
        bool fired = false;
        int dead = 0;          // a describe() given a destroyed record
    };
    inline st_t st;

    void fire();

    // A container of the program's own: its size() is the program's code,
    // and the record's length constraint calls it (validate's check). A
    // sequence filled in place, or a set
    template<bool Set>
    struct ccont {
        using value_type = int64_t;
        sgcl::vector<int64_t> items;
        int64_t owner = -1;

        size_t size() const {
            const size_t n = items.size();
            if (st.armed && owner == st.target) {
                fire();
            }
            return n;
        }
        const int64_t* begin() const {
            return items.data();
        }
        const int64_t* end() const {
            return items.data() + items.size();
        }
        void clear() {
            items.clear();
        }
        void push_back(int64_t&& e)
        requires (!Set)
        {
            items.push_back(e);
        }
        void insert(int64_t&& e)
        requires Set
        {
            items.push_back(e);
        }
    };

    template<bool Set>
    struct cset_key {};
    template<>
    struct cset_key<true> {
        using key_type = int64_t;
    };

    template<bool Set>
    struct cc : ccont<Set>, cset_key<Set> {};

    // A record by value after the checked field, described object by
    // object: its describe() counts a destroyed one
    struct ctail {
        int64_t v = 0;
        uint64_t magic = Alive;

        ctail() = default;
        ctail(const ctail&) = default;
        ctail& operator=(const ctail&) = default;
        virtual ~ctail() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }

        void describe(field_list& f) {
            if (magic != Alive) {
                ++st.dead;
            }
            f.add("v", v);
        }
    };

    template<bool Set>
    struct crec {
        int64_t id = 0;
        cc<Set> items;
        ctail tail;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("items", items).length(1, 64);
            f.add("tail", tail);
        }
    };

    template<bool Set>
    struct cbag {
        sgcl::vector<crec<Set>> l;

        void describe(field_list& f) {
            f.add("l", l);
        }
    };

    // what grows the bag's vector, of the run's kind
    inline void (*grow_now)(void*) = nullptr;

    inline void fire() {
        st.armed = false;
        st.fired = true;
        grow_now(st.bag);
    }

    struct run_t {
        st_t st;
        bool threw = false;
        std::string what;
        size_t errors = 0;
    };

    // the vector grown: its buffer moved, the old records destroyed
    template<bool Set>
    void grow_bag(void* p) {
        auto& b = *static_cast<cbag<Set>*>(p);
        for (int k = 0; k < 4096; ++k) {
            b.l.push_back(crec<Set>{});
        }
        collector::force_collect(true);
        collector::force_collect(true);
    }

    template<bool Set>
    SGCL_NOINLINE run_t run(bool hook, int64_t target) {
        run_t r;
        off_frame([&] {
            tracked_ptr<cbag<Set>> b = make_tracked<cbag<Set>>();
            for (int64_t i = 0; i < 8; ++i) {
                crec<Set> e;
                e.id = i;
                e.items.owner = i;
                e.items.items.push_back(i);
                e.tail.v = 200 + i;
                b->l.push_back(e);
            }
            st = st_t{};
            st.bag = &*b;
            st.target = target;
            grow_now = &grow_bag<Set>;
            st.armed = true;
            sgcl::encoding::detail::graph_walks_by_places = hook;
            try {
                r.errors = validate(*b).size();
            } catch (const std::logic_error& e) {
                r.threw = true;
                r.what = e.what();
            }
            sgcl::encoding::detail::graph_walks_by_places = false;
            st.armed = false;
            st.bag = nullptr;
            r.st = st;
            st = st_t{};
            grow_now = nullptr;
        });
        return r;
    }
}

// validate checks a field's length over a program's own sequence or set by
// its size(), the program's code, which here grows the vector holding the
// record by value (package 1543): the walk throws std::logic_error and the
// next member is never read from the destroyed record. By calls and by kept
// places, at the first record and the last
TEST(GraphHeld_Tests, ValidatesCountOfAProgramsContainerThatMovesTheRecordThrows) {
    using namespace graph_count_check;
    auto check = [](const char* kind, bool hook, int64_t target, const run_t& r) {
        const std::string where = std::string(kind) + " hook " + std::to_string(hook) + " record " + std::to_string(target);
        std::printf("validate's count: %s fired %d threw %d dead %d errors %zu %.80s\n", where.c_str(), int(r.st.fired), int(r.threw), r.st.dead, r.errors, r.what.c_str());
        EXPECT_TRUE(r.st.fired) << where;
        EXPECT_TRUE(r.threw) << where;
        EXPECT_EQ(r.what, "validate: a container was changed by the program's code while it was walked") << where;
        EXPECT_EQ(r.st.dead, 0) << where;
    };
    for (bool hook : {false, true}) {
        for (int64_t target : {int64_t(0), int64_t(7)}) {
            check("sequence", hook, target, run<false>(hook, target));
            collector::force_collect(true);
            check("set", hook, target, run<true>(hook, target));
            collector::force_collect(true);
        }
    }
}
