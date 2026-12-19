//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What clone keeps of the source while the program's code runs (package
// 1508): no place of a container's element. A vector's and a deque's
// elements are found by their index, the count read again, the element open
// while it is copied, so that the program's code that moves or erases it,
// grows its container, resets the optional or switches the variant it lies
// in throws std::logic_error (DESIGN 1514); a list's, a set's and a map's
// elements are copied by core's checked walk, their nodes held for the walk
// (package 1560), an element erased ahead passed over, one added not given
// (a set and a map: the copy holds what the walk gave; a list, whose copy
// holds as many elements as the source had when its copy began, throws
// std::logic_error for an erase; a hashed container's count above what the
// walk gave throws too). The program's code: an entry's getter, a value
// form, a type's own text, a describe object by object.
#include <tests/encoding/common.h>
#include <tests/common/small_stack.h>
#include <tests/encoding/graph_clone.h>
#include <sgcl/concurrent/sorted_set.h>
#include <sgcl/core/deque.h>
#include <sgcl/core/forward_list.h>
#include <sgcl/core/list.h>
#include <sgcl/core/map.h>
#include <sgcl/core/set.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/sorted_set.h>
#include <sgcl/core/thread.h>
#include <sgcl/core/variant.h>
#include <sgcl/core/vector.h>
#include <sgcl/immutable/list.h>
#include <sgcl/immutable/set.h>
#include <sgcl/immutable/vector.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace sgcl::encoding;

// The probe's case (package 1504's snippet, clone_containers.snippet): an
// item's getter erases the container's other elements while clone copies
// them, the first element's and the last's. Clone read a sorted set's, a
// sorted map's and a list's elements by places gathered before any was
// copied: 63 of 63 erased places read. Now none: the set's and the map's
// copy holds what the iteration gave (one element, or all whose copies were
// made before), the list's copy, made with 64 elements, throws where only
// one is given
TEST(GraphClone_Tests, CloneKeepsNoPlaceOfAContainersElement) {
    using namespace graph_clone;
    size_t cases = 0;
    for (kind k : {kind::sorted_set, kind::sorted_map, kind::list}) {
        for (size_t levels : {size_t(1), size_t(12)}) {
            for (bool first : {true, false}) {
                const outcome o = run(k, code::getter, does::erase_others, levels, first);
                ++cases;
                ASSERT_TRUE(o.fired) << int(k) << " " << levels << " " << first;
                EXPECT_EQ(o.dead, 0) << int(k) << " " << levels << " " << first << ": erased elements met";
                if (k == kind::list && first) {
                    EXPECT_TRUE(o.threw) << levels;
                    EXPECT_NE(o.why.find("clone"), std::string::npos) << o.why;
                } else {
                    EXPECT_FALSE(o.threw) << int(k) << " " << levels << " " << first << ": " << o.why;
                    EXPECT_EQ(o.copied, first ? 1u : size_t(Items)) << int(k) << " " << levels;
                    EXPECT_TRUE(o.whole) << int(k) << " " << levels << " " << first;
                }
            }
        }
    }
    EXPECT_EQ(cases, 12u);
}

