//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/detail/graph.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/detail/graph.h>
#include <sgcl/encoding/graph.h>
#include <src/core/detail/stack_guard.h>
#include <src/encoding/detail/graph_given.h>
#include <src/encoding/detail/plain_copies.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cassert>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <typeinfo>
#include <utility>
#include <vector>

namespace sgcl::inline v1::encoding::detail {
    // The tests' hook (graph.h): one definition, in the library
    constinit bool graph_walks_by_places = false;
    constinit unsigned graph_class_hash_bits = 64;
    constinit GraphBounds graph_bounds;

    GraphOpen::Passing::Passing(GraphOpen& open, const void* in, const ValueOps* ops) noexcept
        : barrier(open._barrier), _open(open), _in(in), _ops(ops), _outer(open._passing) {
        open._passing = this;
    }

    GraphOpen::Passing::~Passing() {
        _open._passing = _outer;
    }

    bool graph_by_calls(bool by_places) noexcept {
        return !by_places && !sgcl::detail::stack_low();
    }

    bool graph_open_check(void* o) {
        auto* open = static_cast<GraphOpen*>(o);
        open->ran();
        open->check();
        return true;
    }

    namespace {
        // The same where core itself runs none of the program's code (a
        // container of the library's or std's, keys of the library's kinds
        // under its own hash, equality and order): only fn may, and the
        // walk's fn counts what it runs, so the open values are read again
        // only when it did (package 1560)
        bool graph_open_test(void* o) {
            static_cast<GraphOpen*>(o)->check();
            return true;
        }

        // Which of the two a checked walk of ops takes: whether core's own
        // calls in it (a key's text, a find, the container's iteration) may
        // run the program's code
        CheckFn graph_test_of(const ValueOps* ops) noexcept {
            const bool core_runs = graph_keys_run_program(ops) || !ops->own_iteration || (ops->kind == ValueKind::map && ops->calls_program);
            return core_runs ? &graph_open_check : &graph_open_test;
        }

        // Whether core's key order of a map finds each entry by the
        // program's code: the found form (std's map, a program's map with
        // find) under an order, a hash or an equality of the program's, which
        // the find runs (the held, version and copied forms find nothing)
        bool graph_finds_run_program(const ValueOps* ops) noexcept {
            return ops->kind == ValueKind::map && ops->key_order == KeyOrderForm::found && ops->calls_program;
        }

        // A tool's callback as core's checked walks call it, with the node
        // core holds the element by (DESIGN 1568): where core gives one and
        // the container is not concurrent (whose element another thread may
        // erase: ordinary use, DESIGN 1514), the element is opened as a value
        // of the walk while the callback walks it (GraphOpen::node), so a
        // part of it read after the program's code erased it throws; taken
        // back with no test when the callback returns
        struct GraphNodeCall {
            GraphOpen* open;
            const void* container;
            const ValueOps* ops;
            void* ctx;
            ElementFn element;
            EntryFn entry;
            GraphPlaces places = GraphPlaces::lasting;   // unknown: asked of the container when it matters (GraphOpen::Passing)
        };

        bool graph_open_element(void* c, const void* e, const void* node) {
            auto* x = static_cast<GraphNodeCall*>(c);
            if (x->places != GraphPlaces::lasting) [[unlikely]] {
                const GraphOpen::Passing at(*x->open, x->places == GraphPlaces::unknown ? x->container : nullptr, x->ops);
                x->open->asked = {};   // another element at the last one's address, perhaps
                return x->element(x->ctx, e);
            }
            if (!node || x->ops->concurrent) {
                return x->element(x->ctx, e);
            }
            const size_t n = x->open->size();
            x->open->node(x->container, x->ops, node);
            const bool r = x->element(x->ctx, e);
            x->open->drop(n);
            return r;
        }

        bool graph_open_entry(void* c, std::string_view key, const void* v, const void* node) {
            auto* x = static_cast<GraphNodeCall*>(c);
            if (x->places != GraphPlaces::lasting) [[unlikely]] {
                const GraphOpen::Passing at(*x->open, x->places == GraphPlaces::unknown ? x->container : nullptr, x->ops);
                x->open->asked = {};   // another element at the last one's address, perhaps
                return x->entry(x->ctx, key, v);
            }
            if (!node || x->ops->concurrent) {
                return x->entry(x->ctx, key, v);
            }
            const size_t n = x->open->size();
            x->open->node(x->container, x->ops, node);
            const bool r = x->entry(x->ctx, key, v);
            x->open->drop(n);
            return r;
        }

        // An entry taken by a walk that keeps it past the callback
        // (graph_entries_kept): no node opened, as a place past the thread's
        // stack keeps none (a stated limit, DESIGN 1550 point 6)
        struct GraphKeeping {
            GraphViews* views;
            const ValueOps* in;
            GraphCopied* copied;
            bool keys;   // their texts the program's
            void* ctx;
            KeptEntryFn fn;

            GraphKeptPart taken(const void* v) {
                if (keys) [[unlikely]] {
                    views->open->ran();   // a key's text: the program's to_text
                    views->open->check();   // the entry's place: under the open values the key's code may have moved
                }
                return graph_kept(*views, copied ? copied->of(v) : v, in);
            }
        };

        bool graph_keep_entry(void* c, std::string_view key, const void* v) {
            auto* x = static_cast<GraphKeeping*>(c);
            x->fn(x->ctx, key, x->taken(v));
            return true;
        }

        bool graph_keep_open_entry(void* c, std::string_view key, const void* v, const void*) {
            return graph_keep_entry(c, key, v);
        }

        // An entry of a map keyed by the program's text, taken by the walk
        // in the map's own order: its key's text and the index of its place
        // in the call's list of places, which also orders equal texts
        struct GraphTaken {
            std::string key;
            uint32_t index;
        };

        // The entries' texts sorted, equal texts in the order of their places
        void graph_sort_taken(std::vector<GraphTaken>& taken) {
            std::sort(taken.begin(), taken.end(), [](const GraphTaken& a, const GraphTaken& b) {
                const int c = std::string_view(a.key).compare(b.key);
                return c < 0 || (c == 0 && a.index < b.index);
            });
        }

        // The entries as the walk in the map's own order gives them, each
        // taken there (a pointer's object, the map's own place, the walk's
        // copy), in the order of the keys' texts. A
        // program's map, the one kind that comes here (a map without find:
        // graph_entries_kept), is walked on its own iteration, its code, by
        // core's checked walk: the open values' test after each of its calls
        // core makes and after each entry, which throws before core moves on
        // (package 1560; its keys' texts the program's too or not)
        SGCL_NOINLINE void graph_entries_by_places(GraphKeeping& keeping, const void* p, const ValueOps* ops) {
            std::vector<const void*> places;
            std::vector<GraphTaken> taken;
            if (ops->own_iteration) {
                places.reserve(ops->count(p));   // a program's map may say any size()
                taken.reserve(ops->count(p));
            }
            struct Gather {
                GraphKeeping* keeping;
                std::vector<const void*>* places;
                std::vector<GraphTaken>* taken;
            } g{&keeping, &places, &taken};
            auto gather = [](void* c, std::string_view key, const void* v, const void*) {
                auto* x = static_cast<Gather*>(c);
                if (x->places->size() >= UINT32_MAX) {
                    sgcl::detail::os::memory_refused("a map's entries past 2^32 in a graph walk's list", x->places->size());
                }
                x->places->push_back(x->keeping->taken(v).at);
                x->taken->push_back(GraphTaken{std::string(key), uint32_t(x->places->size() - 1)});
                return true;
            };
            ops->for_each_entry_checked(p, &g, gather, EntryOrder::unsorted, graph_test_of(ops), keeping.views->open);
            graph_sort_taken(taken);
            const ValueOps* const in = graph_part_ops(keeping.in);
            for (const GraphTaken& e : taken) {
                keeping.fn(keeping.ctx, e.key, GraphKeptPart{places[e.index], in});
            }
        }

        // graph_places: the outer iteration, at its first element, asks an
        // inner one for its first
        struct GraphAskedPlaces {
            GraphOpen* open;
            const void* container;
            const ValueOps* ops;
            const void* at = nullptr;   // the outer one's element
            GraphPlaces places = GraphPlaces::unknown;

            static bool inner(void* c, const void* e, const void*) {
                auto* x = static_cast<GraphAskedPlaces*>(c);
                x->places = e == x->at ? GraphPlaces::lasting : GraphPlaces::passing;
                return false;
            }

            static bool inner_entry(void* c, std::string_view, const void* v, const void*) {
                return inner(c, v, nullptr);
            }