// The product: every container kind × every kind of the program's code ×
// what that code does (erases the others, the first element's or the
// last's, erases the open element, grows the container, resets the optional
// or switches the variant it lies in) × the levels by value (1 and 12,
// through vectors: past the sixteen open values a test reads from the
// object, among the newest). Nothing destroyed or stale is ever given to
// the program's code; the copy is thrown for or holds what the page says
TEST(GraphClone_Tests, AContainerTheProgramsCodeChangesWhileItIsCopied) {
    using namespace graph_clone;
    size_t cases = 0;
    const kind kinds[] = {kind::vector, kind::deque, kind::list, kind::sorted_set, kind::hashed_set, kind::sorted_map, kind::hashed_map, kind::optional, kind::variant, kind::keyed_map};
    for (kind k : kinds) {
        for (code c : {code::getter, code::value_form, code::own_text, code::describe}) {
            if (k == kind::variant && (c == code::getter || c == code::value_form)) {
                continue;   // an entry's mapper does not reach into a variant: its item is read by its describe
            }
            std::vector<std::pair<does, bool>> acts;
            if (k == kind::optional || k == kind::variant) {
                acts = {{does::reset_holder, true}};
            } else {
                acts = {{does::erase_others, true}, {does::erase_others, false}, {does::grow, true}};
                if (k == kind::vector || k == kind::deque) {
                    acts.push_back({does::erase_open, true});
                }
            }
            for (const auto& [d, first] : acts) {
                for (size_t levels : {size_t(1), size_t(12)}) {
                    const outcome o = run(k, c, d, levels, first);
                    ++cases;
                    const std::string at = std::to_string(int(k)) + " code " + std::to_string(int(c)) + " does " + std::to_string(int(d)) + " first " + std::to_string(first) + " levels " + std::to_string(levels);
                    ASSERT_TRUE(o.fired) << at;
                    EXPECT_EQ(o.dead, 0) << at << ": the program's code given a destroyed or stale element";
                    switch (expect_of(k, d, first)) {
                        case expect::throws:
                            EXPECT_TRUE(o.threw) << at << ": copied " << o.copied;
                            if (o.threw) {
                                EXPECT_TRUE(o.why == Changed || o.why == Grew) << at << ": " << o.why;
                            }
                            break;
                        case expect::one:
                        case expect::all:
                            EXPECT_FALSE(o.threw) << at << ": " << o.why;
                            EXPECT_EQ(o.copied, expect_of(k, d, first) == expect::one ? 1u : size_t(Items)) << at;
                            EXPECT_TRUE(o.whole) << at;
                            break;
                    }
                }
            }
        }
    }
    // vector and deque: 4 codes × 4 acts × 2 levels; list, the sets and the
    // three maps: 4 × 3 × 2; the optional: 4 × 2; the variant: 2 × 2
    EXPECT_EQ(cases, size_t(2 * 32 + 6 * 24 + 8 + 4));
}

// Nothing changed: the copy equals the source through every container kind,
// the program's code run at every element and idle
TEST(GraphClone_Tests, TheCopyEqualsTheSourceWhereNothingChanged) {
    using namespace graph_clone;
    size_t cases = 0;
    for (kind k : {kind::vector, kind::deque, kind::list, kind::sorted_set, kind::hashed_set, kind::sorted_map, kind::hashed_map, kind::optional, kind::variant, kind::keyed_map}) {
        for (size_t levels : {size_t(1), size_t(12)}) {
            for (bool through : {false, true}) {
                off_frame([&] {
                    cbag top;
                    fill(top, k, levels);
                    watch = watch_t{};
                    const cbag copy = through ? clone(top, bag_mapper()) : clone(top);
                    EXPECT_TRUE(deep_equal(copy, top)) << int(k) << " " << levels << " " << through;
                    EXPECT_EQ(count_of(deepest(copy, levels), k), count_of(deepest(top, levels), k)) << int(k);
                    EXPECT_EQ(watch.dead, 0);
                    ++cases;
                });
            }
        }
    }
    EXPECT_EQ(cases, 40u);
}

namespace graph_clone {
    // The kinds the product leaves out: an immutable vector, list and set, a
    // concurrent set, a forward list and a sequence of the program's own
    // (in place, not by index: a list under its own begin(), size(),
    // push_back and clear)
    struct own_seq {
        using value_type = citem;
        using iterator = sgcl::list<citem>::iterator;
        using const_iterator = sgcl::list<citem>::const_iterator;

        sgcl::list<citem> items;

        iterator begin() {
            return items.begin();
        }
        iterator end() {
            return items.end();
        }
        const_iterator begin() const {
            return items.begin();
        }
        const_iterator end() const {
            return items.end();
        }
        size_t size() const {
            return items.size();
        }
        void push_back(citem&& e) {
            items.push_back(std::move(e));
        }
        void clear() {
            items.clear();
        }
    };