            static bool outer(void* c, const void* e, const void*) {
                auto* x = static_cast<GraphAskedPlaces*>(c);
                graph_open_check(x->open);   // the container, before it is iterated again: e's dereference has no test of core's after it
                x->at = e;
                x->places = GraphPlaces::passing;   // (should the inner one give none)
                x->walk(&inner, &inner_entry);
                return false;
            }

            static bool outer_entry(void* c, std::string_view, const void* v, const void*) {
                return outer(c, v, nullptr);
            }

            void walk(OpenElementFn element, OpenEntryFn entry) {
                if (ops->kind == ValueKind::map) {
                    ops->for_each_entry_checked(container, this, entry, EntryOrder::unsorted, graph_test_of(ops), open);
                } else {
                    ops->for_each_checked(container, this, element, graph_test_of(ops), open);
                }
            }
        };
    }

    GraphPlaces graph_places(GraphOpen& open, const void* p, const ValueOps* ops) {
        if (ops->elements_by_value) {
            return GraphPlaces::passing;
        }
        if (ops->own_iteration) {
            return GraphPlaces::lasting;
        }
        if (open.asked.in == p && open.asked.ops == ops && open.asked.epoch == open.epoch()) {
            return GraphPlaces(open.asked.places);
        }
        GraphAskedPlaces asked{&open, p, ops};
        asked.walk(&GraphAskedPlaces::outer, &GraphAskedPlaces::outer_entry);
        // core tests after every call of the iteration but the dereference an
        // element came from, and the callback ends both walks there: the
        // caller reads its places after the inner one's
        graph_open_check(&open);
        open.asked = {asked.places == GraphPlaces::unknown ? nullptr : p, ops, open.epoch(), uint8_t(asked.places)};
        return asked.places;
    }

    bool GraphOpen::_asked() {
        for (Passing* x = _passing; x && x->barrier == _barrier; x = x->_outer) {
            if (x->_in) {
                check();   // the container: under the open values
                x->_lasts = graph_places(*this, x->_in, x->_ops) == GraphPlaces::lasting;
                x->_in = nullptr;
            }
            if (!x->_lasts) {
                return true;
            }
        }
        return false;
    }

    bool graph_entries_copied(GraphOpen& open, const void* p, const ValueOps* ops) {
        return ops->key_order == KeyOrderForm::copied && ops->inner()->kind != ValueKind::pointer && graph_places(open, p, ops) == GraphPlaces::passing;
    }

    void graph_with_entries(GraphOpen& open, const void* p, const ValueOps* ops, void* ctx, EntryFn take, void (*then)(void* ctx)) {
        // core's copies are all made before the first is given, and destroyed
        // after the last callback: what follows runs inside that one, told by
        // a count of the entries, by the same iteration (a program's map may
        // say any size())
        struct Ctx {
            void* ctx;
            EntryFn take;
            void (*then)(void* ctx);
            GraphOpen* open;
            size_t left = 0;
            bool done = false;
        } x{ctx, take, then, &open};
        ops->for_each_entry_checked(p, &x, [](void* c, std::string_view, const void*, const void*) {
            ++static_cast<Ctx*>(c)->left;
            return true;
        }, EntryOrder::unsorted, graph_test_of(ops), &open);
        if (x.left == 0) {
            then(ctx);
            return;
        }
        ops->for_each_entry_checked(p, &x, [](void* c, std::string_view key, const void* v, const void*) {
            auto* g = static_cast<Ctx*>(c);
            if (g->done) {
                g->open->changed();   // more of them than were counted
            }
            g->take(g->ctx, key, v);
            if (--g->left == 0) {
                g->done = true;
                const GraphOpen::Passing at(*g->open, nullptr, nullptr);
                g->then(g->ctx);
            }
            return true;
        }, EntryOrder::sorted, graph_test_of(ops), &open);
        if (!x.done) {
            open.changed();   // fewer
        }
    }

    namespace {
        constexpr int PlainDepth = 8;     // graph_walk_code's levels of a type
        constexpr int PlainSteps = 64;    // and its entries in all

        // Whether reading a value of o under views runs none of the
        // program's code (graph_walk_code); flat: a leaf, or (at the top) a
        // record of leaves. Iterative over the type's parts (RULES 5 "Small
        // stack"): every part pushed must answer so, at most PlainSteps of
        // them, PlainDepth levels deep
        bool graph_plain_value(const ValueOps* top, const ViewLink* views, bool flat, bool& asked) {
            struct Part {
                const ValueOps* o;
                int depth;
            };
            Part stack[PlainSteps + 1];
            size_t n = 0;
            int steps = 0;
            stack[n++] = Part{top, 0};
            while (n) {
                const Part at = stack[--n];
                const ValueOps* o = at.o;
                if (!o || at.depth > PlainDepth || o->read_calls_program) {
                    return false;   // a type's own text or JSON, a record's text, a program's container (a set's or a map's order, hash and equality not: no read runs them, DESIGN 1568)
                }
                if (o->kind != ValueKind::record && views && find_view(views, o)) {
                    return false;   // a view of a scalar or a container: its value form or representations
                }
                switch (o->kind) {
                    case ValueKind::boolean:
                    case ValueKind::signed_integer:
                    case ValueKind::unsigned_integer:
                    case ValueKind::floating:
                    case ValueKind::string:
                    case ValueKind::enumeration:
                    case ValueKind::json:
                        continue;
                    case ValueKind::optional:
                    case ValueKind::sequence:
                    case ValueKind::set:
                    case ValueKind::fixed:
                    case ValueKind::map:
                        if (flat || ++steps > PlainSteps) {
                            return false;
                        }
                        stack[n++] = Part{o->inner(), at.depth + 1};
                        continue;
                    case ValueKind::record: {
                        if (o->per_object || (flat && at.depth > 0)) {
                            return false;   // its describe, object by object; a record inside a copied element
                        }
                        const MapperTable* t = views ? find_view(views, o) : nullptr;
                        if (!t) {
                            if (!o->default_view) {
                                return false;
                            }
                            asked = true;   // its first ask runs the type's default constructor and describe
                            t = o->default_view(nullptr, nullptr);   // a table made once: no object asked
                        }
                        if (!t || !t->plain) {
                            return false;   // a getter, a setter, a value form, an entry of the program's code
                        }
                        for (const MapperEntry& e : *t) {
                            if (e.flags & NoGet) {
                                continue;
                            }
                            if ((e.flags & Viewed) || ++steps > PlainSteps) {
                                return false;
                            }
                            stack[n++] = Part{e.ops, at.depth + 1};
                        }
                        continue;
                    }
                    default:
                        return false;   // a pointer (its object walked at once), a variant, a tuple, a type's own text or JSON
                }
            }
            return true;
        }

        // A node container of std's (a list, a forward_list, a set, a map
        // and their multi and unordered kinds, under any order, hash,
        // equality or allocator): walked on its own iteration, which holds
        // nothing (no node held, no index, no version)
        bool graph_std_node(const ValueOps* ops) noexcept {
            return ops->own_iteration && ops->element_hold == ElementHold::calls;
        }

        // Whether a view of the walk is in force over a type (the one
        // decision's finder over the graph tools' chain of views)
        bool graph_view_find(const void* views, const ValueOps* o) noexcept {
            return find_view(static_cast<const ViewLink*>(views), o) != nullptr;
        }

        // The copier of what copy_plain does not take (a plain type nested
        // past its depth budget): a deep copy under no view, made at its
        // first use, filled when the gathering ends
        void graph_other_copy(void* c, void* dst, const void* src, const ValueOps* ops) {
            auto& clone = *static_cast<std::optional<GraphClone>*>(c);
            if (!clone) {
                clone.emplace();
            }
            clone->copy(dst, src, ops);
        }

        // An element the copies refused: never (OtherCopy takes every kind,
        // and std's iteration gives its count)
        [[noreturn]] SGCL_NOINLINE void graph_uncopied() {
            throw std::logic_error("a graph walk: an element its copies could not take");
        }

        // A std node container's elements under a view in force
        // (GraphWalk::gathered, review O6): copied first, by core's walk,
        // which runs none of the program's code (a std container holds the
        // library's scalars and strings and std's values of such), then fn
        // over the copies, the open values' test after each. The one copier
        // of the writers' too (PlainCopies, DESIGN 1567): a leaf into plain
        // memory of the call given through one scratch element, a composite
        // whole by copy_plain (one nested past its depth budget by
        // GraphClone under no view). The container is
        // read no more once its copies are made: an element fn's code erases
        // meanwhile is still given, one it adds is not
        SGCL_NOINLINE bool graph_gathered_elements(GraphOpen& open, const void* p, const ValueOps* ops, void* ctx, ElementFn fn) {
            const size_t n = ops->count(p);   // std's size() (a forward_list counted by its own iteration)
            if (n == 0) {
                return true;
            }
            std::optional<GraphClone> clone;   // the copier of what copy_plain refuses, made at the first (a local: it holds tracked words)
            PlainCopies copies;
            copies.start(ops, n, OtherCopy{&clone, &graph_other_copy});
            struct Gather {
                PlainCopies* copies;
                size_t n;
            } g{&copies, n};
            ops->for_each(p, &g, [](void* c, const void* e) {
                auto* x = static_cast<Gather*>(c);
                if (!x->copies->add(e)) [[unlikely]] {
                    graph_uncopied();
                }
                return x->copies->size() < x->n;   // as many as counted: the room made for them
            });
            if (clone) {
                clone->fill();   // the objects the copies' pointers lead to (GraphClone's protocol)
            }
            const CheckFn test = graph_test_of(ops);
            for (size_t k = 0; k < copies.size(); ++k) {
                if (!fn(ctx, copies.at(k))) {
                    return false;
                }
                test(&open);
            }
            return true;
        }

        // The same for a std map's entries (GraphWalk::gathered, keys whose
        // texts are the library's): copied first in its own order, by core's
        // plain walk, the keys' texts and the values (PlainEntries, the
        // writers' copier; package 1576), then fn over the copies in the
        // map's own order or in the order of the keys' texts (sorted: the
        // order a walk in key order gives), the open values' test after
        // each. The map is read no more once its copies are made: an entry
        // fn's code erases meanwhile is still given, one it adds is not
        SGCL_NOINLINE bool graph_gathered_entries(GraphOpen& open, const void* p, const ValueOps* ops, void* ctx, EntryFn fn, bool sorted) {
            if (ops->count(p) == 0) {
                return true;
            }
            PlainEntries es;   // a std map's values: plain (core's IsPlain), copy_plain takes them
            if (!es.gather(p, ops)) [[unlikely]] {
                graph_uncopied();
            }
            if (sorted) {
                es.sort_by_keys();
            }
            const CheckFn test = graph_test_of(ops);
            for (size_t k = 0; k < es.size(); ++k) {
                if (!fn(ctx, es.key(k), es.value(k))) {
                    return false;
                }
                test(&open);
            }
            return true;
        }
    }

    GraphWalk graph_walk_code(GraphViews& gv, const void* p, const ValueOps* container, const ViewLink* views, bool flat) {
        // the answers kept for the call first (review O3, O-R5): each is
        // this function's own for the container's type, the views and flat,
        // worked out below in its order (the gathered test first), so a
        // value of many small containers decides once a type
        const size_t n = gv.answered < GraphViews::Answers ? gv.answered : GraphViews::Answers;
        for (size_t i = 0; i < n; ++i) {
            const GraphViews::WalkAnswer& a = gv.answers[i];
            if (a.ops == container && a.views == views && a.flat == flat) {
                return a.walk;   // decided in this call: the tables answer the same
            }
        }
        GraphWalk walk = GraphWalk::checked;
        bool keep = true;
        ViewedInside viewed = ViewedInside::no;
        if (views && graph_std_node(container)) [[unlikely]] {
            // a node container of std's (a list, a forward_list, a set, a
            // map and their multi and unordered kinds, whatever its order,
            // hash, equality or allocator, which make calls_program true)
            // under a view of its elements or of a type inside them (the
            // writers' decision, viewed_inside: a pair's or a tuple's parts
            // read through the first element, std's iteration to it):
            // gathered, by core's plain for_each, which runs no compare and
            // no hash, before anything below sends it to its own iteration
            // (review O6, R1-D1). An empty one is not kept: its answer says
            // nothing of its type
            viewed = viewed_inside(p, container, views, &graph_view_find);
            keep = viewed != ViewedInside::empty;
        }
        if (viewed == ViewedInside::yes) [[unlikely]] {
            walk = GraphWalk::gathered;
        } else if (container->read_calls_program || !container->own_iteration || graph_keys_run_program(container)) {
            // reading may run the program's code (a set's or a map's order,
            // hash and equality are not counted: no read runs them; a key
            // order's find under them is graph_finds_run_program's, DESIGN 1568)
            walk = GraphWalk::checked;
        } else {
            bool asked = false;
            walk = graph_plain_value(container->inner(), views, flat, asked) ? GraphWalk::core : GraphWalk::checked;
            if (asked) {
                // a default view asked: the program's code, as graph_record_table
                // counts it, and the open values read again before the walk
                gv.open->ran();
                gv.open->check();
            }
        }
        if (keep) {
            gv.answers[gv.answered % GraphViews::Answers] = GraphViews::WalkAnswer{container, views, flat, walk};
            gv.answered = uint8_t(gv.answered % (2 * GraphViews::Answers) + 1);
        }
        return walk;
    }

    namespace {
        // Where an element under a walk's callback lies, as far as its
        // container's type tells (a pointer's place is never asked about: its
        // object is)
        GraphPlaces graph_places_of(const ValueOps* ops) {
            if ((ops->own_iteration && !ops->elements_by_value) || ops->inner()->kind == ValueKind::pointer) {
                return GraphPlaces::lasting;
            }
            return ops->elements_by_value ? GraphPlaces::passing : GraphPlaces::unknown;
        }
    }

    bool graph_for_each_entry(GraphOpen& open, const void* p, const ValueOps* ops, void* ctx, EntryFn fn, bool sorted, GraphWalk walk) {
        if (!sorted) {
            return graph_entries_own(open, p, ops, ctx, fn, walk);
        }
        if (walk == GraphWalk::core && ops->own_iteration && !graph_keys_run_program(ops) && !graph_finds_run_program(ops)) {
            // nothing of the program's code runs in this walk (code: the
            // table's marks, graph_walk_code), nor in the key order of a
            // library's or std's map of the library's keys: core's key order
            // with no test, its cost and frame, as on 361f9c5fc (package 1560)
            return ops->for_each_entry(p, ctx, fn, true);
        }
        if (walk == GraphWalk::gathered) [[unlikely]] {
            // a std map a view in force reads: its entries copied first
            // (a key's text of the program's run on a copy of the key, by
            // core's walk in the keys' order), then given in the order of the
            // keys' texts (package 1576)
            return graph_gathered_entries(open, p, ops, ctx, fn, true);
        }
        // core's key order with the open values' test after each fn, and
        // after each key's text and each find where they are the program's
        // (DESIGN 1562; package 1560 for every map: the walk with no test
        // left the found form to find in a map whose holder fn destroyed):
        // a node map's nodes held, an immutable map's version, std's and a
        // program's map with find found again by its keys, a program's map
        // without find copied, or refused (core's logic_error, before any
        // key's text) where its entries cannot be copied; the held form gives
        // each entry with its node, opened while fn walks it (DESIGN 1568)
        GraphNodeCall c{&open, p, ops, ctx, nullptr, fn, ops->key_order == KeyOrderForm::copied ? GraphPlaces::passing : graph_places_of(ops)};
        return ops->for_each_entry_checked(p, &c, &graph_open_entry, EntryOrder::sorted, graph_test_of(ops), &open);
    }

    void graph_entries_kept(GraphViews& views, const void* p, const ValueOps* ops, GraphCopied* copied, void* ctx, KeptEntryFn fn) {
        GraphKeeping keeping{&views, ops->inner(), copied, graph_keys_run_program(ops), ctx, fn};
        switch (ops->key_order) {
            case KeyOrderForm::copied:
            case KeyOrderForm::refused:
                // a program's map without find: the entries the walk in its
                // own order gives, the map's own, sorted by the keys' texts
                // here, never core's copies, which it destroys when it
                // returns (DESIGN 1550), nor its refusal: such a map is
                // served by places as every map is
                graph_entries_by_places(keeping, p, ops);
                return;
            case KeyOrderForm::held:
            case KeyOrderForm::version:
            case KeyOrderForm::found:
            case KeyOrderForm::none:
                break;
        }
        if (keeping.keys || !ops->own_iteration || graph_finds_run_program(ops)) [[unlikely]] {
            // core's key order gives places in the map (its nodes, its
            // version, the entries found again), its test after the keys'
            // texts and the program's finds; no node opened: the places are
            // kept past fn
            ops->for_each_entry_checked(p, &keeping, &graph_keep_open_entry, EntryOrder::sorted, graph_test_of(ops), views.open);
            return;
        }
        // a library's or std's map of the library's keys, whose key order
        // runs none of the program's code, nor does fn (it keeps places):
        // core's key order with no test, its cost and frame (package 1560)
        ops->for_each_entry(p, &keeping, &graph_keep_entry, true);
    }