    enum class other : uint8_t { ivector, ilist, iset, cset, flist, own };

    // A concurrent set neither copies nor moves: obag holds it in an object
    // of its own, which clone makes anew by its default view (the elements'
    // describe tells the watch, through graph_clone::described)
    struct cbox {
        sgcl::concurrent::sorted_set<citem> set;

        void describe(field_list& f) {
            f.add("set", set);
        }
    };

    struct obag {
        sgcl::immutable::vector<citem> iv;
        sgcl::immutable::list<citem> il;
        sgcl::immutable::set<citem, chash> is;
        tracked_ptr<cbox> cs = make_tracked<cbox>();
        sgcl::forward_list<citem> fl;
        own_seq own;

        void describe(field_list& f) {
            f.add("iv", iv);
            f.add("il", il);
            f.add("is", is);
            f.add("cs", cs);
            f.add("fl", fl);
            f.add("own", own);
        }
    };

    inline std::vector<const void*> oplaces(const obag& b, other k) {
        std::vector<const void*> out;
        auto add = [&](const citem& i) {
            out.push_back(&i);
            out.push_back(&i.st);
            out.push_back(&i.label);
        };
        switch (k) {
            case other::ivector:
                for (const citem& i : b.iv) {
                    add(i);
                }
                break;
            case other::ilist:
                for (const citem& i : b.il) {
                    add(i);
                }
                break;
            case other::iset:
                for (const citem& i : b.is) {
                    add(i);
                }
                break;
            case other::cset:
                for (const citem& i : b.cs->set) {
                    add(i);
                }
                break;
            case other::flist:
                for (const citem& i : b.fl) {
                    add(i);
                }
                break;
            case other::own:
                for (const citem& i : b.own) {
                    add(i);
                }
                break;
        }
        return out;
    }

    struct owatch_t {
        bool armed = false;
        bool fired = false;
        other where = other::ivector;
        int64_t at_id = 0;
        obag* target = nullptr;
        std::vector<const void*> stale;
        int dead = 0;
    };
    inline owatch_t owatch;

    // The other kinds' change, from the element's describe: an immutable
    // container's field replaced by a version holding the element alone
    // (the version iterated let go of), the others' other elements erased
    inline void oact(const citem& i) {
        owatch_t& w = owatch;
        if (i.magic != Alive || std::find(w.stale.begin(), w.stale.end(), &i) != w.stale.end()) {
            ++w.dead;
            return;
        }
        if (!w.armed || i.id != w.at_id) {
            return;
        }
        w.armed = false;
        w.fired = true;
        obag& b = *w.target;
        const std::vector<const void*> before = oplaces(b, w.where);
        const int64_t keep = i.id;
        const citem alone = item(keep);
        switch (w.where) {
            case other::ivector:
                b.iv = sgcl::immutable::vector<citem>({alone});
                break;
            case other::ilist:
                b.il = sgcl::immutable::list<citem>({alone});
                break;
            case other::iset:
                b.is = sgcl::immutable::set<citem, chash>({alone});
                break;
            case other::cset:
                for (int64_t j = First; j < First + Items; ++j) {
                    if (j != keep) {
                        b.cs->set.erase(item(j));
                    }
                }
                break;
            case other::flist:
                b.fl.remove_if([keep](const citem& e) noexcept { return e.id != keep; });
                break;
            case other::own:
                b.own.items.remove_if([keep](const citem& e) noexcept { return e.id != keep; });
                break;
        }
        const std::vector<const void*> after = oplaces(b, w.where);
        // an immutable container's version iterated, and a concurrent set's
        // erased node, die by the collector: alive while the iteration holds
        // them, so only a destroyed element counts there (its magic)
        const bool collected = w.where == other::ilist || w.where == other::iset || w.where == other::cset;
        for (const void* p : collected ? std::vector<const void*>() : before) {
            if (std::find(after.begin(), after.end(), p) == after.end()) {
                w.stale.push_back(p);
            }
        }
        collector::force_collect(true);
        collector::force_collect(true);
    }

    // obag's elements are citems whose describe runs act; the other kinds'
    // watch is told from there through a mapper of citem whose getter calls
    // oact (the describe of citem stays idle: watch unarmed)
    inline mapper<citem> oitem_mapper() {
        return mapper<citem>({
            {"id", [](citem& i, int64_t v) { i.id = v; }, [](const citem& i) {
                 oact(i);
                 return i.id;
             }},
            {"st", &citem::st, &citem::st},
            {"label", &citem::label, &citem::label},
            {"tail", &citem::tail, &citem::tail},
        });
    }

    inline mapper<obag> obag_mapper() {
        const mapper<citem> it = oitem_mapper();
        return mapper<obag>({
            {"iv", &obag::iv, &obag::iv, it},
            {"il", &obag::il, &obag::il, it},
            {"is", &obag::is, &obag::is, it},
            {"cs", &obag::cs, &obag::cs},
            {"fl", &obag::fl, &obag::fl, it},
            {"own", &obag::own, &obag::own, it},
        });
    }
}

// The kinds the product leaves out, an item's getter replacing or erasing
// while clone copies them: an immutable vector (by index: the field holds a
// version of one element now, a change of the count, std::logic_error), an
// immutable list and set (the version iterated walked whole: the copy holds
// all 64), a concurrent set and a forward list (made in a block: the
// elements erased ahead passed over), and a sequence of the program's own
// in place (as a list: made with 64 elements, std::logic_error where fewer
// are given). Never an element given destroyed
TEST(GraphClone_Tests, ImmutableConcurrentAndProgramsContainers) {
    using namespace graph_clone;
    size_t cases = 0;
    for (other k : {other::ivector, other::ilist, other::iset, other::cset, other::flist, other::own}) {
        for (bool first : {true, false}) {
            bool fired = false;
            bool threw = false;
            int dead = 0;
            size_t copied = 0;
            bool whole = true;
            off_frame([&] {
                obag b;
                std::vector<citem> made;
                for (int64_t j = First; j < First + Items; ++j) {
                    made.push_back(item(j));
                }
                switch (k) {
                    case other::ivector:
                        b.iv = sgcl::immutable::vector<citem>(made.begin(), made.end());
                        break;
                    case other::ilist:
                        b.il = sgcl::immutable::list<citem>(made.begin(), made.end());
                        break;
                    case other::iset:
                        b.is = sgcl::immutable::set<citem, chash>(made.begin(), made.end());
                        break;
                    case other::cset:
                        for (const citem& e : made) {
                            b.cs->set.insert(e);
                        }
                        break;
                    case other::flist:
                        for (size_t j = made.size(); j-- > 0;) {
                            b.fl.push_front(made[j]);
                        }
                        break;
                    case other::own:
                        for (const citem& e : made) {
                            b.own.items.push_back(e);
                        }
                        break;
                }
                made.clear();
                std::vector<const void*> p = oplaces(b, k);
                owatch = owatch_t{};
                owatch.where = k;
                owatch.target = &b;
                owatch.at_id = static_cast<const citem*>(first ? p.front() : p[p.size() - 3])->id;
                owatch.armed = true;
                described = k == other::cset ? [](const citem& i) { oact(i); } : nullptr;   // a concurrent set's elements by their default view
                try {
                    const obag copy = clone(b, obag_mapper());
                    const std::vector<const void*> q = oplaces(copy, k);
                    copied = q.size() / 3;
                    for (size_t i = 0; i < q.size(); i += 3) {
                        whole = whole && whole_item(*static_cast<const citem*>(q[i]));
                    }
                } catch (const std::logic_error& e) {
                    threw = std::string(e.what()).find("clone") != std::string::npos;
                }
                described = nullptr;
                fired = owatch.fired;
                dead = owatch.dead;
                owatch = owatch_t{};
            });
            ++cases;
            const std::string at = std::to_string(int(k)) + " first " + std::to_string(first);
            ASSERT_TRUE(fired) << at;
            EXPECT_EQ(dead, 0) << at;
            switch (k) {
                case other::ivector:
                    EXPECT_TRUE(threw) << at;
                    break;
                case other::ilist:
                case other::iset:
                    EXPECT_FALSE(threw) << at;
                    EXPECT_EQ(copied, size_t(Items)) << at;
                    EXPECT_TRUE(whole) << at;
                    break;
                case other::cset:
                    // the iteration weakly consistent: an element erased ahead is
                    // passed over, or given alive (its node held by the iterator)
                    EXPECT_FALSE(threw) << at;
                    EXPECT_GE(copied, 1u) << at;
                    EXPECT_LE(copied, size_t(Items)) << at;
                    EXPECT_TRUE(whole) << at;
                    break;
                case other::flist:
                    EXPECT_FALSE(threw) << at;
                    EXPECT_EQ(copied, first ? 1u : size_t(Items)) << at;
                    EXPECT_TRUE(whole) << at;
                    break;
                case other::own:
                    EXPECT_EQ(threw, first) << at;
                    if (!first) {
                        EXPECT_EQ(copied, size_t(Items)) << at;
                    }
                    break;
            }
        }
    }
    EXPECT_EQ(cases, 12u);
}