    bool graph_entries_own(GraphOpen& open, const void* p, const ValueOps* ops, void* ctx, EntryFn fn, GraphWalk walk) {
        if (walk == GraphWalk::core && ops->own_iteration && !graph_keys_run_program(ops)) [[likely]] {
            // fn runs none of the program's code, nor does the map's own
            // iteration of the library's keys: core's walk in its own order,
            // its cost and frame (package 1560)
            return ops->for_each_entry(p, ctx, fn, false);
        }
        if (walk == GraphWalk::gathered && !graph_keys_run_program(ops)) [[unlikely]] {
            // copied in its own order by std's iteration; a std map whose
            // keys' texts are the program's (an enum's to_text) keeps core's
            // checked walk below: its callbacks in its own order read no
            // value form (hash, equal, clone, cbor's count)
            return graph_gathered_entries(open, p, ops, ctx, fn, false);
        }
        // a node map's own order held: each entry with its node (DESIGN 1568)
        GraphNodeCall c{&open, p, ops, ctx, nullptr, fn, graph_places_of(ops)};
        return ops->for_each_entry_checked(p, &c, &graph_open_entry, EntryOrder::unsorted, graph_test_of(ops), &open);
    }

    bool graph_for_each(GraphOpen& open, const void* p, const ValueOps* ops, void* ctx, ElementFn fn, GraphWalk walk) {
        if (walk == GraphWalk::core) [[likely]] {
            return graph_for_each_plain(open, p, ops, ctx, fn);   // nothing of the program's code in fn
        }
        if (walk == GraphWalk::gathered) [[unlikely]] {
            return graph_gathered_elements(open, p, ops, ctx, fn);
        }
        if (!ops->for_each_checked) [[unlikely]] {
            return ops->for_each(p, ctx, fn);   // a fixed array: its elements stay where they lie, none erased
        }
        GraphNodeCall c{&open, p, ops, ctx, fn, nullptr, graph_places_of(ops)};   // a node container held: each element with its node (DESIGN 1568)
        return ops->for_each_checked(p, &c, &graph_open_element, graph_test_of(ops), &open);
    }

    bool graph_for_each_plain(GraphOpen& open, const void* p, const ValueOps* ops, void* ctx, ElementFn fn) {
        if (ops->own_iteration || !ops->for_each_checked) [[likely]] {
            // fn runs none of the program's code, nor does the iteration of a
            // container of the library's or std's: core's walk, its cost and
            // frame (package 1560)
            return ops->for_each(p, ctx, fn);
        }
        GraphNodeCall c{&open, p, ops, ctx, fn, nullptr};
        return ops->for_each_checked(p, &c, &graph_open_element, &graph_open_check, &open);   // a program's range: its iteration its code (no node)
    }

    bool GraphViews::leads(const ValueOps* ops, const void* v, bool viewed) {
        if (ops->kind == ValueKind::pointer) {
            return true;
        }
        viewed |= !_blocks.empty();   // an entry's view may be in force: a record read by another table than the type's
        return !graph_leaf(ops) && (viewed || _leadless_at(ops) != ops) && _leads(ops, v, viewed);
    }

    bool GraphViews::_leads(const ValueOps* top, const void* v, bool viewed) {
        struct Part {
            const ValueOps* o;
            const void* v;   // a value of the type, or null (none at hand)
        };
        constexpr int Parts = 64;   // looked at; every part pushed must lead to none
        Part stack[Parts + 1];
        size_t n = 0;
        int parts = 0;
        stack[n++] = Part{top, v};
        while (n) {
            const Part at = stack[--n];
            const ValueOps* const o = at.o;
            if (graph_leaf(o)) {
                continue;
            }
            switch (o->kind) {
                case ValueKind::optional:
                case ValueKind::sequence:
                case ValueKind::set:
                case ValueKind::fixed:
                case ValueKind::map:
                    if (++parts > Parts) {
                        return true;
                    }
                    stack[n++] = Part{o->inner(), nullptr};
                    continue;
                case ValueKind::tuple:
                    if (!at.v || (parts += int(std::min<size_t>(o->fixed_count, Parts))) >= Parts) {
                        return true;   // its parts' types are reached through a value
                    }
                    for (size_t i = 0; i < o->fixed_count; ++i) {
                        const ValueOps* e = nullptr;
                        const void* const part = o->element_of(at.v, i, &e);
                        stack[n++] = Part{e, part};
                    }
                    continue;
                case ValueKind::record: {
                    if (viewed || o->per_object) {
                        return true;
                    }
                    const MapperTable* t = root ? find_view(root, o) : nullptr;
                    if (!t) {
                        if (!o->default_view) {
                            return true;
                        }
                        open->ran();   // its first ask runs the type's default constructor and describe
                        t = o->default_view(nullptr, nullptr);
                    }
                    if (!t) {
                        return true;
                    }
                    if (writes_value_form(*t)) {
                        continue;   // what it gives says so itself
                    }
                    for (const MapperEntry& f : *t) {
                        if (f.flags & NoGet) {
                            continue;
                        }
                        const ValueOps* in = f.ops;
                        if (f.flags & GetsThrough) {
                            const MapperAccessor& a = t->accessors[f.accessor - 1];
                            if (!a.get_place) {
                                continue;   // what it gives says so itself
                            }
                            in = a.value_ops;
                        }
                        if ((f.flags & Viewed) || ++parts > Parts) {
                            return true;
                        }
                        stack[n++] = Part{in, at.v && !(f.flags & GetsThrough) ? f.at(at.v) : nullptr};
                    }
                    continue;
                }
                default:
                    return true;   // a pointer, a variant
            }
        }
        _leadless_at(top) = top;
        return false;
    }

    void graph_copied_elements(GraphViews& views, const void* p, const ValueOps* ops, const void*& first, size_t& n) {
        if (const GraphGiven* const given = views.kept()) [[unlikely]] {
            if (const GraphGiven::Slot* s = given->find(p, ops)) {
                first = s->value;
                n = s->count;
                return;
            }
        }
        tracked_ptr<const void> owner;
        views.gave = views.gave || views.leads(ops->inner(), nullptr, false);
        first = nullptr;
        n = 0;
        if (!ops->copy_elements) [[unlikely]] {
            throw std::logic_error("a graph walk: a range whose iterator gives its elements by value, which cannot be copied, where the walk keeps their places");
        }
        if (!ops->copy_elements(p, owner, first, n, &graph_open_check, views.open)) {
            first = nullptr;
            n = 0;
            return;
        }
        views.held->push_back(owner);   // to the walk's end, past every place kept in it
        if (GraphGiven* const given = views.kept()) [[unlikely]] {
            given->add(p, ops, first, n);
        }
    }

    std::atomic<uint64_t> GraphOpen::reads{0};
    std::atomic<bool> GraphOpen::counting{false};

    // Whether an open value is still where the walk opened it: its
    // container's count and its place, the optional engaged and its place,
    // the variant's alternative and its place, the node of a list's, a
    // set's or a map's element still linked
    bool GraphOpen::_same(const Entry& e) {
        switch (e.kind) {
            case Element: {
                const size_t n = e.ops->kind == ValueKind::fixed ? e.ops->fixed_count : e.ops->count(e.in);
                if (n != e.count || e.index >= n) {
                    return false;
                }
                const ValueOps* eo = nullptr;
                return e.ops->element_of(e.in, e.index, &eo) == e.at;
            }
            case Optional:
                return e.ops->has_value(e.in) && e.ops->value(e.in) == e.at;
            case Variant: {
                const ValueOps* a = nullptr;
                return e.ops->index(e.in) == e.index && e.ops->alternative(e.in, &a) == e.at;
            }
            case Node:
                return e.ops->held_in(e.in, e.at);   // core's word keeps the node's memory for the walk
            case Barrier:
                break;
        }
        return true;
    }