namespace graph_clone {
    // A tree by value through vectors, lists, sorted sets and sorted maps of
    // itself
    struct tnode {
        int32_t id = 0;
        sgcl::vector<tnode> v;
        sgcl::list<tnode> l;
        sgcl::sorted_set<tnode> s;
        sgcl::sorted_map<int32_t, tnode> m;

        bool operator<(const tnode& o) const noexcept {
            return id < o.id;
        }

        void describe(field_list& f) {
            f.add("id", id);
            f.add("v", v);
            f.add("l", l);
            f.add("s", s);
            f.add("m", m);
        }
    };

    inline tnode tchain(int32_t n) {
        tnode t;
        t.id = n;
        for (int32_t i = n - 1; i-- > 0;) {
            tnode up;
            up.id = i;
            switch (i % 4) {
                case 0:
                    up.v.push_back(std::move(t));
                    break;
                case 1:
                    up.l.push_back(std::move(t));
                    break;
                case 2:
                    up.s.insert(std::move(t));
                    break;
                default:
                    up.m.try_emplace(i, std::move(t));
                    break;
            }
            t = std::move(up);
        }
        return t;
    }
}

// 10 000 levels by value through vectors, lists, sets and maps on a thread
// of 128 KB: a vector's elements by frames, a list's, a set's and a map's
// inside the source's iteration by calls while the stack lasts and by kept
// places past it (RULES 5: no depth limit of clone's own)
TEST(GraphClone_Tests, TreesThroughEveryKindByValueOnA128KBStack) {
    using namespace graph_clone;
    constexpr int32_t Deep = 10000;
    const tnode t = tchain(Deep);
    small_stack::on_stack([&] {
        const tnode c = clone(t);
        EXPECT_TRUE(deep_equal(c, t));
        size_t depth = 0;
        const tnode* at = &c;
        for (;;) {
            if (!at->v.empty()) {
                at = &at->v[0];
            } else if (!at->l.empty()) {
                at = &at->l.front();
            } else if (!at->s.empty()) {
                at = &*at->s.begin();
            } else if (!at->m.empty()) {
                at = &at->m.begin()->second;
            } else {
                break;
            }
            ++depth;
        }
        EXPECT_EQ(depth, size_t(Deep - 1));
        EXPECT_EQ(at->id, Deep);
    }, 128 * 1024);
}

namespace graph_clone {
    // A map key of a text of its own whose from_text, run by core when it
    // puts the copy's entries into the map, may run more of the program's
    // code (tfrom)
    inline void (*tfrom)() = nullptr;
    inline int tdead = 0;

    struct tkey {
        int64_t id = 0;

        sgcl::string to_text() const {
            return sgcl::string(std::to_string(id));
        }

        static sgcl::optional<tkey> from_text(const sgcl::string& s) {
            if (tfrom) {
                void (*f)() = tfrom;
                tfrom = nullptr;
                f();
            }
            tkey k;
            k.id = std::stoll(std::string(s.as_string_view()));
            return k;
        }

        friend bool operator<(const tkey& a, const tkey& b) noexcept {
            return a.id < b.id;
        }
        friend bool operator==(const tkey& a, const tkey& b) noexcept {
            return a.id == b.id;
        }
    };

    // Described object by object: its describe counts a destroyed object
    struct tkin {
        int64_t id = 0;
        uint64_t magic = Alive;

        tkin() = default;
        tkin(const tkin&) = default;
        tkin(tkin&&) = default;
        tkin& operator=(const tkin&) = default;
        tkin& operator=(tkin&&) = default;
        virtual ~tkin() {
            *static_cast<volatile uint64_t*>(&magic) = Dead;
        }

        virtual void describe(field_list& f) {
            tdead += magic != Alive;
            f.add("id", id);
        }
    };

    struct trec {
        sgcl::sorted_map<tkey, int64_t> m;   // values without parts: copied by calls at any depth
        sgcl::sorted_map<tkey, tkin> mk;     // values with parts: by calls, or by kept places past the stack
        tkin in;

        void describe(field_list& f) {
            f.add("m", m);
            f.add("mk", mk);
            f.add("in", in);
        }
    };

    inline sgcl::vector<trec>* tsrc = nullptr;
}

// Review R1 (critical): a key's from_text, which core runs for every key
// when it puts a map's copy into the map (take_entries), grows the source
// vector whose element is open. The walk read the element's next field from
// its old place: a destroyed object given to the program's describe before
// the throw (both sites: a map copied by calls, and a map past the stack, by
// kept places, the hook's way). Now the open values are read again after
// each key core makes and after the map's assignment: std::logic_error
// before any read
TEST(GraphClone_Tests, AKeysFromTextThatChangesTheSourceThrows) {
    using namespace graph_clone;
    size_t cases = 0;
    for (size_t n : {size_t(1), size_t(8)}) {
        for (int way = 0; way < 3; ++way) {   // m by calls; mk by calls; mk by kept places
            bool threw = false;
            std::string why;
            int dead = 0;
            bool ran = false;
            case_frame([&] {
                sgcl::vector<trec> src;
                for (size_t i = 0; i < n; ++i) {
                    trec r;
                    if (way == 0) {
                        r.m.try_emplace(tkey{1}, 10);
                        r.m.try_emplace(tkey{2}, 20);
                    } else {
                        r.mk.try_emplace(tkey{1}, tkin{});
                        r.mk.try_emplace(tkey{2}, tkin{});
                    }
                    r.in.id = int64_t(100 + i);
                    src.push_back(std::move(r));
                }
                tsrc = &src;
                tdead = 0;
                tfrom = [] {
                    for (int j = 0; j < 4096; ++j) {
                        tsrc->push_back(trec{});
                    }
                    collector::force_collect(true);
                };
                sgcl::encoding::detail::graph_walks_by_places = way == 2;
                try {
                    const sgcl::vector<trec> c = clone(src);
                } catch (const std::logic_error& e) {
                    threw = true;
                    why = e.what();
                }
                sgcl::encoding::detail::graph_walks_by_places = false;
                ran = tfrom == nullptr;
                tfrom = nullptr;
                dead = tdead;
                tsrc = nullptr;
            });
            ++cases;
            ASSERT_TRUE(ran) << n << " way " << way;
            EXPECT_EQ(dead, 0) << n << " way " << way << ": a destroyed object described";
            EXPECT_TRUE(threw) << n << " way " << way;
            EXPECT_EQ(why, Changed) << n << " way " << way;
        }
    }
    EXPECT_EQ(cases, 6u);
}