    void GraphOpen::_check() {
        // the Guarded values from the barrier up, then the Newest past them
        // and on down to the nearest two elements (the leaf's optionals and
        // variants and the element pair that holds them), at most Extension
        // more, outermost first in each (a value's place lies in the one
        // before it); between the two none (_gap, read again once one of
        // them is among the newest: _uncovered). The nodes of a list's, a
        // set's or a map's elements (DESIGN 1568) are read where they lie
        // among them, outermost first too (a node's container lies in the
        // value before it), and take no value's room: each range counts its
        // values as before and its nodes apart, at most as many as its
        // values may be, so the bounds the pages state for the values hold
        // whatever the nodes, and a test reads at most twice them
        const size_t n = _open.size();
        if (n - _barrier <= Guarded) [[likely]] {
            // as few under the object as Guarded values may be: the ranges
            // below take them all (the first ends at n, the newest is
            // empty), read here without counting them
            for (size_t k = _barrier; k < n; ++k) {
                if (!_same(_open[k])) [[unlikely]] {
                    _changed(k + 1 - _barrier);
                }
            }
            _gap = 0;
            if (counting.load(std::memory_order_relaxed)) [[unlikely]] {
                reads.fetch_add(n - _barrier, std::memory_order_relaxed);
            }
            _checked = _ran;
            return;
        }
        size_t end = _barrier;
        for (size_t values = 0, nodes = 0; end < n; ++end) {
            if (_open[end].kind == Node) {
                if (++nodes > Guarded) {
                    break;
                }
            } else if (++values > Guarded) {
                break;
            }
        }
        size_t newest = n;
        size_t taken = 0;
        size_t nodes = 0;
        size_t elements = 0;
        while (newest > end) {
            if (taken >= Newest && (elements >= 2 || taken == Newest + Extension)) {
                break;   // a node below the last value read lies in a value not read
            }
            const Entry& e = _open[newest - 1];
            if (e.kind == Node) {
                if (nodes == Newest + Extension) {
                    break;
                }
                ++nodes;
            } else {
                ++taken;
                elements += e.kind == Element;
            }
            --newest;
        }
        size_t k = _barrier;
        for (; k < end; ++k) {
            if (!_same(_open[k])) [[unlikely]] {
                _changed(k + 1 - _barrier);
            }
        }
        for (k = newest; k < n; ++k) {
            if (!_same(_open[k])) [[unlikely]] {
                _changed(end - _barrier + k + 1 - newest);
            }
        }
        _gap = newest > end ? newest : 0;
        if (counting.load(std::memory_order_relaxed)) [[unlikely]] {
            reads.fetch_add(end - _barrier + n - newest, std::memory_order_relaxed);   // one add a test, not one an entry
        }
        _checked = _ran;
    }

    void GraphOpen::_uncovered() noexcept {
        const size_t n = _open.size();
        if (n <= _barrier + Guarded) {
            _gap = 0;   // every value the test left unread is closed
            return;
        }
        size_t at = n;
        for (size_t values = 0; at > _barrier && values < Newest;) {
            --at;
            values += _open[at].kind != Node;
        }
        if (at < _gap) {
            _checked = _ran - 1;
            _gap = 0;
        }
    }

    void GraphOpen::_changed(size_t read) {
        if (counting.load(std::memory_order_relaxed)) {
            reads.fetch_add(read, std::memory_order_relaxed);
        }
        throw std::logic_error(std::string(_tool) + ": a container was changed by the program's code while it was walked");
    }

    void GraphHeld::_spill(const tracked_ptr<const void>& p) {
        if (_more.capacity() == 0) {
            _more.reserve(64);
        }
        _more.push_back(p);
    }

    void GraphHeld::copies(const tracked_ptr<const void>& owner, void* first, size_t n, size_t stride, const ValueOps* ops) {
        push_back(owner);
        _copied.push_back(Copied{static_cast<unsigned char*>(first), n, stride, ops});
    }

    void GraphHeld::_give_back() noexcept {
        for (const Copied& c : _copied) {
            for (size_t i = 0; i < c.n; ++i) {
                c.ops->clear(c.first + i * c.stride);
            }
        }
    }

    const void* GraphCopied::of(const void* e) {
        if (places) [[unlikely]] {
            if (at == count) {
                return passing ? none() : e;   // past the count: as _copy has it
            }
            const void*& place = places[at++];
            if (!made) {
                place = _copy(e);
            }
            return place ? place : e;   // (fewer were there when the copies were made)
        }
        return _copy(e);
    }

    const void* GraphCopied::_copy(const void* e) {
        if (!left) [[unlikely]] {
            return passing ? none() : e;
        }
        uint32_t depth = 0;
        if (!copy_plain(next, e, ops, depth)) [[unlikely]] {
            return passing ? none() : e;
        }
        const void* at = next;
        next += stride;
        --left;
        return at;
    }

    // How many elements the iteration of a container of the program's own
    // gives, whose size() may say any number
    static size_t graph_counted(GraphOpen& open, const void* p, const ValueOps* ops) {
        size_t n = 0;
        if (ops->kind == ValueKind::map) {
            ops->for_each_entry_checked(p, &n, [](void* c, std::string_view, const void*, const void*) {
                ++*static_cast<size_t*>(c);
                return true;
            }, EntryOrder::unsorted, graph_test_of(ops), &open);
        } else {
            ops->for_each_checked(p, &n, [](void* c, const void*, const void*) {
                ++*static_cast<size_t*>(c);
                return true;
            }, graph_test_of(ops), &open);
        }
        return n;
    }

    const void* GraphCopied::none() {
        throw std::logic_error("a graph walk: a container whose iterator gives its elements by value or in a place of its own, where the walk keeps them and has no copy of them");
    }

    // Whether copy_plain may take a value of the type
    static bool graph_plain_kind(const ValueOps* ops) noexcept {
        switch (ops->kind) {
            case ValueKind::boolean:
            case ValueKind::signed_integer:
            case ValueKind::unsigned_integer:
            case ValueKind::floating:
            case ValueKind::string:
            case ValueKind::enumeration:
            case ValueKind::optional:
            case ValueKind::tuple:
            case ValueKind::fixed:
            case ValueKind::sequence:
                return true;
            default:
                return false;   // a record, a pointer, a variant: kept by its place or its object
        }
    }

    // Whether graph_copies copies them for a view's sake
    static bool graph_copied(const void* p, const ValueOps* ops, const ViewLink* chain) {
        if (!graph_plain_kind(ops->inner()) || !ops->own_iteration || !ops->stage || ops->elements_by_value) {
            return false;   // a program's own container: its iteration its code, the stated limit
        }
        return viewed_inside(p, ops, chain, &graph_view_find) == ViewedInside::yes;
    }

    bool graph_copies(GraphViews& views, const void* p, const ValueOps* ops, const ViewLink* chain, GraphCopied& to) {
        const ValueOps* in = ops->inner();
        if (!ops->own_iteration) [[unlikely]] {
            if (graph_places_of(ops) != GraphPlaces::unknown || graph_places(*views.open, p, ops) != GraphPlaces::passing) {
                return false;   // core's copies; places of their own, or a pointer's object
            }
            if (!graph_plain_kind(in) || !ops->stage) {
                GraphCopied::none();
            }
            to.passing = true;
        } else if (!graph_copied(p, ops, chain)) {
            return false;
        }
        GraphGiven* const given = views.kept();
        if (given) [[unlikely]] {
            if (const GraphGiven::Slot* s = given->find(p, ops)) {
                to.places = const_cast<const void**>(static_cast<const void* const*>(s->value));
                to.count = s->count;
                to.made = true;
                return true;
            }
        }
        const size_t n = to.passing ? graph_counted(*views.open, p, ops) : ops->count(p);
        tracked_ptr<const void> owner;
        to.next = static_cast<unsigned char*>(ops->stage(n, owner));
        to.left = n;
        to.stride = ops->stage_stride;
        to.ops = in;
        views.held->copies(owner, to.next, n, to.stride, in);
        if (given) [[unlikely]] {
            to.places = given->list(p, ops, n);
            to.count = n;
        }
        return true;
    }

    bool GraphViews::_apart(const void* a, const void* b, const ValueOps* ops, const ViewLink* chain) {
        if (ops->elements_by_value) {
            return graph_walk_code(*this, a, ops, chain, false) != GraphWalk::core;   // (else no getter is asked at them)
        }
        if (ops->key_order == KeyOrderForm::copied) {
            // a map of the program's own without find: in its keys' order core
            // gives copies it destroys (of numbers and texts no getter is
            // asked, and of a pointer its object is). By the entries' own
            // places, then, where they have any: else the copies are all
            // there is, and nothing is kept at a place in them
            if (ops->inner()->kind == ValueKind::pointer || (!chain && graph_leaf(ops->inner()))) {
                return false;
            }
            const GraphPlaces places = graph_places(*open, a, ops);
            return (places == GraphPlaces::unknown && b ? graph_places(*open, b, ops) : places) == GraphPlaces::lasting;
        }
        return chain && (graph_copied(a, ops, chain) || (b && graph_copied(b, ops, chain)));
    }

    void GraphCount::walk(const void* p, const ValueOps* ops) {
        _by_places = graph_walks_by_places;
        _visit(p, ops, views.root);
        _run(0);
    }

    void GraphCount::_run(size_t bottom) {
        GraphOpen& open = *views.open;
        while (_todo.size() > bottom) {
            const size_t top = _todo.size() - 1;
            const Todo next = _todo[top];
            if (next.index == Close) {
                _todo.resize(top);
                open.close(size_t(reinterpret_cast<uintptr_t>(next.p)));
                continue;
            }
            if (next.index == Whole || next.index == Object) {
                _todo.resize(top);
                const bool object = next.index == Object;
                if (!object) {
                    open.check();   // the value's place: under the open values (an object is held)
                }
                _visit(next.p, next.ops, next.views, object);
                continue;
            }
            // a vector's, a deque's or a fixed array's next element: the one
            // before closed (nothing reads it again), the open values read
            // again if the program's code ran, the count read again
            if (next.index > 0 && open.top_element(next.p, next.index - 1)) {
                open.close(1);
            }
            open.check();
            const size_t n = next.ops->kind == ValueKind::fixed ? next.ops->fixed_count : next.ops->count(next.p);
            if (next.index >= n) {
                _todo.resize(top);
                continue;
            }
            _todo[top].index = next.index + 1;
            const ValueOps* eo = nullptr;
            const void* e = next.ops->element_of(next.p, next.index, &eo);
            // open while what it pushes is walked: the program's code there
            // may move it (a pointer's object is held, a leaf read once)
            if (!graph_reread(eo)) {
                _part(e, eo, next.views);
                continue;
            }
            open.element(next.p, next.ops, next.index, e, n);
            _part(e, eo, next.views);
            if (_todo.size() == top + 1) {
                open.close(1);   // nothing of it left to read
            }
        }
    }

    void GraphCount::_visit(const void* p, const ValueOps* ops, const ViewLink* chain, bool object) {
        GraphOpen& open = *views.open;
        // what this visit opens (the object's barrier, the optionals'
        // values), closed by a todo under the parts it pushes, pushed only
        // when it opened any
        size_t opened = object && open.object() ? 1 : 0;
        for (;;) {
            if (ops->kind == ValueKind::pointer) {
                if (!ops->has_value(p)) {
                    break;
                }
                const void* o = ops->value(p);
                const uint32_t type = views.types->of(ops->inner());
                if (counts.meet(o, type) > 0) {
                    break;   // seen: shared or a cycle, not walked again
                }
                if (written && !written->enters(o, type)) [[unlikely]] {
                    break;
                }
                views.hold(p, ops);
                p = o;
                ops = ops->inner();
                chain = views.root;   // an object: under the call's view alone
                opened += open.object() ? 1 : 0;
                continue;
            }
            if (ops->kind == ValueKind::optional) {
                if (!ops->has_value(p)) {
                    break;
                }
                const void* v = ops->value(p);
                if (graph_reread(ops->inner())) {
                    open.optional(p, ops, v);
                    ++opened;
                }
                p = v;
                ops = ops->inner();
                continue;
            }
            if (const MapperTable* t = graph_form_inside(chain, ops)) [[unlikely]] {
                // a value form over a number, a text, a pair: what it gives
                const ValueOps* o = nullptr;
                const ViewLink* below = chain;
                p = graph_value_form(views, *t, p, ops, o, below);
                open.check();
                ops = o;
                chain = below;
                continue;
            }
            if (!opened) [[likely]] {
                _parts_of(p, ops, chain);
                return;
            }
            const size_t mark = _todo.size();
            _todo.push_back(Todo{reinterpret_cast<const void*>(uintptr_t(opened)), nullptr, nullptr, Close});
            _parts_of(p, ops, chain);
            if (_todo.size() == mark + 1) {
                _todo.resize(mark);   // nothing pushed: closed at once
                break;
            }
            return;
        }
        open.close(opened);
    }

    void GraphCount::_parts_of(const void* p, const ValueOps* ops, const ViewLink* chain) {
        switch (ops->kind) {
            case ValueKind::sequence:
            case ValueKind::fixed:
            case ValueKind::set:
            case ValueKind::map:
                if (graph_leaf(ops->inner()) && !graph_form_inside(chain, ops->inner())) {
                    return;   // numbers, strings: no pointer inside
                }
                if (graph_indexed(ops)) {
                    _todo.push_back(Todo{p, ops, chain, 0});
                } else {
                    _inside(p, ops, chain);
                }
                return;
            default:
                if (graph_leaf(ops)) {
                    return;
                }
        }
        if (ops->kind == ValueKind::record) {
            _record(p, ops, chain);
            return;
        }
        if (ops->kind == ValueKind::variant) {
            // its alternative: open while its parts are walked
            const ValueOps* a = nullptr;
            const void* v = ops->alternative(p, &a);
            if (!v) {
                return;
            }
            const size_t mark = _todo.size();
            _todo.push_back(Todo{reinterpret_cast<const void*>(uintptr_t(1)), nullptr, nullptr, Close});
            views.open->variant(p, ops, ops->index(p), v);
            _part(v, a, chain);
            if (_todo.size() == mark + 1) {
                views.open->close(1);
                _todo.resize(mark);
            }
            return;
        }
        // a tuple's elements: parts of the value
        graph_parts(views, p, ops, chain, [&](const GraphPart& part) {
            _part(part.value, part.ops, part.views);
            return true;
        });
    }

    SGCL_NOINLINE void GraphCount::_inside(const void* p, const ValueOps* ops, const ViewLink* chain) {
        struct Ctx {
            GraphCount* c;
            const ValueOps* in;
            const ViewLink* views;
            GraphCopied* copied;
        } ctx{this, ops->inner(), chain, nullptr};
        GraphOpen& open = *views.open;
        if (!graph_by_calls(_by_places) || views.apart(p, ops, chain)) {
            // past the stack, or elements at no place of their own where
            // what is given there is kept (a text of diff_fields'): each
            // element put on the stack, a pointer
            // element's object counted and held at once (its place not
            // kept), an element by value by its place (the stated limit;
            // one a range's iterator gives by value by the place of the
            // walk's copy of it).
            // _part runs none of the program's code: core's walk in the
            // container's own order, but where the keys' texts or the
            // container's iteration are the program's (core's checked walk,
            // the open values' test after each of its calls)
            GraphCopied copied;
            if ((chain || !ops->own_iteration) && graph_copies(views, p, ops, chain, copied)) [[unlikely]] {
                ctx.copied = &copied;   // elements a value form reads, or at no place that stays
            }
            if (ops->kind == ValueKind::map) {
                if (views.kept() && ctx.copied) [[unlikely]] {
                    // the copies are the text's too, which keeps them in its order
                    graph_entries_kept(views, p, ops, ctx.copied, &ctx, [](void* c, std::string_view, const GraphKeptPart& value) {
                        auto* x = static_cast<Ctx*>(c);
                        x->c->_part(value.at, x->in, x->views);   // (a copy: no pointer's object)
                    });
                } else {
                    graph_entries_own(open, p, ops, &ctx, [](void* c, std::string_view, const void* v) {
                        auto* x = static_cast<Ctx*>(c);
                        x->c->_part(x->copied ? x->copied->of(v) : v, x->in, x->views);
                        return true;
                    }, GraphWalk::core);
                }
                return;
            }
            if (ops->elements_by_value) [[unlikely]] {
                // a range whose iterator gives its elements by value: the
                // place of each is a temporary's, gone when its step ends,
                // so the walk's copies (held to its end) go on the stack
                // instead (DESIGN 1624, round 2)
                const void* first = nullptr;
                size_t n = 0;
                graph_copied_elements(views, p, ops, first, n);
                const auto* e = static_cast<const unsigned char*>(first);
                for (size_t i = 0; i < n; ++i, e += ops->stage_stride) {
                    _part(e, ctx.in, chain);
                }
                return;
            }
            graph_for_each_plain(open, p, ops, &ctx, [](void* c, const void* e) {
                auto* x = static_cast<Ctx*>(c);
                x->c->_part(x->copied ? x->copied->of(e) : e, x->in, x->views);
                return true;
            });
            return;
        }
        // each element walked by a call, which may run the program's code (a
        // getter, a value form, a describe): core's checked walk, a node
        // container's nodes held for the call, an element erased meanwhile
        // passed over, one added not given, the open values read again after
        // each element (the container lies under them) and after each key's
        // text of the program's, before core goes on (package 1560); where
        // the table shows no read of the elements runs any, core's walk
        const GraphWalk walk = graph_walk_code(views, p, ops, chain, false);
        if (ops->kind == ValueKind::map) {
            graph_entries_own(open, p, ops, &ctx, [](void* c, std::string_view, const void* v) {
                auto* x = static_cast<Ctx*>(c);
                x->c->views.open->check();
                const size_t bottom = x->c->_todo.size();
                x->c->_part(v, x->in, x->views);
                x->c->_run(bottom);
                return true;
            }, walk);
            return;
        }
        graph_for_each(open, p, ops, &ctx, [](void* c, const void* e) {
            auto* x = static_cast<Ctx*>(c);
            const size_t bottom = x->c->_todo.size();
            x->c->_part(e, x->in, x->views);
            x->c->_run(bottom);
            return true;
        }, walk);
    }