// Review R2: a hashed container grown from an element's own code by a few
// elements, as well as by many, while clone copies it. Its growth relinks
// the table; core's checked walk holds every node before the program's code
// runs and gives each held one still in the container, so nothing that
// stood in it is passed over: the copy holds the elements the walk began
// with, the ones added not given (DESIGN 1568; on b233a9cd7 the count read
// again after the iteration threw, Grew, and before that a copy of one
// element and no word)
TEST(GraphClone_Tests, AHashedContainerGrownByAFewOrManyIsCopiedAsWalked) {
    using namespace graph_clone;
    size_t cases = 0;
    for (kind k : {kind::hashed_set, kind::hashed_map}) {
        for (code c : {code::getter, code::describe}) {
            for (size_t g : {size_t(1), size_t(8), size_t(64), size_t(4096)}) {
                for (size_t levels : {size_t(1), size_t(12)}) {
                    const outcome o = run(k, c, does::grow, levels, true, g);
                    ++cases;
                    const std::string at = std::to_string(int(k)) + " code " + std::to_string(int(c)) + " grown by " + std::to_string(g) + " levels " + std::to_string(levels);
                    ASSERT_TRUE(o.fired) << at;
                    EXPECT_EQ(o.dead, 0) << at;
                    EXPECT_FALSE(o.threw) << at << ": " << o.why;
                    EXPECT_EQ(o.copied, size_t(Items)) << at;
                    EXPECT_TRUE(o.whole) << at;
                }
            }
        }
    }
    EXPECT_EQ(cases, 32u);
}

// Review R3: a concurrent set to which another thread adds 8 elements while
// clone copies it (the thread started and joined from the first element's
// describe). Its copy, made in a block of the count it had, cannot take
// more: std::logic_error, whose words do not blame the program's code
// (entry 1514's second point departed from until core lets a block grow;
// DESIGN 1508)
TEST(GraphClone_Tests, AConcurrentSetGrownByAnotherThreadThrowsGrew) {
    using namespace graph_clone;
    bool threw = false;
    std::string why;
    bool fired = false;
    static sgcl::concurrent::sorted_set<citem>* target = nullptr;
    static bool armed = false;
    case_frame([&] {
        tracked_ptr<cbox> box = make_tracked<cbox>();
        for (int64_t j = First; j < First + Items; ++j) {
            box->set.insert(item(j));
        }
        target = &box->set;
        armed = true;
        described = [](const citem&) {
            if (!armed) {
                return;
            }
            armed = false;
            sgcl::thread t([] {
                for (int64_t j = 5000; j < 5008; ++j) {
                    target->insert(item(j));
                }
            });
            t.join();
        };
        try {
            const tracked_ptr<cbox> c = clone(box);
        } catch (const std::logic_error& e) {
            threw = true;
            why = e.what();
        }
        described = nullptr;
        fired = !armed;
        armed = false;
        target = nullptr;
    });
    ASSERT_TRUE(fired);
    EXPECT_TRUE(threw);
    EXPECT_EQ(why, Grew);
}

// Review R4: a map key whose from_text refuses the text its to_text gave
// ends the copy with invalid_argument naming the text, never a copy with an
// empty map (core's EntryStatus read at both sites: by calls, and by kept
// places past the stack)
TEST(GraphClone_Tests, AMapKeyWhoseTextDoesNotReadBackThrowsInvalidArgument) {
    using namespace graph_clone;
    size_t cases = 0;
    for (bool places : {false, true}) {
        for (size_t levels : {size_t(1), size_t(12)}) {
            bool threw = false;
            std::string why;
            off_frame([&] {
                cbag top;
                fill(top, kind::keyed_map, levels);
                watch = watch_t{};
                ckey::refused = First + 5;
                sgcl::encoding::detail::graph_walks_by_places = places;
                try {
                    const cbag copy = clone(top);
                } catch (const std::invalid_argument& e) {
                    threw = true;
                    why = e.what();
                }
                sgcl::encoding::detail::graph_walks_by_places = false;
                ckey::refused = -1;
            });
            ++cases;
            EXPECT_TRUE(threw) << places << " " << levels;
            EXPECT_NE(why.find("\"1005\""), std::string::npos) << why;
        }
    }
    EXPECT_EQ(cases, 4u);
}