    SGCL_NOINLINE void GraphCount::_record(const void* p, const ValueOps* ops, const ViewLink* chain) {
        GraphOpen& open = *views.open;
        field_list list;
        // a record without a table (no describe, no view) has no parts to
        // count: what walks it after the count fails on it, in its own way
        // (CBOR's unsupported_value, debug_string's type name)
        const MapperTable* t = graph_record_table(views, p, ops, chain, list);
        if (!t) {
            return;
        }
        open.check();
        if (writes_value_form(*t)) {
            const ValueOps* o = nullptr;
            const ViewLink* below = chain;
            const void* v = graph_value_form(views, *t, p, ops, o, below);
            open.check();
            _part(v, o, below);
            return;
        }
        for (const MapperEntry& f : *t) {
            if (f.flags & NoGet) {
                continue;
            }
            const ValueOps* o = nullptr;
            open.check();
            const void* v = graph_entry(views, *t, f, p, o);
            open.check();
            _part(v, o, graph_below(views, chain, *t, f));
        }
    }

    const MapperTable* graph_record_table(GraphViews& gv, const void* p, const ValueOps* ops, const ViewLink* views, field_list& scratch) {
        // a view's table runs nothing of the program; a type's own (its
        // describe, object by object) does
        if (!(views && find_view(views, ops)) && ops->default_view) {
            gv.open->ran();
        }
        return record_table(p, ops, views, scratch);
    }

    const MapperTable& graph_table(GraphViews& gv, const void* p, const ValueOps* ops, const ViewLink* views, field_list& scratch) {
        const MapperTable* t = graph_record_table(gv, p, ops, views, scratch);
        if (!t) {
            throw invalid_argument(no_view_message(ops));
        }
        return *t;
    }

    const MapperTable& graph_table(const void* p, const ValueOps* ops, const ViewLink* views, field_list& scratch) {
        const MapperTable* t = record_table(p, ops, views, scratch);
        if (!t) {
            throw invalid_argument(no_view_message(ops));
        }
        return *t;
    }

    void GraphViews::bind(GraphHeld& h, const char* tool) noexcept {
        held = &h;
        _open.set_tool(tool);
    }

    bool GraphViews::_ask_formed(const void* p, const ValueOps* ops, const ViewLink* at) {
        field_list list;
        const MapperTable& fs = graph_table(*this, p, ops, at, list);
        bool any = false;
        for (const MapperEntry& f : fs) {
            any = any || graph_formed(at, f.ops);
        }
        if (!ops->per_object) {   // a type described object by object: other fields in another
            _formed_at(ops) = Formed{ops, reinterpret_cast<uintptr_t>(at) | uintptr_t(any)};
        }
        return any;
    }

    const ViewLink* GraphViews::link(const ValueOps* of, const MapperTable* table, const ViewLink* up) {
        if (_used == Block) {
            _blocks.push_back(std::make_unique<ViewLink[]>(Block));
            _used = 0;
        }
        ViewLink& l = _blocks.back()[_used++];
        l = ViewLink{of, table, up};
        return &l;
    }

    const void* GraphViews::keep(tracked_ptr<const void> value) {
        const void* p = value.get();
        held->push_back(value);
        return p;
    }

    // What a getter or a value form gives for p, kept for the walk
    static const void* graph_given(GraphViews& gv, const MapperAccessor& a, const void* p, bool viewed) {
        const void* v = gv.keep(a.hold(a.get_fn, p));
        gv.gave = gv.gave || gv.leads(a.value_ops, v, viewed);
        if (GraphGiven* const given = gv.kept()) [[unlikely]] {
            given->add(p, &a, v);
        }
        return v;
    }

    const void* graph_through(GraphViews& gv, const MapperTable& t, const MapperEntry& e, const void* p, const ValueOps*& ops) {
        const MapperAccessor& a = t.accessors[e.accessor - 1];
        ops = a.value_ops;
        if (a.get_place) {
            gv.open->ran();
            return a.get_place(a.get_fn, p);   // a member a pointer names, of a class whose offsets are not fixed: in the object itself
        }
        if (GraphGiven* const given = gv.kept()) [[unlikely]] {
            if (const GraphGiven::Slot* s = given->find(p, &a)) {
                return s->value;
            }
        }
        gv.open->ran();   // the program's getter
        if (!a.hold) {
            throw invalid_argument("the entry \"" + std::string(e.name) + "\" gives a value the tools over object graphs cannot keep (it cannot be copied)");
        }
        return graph_given(gv, a, p, (e.flags & Viewed) != 0);
    }

    const void* graph_value_form(GraphViews& gv, const MapperTable& t, const void* p, const ValueOps* record, const ValueOps*& ops, const ViewLink*& views) {
        const MapperAccessor& a = *t.value_form;
        ops = a.value_ops;
        views = gv.link(record, nullptr, views);   // its own value: plain
        if (GraphGiven* const given = gv.kept()) [[unlikely]] {
            if (const GraphGiven::Slot* s = given->find(p, &a)) {
                return s->value;
            }
        }
        gv.open->ran();   // the program's value form
        if (!a.hold) {
            throw invalid_argument("a value form of " + std::string(record->type) + " the tools over object graphs cannot keep (it cannot be copied)");
        }
        return graph_given(gv, a, p, false);
    }
}

namespace sgcl::inline v1::encoding::detail {
    void GraphCount::walk_root(const void* p, const ValueOps* ops) {
        walk_part(p, ops, views.root);
    }

    void GraphCount::walk_part(const void* p, const ValueOps* ops, const ViewLink* chain) {
        const bool object = graph_is_object_part(ops);
        if (object) {
            if (!p) {
                return;
            }
            ops = graph_untagged(ops)->inner();
            chain = views.root;   // an object: under the call's view alone
        }
        if (object || ops->kind != ValueKind::pointer) {
            (void)counts.meet(p, views.types->of(ops));   // the value: one way to it
        }
        if (object && written && !written->enters(p, views.types->of(ops))) [[unlikely]] {
            return;
        }
        _by_places = graph_walks_by_places;
        _visit(p, ops, chain, object);
        _run(0);
    }
}

namespace sgcl::inline v1::encoding::detail {
    uint32_t GraphTypes::find(const std::type_info& type) const noexcept {
        for (size_t i = 0; i < _cap; ++i) {
            if (_slots[i].ops && same_type(*_slots[i].ops->type_id, type)) {
                return _slots[i].index;
            }
        }
        return None;
    }

    const ValueOps* GraphTypes::ops_of(uint32_t index) const noexcept {
        size_t i = 0;
        while (!_slots[i].ops || _slots[i].index != index) {
            ++i;
        }
        return _slots[i].ops;
    }

    SGCL_NOINLINE uint32_t GraphTypes::_add(const ValueOps* ops) {
        uint32_t index = _next;
        for (size_t i = 0; i < _cap; ++i) {
            if (_slots[i].ops && same_ops(_slots[i].ops, ops)) {
                index = _slots[i].index;   // another image's table of a type met
                break;
            }
        }
        _next += index == _next;
        assert(_next < uint32_t(1) << Bits);
        if ((_n + 1) * 4 > _cap * 3) {
            const size_t old = _cap;
            const Slot* from = _slots;
            auto more = std::make_unique<Slot[]>(old * 2);
            _cap = old * 2;
            _slots = more.get();
            for (size_t i = 0; i < old; ++i) {
                if (from[i].ops) {
                    _at(from[i].ops) = from[i];
                }
            }
            _more = std::move(more);
        }
        _at(ops) = Slot{ops, index};
        ++_n;
        return index;
    }

    void GraphPairTable::erase(size_t i) noexcept {
        const size_t m = _cap - 1;
        for (size_t j = (i + 1) & m; _slots[j].x; j = (j + 1) & m) {
            // a slot of the run after the hole moves into it when
            // its home is not between the hole and itself
            const size_t home = _home(_slots[j].x, _slots[j].y);
            if (((j - home) & m) >= ((j - i) & m)) {
                _slots[i] = _slots[j];
                i = j;
            }
        }
        _slots[i].x = nullptr;
        --_n;
    }

    void GraphPairTable::clear() noexcept {
        _slots.reset();
        _cap = _n = 0;
    }

    size_t GraphPairTable::objects() const {
        // a bit for each object's hash: at least 16 bits a pair, so at most
        // an eighth as many objects as bits, and one in 16 of them, as a
        // rule, on a bit another has. The bits are set without a branch, an
        // empty slot setting none, and counted after: 0.5 to 0.8 of the time
        // of a test of each object's bit, from 4 500 objects up
        const size_t bits = std::bit_ceil(std::max(_n * 16, size_t(64)));
        const auto seen = std::make_unique<uint64_t[]>(bits / 64);
        const int shift = 64 - std::countr_zero(bits);
        // two multiplications with a fold between: objects lie at equal
        // distances in runs of pages, and one alone keeps such a pattern in
        // the bits it is cut to, where two runs may fall on one another
        const auto bit = [shift](const void* p, uint64_t t) noexcept {
            uint64_t h = (uint64_t(reinterpret_cast<uintptr_t>(p)) + t) * 0x9E3779B97F4A7C15ull;
            h = (h ^ (h >> 32)) * 0xff51afd7ed558ccdull;
            return h >> shift;
        };
        for (size_t i = 0; i < _cap; ++i) {
            const Slot& s = _slots[i];
            const uint64_t used = s.x != nullptr, t = uint64_t(s.type) * 2;
            const uint64_t x = bit(s.x, t), y = bit(s.y, t + 1);
            seen[size_t(x / 64)] |= used << (x % 64);
            seen[size_t(y / 64)] |= used << (y % 64);
        }
        size_t n = 0;
        for (size_t i = 0; i < bits / 64; ++i) {
            n += size_t(std::popcount(seen[i]));
        }
        return n;
    }

    SGCL_NOINLINE void GraphPairTable::_grow() {
        const size_t old = _cap;
        std::unique_ptr<Slot[]> slots = std::move(_slots);
        _cap = old ? old * 2 : 16;
        _slots = std::make_unique<Slot[]>(_cap);
        for (size_t i = 0; i < old; ++i) {
            if (slots[i].x) {
                _slots[_probe(slots[i].x, slots[i].y, uint32_t(slots[i].type))] = slots[i];
            }
        }
    }

    SGCL_NOINLINE void GraphMeetings::_begin() {
        _of.reset(new Counts);
    }

    void GraphMeetings::clear() noexcept {
        _of.reset();
    }

    // How often the object was met before, to 15
    SGCL_INLINE_HOT size_t GraphMeetings::Counts::meet(uint64_t word) noexcept {
        uint64_t& at = slots[slot(word)];
        if (!at) {
            at = word;
            ++n;
        }
        const size_t met = size_t(at & Met);
        at += met < Met;
        ++reached[met];
        return met;
    }

    void GraphMeetings::count() {
        Counts& c = *_of;
        if ((c.n + c.count) * 4 > c.cap * 3) {
            const size_t old = c.cap;
            const std::unique_ptr<uint64_t[]> slots = std::move(c.slots);
            c.cap = old ? old * 2 : 2 * Most;
            c.slots = std::make_unique<uint64_t[]>(c.cap);
            for (size_t i = 0; i < old; ++i) {
                if (slots[i]) {
                    c.slots[c.slot(slots[i] & ~Met)] = slots[i];
                }
            }
        }
        size_t before = 0;   // the pair's first object was
        for (size_t i = 0; i < c.count; ++i) {
            const uint64_t word = c.noted[i];
            const size_t met = c.meet(word);
            if (word & Second) {
                ++c.both[std::min(met, before)];
                c.second_again += met != 0;
            } else {
                ++c.pairs;
                c.again += met != 0;
                before = met;
            }
        }
        c.count = 0;
        c.due = std::max(Most - std::min(Most, c.again), Most / 8);
    }

    bool GraphMeetings::often() const noexcept {
        size_t pairs = _of->both[Met];
        for (size_t t = Met - 1; t; --t) {
            pairs += _of->both[t];
            if (pairs >= 4 * _of->reached[t] + Most) {
                return true;
            }
        }
        return false;
    }

    void GraphWritten::begin(size_t change) noexcept {
        _change = change;
        _again = 0;
        references = false;
    }

    size_t GraphWritten::_slot(const void* object, uint32_t type) const noexcept {
        uint64_t h = uint64_t(reinterpret_cast<uintptr_t>(object));
        h ^= h >> 33;
        h *= 0xff51afd7ed558ccdull;
        h ^= h >> 33;
        size_t i = size_t(h) & (_cap - 1);
        while (_slots[i] && (_entries[_slots[i] - 1].object != object || _entries[_slots[i] - 1].type != type)) {
            i = (i + 1) & (_cap - 1);
        }
        return i;
    }

    auto GraphWritten::_find(const void* object, uint32_t type) const noexcept -> const Entry* {
        if (!_cap) {
            return nullptr;
        }
        const uint32_t at = _slots[_slot(object, type)];
        return at ? &_entries[at - 1] : nullptr;
    }

    bool GraphWritten::enters(const void* object, uint32_t type) noexcept {
        const Entry* e = _find(object, type);
        if (!e) {
            return true;
        }
        if (references) {
            return false;
        }
        _again += e->own;
        return _again <= _left();
    }

    bool GraphWritten::admit() noexcept {
        const bool fits = _again <= _left();
        _again = 0;   // counted as they are written from here on
        if (!fits) {
            _spent = _first + Free;
            references = true;
        }
        return fits;
    }

    size_t GraphWritten::change_of(const void* object, uint32_t type) const noexcept {
        const Entry* e = _find(object, type);
        return e && e->change != _change ? size_t(e->change) : None;
    }

    void GraphWritten::wrote(const void* object, uint32_t type, size_t own, bool again) {
        own = std::max<size_t>(own, 1);
        const bool known = _find(object, type) != nullptr;
        if (known || again) {
            _again += own;
        }
        if (known) {
            return;
        }
        _entries.push_back(Entry{object, type, _change, own});
        if (_entries.size() * 4 > _cap * 3) {
            _cap = _cap ? _cap * 2 : 16;
            _slots = std::make_unique<uint32_t[]>(_cap);
            for (size_t i = 0; i + 1 < _entries.size(); ++i) {
                _slots[_slot(_entries[i].object, uint32_t(_entries[i].type))] = uint32_t(i + 1);
            }
        }
        _slots[_slot(object, type)] = uint32_t(_entries.size());
    }

    void GraphWritten::end(size_t n) noexcept {
        _first += n - std::min(_again, n);
        _spent = std::min(_spent + _again, _first + Free);
        _again = 0;
    }

    size_t GraphPath::at(size_t end, size_t index) {
        char digits[20];
        char* const last = std::to_chars(digits, digits + sizeof digits, index).ptr;
        return at(end, std::string_view(digits, size_t(last - digits)));
    }

    SGCL_NOINLINE void GraphPath::_leave(size_t end) noexcept {
        for (size_t i = end; i < _common; ++i) {
            _up += _text[i] == '/';   // (one in a step is ~1)
        }
        _common = end;
    }

    SGCL_NOINLINE void GraphPath::_escape(size_t end, std::string_view step) {
        _text.resize(end + 1);
        for (const char c : step) {
            if (c == '~' || c == '/') {
                _text.push_back('~');
                _text.push_back(c == '~' ? '0' : '1');
            } else {
                _text.push_back(c);
            }
        }
    }

    string GraphPath::named(size_t end, std::string_view what, size_t index) {
        if (end < _common) {
            _leave(end);
        }
        const std::string_view path(_text.data(), end);
        const size_t common = std::exchange(_common, end), up = std::exchange(_up, 0);
        if (end > graph_bounds.whole_path) [[unlikely]] {
            if (end <= graph_bounds.long_paths && _long <= graph_bounds.long_paths - end) {
                _long += end;
            } else if (index) {
                std::string from = "#(";
                from += what;
                from += ' ';
                from += std::to_string(index - 1);
                if (up) {
                    from += ", " + std::to_string(up) + " up";
                }
                from += ")#";
                if (from.size() < common) {   // (else the path has no more new characters than that)
                    from += path.substr(common);
                    return string(from);
                }
            }
        }
        return string(path);
    }

    SGCL_NOINLINE void GraphPassed::_grow() {
        _cap = _cap ? _cap * 2 : Inline;
        if (_cap == Inline) {
            std::fill_n(_first, 2 * Inline, uint64_t(0));
        } else {
            _more = std::make_unique<uint64_t[]>(2 * _cap);
            _slots = _more.get();
        }
        for (size_t i = 0; i < _pairs.size(); ++i) {
            const Pair& p = _pairs[i];
            const bool of[2] = {p.of_x, p.of_y};
            for (size_t side = 0; side < 2; ++side) {
                if (of[side]) {
                    (void)_find(side, side ? p.y : p.x, p.type);
                    _slots[_at[side]] = _word[side] | (i + 1);
                }
            }
        }
    }

    void GraphCounts::_grow() {
        const size_t old = _cap;
        auto keys = std::move(_keys);
        auto vals = std::move(_vals);
        _cap = old ? old * 2 : 64;
        _keys = std::make_unique<const void*[]>(_cap);
        _vals = std::make_unique_for_overwrite<uint32_t[]>(_cap);
        for (size_t i = 0; i < old; ++i) {
            if (keys[i]) {
                const size_t j = _slot(keys[i], vals[i] >> CountBits);
                _keys[j] = keys[i];
                _vals[j] = vals[i];
            }
        }
    }
}
