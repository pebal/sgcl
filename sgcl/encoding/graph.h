//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/frame_stack.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/field_list.h>
#include <sgcl/encoding/error.h>
#include <sgcl/core/mapper.h>
#include <sgcl/encoding/detail/graph.h>
#include <sgcl/core/detail/small_vector.h>
#include <sgcl/core/map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>

#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The operations of the types and their tables are core's (core/detail/value_ops.h)
namespace sgcl::inline v1::encoding::detail {
    using namespace sgcl::detail;
}

// Tools over the description of a program's types (describe(field_list&)),
// for any value of one, its object graph whole: shared objects and cycles
// are no trouble for any of them.
//
//     deep_equal(a, b)    the same values, through every pointer; a cycle
//                         equal to a cycle of the same values
//     deep_hash(v)        a hash equal for deep_equal values of the same
//                         shape (a tree, a DAG, the same cycles)
//     debug_string(v)     {name: "Ala", manager: #1={..., report: #1#}}: an
//                         object reached twice marked #n= and referred to #n#
//     diff_fields(a, b)   /manager/name: "Ola" → "Ela", each change by its path
//     clone(v)            a deep copy, shared objects shared in the copy and
//                         cycles cycles
//     validate(v)         every field's constraints (min, max, length,
//                         pattern, one_of) and required() pointers, each
//                         failure by its path
//
// What Go's reflect.DeepEqual is, but for cycles, which it follows forever
// on some graphs, and Python's and Java's printing, which recurse until the
// stack is gone.
//
// What the walks do not catch (each tool's page says more): a change the
// program's code makes to an open value past those a test reads (the 16
// nearest the object a pointer led to, the 4 newest and, past them, down to
// the nearest two elements, at most 16 more): a change made in place there
// is read on from its old place until the walk closes back to it, while a
// holder there that the program's code destroys (an element erased at or
// before the open one, its container emptied or moved to a new buffer, an
// optional reset, a variant switched) leaves the newest values inside
// destroyed objects, the next test reads through them, and the behaviour is
// undefined (the process may end): what lifts it is a change of core (an
// element handed out with its owner), not a longer test; an element of a
// list, a set or a map the
// program's code erases while that container's iteration has it open; and
// the operations of a container type the program writes itself (its
// begin(), size(), iterator), which core reaches as it reaches the library's,
// so they are not counted as the program's code. Lifting the last two takes
// core's operations telling the walk.
namespace sgcl::inline v1::encoding {
    // A change of diff_fields: where, and the two values as debug_string
    // writes them ("(none)" for a value not there). path: a JSON Pointer, ""
    // the value itself; a long one, once the long ones of a result are many,
    // begins at an earlier change, "#(change 12, 2 up)#/next/v": the path of
    // the result's change 12 without its last two steps, then /next/v. Such a
    // text is no JSON Pointer, and reads as none
    struct field_change {
        string path;
        string before;
        string after;
    };

    template<class T>
    bool deep_equal(const T& a, const T& b);

    template<class T>
    size_t deep_hash(const T& value);

    template<class T>
    string debug_string(const T& value);

    template<class T>
    vector<field_change> diff_fields(const T& before, const T& after);

    template<class T>
    T clone(const T& value);

    template<class T>
    vector<error> validate(const T& value);

    // The same through a view of T (the value a T, or one holding Ts): each
    // T by the view's entries. An entry's own view holds down to the first
    // pointer; the objects pointers lead to are walked under the call's
    // view alone (an object reached from two places is one object)
    template<class V, class T>
    bool deep_equal(const V& a, const V& b, const mapper_view<T>& view);

    template<class V, class T>
    size_t deep_hash(const V& value, const mapper_view<T>& view);

    template<class V, class T>
    string debug_string(const V& value, const mapper_view<T>& view);

    template<class V, class T>
    vector<field_change> diff_fields(const V& before, const V& after, const mapper_view<T>& view);

    // Read through the mapper's getters, written through its setters (a
    // setter's refusal: invalid_argument with its message)
    template<class V, class T>
    V clone(const V& value, const mapper<T>& m);

    template<class V, class T>
    vector<error> validate(const V& value, const mapper_view<T>& view);

    // Each tool walks with an explicit stack (DESIGN 545, 546): a level that
    // has parts left to visit is a frame of a FrameStack (the first levels in
    // the tool itself, the deeper ones on the heap), not a call, so a value
    // of any depth — a list of a million nodes, a tree a million records
    // deep by value, a chain through sets — is walked on a thread of any
    // stack, bounded by memory alone. A level's parts wait in the walk's side
    // buffers (one for the walk, a range a frame, dropped with the frame), its
    // path is the walk's path buffer up to where it ends, so a level costs a
    // frame of a few words and its own parts, never its parent's path or a
    // field list again. A part with no parts of its own (a number, a text) is
    // visited where it is met, without a frame; a chain of optionals,
    // pointers and variants is followed in a loop. The order of the visits is
    // the recursion's it replaced, so the results are its.
    namespace detail {
        class GraphClasses;   // src/encoding/detail/graph_classes.h
        struct GraphReading;  // src/encoding/graph.cpp
        struct GraphAgain;    // src/encoding/graph.cpp
        class GraphSets;      // src/encoding/detail/graph_sets.h

        // Two values side by side (compared, or copied: a the destination)
        struct GraphPair {
            const void* a;
            const void* b;
            const ValueOps* ops;
            const ViewLink* views = nullptr;   // the views in force over them
            const MapperAccessor* commit = nullptr;   // deep clone: a's setter, given b's copy made apart (a the record)
        };

        // A part with the hash of its map key (deep_hash); the views in
        // force over it apart (GraphHash::_part_views), held only once a
        // walk meets one: a deep value has a part a level, and a word more
        // a part cost a tenth of deep_hash's memory
        struct GraphHashPart {
            const void* value;
            const ValueOps* ops;
            size_t key;
        };

        // A part a walk visits later, in its side buffer: the value (two,
        // side by side, for diff_fields), how it is named under its parent —
        // a field's name (a literal, which describe() keeps), a map key's
        // text (in the walk's key buffer), an element's index — and the names
        // its enums and variants are written by (in the walk's name buffer)
        struct GraphItem {
            const void* a;
            const void* b;
            const ValueOps* ops;
            const char* name;    // a field's, or nullptr
            size_t name_len;
            size_t key;          // a map key's place in the key buffer, and its length
            size_t key_len;
            size_t names;        // the field's names in the name buffer (validate: its failures)
            size_t names_count;
            size_t index;
            const ViewLink* views = nullptr;   // the views in force over it
        };

        // The names an enum or a variant is written by: in the walk's name
        // buffer (at, count), or given from outside (ext)
        struct GraphNames {
            const std::string_view* ext = nullptr;
            size_t at = 0;
            size_t count = 0;
        };

        // A map entry's key in a walk's key buffer, and its value
        struct GraphKey {
            size_t at;
            size_t len;
            const void* value;
        };

        // The parts of a value, gathered: what a frame visits one at a time
        template<class V>
        void graph_gather(GraphViews& gv, const void* p, const ValueOps* ops, const ViewLink* views, V& out) {
            graph_parts(gv, p, ops, views, [&](const GraphPart& part) {
                out.push_back(GraphPart{part.value, part.ops, {}, part.index, nullptr, part.views});
                return true;
            });
        }

        // A field's names (literals) after the names a walk keeps, as pointers
        SGCL_INLINE_HOT void graph_name_ptrs_of(const MapperTable& list, const MapperEntry& f, sgcl::detail::SmallVector<const char*, 32>& names) {
            for (size_t k = 0; k < f.names_count; ++k) {
                names.push_back(FieldAccess::name(list, f, k).data());
            }
        }

        // A field's names copied after the names a walk keeps
        SGCL_INLINE_HOT void graph_names_of(const MapperTable& list, const MapperEntry& f, sgcl::detail::SmallVector<std::string_view, 32>& names) {
            for (size_t k = 0; k < f.names_count; ++k) {
                names.push_back(FieldAccess::name(list, f, k));
            }
        }

        // --- the hash ---

        // The objects a deep_hash reached, by address and type (GraphTypes,
        // its number beside the state): their hashes, and the
        // ones being hashed (a pointer back into one is a cycle). An
        // open-addressed table of a slot an object, at most three quarters
        // full (24 bytes a slot: 32 to 64 an object, 96 while it doubles; a
        // set and a map of nodes, which it replaced, allocated a node of 32
        // bytes for each object twice and freed one, and kept a bucket
        // each). A slot keeps the call (hash()) that made it: a hash made by
        // the walk of a call that met a cycle is that walk's, not the final
        // one, until the second pass of the call writes the final one over
        // it (state node meanwhile: hash the object's place in that pass).
        // The objects are reached from the value hashed, which keeps them
        class GraphHashMemo {
        public:
            enum Found : uint8_t {
                fresh,   // met the first time: marked as being hashed
                open,    // being hashed: a cycle
                done,    // hashed before: h set
                node     // in the second pass of a call: hash its place there
            };

            struct Slot {
                const void* key;
                size_t hash;
                uint32_t call;   // the call that made it (it wraps: a slot taken for this call's is hashed again, alike)
                uint32_t type : 24;
                uint32_t state : 8;   // a Found
            };

            GraphHashMemo() noexcept = default;
            GraphHashMemo(const GraphHashMemo&) = delete;
            GraphHashMemo& operator=(const GraphHashMemo&) = delete;

            // A call of hash() begun: the slots made from now on are its
            SGCL_INLINE_HOT void next_call() noexcept {
                ++_call;
                _n_before = _n;
            }

            SGCL_INLINE_HOT uint32_t call() const noexcept {
                return _call;
            }

            // The objects the call met first (the second pass's objects)
            size_t made_by_call() const noexcept {
                return _n - _n_before;
            }

            SGCL_INLINE_HOT Found begin(const void* k, uint32_t type, size_t& h) {
                if ((_n + 1) * 4 > _cap * 3) {
                    _grow();
                }
                Slot& s = _slots[_slot(k, type)];
                if (!s.key) {
                    s.key = k;
                    s.call = _call;
                    s.type = type;
                    s.state = open;
                    ++_n;
                    return fresh;
                }
                if (s.state == open) {
                    return open;
                }
                h = s.hash;
                return done;
            }

            // The hash of an object begin() found fresh
            SGCL_INLINE_HOT void end(const void* k, uint32_t type, size_t h) noexcept {
                Slot& s = _slots[_slot(k, type)];
                s.state = done;
                s.hash = h;
            }

            // The slot of an object (the second pass: one the walk of the
            // call reached, or one made now, of this call; valid until the
            // next begin() or slot())
            SGCL_API Slot& slot(const void* k, uint32_t type);

        private:

            SGCL_INLINE_HOT size_t _slot(const void* k, uint32_t type) const noexcept {
                uint64_t x = uint64_t(reinterpret_cast<uintptr_t>(k));
                x ^= x >> 33;
                x *= 0xff51afd7ed558ccdull;
                x ^= x >> 33;
                size_t i = size_t(x) & (_cap - 1);
                while (_slots[i].key && (_slots[i].key != k || _slots[i].type != type)) {
                    i = (i + 1) & (_cap - 1);
                }
                return i;
            }

            SGCL_API SGCL_NOINLINE void _grow();

            std::unique_ptr<Slot[]> _slots;
            size_t _cap = 0;
            size_t _n = 0;
            size_t _n_before = 0;   // _n when the call began
            uint32_t _call = 0;
        };

        // Every hash through the process's key (KeyedHash): the leaves
        // (numbers, texts, a map's keys), and what joins them, a tag and a
        // value, a list's hash and its next element (_mix). The values of a
        // set may come from input, and deep_equal looks them up by this
        // hash, so which of them share one must not be known outside the
        // process: n of them would cost n^2
        //
        // An object is hashed once, its hash (8 mixed with its value's) taken
        // again wherever it is reached. A pointer back into an object being
        // hashed is a cycle: its hash would depend on where the walk entered
        // the cycle, which a map's or a set's order chooses, so a call whose
        // walk met one (and only such a call) hashes again in a second pass,
        // by the strongly connected components of the objects it reached
        // (Tarjan's, with a stack of its own), each after the components it
        // leads to: an object's local hash is its value's, a pointer to an
        // object of another component that object's final hash, one into
        // its own component 7; an object alone in its component (no pointer
        // to itself) has 8 mixed with that, the final hash the walk gives
        // it; a component of more, or one with a pointer to itself, has
        // the sum of its objects' local hashes (in any order), and each of
        // its objects two rounds of its value hashed again with a pointer
        // into the component taken as the hash of the round before, mixed
        // with that sum. Every step is one of the values' shape, not of the
        // order the walk met them, so values of the same shape hash alike
        class GraphHash {
        public:
            // held: the holds of the call (a local of deep_hash's, or the
            // holds of the walk this one serves: deep_equal's)
            explicit GraphHash(GraphHeld& held) noexcept {
                views.bind(held, "deep_hash");
            }

            SGCL_API size_t hash(const void* p, const ValueOps* ops);

            // The same with the views in force over the value given (a
            // tool's walk inside a tool's: the outer walk's, kept by it)
            SGCL_API size_t hash(const void* p, const ValueOps* ops, const ViewLink* chain);

            SGCL_API SGCL_NOINLINE static size_t scalar_hash(const void* p, const ValueOps* ops);

            // One value read into the classes' nodes (GraphClasses): the hash
            // of all in it that is no pointer, each pointer a link, its
            // object held where it is met the first time and not walked into.
            // A part of the classes is begun for it, which the caller ends
            SGCL_API size_t nodes(const void* p, const ValueOps* ops, const ViewLink* chain, GraphClasses& into);

            // The views of the call (GraphViews: an entry's view down to the first pointer)
            GraphViews views;

            // The classes of objects, where there are any (deep_equal's):
            // an object of one is hashed as its class and not walked into,
            // so values equal by the classes hash alike, a cycle and its
            // unrolling too
            GraphClasses* classes = nullptr;

            // The large sets a call met (deep_equal's): one met again is
            // hashed by what is kept of it
            GraphSets* sets = nullptr;

        private:
            // What a pointer's object is to the walk: remembered in the
            // memo (the walk of a call), or not walked into: a place in the
            // second pass's edges (its walk of an object's value for the
            // pointers in it), a hash given (its walk of an object's value
            // for its hash), or a link of the classes' nodes (nodes())
            enum Mode : uint8_t {
                M_memo,
                M_edges,
                M_given,
                M_nodes
            };

            // An object of the second pass: its edges (the objects its
            // pointers lead to, by their places here) in _edges from `from`
            // to `to`, Tarjan's numbers (low with Done: its component's, the
            // component done), and two hashes: its local one, then its final
            // one, and the rounds' (a, b in turn)
            struct SccNode {
                const void* object;
                const ValueOps* ops;
                size_t from;
                size_t to;
                size_t pre;
                size_t low;
                size_t a;
                size_t b;
            };

            struct SccStep {
                size_t node;
                size_t edge;   // the next edge of node to follow
            };

            static constexpr size_t Unvisited = SIZE_MAX;
            static constexpr size_t Done = size_t(1) << (sizeof(size_t) * 8 - 1);

            // The walk: the hash of p's value (a pointer's object as the
            // mode has it), the views in force over it given
            SGCL_API size_t _walk(const void* p, const ValueOps* ops, const ViewLink* chain);

            // The second pass of a call whose walk met a cycle (above): the
            // objects reached that the memo has no final hash of (made by an
            // earlier call) found from the root's pointers, their components
            // hashed each after the ones it leads to, the root hashed with
            // each pointer's object's final hash, the final hashes kept in
            // the memo for the calls after (a set's elements, one hasher)
            SGCL_API SGCL_NOINLINE size_t _cyclic(const void* p, const ValueOps* ops, const ViewLink* chain);

            // Tarjan's walk from one object, iterative: an object's edges
            // followed one at a time from its step on _dfs, a component
            // hashed when its first object's edges are done
            SGCL_API void _tarjan(size_t root);

            // An object first followed: its numbers, its edges (its value
            // walked for its pointers), on the stacks
            SGCL_API void _visit(size_t v);

            // A component done (v its first object; it and the ones above it
            // on _members): its objects' final hashes
            SGCL_API void _component(size_t v);

            // A pointer's object outside the memo's walk (M_edges, M_given):
            // its hash in the walk (M_given), or 0 with its edge noted (an
            // object first noted held); p the pointer, ops its operations
            SGCL_API SGCL_NOINLINE size_t _given(const void* p, const void* v, const ValueOps* ops);

            // An object of a class: its hash by it (true)
            SGCL_API SGCL_NOINLINE bool _classed(const void* v, const ValueOps* ops, size_t& r) const noexcept;

            // A pointer's object v met in the memo's walk (or given, past it):
            // true when it is to be walked now (fresh in the memo, held;
            // p null for a kept object part, held already), false with r set
            SGCL_API bool _pointer(const void* p, const void* v, const ValueOps* ops, size_t& r);

            // A kept object part (graph_kept): v the object (null: none),
            // ops the pointer's operations
            SGCL_API SGCL_NOINLINE bool _object(const void* v, const ValueOps* ops, size_t& r);

            // A list's, a set's or a map's elements kept, past the thread's
            // stack (graph_by_calls): a frame of them (true), or the hash of
            // an empty one (false, r set)
            SGCL_API SGCL_NOINLINE bool _kept(const void* p, const ValueOps* ops, size_t& r);

            enum Kind : uint8_t {
                K_wrap,      // one part: a pointer's object (remembered), an optional's value, a variant's alternative
                K_list,      // the parts in order: a tuple, a record, a list's kept elements
                K_indexed,   // a vector's, a deque's, a fixed array's elements by index (v the container, in its operations)
                K_set,       // a set's kept elements, summed
                K_set_kept,  // the same of a set whose hash is to be kept (the last of GraphSets::keeping)
                K_map        // a map's kept values, summed with their keys' hashes (the parts' key)
            };

            // A level. Its value's wrapper (a pointer, an optional, a
            // variant) finished by the frame of the value it wraps (tag not
            // 0): one frame a level, not two; K_wrap only for a wrapper of a
            // wrapper. A list's, a set's and a map's elements are hashed
            // inside the container's own iteration, each by a call
            // (_by_calls), while the thread's stack lasts; past it they are
            // kept (K_list, K_set, K_map: a pointer element by its object
            // held, an element by value by its place)
            struct Frame {
                Kind kind = K_wrap;
                uint8_t opened = 0;  // the open values it opened (its wrapper's value, its object's barrier), closed with it
                bool elem = false;   // K_indexed: its element under way is an open value (DESIGN 1514)
                bool plain = false;  // K_list: no value form stands over a part of it or its elements (_record)
                uint32_t memo = 0;   // a pointer's object, remembered in _memo: its type's number and 1 (0: none)
                size_t tag = 0;      // the mix of the wrapped value's hash (0: no wrapper)
                const void* v = nullptr;   // the wrapped value (K_indexed: the container, the wrapped value when it has a wrapper)
                const ValueOps* in = nullptr;
                union {
                    size_t acc = 0;                // the others: the parts' hashes so far
                    const ViewLink* views;         // K_wrap: the views over the wrapped value
                };
                size_t i = 0;
                size_t from = 0;     // its parts: _parts from `from` to `to`
                union {
                    size_t to = 0;
                    const ViewLink* over;          // K_indexed (no parts): the views over the elements
                };
            };

            // The hash of a value whose parts have no parts (a number, a text,
            // a container of them, an empty container), computed where it is
            // met (true, r set); false for any other. A type's own text or
            // JSON is the program's code (counted in the open values). False
            // under a value form in force over it or over its elements
            SGCL_INLINE_HOT bool _flat(const void* p, const ValueOps* ops, size_t& r) {
                if (_cur && graph_formed(_cur, ops)) [[unlikely]] {
                    return false;
                }
                return _flat_value(p, ops, r);
            }

            // The same where no value form stands over it
            SGCL_INLINE_HOT bool _flat_value(const void* p, const ValueOps* ops, size_t& r) {
                if (graph_leaf(ops)) {
                    if (graph_runs_program(ops)) [[unlikely]] {
                        views.open->ran();
                    }
                    r = scalar_hash(p, ops);   // out of line: the walk's own work small
                    return true;
                }
                switch (ops->kind) {
                    case ValueKind::map:
                    case ValueKind::set:
                    case ValueKind::sequence:
                    case ValueKind::fixed: {
                        const ValueOps* in = ops->inner();
                        if (graph_leaf(in) || ops->is_empty(p)) {
                            if (graph_runs_program(in) || graph_keys_run_program(ops)) [[unlikely]] {
                                views.open->ran();   // a type's own text, a map's keys' text
                            }
                            r = _flat_container(p, ops, in);
                            return true;
                        }
                        return false;
                    }
                    default:
                        return false;
                }
            }

            // A container of values without parts (or of none): a map's
            // entries and a set's elements in any order (a hash set's order is its
            // history's), summed, as deep_equal has them; a sequence's in
            // order
            SGCL_API SGCL_NOINLINE size_t _flat_container(const void* p, const ValueOps* ops, const ValueOps* in);

            // A value's hash when it has no part to wait for (false, r set),
            // or a frame for it pushed (true). plain: no value form stands
            // over it or its elements, so none is asked for (a record's parts
            // each asked again under a view: 6 % of the hash of records read
            // through getters, DESIGN 1656)
            SGCL_API bool _begin(const void* p, const ValueOps* ops, size_t& r, bool plain = false);

            // A K_indexed frame's next element begun (true: it pushed a
            // frame), or the hash of the elements (false, r set)
            SGCL_API bool _indexed_step(Frame& f, bool have, size_t& r);

            // The wrapper's hash of its value's (h), a pointer's object's
            // remembered
            SGCL_API size_t _unwrap(size_t tag, uint32_t memo, const void* v, size_t h);

            // A value of parts but no wrapper: a frame for its parts (true),
            // or its hash when no part is left to wait for (false, r set)
            SGCL_API bool _frame(const void* p, const ValueOps* ops, size_t& r);

            // A value form t in force over a value that is no record: the
            // value it gives as the one part, as a record's form has it
            SGCL_API SGCL_NOINLINE bool _form(const MapperTable& t, const void* p, const ValueOps* ops, size_t& r);

            // A record's fields in order, as _gathered has them, from its
            // field list on the stack of this call only. No value form stands
            // over one of them (_frame asks, with no function between: one
            // was 3 % of deep_equal of a set read through a getter): its
            // fields ask for none
            SGCL_API SGCL_NOINLINE bool _record(const void* p, const ValueOps* ops, size_t& r);

            // A list's, a set's or a map's hash, its elements hashed inside
            // its own iteration, each by a call (_walk)
            SGCL_API SGCL_NOINLINE size_t _by_calls(const void* p, const ValueOps* ops);

            // Whether the hash of a large set is kept from before (r); where
            // it was met before, keep is where it is to be kept
            SGCL_API SGCL_NOINLINE bool _kept_hash(const void* p, const ValueOps* ops, std::optional<size_t>*& keep, size_t& r);
            SGCL_API SGCL_NOINLINE size_t _map_by_calls(const void* p, const ValueOps* ops);

            SGCL_API void _wrap(size_t tag, uint32_t memo, const void* v, const ValueOps* in, const ViewLink* chain);

            // The wrapped value v of p (a pointer's object, an optional's or a
            // variant's value) begun: a frame for it (true, its open value
            // or barrier its frame's), or its hash (false, r set)
            SGCL_API bool _wrapped(size_t tag, bool object, const void* p, const ValueOps* ops, const void* v, const ValueOps* in, size_t& r);

            SGCL_API Frame& _push(Kind kind, size_t acc);

            // The parts in order, the first ones without parts of their own
            // (numbers, texts, containers of them: a record's usual first
            // fields) mixed in where they are met; a frame for the rest
            // (true), or none when no part is left (false, r the hash)
            SGCL_API bool _gathered(Kind kind, size_t acc, const void* p, const ValueOps* ops, size_t& r);

            // A frame's next part, or its hash (false, r set). have: r is the
            // hash of the part it pushed
            SGCL_API bool _step(Frame& f, bool have, size_t& r);

            SGCL_API static size_t _mix(uint64_t a, uint64_t b) noexcept;

            // A part begun, for the links of the classes' nodes, and ended,
            // hashed as r: the parent's hash with it, term(r), is its place
            // there. (nodes(): each part's links are made one)
            SGCL_INLINE_HOT void _part_begins() {
                if (_mode == M_nodes) [[unlikely]] {
                    _part_of_nodes();
                }
            }

            template<class F>
            SGCL_INLINE_HOT size_t _part_ends(size_t r, F&& term) {
                if (_mode == M_nodes) [[unlikely]] {
                    const size_t t = term(_joined(r));
                    _placed(t, true);
                    return t;
                }
                return term(r);
            }

            SGCL_API SGCL_NOINLINE void _part_of_nodes();
            SGCL_API SGCL_NOINLINE size_t _joined(size_t r);
            SGCL_API SGCL_NOINLINE void _placed(size_t t, bool ends);

            // A frame's hash of its parts' (a set's and a map's sum mixed)
            SGCL_API static size_t _folded(const Frame& f) noexcept;

            // A part added, and the views over it: kept beside the parts
            // from the first part under a view on (_viewing)
            SGCL_INLINE_HOT void _add_part(const void* v, const ValueOps* o, size_t key, const ViewLink* views) {
                _parts.push_back(GraphHashPart{v, o, key});
                if (views || _viewing) [[unlikely]] {
                    _add_part_views(views);
                }
            }

            SGCL_API SGCL_NOINLINE void _add_part_views(const ViewLink* views);

            SGCL_INLINE_HOT const ViewLink* _views_of(size_t part) const noexcept {
                return _viewing ? _part_views[part] : nullptr;
            }

            SGCL_INLINE_HOT void _drop_parts(size_t from) {
                _parts.resize(from);
                if (_viewing) [[unlikely]] {
                    _part_views.resize(from);
                }
            }

            GraphHashMemo _memo;
            GraphKeyTexts _key_texts;
            bool _by_places = false;   // graph_walks_by_places, read where the call began
            const ViewLink* _cur = nullptr;   // the views over the value _begin is given
            sgcl::detail::SmallVector<GraphHashPart, 32> _parts;
            std::vector<const ViewLink*> _part_views;   // with _viewing: the views over each part
            bool _viewing = false;
            sgcl::detail::FrameStack<Frame, 8> _frames;
            Mode _mode = M_memo;
            bool _cycle = false;   // the call's walk met a pointer back into an object being hashed
            // the second pass (made only by a call that met a cycle): its
            // objects, their edges, Tarjan's stack of the objects whose
            // component is open and its walk's steps, the component whose
            // hashes are made (its low) and the round
            std::vector<SccNode> _nodes;
            std::vector<size_t> _edges;
            std::vector<size_t> _members;
            std::vector<SccStep> _dfs;
            size_t _counter = 0;
            size_t _components = 0;
            size_t _inside = 0;
            uint8_t _round = 0;
        };

        // --- equality ---

        // deep_equal: two values side by side, the objects of their pointers
        // held to the call's end. A vector's, a deque's and a fixed array's
        // elements by index on both sides, the counts read again, the open
        // elements read again after the program's code ran (DESIGN 1514); a list's,
        // a set's and a map's elements of the first value inside its own
        // iteration, each by a call, matched to the second's, which are found
        // by their places (core's operations give a container's elements
        // only inside one iteration: two cannot be walked at once). So an
        // element kept by value in a node of the second value that the
        // program's code or another thread erases while the call runs is
        // read from its erased place (DESIGN 1504)
        class GraphEqual {
        public:
            GraphEqual() noexcept {
                views.bind(_held, "deep_equal");
            }

            // Whether a and b are deep equal: equal(), then the pairs of
            // objects it put off compared
            SGCL_API bool same(const void* a, const void* b, const ValueOps* ops);

            // The same with the views in force over the values given (a
            // tool's walk inside a tool's: the outer walk's, kept by it)
            SGCL_API bool same(const void* a, const void* b, const ValueOps* ops, const ViewLink* chain);

            // Whether a and b are equal, the objects of pointers met outside
            // a set's tentative match put off to same()'s list
            SGCL_API bool equal(const void* a, const void* b, const ValueOps* ops, const ViewLink* chain);

            // Two values of a kind without parts, as == has them (NaN equal to NaN)
            SGCL_API SGCL_NOINLINE static bool scalar_equal(const void* a, const void* b, const ValueOps* ops);

            // Two leaves of a type's own text or JSON (graph_runs_program),
            // as scalar_equal has them, each side's text read apart: the
            // first side's code may move the second's place, so the open
            // values are read again between them, and after the second
            // before its answer is used (DESIGN 1514)
            SGCL_API SGCL_NOINLINE static bool program_equal(const void* a, const void* b, const ValueOps* ops, GraphOpen& open);

            // Many comparisons in one call (diff_fields' values compared
            // whole), of parts of the values a and b: a pair of objects
            // settled in one, equal or unequal, is not compared again in the
            // next, so that n values that reach one object compare it once;
            // and classes, where one comes to them, are of all that a and b
            // reach, for the next ones too
            SGCL_API void lasting(const void* a, const void* b, const ValueOps* ops) noexcept;

            // The classes of all that the whole values reach made now (a
            // comparison that weighed its pairs itself: diff_fields'), and
            // whether two objects are of one, so equal; false where either
            // has none
            SGCL_API SGCL_NOINLINE void part();

            // From here on each getter and value form is asked once at a
            // place, and what it gave is given again: where it is kept, for
            // the walk outside to take it from there too (GraphViews::given)
            SGCL_API GraphGiven* remember();
            SGCL_API bool alike(const void* x, const void* y, const ValueOps* type) const;

            // The tests' counters of the work that reads no object, counted
            // only while GraphOpen::counting is set: the candidates of sets'
            // elements looked at, and the steps of the classes' parting
            SGCL_API static std::atomic<uint64_t> looked;
            SGCL_API static std::atomic<uint64_t> parted;

            // The views of the call (GraphViews: an entry's view down to the first pointer)
            GraphViews views;

        private:
            // A comparison's answer, or a frame pushed that gives it, or
            // (_record) the comparison of its last field, whose answer is the
            // record's: followed without a frame
            enum class Call : uint8_t {
                no,
                yes,
                pushed,
                tail
            };

            enum Kind : uint8_t {
                K_pointer,   // two objects compared, the pair assumed equal meanwhile
                K_pairs,     // parts side by side: a record's fields, a tuple's elements, two lists' kept elements
                K_indexed,   // a vector's, a deque's, a fixed array's elements by their indexes
                K_map,       // two maps' kept entries in order of their keys' texts
                K_set        // two sets' kept elements, matched as _set matches them
            };

            // What a candidate of a set's element that fails is taken back to
            struct Tried {
                size_t mark = 0;       // _log's size
                size_t standing = 0;   // _standing
            };

            // A set's match under way: b's elements in _elems from elems. More
            // than a few (large) are in the order of their hashes, which are
            // in _large's from hashes; after them, for each of nb equal parts
            // of the hashes' range, the first element in it, and the end, by
            // which a hash is found in a step or two. Which are taken stands in
            // _used from used, nb + 1 words: an element's own number while it
            // is free, else the number of one after it, from which the next
            // free one is found (shortened as it is followed), so that the
            // taken ones are passed over and never looked at
            struct SetMatch {
                // What is compared with a's element under way: b's free
                // elements of its hash; every free one (values equal in
                // another shape, a cycle and its unrolling, may hash apart);
                // the taken ones, where one was taken by an element equal to
                // it only while a pair under comparison is
                enum Stage : uint8_t { none, alike, free, taken };   // none: no element under way

                const ValueOps* in;
                const ViewLink* here;
                size_t elems;
                size_t used;
                size_t hashes;
                size_t nb;
                std::vector<size_t>* kept = nullptr;   // of a's elements, in its order, where a is a set met before
                size_t i = 0;      // which of them is under way
                size_t hash = 0;   // and its hash
                size_t j = 0;      // b's element compared with it
                size_t met = 0;    // _unsettled_met() when that comparison began
                Tried tried = {};  // and what _try gave
                Stage stage = none;
                bool large;
                bool doubtful = false;   // one was taken so
            };

            // _set's, inside a's own iteration
            struct SetWalk {
                GraphEqual* g;
                SetMatch m;
                bool ok;
            };

            // A level: its kind and its parts' place in the side buffers
            // (K_pairs: _pairs from m_pairs; K_map: a's kept entries in
            // _entries from m_entries, b's after them; K_set: a's kept
            // elements in _elems from m_elems, b's as their match has them).
            // The kept kinds are the walk past
            // the thread's stack (graph_by_calls): a pointer element by its
            // object, held, an element by value by its place
            struct Frame {
                Kind kind = K_pairs;
                uint8_t opened = 0;  // the open values it opened (its wrappers' values, its objects' barrier), closed with it
                bool elem = false;   // K_indexed: its elements under way (both values') are open values (DESIGN 1514)
                const ValueOps* ops = nullptr;
                const void* a = nullptr;
                const void* b = nullptr;
                size_t i = 0;
                size_t n = 0;
                size_t m_pairs = 0, m_entries = 0, m_keys = 0, m_elems = 0;
                // K_pointer: the pair's place in _log, its type's number,
                // _leaned of the comparison it lies in and _met_while when it
                // began
                size_t self = 0;
                uint32_t type = 0;
                size_t outer = 0;
                size_t mark = 0;
                std::unique_ptr<SetMatch> set;   // K_set
                const ViewLink* views = nullptr;   // over the values compared (K_pairs: each pair's own)
            };

            // A frame of a level; the places in the side buffers its kind
            // fills set by the caller
            SGCL_INLINE_HOT Frame& _push(Kind kind, const void* a, const void* b, const ValueOps* ops) {
                Frame& f = _frames.push();
                f.kind = kind;
                f.a = a;
                f.b = b;
                f.ops = ops;
                f.i = 0;
                f.n = 0;
                f.opened = 0;
                f.elem = false;
                f.views = _cur;
                return f;
            }

            // A level done: the side buffers its kind filled back to where
            // they were (its children gave theirs back before it)
            SGCL_INLINE_HOT void _drop(const Frame& f) noexcept {
                switch (f.kind) {
                    case K_pairs:
                        _pairs.resize(f.m_pairs);
                        break;
                    case K_map:
                        _entries.resize(f.m_entries);
                        _keys.resize(f.m_keys);
                        break;
                    case K_set:
                        _set_end(*f.set);
                        _elems.resize(f.m_elems);
                        break;
                    default:
                        break;
                }
            }

            // A comparison begun: its answer when it needs no frame, the
            // chains of optionals and variants followed in a loop
            SGCL_API Call _begin(const void* a, const void* b, const ValueOps* ops);

            // _begin's chain of optionals, variants and a record's last
            // field, the optionals' and variants' values opened (opened:
            // how many) while what they hold is compared
            SGCL_API Call _chain(const void* a, const void* b, const ValueOps* ops, uint8_t& opened);

            // A pair under a value form in force over its type, no record's:
            // the values it gives, compared plainly for their type, in a, b
            // and ops (true); false for any other
            SGCL_API SGCL_NOINLINE bool _formed_pair(const void*& a, const void*& b, const ValueOps*& ops);

            // Two pointers: the same object, a pair met before (assumed,
            // refuted, put off), or their objects compared in a frame
            SGCL_API Call _pointer(const void* a, const void* b, const ValueOps* ops);

            // Two kept object parts (graph_kept): x, y the objects (null:
            // none), held; ops the pointers' operations
            SGCL_API SGCL_NOINLINE Call _objects(const void* x, const void* y, const ValueOps* ops);

            // A pair of objects, both there, compared as _pointer has them
            // (pa, pb: the pointers, held when the pair is new; null for
            // kept objects, held already)
            SGCL_API Call _pair(const void* pa, const void* pb, const void* x, const void* y, const ValueOps* ops);

            // The fields side by side, from two lists on the stack of this
            // call (2 KB each, one pair of them at a time). The first fields
            // without parts (numbers, texts, sequences of them) compared
            // here, in their order; the rest from a frame, or the last one
            // alone followed where it is (tail: a, b and ops set to it)
            SGCL_API SGCL_NOINLINE Call _record(const void*& a, const void*& b, const ValueOps*& ops);

            // Two records of tables with getters, views or a value form: the
            // values side by side in a frame
            SGCL_API SGCL_NOINLINE Call _viewed(const void* a, const void* b, const ValueOps* ops, const MapperTable& fa, const MapperTable& fb);

            // A sequence of values without parts by indexes: compared in a
            // loop, no frame
            SGCL_INLINE_HOT static bool _leaves(const ValueOps* ops) noexcept {
                return graph_indexed(ops) && graph_leaf(ops->inner());
            }

            SGCL_API bool _leaves_equal(const void* a, const void* b, const ValueOps* ops);

            // A list, a set or a map past the thread's stack
            // (graph_by_calls): both values' elements kept, compared in a
            // frame (K_pairs, K_map, K_set)
            SGCL_API SGCL_NOINLINE Call _kept(const void* a, const void* b, const ValueOps* ops);

            // A K_set frame's next tentative comparison, or its answer
            SGCL_API Call _set_step(Frame& f, bool have, bool r);

            // A map's entries: a's inside its own iteration, each found
            // among b's by its key's text, its value compared by a call
            SGCL_API SGCL_NOINLINE Call _map(const void* a, const void* b, const ValueOps* ops);

            // Two maps under _map: a's entries against b's, taken already
            struct MapWalk {
                GraphEqual* g;
                const void* a;
                const ValueOps* ops;
                const ViewLink* here;
                size_t me, mu, nb;   // b's: the first in _entries and _used, how many
                bool ok;
            };
            SGCL_API void _map_entries(MapWalk& w);

            // A tuple's elements side by side in a frame; a list's, a's
            // inside its own iteration, each compared with b's of its
            // place by a call
            SGCL_API SGCL_NOINLINE Call _parts(const void* a, const void* b, const ValueOps* ops);

            // A set's elements in any order: each of a, inside a's own
            // iteration, has an equal one in b, looked for among b's of the
            // same hash past a few (a scan of every pair of a large set was
            // quadratic): its candidates tried one at a time, each by a
            // tentative comparison whose assumptions are taken back when it
            // fails, the first equal one taken (SetMatch)
            SGCL_API SGCL_NOINLINE Call _set(const void* a, const void* b, const ValueOps* ops);

            // A match of b's elements, gathered last in _elems, and its end
            SGCL_API SetMatch _set_begin(size_t elems, const ValueOps* in, const void* a, const void* b, const ValueOps* ops);

            // The hash of element i of a set met before by which it is
            // matched: the one kept, or worked out, and kept where it is the
            // next of them
            SGCL_API SGCL_NOINLINE size_t _kept_hash(std::vector<size_t>& kept, size_t i, const void* e, const ValueOps* in, const ViewLink* views);

            // The hashes known are of other classes, or of what getters gave
            // anew: none is kept
            SGCL_API void _forget_hashes() noexcept;
            SGCL_API void _set_end(const SetMatch& m) noexcept;

            // The part of the hashes' range a hash is in, of n (the order of
            // the parts is the hashes'); a part's elements put in order
            SGCL_INLINE_HOT static size_t _set_part(size_t hash, size_t n) noexcept {
                return size_t((uint64_t(hash) >> 32) * uint64_t(n < UINT32_MAX ? n : UINT32_MAX) >> 32);
            }
            SGCL_API void _set_order(size_t* hashes, const void** elems, size_t from, size_t to);

            // a's element under way; its next candidate, m.j (false: none is
            // left), tried; the answer of that (true: it is matched)
            SGCL_API void _set_element(SetMatch& m, const void* x);
            SGCL_API bool _set_next(SetMatch& m);
            SGCL_API bool _set_answer(SetMatch& m, bool same);

            // b's first free element from j on
            SGCL_INLINE_HOT size_t _free(const SetMatch& m, size_t j) noexcept {
                size_t* const next = _used.data() + m.used;
                while (next[j] != j) {
                    next[j] = next[next[j]];
                    j = next[j];
                }
                return j;
            }

            // b's j matched with a's element, _unsettled_met() met before
            SGCL_INLINE_HOT void _set_take(SetMatch& m, size_t j, size_t met) noexcept {
                m.doubtful |= _unsettled_met() != met;
                _used[m.used + j] = j + 1;
            }

            // One element of a matched (false: b has no equal one for it)
            SGCL_API bool _match(SetWalk& w, const void* x);

            // A frame's next comparison, or its answer. have: r is the answer
            // of the comparison it pushed
            SGCL_API Call _step(Frame& f, bool have, bool r);

            enum class Decided : uint8_t {
                equal,
                unequal,
                open   // to be compared now
            };

            // A pair of objects before its comparison: known from before (its
            // word in _pairs_met), put off to the list outside a set's
            // tentative match, or to be compared now (self its place in
            // _log); a pair met the first time has both objects held (pa,
            // pb: the pointers, of ops)
            SGCL_API SGCL_NOINLINE Decided _assume(const void* pa, const void* pb, const void* x, const void* y, uint32_t type, const ValueOps* ops, size_t& self);

            // A map's entries after the ones in the buffers, kept, in order
            // of their keys' texts
            SGCL_API void _kept_entries_of(const void* p, const ValueOps* ops);

            // An element kept, gathered after the ones in _elems
            SGCL_API void _kept_elements_of(const void* p, const ValueOps* ops);

            // A pair of a tentative match compared: its word
            SGCL_API SGCL_NOINLINE void _settle(const Frame& f, bool same);

            // How often a pair was met that is equal only while another is:
            // the same before and after a comparison, its answer is for good
            SGCL_INLINE_HOT size_t _unsettled_met() const noexcept {
                return size_t(_met_open + _met_while);
            }

            // A set's candidate tried (the mark _tried takes), and its answer
            SGCL_INLINE_HOT Tried _try() noexcept {
                if (_trying++ == 0) {   // the answer is needed now: nothing put off
                    _before = _met_while;
                }
                return Tried{_log.size(), _standing};
            }

            SGCL_API void _tried(const Tried& tried, bool same);

            // The pairs logged from mark on: a refuted candidate's taken
            // back, but what stands by itself; of the outermost one kept,
            // the pairs that leaned on one under way then: no pair of it is
            // under way now
            SGCL_API SGCL_NOINLINE void _take_back(size_t mark, bool kept);

            SGCL_API GraphHash& _hash_of();

            // What is known of a pair of objects met, its word in _pairs_met:
            // a kind in the low two bits, a value above.
            //
            // The rule. A pair met again before it is settled is taken as
            // equal. Equal means: in the largest relation no difference
            // refutes, so a cycle and its unrolling are equal.
            //
            // Unequal is for good, wherever it is found. A comparison ends
            // so only when no reading of the pairs taken as equal makes the
            // two equal, and those contain every pair that is. It stands on
            // three things:
            // 1. No pair is taken as unequal but by a comparison that ended
            //    so (_settle, _same_lasting's end: the one that put off the
            //    failed pair has it as a part, and so on down).
            // 2. Each comparison finds an equal where there is one. Parts
            //    are compared side by side: fields, tuples, lists, a map's
            //    entries by their keys' texts, those of one text in their
            //    order. A set's elements, of every kind of set, each as
            //    often as it is there, need an arrangement: the first free
            //    candidate is taken. With every pair settled equality is an
            //    equivalence, and the first candidate is as good as any. An
            //    element left with no free one is sure to be without any
            //    where it is equal to no taken one either; else, where one was
            //    taken under a pair not settled, another arrangement may
            //    hold, and the answer is the classes' (_turn).
            // 3. What was found equal under a pair that fails is taken back
            //    whole (_tried), unless it stands by itself: it may have
            //    been equal only with that pair. The innermost candidate
            //    around the pair fails with it, and all that leans on the
            //    pair was found inside that candidate: it takes it back, and
            //    the candidates around it have nothing to.
            //
            // Equal for good is a pair whose comparison met none unsettled
            // but those begun inside it (_settle), and, where many are
            // compared in one call (lasting(): diff_fields'), a group that
            // met none of an older one. The pairs put off are compared from
            // _pending's end, each with the pairs it puts off above it: a
            // group, numbered in the order they begin, done when _pending is
            // back to its place (Tarjan's strongly connected components,
            // over pairs). One comparison alone (deep_equal's) ends with its
            // first difference, so a pair it puts off may stand as equal.
            //
            // The work. Of the pairs alone it has no bound near the size of
            // the values: one object may meet every other, and what is taken
            // back is compared again. So it is weighed (_weigh, _tried): the
            // pairs opened, again each time, may be 3 to 4 times the objects
            // met (6 times the first value's where those are counted; where a
            // getter's new objects hide more, the bound of _outgrown), and
            // the candidates that failed 8 times the sets' elements. Past
            // that the call turns to classes of the objects (_by_classes), by
            // which a pair is two numbers; among objects of classes nothing is
            // weighed.
            enum Known : uint8_t {
                K_open,       // being compared in a tentative match, or equal while the older one of it is at that place: the place in _log
                K_while,      // equal while the group of that number is
                K_equal,
                K_unequal
            };

            struct Group {
                size_t at;       // the pair's place in _pending
                size_t number;   // in the order they began, over the call
                size_t low;      // the lowest number it met a pair of
                size_t from;     // _log's size when it began: its pair there
            };

            static constexpr size_t None = SIZE_MAX;

            SGCL_INLINE_HOT static constexpr uint64_t _word(Known k, uint64_t v) noexcept {
                return v << 2 | k;
            }

            SGCL_API SGCL_NOINLINE bool _same_lasting(const void* a, const void* b, const ValueOps* ops, const ViewLink* chain);

            // The word of a pair found equal, met_while _met_while when its
            // comparison began: for good where no pair of a group was met
            SGCL_API uint64_t _settled_word(size_t met_while) const noexcept;
            SGCL_API void _settle_group(size_t from);
            SGCL_API void _forget();

            // The pairs compared so far cost more than the objects met: a
            // turn; else when to look again
            SGCL_API SGCL_NOINLINE void _weigh();

            // The pairs do not pass 3 for each object where each pair brings
            // objects of its own: a getter that makes its object at each call
            // gives two rings of n and n + 1 objects n * (n + 1) pairs of
            // new ones beside as many of the rings'. So once something was
            // given that may lead to objects (GraphViews::gave), the first
            // value's objects are counted apart (_firsts), and met again
            // Most times the comparison begins again, with what is given kept
            // and given again at the same place (_remember). Then there are
            // no more objects than places, and the pairs are weighed as any.
            // Nothing turns sooner for it, and a value whose getters give
            // none pays a test a pair.
            // Two equal values meet an object again too, where an element of
            // a set is tried with several candidates (4.5 of 8 at the worst).
            // So only the pairs that stand count there, against the objects of
            // either value, those opened in a candidate that failed taken
            // off; and of the pairs opened in any candidate those whose two
            // objects were both met often (GraphMeetings::often). A
            // candidate's pair that opened none is left out: those cost no
            // more than the elements tried, which _tried weighs.
            // None of it is a bound: objects given anew at enough places of
            // both values hide the others. It turns the usual cases early,
            // and the bound is _outgrown's
            SGCL_API SGCL_NOINLINE bool _masked();

            // Whether the pairs are more than the first value pays for, whatever
            // its getters give: what _masked counts tells the usual cases
            // early, but a getter may hide every pair from it. Asked at
            // FirstRead pairs opened and whenever they have grown by a quarter
            // since, those of failed candidates with them, none ever taken
            // off. The first value is read by itself, each object once, on
            // from where the last such reading stopped, until it has met more
            // than one object for PairsAnObject pairs: then there are fewer
            // pairs than that for each of its objects, and the comparison
            // goes on. Where it ends before, the comparison begins again
            // (_remember). So before that the pairs are at most FirstRead and
            // a quarter, or 5 / 4 * PairsAnObject for each object one reading
            // of the first value meets, and all the readings are at most that
            // one. Neither rests on which objects a getter gives nor on how
            // often it gives one
            SGCL_API SGCL_NOINLINE bool _outgrown();

            // From here on what the getters and the value forms give is kept
            SGCL_API void _remember();

            // a and b compared, a turn aside (_turn set: no answer)
            SGCL_API bool _compared(const void* a, const void* b, const ValueOps* ops, const ViewLink* chain);

            // The pairs put off compared
            SGCL_API bool _put_off();

            // The turn (DESIGN 1656): the objects in classes (GraphClasses),
            // all those the whole values reach where there are such
            // (lasting()), kept for the comparisons after, and a and b
            // compared again, the pairs of objects of classes by them, to the
            // end: no hash is taken for an answer. What the getters give is
            // kept from here on and given again (GraphGiven), so that the
            // objects compared are the ones read. Only where a and b are not
            // the whole values' own parts, but what a getter of the walk
            // outside gave it (diff_fields'), may objects have no class: they
            // are compared as ever, and where that turns too, a and b and
            // what they reach have classes of their own, for this answer
            SGCL_API SGCL_NOINLINE bool _by_classes(const void* a, const void* b, const ValueOps* ops, const ViewLink* chain);

            // The objects a and b reach read and parted into _classes, each
            // class's compared with one of it, so that a class is equality
            // and not a hash's word for it; false: a and b differ, as far as
            // sure (asked: answer), and the rest left
            SGCL_API bool _classify(const void* a, const void* b, const ValueOps* ops, const ViewLink* chain, bool answer);

            // The objects of one value read
            SGCL_API uint32_t _read_nodes(GraphHash& hash, const void* p, const ValueOps* ops, const ViewLink* chain, GraphClasses& into);

            // The node's object read, where it is one
            SGCL_API void _read_node(GraphHash& hash, size_t i, GraphClasses& into);

            // The objects whose classes have changed since they were compared
            // (at first all) compared with one of their class, and each class
            // parted into the kinds found (false: none was, and every class
            // is one of equals)
            SGCL_API bool _checked();

            // Two objects of one class compared, pointers by the classes
            SGCL_API bool _of_one_kind(uint32_t x, uint32_t y);

            // What the program's code makes of the values while they are
            // compared: objects without a class, past every bound
            [[noreturn]] SGCL_API SGCL_NOINLINE void _changed() const;

            // Back to no pair under way, after a turn
            SGCL_API void _again();

            struct ClassesEnd {
                SGCL_API void operator()(GraphClasses* c) const noexcept;
            };

            struct ReadingEnd {
                SGCL_API void operator()(GraphReading* r) const noexcept;
            };

            // The value compared, for _outgrown
            struct First {
                const void* p;
                const ValueOps* ops;
                const ViewLink* chain;
            };

            struct Wholes {
                const void* a = nullptr;   // (none: the rest is not set)
                const void* b;
                const ValueOps* ops;
            };

            struct LogEntry {
                const void* x = nullptr;
                const void* y = nullptr;
                uint32_t type = 0;
            };

            struct SetsEnd {
                SGCL_API void operator()(GraphSets* s) const noexcept;
            };

            static constexpr size_t FirstWeighed = 256;
            static constexpr size_t FirstRead = 4096;
            static constexpr size_t PairsAnObject = 32;

            // Every call makes and ends these, the smallest too, so what only
            // some need lies behind a pointer: 11 ns of a call's 54 went to
            // them before
            std::unique_ptr<GraphGiven, GivenEnd> _given;   // with _classes, and where _masked
            GraphMeetings _firsts;          // with views.gave, until _given: the pairs' objects (_masked),
            size_t _standing = 0;           // and how many of those pairs stand: not opened in a candidate that failed
            size_t _read_at = FirstRead;      // at how many pairs _outgrown is asked
            std::unique_ptr<GraphReading, ReadingEnd> _reading;   // the reading it goes on with
            First _value;
            LogEntry _childless;            // the last pair a tentative match opened, until it opens another or ends (x null: none)
            std::unique_ptr<GraphClasses, ClassesEnd> _classes;
            bool _turn = false;            // the comparison ends with no answer: the classes' it is,
            bool _anew = false;            // or that of the same begun again (_remember)
            Wholes _wholes;
            size_t _opened = 0;                 // the pairs whose comparison began,
            size_t _weighed_at = FirstWeighed;  // and at how many they are weighed
            size_t _matched = 0;                // the elements of b's sets matched with,
            size_t _failed = 0;                 // and the candidates that were unequal
            size_t _looked = 0;
            bool _unclassed = false;            // a pair of objects was met that the classes do not know
            bool _lasting = false;
            size_t _number = 0;
            std::vector<Group> _groups;
            uint64_t _met_open = 0;    // how often a pair was met under way (K_open),
            uint64_t _met_while = 0;   // and one of a group not settled (K_while)
            uint64_t _before = 0;      // _met_while when the outermost tentative match began

            GraphHeld _held;
            std::unique_ptr<GraphHash> _hasher;   // of the large sets, made at the first
            const ViewLink* _cur = nullptr;   // the views over the values _begin is given
            bool _by_places = false;   // graph_walks_by_places, read where the call began
            GraphPairTable _pairs_met;
            std::vector<LogEntry> _log;   // the pairs compared whose word may change, in the order they began: the groups', and those of tentative matches
            size_t _leaned = None;        // the place of the oldest pair under way (K_open) the comparison met

            // A pair of objects assumed equal, its comparison put off
            struct Pending {
                const void* x;
                const void* y;
                const ValueOps* ops;
                uint32_t type;
            };

            std::vector<Pending> _pending;
            uint32_t _trying = 0;   // the tentative matches under way (sets)
            bool _refuted = false;  // a pair ended unequal in the innermost of them
            // the levels' parts: a record's or a tuple's pairs; b's map
            // entries, list and set elements of the comparisons by calls
            // under way, a set's hashes, and which are taken
            sgcl::detail::SmallVector<GraphPair, 32> _pairs;
            sgcl::detail::SmallVector<GraphKey, 16> _entries;
            std::string _keys;
            sgcl::detail::SmallVector<const void*, 16> _elems;
            sgcl::detail::SmallVector<size_t, 16> _used;
            std::unique_ptr<GraphSets, SetsEnd> _large;   // made at the first set that has hashes
            sgcl::detail::FrameStack<Frame, 8> _frames;
        };

        // --- the debug text ---

        SGCL_API void graph_quote(std::string& out, std::string_view s);

        // debug_string: the objects of its pointers held to the call's end
        // (the count's, and the ones its walk meets first); a vector's, a
        // deque's and a fixed array's elements by index, the count read
        // again, the open element read again after the program's code ran
        // (DESIGN 1514); a list's, a set's and a map's inside the container's
        // own iteration, each written by a call (DESIGN 1504)
        class GraphText {
        public:
            GraphText() noexcept {
                views.bind(_held, "debug_string");
            }

            SGCL_API std::string text(const void* p, const ValueOps* ops);

            // One value inside another walk's (diff_fields' words), under
            // the views of that walk: the call's, and chain over the value.
            // The text debug_string gives for it, its marks numbered from
            // #1; names: what an enum or a variant at the top is written by;
            // written: what that side's texts before it wrote, and changes
            // the changes they stand in. given: what getters gave the texts
            // before, by its place, made by the first that asked one: an
            // object written is known by its address, so one a getter makes
            // at each call is given again at its place
            SGCL_API static std::string part(const void* p, const ValueOps* ops, const std::string_view* names, size_t count, const GraphViews& gv,
                                             const ViewLink* chain, GraphWritten& written, const vector<field_change>& changes, std::unique_ptr<GraphGiven, GivenEnd>& given);

            // The views of the call (GraphViews: an entry's view down to the first pointer)
            GraphViews views;

        private:
            enum Kind : uint8_t {
                K_record,    // the fields: name: value
                K_list,      // the elements of a vector, a deque, a fixed array, by their indexes
                K_tuple,     // the elements of a tuple
                K_one,       // one value: a variant's alternative
                K_object,    // an object a part() counts the characters of: _out's size when it began in m_items, _nested in m_names
                K_kept,      // a list's or a set's elements kept, past the thread's stack
                K_kept_map   // a map's entries kept, past the thread's stack, in order of their keys' texts
            };

            struct Frame {
                Kind kind = K_one;
                bool comma = false;     // K_record: fields written before its parts (", " before the first)
                char close = 0;
                uint8_t opened = 0;     // the open values it opened (its wrappers' values, its object's barrier), closed with it
                bool elem = false;      // K_list: its element under way is an open value (DESIGN 1514)
                const void* p = nullptr;
                const ValueOps* ops = nullptr;
                GraphNames names;              // what its parts' enums and variants are named by (not a record's)
                size_t i = 0;
                size_t n = 0;
                size_t m_items = 0, m_names = 0;   // its parts' place in the side buffers
                const ViewLink* views = nullptr;   // over its value (a list's elements, K_one's value)
            };

            // A value of a kind without parts a view in force gives a value
            // form: what the walk writes instead (the fast paths of numbers
            // and texts pass it otherwise)
            SGCL_INLINE_HOT bool _viewed(const ValueOps* ops) const noexcept {
                return _cur && find_view(_cur, ops);
            }

            // A value's objects counted, then its text with their marks
            SGCL_API void _marked(std::string& out, const void* p, const ValueOps* ops, GraphNames names, const ViewLink* chain);

            SGCL_API void _write(std::string& out, const void* p, const ValueOps* ops, GraphNames names);

            SGCL_API Frame& _push(Kind kind, char close, const void* p, const ValueOps* ops, GraphNames names);

            // A level done: the side buffers its kind filled back to where
            // they were (its children gave theirs back before it)
            SGCL_INLINE_HOT void _drop(const Frame& fr) noexcept {
                switch (fr.kind) {
                    case K_record:
                        _items.resize(fr.m_items);
                        _names.resize(fr.m_names);
                        break;
                    case K_tuple:
                    case K_kept:
                        _items.resize(fr.m_items);
                        break;
                    case K_kept_map:
                        _items.resize(fr.m_items);
                        _keys.resize(fr.m_names);   // (a kept map's keys: m_names their place in _keys)
                        break;
                    default:
                        break;
                }
            }

            // The names an enum or a variant is written by, found: given from
            // outside, or literals in the walk's name buffer (pointers, which
            // the buffer leaves unwritten until they are put there: a buffer
            // of string_views was zeroed whole each time a text began)
            struct Names {
                const std::string_view* ext;
                const char* const* own;
                size_t count;

                SGCL_INLINE_HOT std::string_view operator[](size_t i) const noexcept {
                    return ext ? ext[i] : std::string_view(own[i]);
                }
            };

            SGCL_INLINE_HOT Names _resolve(const GraphNames& n) const noexcept {
                return Names{n.ext, n.ext ? nullptr : _names.data() + n.at, n.count};
            }

            // Whether _begin writes the value whole, with no frame and nothing
            // remembered: a value without parts, a sequence or set of them or
            // of bytes, an empty container; not one a view in force may give
            // a value form (over it or over its elements), which may need a
            // frame (DESIGN 1653)
            SGCL_INLINE_HOT bool _flat(const void* p, const ValueOps* ops) const {
                if (_viewed(ops)) [[unlikely]] {
                    return false;
                }
                if (graph_leaf(ops)) {
                    return true;
                }
                switch (ops->kind) {
                    case ValueKind::sequence:
                    case ValueKind::fixed:
                    case ValueKind::set:
                        return (graph_leaf(ops->inner()) && !_viewed(ops->inner())) || ops->is_empty(p);
                    case ValueKind::map:
                        return ops->is_empty(p);
                    default:
                        return false;
                }
            }

            // A value written: whole when it has no part to wait for (false),
            // its opening and a frame for its parts otherwise (true)
            SGCL_API bool _begin(std::string& out, const void* p, const ValueOps* ops, GraphNames names);

            // _begin's chain of value forms, optionals and pointers, the
            // optionals' and variants' values and the objects' barriers
            // opened (opened: how many) while what they hold is written
            SGCL_API bool _chain(std::string& out, const void* p, const ValueOps* ops, GraphNames names, uint8_t& opened);

            // The first n fields of a record's list, flat, written
            SGCL_API void _flat_fields(std::string& out, const MapperTable& list, const void* p, size_t n);

            // A record: its first fields that _begin writes whole (numbers,
            // texts, sequences of them: a record's usual first fields) written
            // here, the rest in the side buffers for a frame (true), its field
            // list on the stack of this call only (its names copied); the
            // record whole and no frame when no field is left (false)
            SGCL_API SGCL_NOINLINE bool _record(std::string& out, const void* p, const ValueOps* ops);

            SGCL_API size_t _gather(const void* p, const ValueOps* ops);

            // A sequence or a set: bytes in hex, elements without parts
            // written where they are met; a vector's, a deque's, a fixed
            // array's others from a frame, by index; a list's and a set's
            // inside its own iteration, each by a call
            SGCL_API SGCL_NOINLINE bool _list(std::string& out, const void* p, const ValueOps* ops, GraphNames names);

            // A map's entries inside its own iteration, each value written
            // by a call
            SGCL_API SGCL_NOINLINE void _map(std::string& out, const void* p, const ValueOps* ops, GraphNames names);

            // A pointer's object v (p the pointer, null for a kept object
            // part, held already): whether its mark alone was written; else
            // it is to be written in place
            SGCL_API bool _pointer(std::string& out, const void* p, const void* v, const ValueOps* ops);

            // Part of a diff: whether the object an earlier change wrote was
            // written as a reference to it
            SGCL_API SGCL_NOINLINE bool _reference(std::string& out, const void* v, uint32_t type);

            // Part of a diff: an object's frame, its characters counted when it is done
            SGCL_API SGCL_NOINLINE void _object(std::string& out, const void* v, const ValueOps* in, GraphNames names);

            // A list's, a set's (']') or a map's ('}') elements kept, past
            // the thread's stack (graph_by_calls): a frame (true), or none
            // for an empty one, closed (false)
            SGCL_API SGCL_NOINLINE bool _kept(std::string& out, const void* p, const ValueOps* ops, GraphNames names);

            // A frame's next part written (true when that one pushed a frame),
            // false when the parts are done
            SGCL_API bool _step(std::string& out, Frame& fr);

            // A shared object's mark: #n# when it was written before (true),
            // else #n= in front of it
            SGCL_API SGCL_NOINLINE bool _mark(std::string& out, const void* v, uint32_t type);

            // A value of a kind without parts; names: its field's (an enum's)
            SGCL_API SGCL_NOINLINE static void _scalar(std::string& out, const void* p, const ValueOps* ops, const Names& names);

            static constexpr size_t LongestPath = 128;

            GraphHeld _held;
            GraphCount _count;
            const ViewLink* _cur = nullptr;         // the views over the value _begin is given
            GraphPairTable _marks;                  // the shared objects written, with their numbers
            bool _again = false;                             // part(): the object under way lies in one an earlier text wrote, or is it
            GraphWritten* _written = nullptr;                // part(): the side's texts before this one,
            const vector<field_change>* _changes = nullptr;  // the changes they stand in,
            size_t _nested = 0;                              // and the characters of the objects done inside the one under way
            sgcl::detail::SmallVector<GraphItem, 16> _items;            // the levels' parts
            sgcl::detail::SmallVector<const char*, 32> _names;          // their fields' names (literals)
            std::string _keys;                                          // the kept maps' keys
            bool _by_places = false;                                    // graph_walks_by_places, read where the call began
            sgcl::detail::FrameStack<Frame, 8> _frames;
        };

        // --- the differences ---

        // diff_fields: two values side by side, the objects of their
        // pointers held to the call's end. A vector's, a deque's and a fixed
        // array's elements by index on both sides, the counts read again, the
        // open elements read again after the program's code ran (DESIGN
        // 1514); a list's and a map's elements of the first value inside its own
        // iteration, each by a call, the second's found by their places (as
        // GraphEqual: an element kept by value in a node of the second value
        // that the program's code or another thread erases while the call
        // runs is read from its erased place; DESIGN 1504)
        class GraphDiff {
        public:
            GraphDiff() noexcept {
                views.bind(_held, "diff_fields");
            }

            vector<field_change> changes;

            SGCL_API void diff(const void* a, const void* b, const ValueOps* ops);

            // The views of the call (GraphViews: an entry's view down to the first pointer)
            GraphViews views;

        private:
            enum Kind : uint8_t {
                K_record,    // the fields side by side
                K_indexed,   // a vector's, a deque's, a fixed array's elements by their indexes, those of one side only changes
                K_kept_list, // two lists' elements kept past the thread's stack (a's in the items' a, b's in their b), by index
                K_kept_map   // two maps' entries kept past the thread's stack (a's, then b's), merged by their keys' texts
            };

            // A level: its path (_path up to end) and its parts in the side
            // buffers (K_record: pairs from m_items)
            struct Frame {
                Kind kind = K_record;
                const ValueOps* ops = nullptr;
                GraphNames names;
                const void* a = nullptr;   // K_indexed: the containers
                const void* b = nullptr;
                const ViewLink* views = nullptr;   // K_indexed: over the elements
                size_t end = 0;
                size_t i = 0;
                size_t nx = 0;
                size_t ny = 0;   // the kept kinds: b's elements or entries
                size_t j = 0;    // K_kept_map: b's next entry
                size_t m_items = 0, m_keys = 0, m_names = 0;
                uint8_t opened = 0;   // the open values it opened (its wrappers' values, its objects' barrier), closed with it
                bool elem = false;    // K_indexed: its pair of elements under way are open values (DESIGN 1514)
                bool again = false;   // it lies in what is gone through again (_keep)
            };

            SGCL_API Frame& _push(Kind kind, const ValueOps* ops, GraphNames names, size_t end);

            SGCL_INLINE_HOT const std::string_view* _resolve(const GraphNames& n) const noexcept {
                return n.ext ? n.ext : _names.data() + n.at;
            }

            // A pair of values compared, by frames, re-entered by the
            // comparisons by calls; its path is _path up to end
            SGCL_API void _run(const void* a, const void* b, const ValueOps* ops, GraphNames names, size_t end);

            // A pair of values compared: its changes when it needs no frame
            // (false), a frame for its parts pushed otherwise (true); its path
            // is _path up to end
            SGCL_API bool _begin(const void* a, const void* b, const ValueOps* ops, GraphNames names, size_t end);

            // _begin's chain of value forms, optionals and pointers, the
            // optionals' and variants' values and the objects' barrier opened
            // (opened: how many) while what they hold is compared
            SGCL_API bool _chain(const void* a, const void* b, const ValueOps* ops, GraphNames names, size_t end, uint8_t& opened);

            // The fields side by side, from two lists on the stack of this
            // call only (the names of a's copied)
            SGCL_API SGCL_NOINLINE void _record(const void* a, const void* b, const ValueOps* ops, size_t end);

            // A list's elements: a's inside its own iteration, each compared
            // with b's of its index by a call; those of one side only changes
            SGCL_API SGCL_NOINLINE void _list(const void* a, const void* b, const ValueOps* ops, GraphNames names, size_t end);

            // A map's entries: a's inside its own iteration in order of their
            // keys' texts, merged with b's (in the same order) by a call each
            SGCL_API SGCL_NOINLINE void _map(const void* a, const void* b, const ValueOps* ops, GraphNames names, size_t end);

            // Two maps under _map: a's entries against b's, taken already;
            // the key of b's next one, and that one a change of its own
            struct MapWalk {
                GraphDiff* d;
                const void* a;
                const ValueOps* ops;
                const ViewLink* here;
                GraphNames names;
                size_t end, mi, ny, j;   // the path's; b's: the first in _items, how many, the next
                bool keep;
            };
            SGCL_API void _map_entries(MapWalk& w);
            SGCL_API std::string_view _map_key(const MapWalk& w) const;
            SGCL_API void _map_added(MapWalk& w);

            // A list or a map past the thread's stack (graph_by_calls): both
            // values' elements kept (a pointer element by its object, held;
            // an element by value by its place), compared in a frame
            SGCL_API SGCL_NOINLINE void _kept(const void* a, const void* b, const ValueOps* ops, GraphNames names, size_t end);

            // The text of a value of before (side 0) or after (1)
            std::string _text(int side, const void* p, const ValueOps* ops, const ViewLink* over, GraphNames names) {
                return GraphText::part(p, ops, _resolve(names), names.count, views, over, _written[side], changes, _told);
            }

            // A value compared whole: one change when it differs
            SGCL_API SGCL_NOINLINE void _whole(const void* a, const void* b, const ValueOps* ops, GraphNames names, size_t end);

            // A frame's next pair compared (true when it pushed a frame),
            // false when its parts are done
            SGCL_API bool _step(Frame& fr);

            // What is done with a pair of objects
            enum class Pass : uint8_t {
                into,    // gone through
                over,    // the same object, a pair met before (a cycle), or one known for equal: no change
                whole    // one change at its own path, where not equal
            };

            // A pair of objects met (pa, pb: the pointers, of ops; null for
            // kept objects, held already). The rule (DESIGN 1657): two of
            // which neither was gone through before are gone through. Two of
            // which one was, with another partner, are so while the sizes of
            // all objects so met again (GraphSize) come to at most
            // GraphBounds::met_again more than those of the objects gone
            // through; a pair that would take them past that is one change
            // where not equal. So the objects read are at most
            // twice those of the values and that many more, whatever leads to
            // what: each pair's size is asked for before it is gone through,
            // and those waiting in the frames are paid for. The sizes and the
            // order are the values' own: one input gives one result.
            //
            // The sizes are asked for when they matter: of an object when it
            // is met again, of all when the first sum comes past the bound.
            // There, or where the pairs come to more than three for each
            // object, the objects are parted into classes too
            // (GraphEqual::part), so that equal ones cost no more.
            //
            // That holds where the values are one graph. A getter that makes
            // its object at each call would give every object met again new
            // ones below it, which nobody met before: see _resume
            SGCL_INLINE_HOT Pass _pass(const void* pa, const void* pb, const void* x, const void* y, const ValueOps* ops) {
                const ValueOps* const in = ops->inner();
                const uint32_t type = views.types->of(in);
                const GraphPassed::Found found = _passed.find(x, y, type);
                if (found.x != GraphPassed::None || found.y != GraphPassed::None || _again) [[unlikely]] {
                    return _weighed(pa, pb, x, y, ops, type, found);
                }
                if (pa) {
                    views.hold(pa, ops);   // both to the call's end: _passed knows them by their addresses
                    views.hold(pb, ops);
                }
                _passed.add(x, y, type, found);
                return Pass::into;
            }
            SGCL_API SGCL_NOINLINE Pass _weighed(const void* pa, const void* pb, const void* x, const void* y, const ValueOps* ops, uint32_t type, const GraphPassed::Found& found);

            // The objects parted into classes
            SGCL_API void _part();

            // The walk goes on in a part of what is gone through again, or
            // not (keep). What an object holds by value, and all that lies
            // below it, is gone through once for the first pair the object is
            // met in; from the second on each getter there, each value form
            // and each range that gives its elements by value is asked once
            // at a place, and what it gave is given again there
            // (GraphViews::given), to the walk and to the sizes.
            // So a place gives at most two objects, one before and one kept,
            // and what is gone through is at most twice what the values are.
            // Kept only where something given may lead to an object
            // (GraphViews::gave): the first that does at such a
            // place is asked there once more. Once the objects are parted
            // all is kept: the classes are of what was given there.
            //
            // Every container that gives its elements at no place of their
            // own is walked by the copies' (GraphViews::placeless), so that
            // the walk may be told so anywhere
            SGCL_INLINE_HOT void _resume(bool keep) {
                if (_again) [[unlikely]] {
                    _resume_again(keep);
                }
            }
            SGCL_API void _resume_again(bool keep);

            // The size of the object of value side first gone through in pair i
            SGCL_API size_t _size(size_t side, size_t i);

            static constexpr size_t LeastParted = 256;   // the pairs met before the objects are parted

            struct AgainEnd {
                SGCL_API void operator()(GraphAgain* a) const noexcept;
            };

            // The comparison of the values compared whole, one for the call:
            // what it settled under one field is not compared again under
            // the next
            SGCL_API GraphEqual& _comparison();

            // A change at the path _path up to end
            SGCL_API void _change(size_t end, const std::string& before, const std::string& after);

            GraphHeld _held;
            GraphPassed _passed;                                        // the objects gone through,
            std::unique_ptr<GraphAgain, AgainEnd> _again;               // and from the first met again on what is asked of them
            const void* _a = nullptr;                                   // the two values,
            const void* _b = nullptr;
            const ValueOps* _of = nullptr;                              // and their type
            bool _keep = false;                                         // what is under way lies in what is gone through again (_resume)
            std::optional<GraphEqual> _equal;                           // the comparison of the values compared whole (_comparison)
            GraphWritten _written[2];                                   // the objects before's texts wrote, and after's
            std::unique_ptr<GraphGiven, GivenEnd> _told;                // what getters gave the texts of both (GraphText::part), from the second that asked on
            const ViewLink* _cur = nullptr;                             // the views over the values _begin is given
            GraphPath _path;                                            // the live levels' paths
            sgcl::detail::SmallVector<GraphItem, 16> _items;            // the levels' parts; b's list and map elements of the comparisons by calls under way
            std::string _keys;                                          // b's map keys
            sgcl::detail::SmallVector<std::string_view, 32> _names;     // their fields' names
            bool _by_places = false;                                    // graph_walks_by_places, read where the call began
            sgcl::detail::FrameStack<Frame, 8> _frames;
        };

        // --- the copy ---

        // A deep copy, never a call a level for what the data nests by
        // value in records, vectors, deques and fixed arrays. No place of
        // the source is kept across the program's code (a getter, a value
        // form, a describe object by object, a type's own text or JSON, a
        // setter, a map's keys' text and their from_text in take_entries, a
        // set's comparison in take; DESIGN 1508): a vector's, a deque's
        // and a fixed array's elements are found by their index, the count
        // read again before each, and the element open while it is copied
        // (GraphOpen: the source's and the copy's, side by side), so that
        // the program's code that moves it, erases it, resets the optional
        // or switches the variant it lies in throws std::logic_error; a
        // list's, a set's and a map's elements are copied inside the
        // source's own iteration, each by a call while the thread's stack
        // lasts (graph_by_calls), by places kept past it (graph_keep: the
        // tools' stated limit), and elements without parts and with no
        // code of the program (numbers, strings, pointers but a set's)
        // through the copy's own read_elements or read_entries, from places
        // no code of the program can move while it runs. The copy of a
        // container is made with the count its source has when its copy
        // begins: a vector, a deque or a list whose count the program's code
        // changes meanwhile throws; a set, a map and an immutable or
        // concurrent container, made in a block and moved in at once
        // (ValueOps::stage, take, take_entries), take what the iteration
        // gave (an element erased ahead passed over), and throw where it
        // gives more or, hashed, where the count read again after the
        // iteration is larger (a growth relinks the table: _grew). A set
        // orders or hashes an element as it takes it,
        // which may look at what the element's pointers lead to, so while a
        // set's elements are copied every object they reach is filled at
        // once (_eager), the ones made before and not yet filled too
        class GraphClone {
        public:
            GraphClone() noexcept {
                views.bind(_held, "clone");
            }

            // dst holds a default value of the type; filled as src, the
            // objects its pointers lead to after (fill())
            SGCL_API void copy(void* dst, const void* src, const ValueOps* ops);

            // The objects made and not yet filled, filled; each may make
            // more
            SGCL_API void fill();

            // The views of the call (GraphViews: an entry's view down to the first pointer)
            GraphViews views;

        private:
            // An object made, to be filled as its original (the copy holds
            // it, and _made); dst null: filled already, at once
            struct Pending {
                void* dst;
                const void* src;
                const ValueOps* ops;
            };

            // A copy made, its original (held to the call's end: _made knows
            // it by its address), and its place in _pending while it waits
            // there
            struct Made {
                tracked_ptr<const void> copy;
                tracked_ptr<const void> source;
                size_t pending;
            };

            // An object copied as one of a type (its number: GraphTypes)
            struct MadeKey {
                uintptr_t object;
                uint32_t type;

                bool operator==(const MadeKey&) const = default;
            };

            struct MadeHash {
                SGCL_INLINE_HOT size_t operator()(const MadeKey& k) const noexcept {
                    uint64_t h = (uint64_t(k.object) ^ k.type) * 0xff51afd7ed558ccdull;
                    return size_t(h ^ (h >> 33));
                }
            };

            static constexpr size_t NotPending = SIZE_MAX;

            enum Kind : uint8_t {
                K_parts,     // parts filled one after another: a record's fields, a fixed array's or a tuple's elements
                K_indexed,   // a vector's or a deque's elements with parts, by index (the copy's by index, or its block)
                K_read,      // elements without parts or code: copied inside the copy's read_elements or read_entries
                K_kept,      // a list's, a set's or a map's elements kept past the thread's stack, filled one after another
                K_commit     // a value made apart for a setter, filled, then given to it
            };

            enum Phase : uint8_t {
                P_read,    // K_read: its call to make
                P_parts,   // its parts filled
                P_made,    // K_read: the objects its call made, filled at once when _eager
                P_take     // the block's elements moved in
            };

            struct Frame {
                Kind kind = K_parts;
                Phase phase = P_parts;
                bool eager = false;      // it raised _eager while its elements are filled
                bool by_index = false;   // K_read: the source's elements by their index
                bool reread = false;     // K_read by index: its leaves run the program's code, the count read again before each
                uint8_t opened = 0;      // the open values its value's chain opened, closed with it
                uint8_t elem = 0;        // K_indexed: the open values of its element under way (source, copy)
                void* dst = nullptr;
                const void* src = nullptr;
                const ValueOps* ops = nullptr;
                size_t i = 0;
                size_t n = 0;            // its elements (entries)
                size_t parts = 0;        // K_parts, K_commit: its parts to fill (from m_items)
                size_t mark = 0;         // K_read: _pending's size before its call; K_indexed: the epoch its count was read at
                void* staged = nullptr;  // the block of a copy not in place; K_commit: the value made
                const ViewLink* views = nullptr;           // the views over its parts (a container's elements)
                const MapperAccessor* commit = nullptr;    // K_commit: the setter
                size_t m_items = 0, m_kept = 0, m_dsts = 0, m_entries = 0, m_keys = 0;   // its parts' place in the side buffers
            };

            SGCL_API void _run(void* dst, const void* src, const ValueOps* ops, bool object);

            SGCL_API Frame& _push(Kind kind, void* dst, const void* src, const ValueOps* ops);

            // The object of a made copy waiting in _pending, taken out of it
            // (null when it is filled or being filled)
            // The copy made of the object that a pointer of the type may lead
            // to: the one made as that type, or as the whole object it is;
            // null: none
            SGCL_API Made* _made_before(MadeKey key, const tracked_ptr<const void>& source, const ValueOps* type) noexcept;
            SGCL_API Pending* _waiting(Made& m, const void* object) noexcept;

            // A value copied: whole when it needs no frame (false), a frame
            // for its parts pushed otherwise (true); object: the object of a
            // pointer, held, the open values under it read again once the
            // copy leaves it
            SGCL_API bool _begin(void* dst, const void* src, const ValueOps* ops, bool object = false);

            // _begin's chain of optionals, pointers and variants, the values
            // it opens counted in opened
            SGCL_API bool _chain(void* dst, const void* src, const ValueOps* ops, uint8_t& opened);

            // A pointer to object (its place in the source, or null where the
            // walk holds the object): the copy's pointer set to its copy, made
            // or shared; true when the object is to be filled now (dst, src
            // and ops then the object's)
            SGCL_API bool _pointer(void*& dst, const void*& src, const ValueOps*& ops, const void* object, const void* place, uint8_t& opened);

            SGCL_API void _scalar(void* dst, const void* src, const ValueOps* ops);

            // A record's table, the type's describe run object by object
            // counted as the program's code
            SGCL_API const MapperTable& _table(const void* p, const ValueOps* ops, field_list& scratch);

            // The fields side by side, from two lists on the stack of this
            // call only
            SGCL_API SGCL_NOINLINE void _record(void* dst, const void* src, const ValueOps* ops);

            // A sequence, a set or a map: a frame for its elements pushed
            // (true), or copied inside its own iteration (false)
            SGCL_API SGCL_NOINLINE bool _container(void* dst, const void* src, const ValueOps* ops);

            // The elements of a list, a set or a map copied inside the
            // source's iteration, each by a call
            SGCL_API SGCL_NOINLINE void _by_calls(void* dst, const void* src, const ValueOps* ops);

            // The copy of a sequence filled in place (the library's or
            // std's) read with n default elements, their places kept for the
            // copy when places (a list's)
            SGCL_API void _defaults(void* dst, const ValueOps* ops, size_t n, bool places);

            // A frame's next part (true when it pushed a frame), false when
            // it is done
            SGCL_API bool _step(Frame& f);

            // K_indexed's next element (true when it pushed a frame)
            SGCL_API bool _indexed(Frame& f);

            // K_read: the container read through its call, each element
            // copied inside it
            SGCL_API void _read(Frame& f);

            // An element without parts copied: a value without parts, or a
            // pointer (its place, or its object held: ops tagged), its
            // object made and left to _pending (an object made before and
            // waiting, while a set's elements are filled, moved to the top
            // of _pending for this frame to fill)
            SGCL_API void _shallow(void* dst, const void* src, const ValueOps* ops);

            // The block's elements moved in
            SGCL_API void _take(Frame& f);

            // A staged block's n elements moved into dst: a map's under the
            // keys of _entries from entries, the open values read again
            // after every key core makes from its text and after the map is
            // assigned where the keys' type has a text of its own, and after
            // a set's take where its comparison is the program's; a key that
            // does not read back: invalid_argument
            SGCL_API void _move_in(void* dst, const ValueOps* ops, void* block, size_t entries, size_t n);

            // The key of _entries[entry] refused by its type's from_text:
            // invalid_argument naming its text
            [[noreturn]] SGCL_API SGCL_NOINLINE void _refused(size_t entry);

            // A setter's value made apart, a frame to fill it pushed
            SGCL_API void _make(const GraphPair& t);

            // K_commit: the value filled given to the setter
            SGCL_API void _commit(Frame& f);

            // A setter the walk gives a value made apart (a default made,
            // moved in after): one that can be, or invalid_argument; name
            // its entry's (empty: a value form)
            SGCL_API static const MapperAccessor* _settable(const MapperAccessor& a, std::string_view name);

            // The program's code changed a container whose copy has another
            // count: std::logic_error
            [[noreturn]] SGCL_API SGCL_NOINLINE static void _changed();

            // A set's, a map's, an immutable or a concurrent container's
            // iteration gave more elements than its copy was made for, or a
            // hashed container holds more after its iteration than it gave
            // (by the program's code, or by another thread where it is a
            // concurrent container): std::logic_error (DESIGN 1508)
            [[noreturn]] SGCL_API SGCL_NOINLINE static void _grew();

            // the copies made, by the address and type of their original: a managed
            // map, as it holds the copies' and the originals' pointers
            GraphHeld _held;
            map<MadeKey, Made, MadeHash> _made;
            std::vector<Pending> _pending;
            uint32_t _eager = 0;   // the sets whose elements are being filled: every object reached filled at once
            bool _by_places = false;   // graph_walks_by_places, read where the call began
            const ViewLink* _cur = nullptr;   // the views over the values _begin is given
            vector<tracked_ptr<const void>> _stages;   // the staged blocks, a staging level one (managed: they hold the elements)
            sgcl::detail::SmallVector<GraphPair, 16> _items;     // (destination, source, operations) of the levels' parts
            sgcl::detail::SmallVector<GraphKeptPart, 16> _kept;  // the elements kept past the stack, or without parts
            sgcl::detail::SmallVector<void*, 16> _dsts;          // the places of a list's copy's elements
            sgcl::detail::SmallVector<GraphKey, 16> _entries;    // the maps' keys, in the key buffer
            std::string _keys;                                     // their texts
            sgcl::detail::FrameStack<Frame, 8> _frames;
        };

        // --- the constraints ---

        // validate: the objects of its pointers held to the call's end (its
        // seen set keys them by their addresses); a vector's, a deque's and a
        // fixed array's elements by index, the count read again, the open
        // element read again after the program's code ran (DESIGN 1514); a
        // list's, a set's and a map's inside the container's own iteration,
        // each walked by a call (DESIGN 1504)
        class GraphValidate {
        public:
            GraphValidate() noexcept {
                views.bind(_held, "validate");
            }

            vector<error> errors;

            SGCL_API void walk(const void* p, const ValueOps* ops);

            // The value at the top checked once too, when a pointer inside
            // leads back to it
            void root(const void* p, const ValueOps* ops) {
                (void)_first(p, ops);
            }

            // The views of the call (GraphViews: an entry's view down to the first pointer)
            GraphViews views;

        private:
            enum Kind : uint8_t {
                K_record,    // the fields: each one's failures reported, then the field walked
                K_parts,     // a tuple's elements, named by their indexes
                K_indexed,   // a vector's, a deque's, a fixed array's elements by their indexes
                K_kept       // a list's, a set's (by their indexes) or a map's (by their keys) elements kept, past the thread's stack
            };

            // A field's constraint that failed, found when its record began
            struct Fail {
                errc code;
                std::string why;
            };

            struct Frame {
                Kind kind = K_record;
                const void* p = nullptr;           // K_indexed: the container
                const ValueOps* ops = nullptr;
                const ViewLink* views = nullptr;   // K_indexed: over the elements
                size_t end = 0;   // its path: _path up to end
                size_t i = 0;
                size_t n = 0;
                size_t m_items = 0, m_fails = 0, m_keys = 0;
                uint8_t opened = 0;   // the open values it opened (its wrappers' values, its object's barrier), closed with it
                bool elem = false;    // K_indexed: its element under way is an open value (DESIGN 1514)
            };

            SGCL_API Frame& _push(Kind kind, size_t end);

            // A value walked by frames, re-entered by the walks by calls;
            // its path is _path up to end
            SGCL_API void _run(const void* p, const ValueOps* ops, size_t end);

            // A value walked: nothing to wait for (false), or a frame for
            // its parts pushed (true); its path is _path up to end
            SGCL_API bool _begin(const void* p, const ValueOps* ops, size_t end);

            // _begin's chain of optionals and pointers, the optionals' and
            // variants' values and the objects' barriers opened (opened: how
            // many) while what they hold is walked
            SGCL_API bool _chain(const void* p, const ValueOps* ops, size_t end, uint8_t& opened);

            // A list's, a set's or a map's elements inside its own iteration,
            // each walked by a call at its index's or its key's path
            SGCL_API SGCL_NOINLINE void _by_calls(const void* p, const ValueOps* ops, size_t end);

            // The same past the thread's stack (graph_by_calls): the elements
            // kept (a pointer element by its object, held; one by value by
            // its place), walked from a frame (K_kept)
            SGCL_API SGCL_NOINLINE void _kept(const void* p, const ValueOps* ops, size_t end);

            // A record's fields, each with the failures of its own checks,
            // from a field list on the stack of this call only
            SGCL_API SGCL_NOINLINE void _record(const void* p, const ValueOps* ops, size_t end);

            // A frame's next part (true when it pushed a frame), false when
            // its parts are done
            SGCL_API bool _step(Frame& fr);

            // A field's own checks, their failures kept for when it is walked
            SGCL_API SGCL_NOINLINE void _check(const MapperTable& fields, const MapperEntry& f, const void* value, const ValueOps* ops);

            // An error at the path _path up to end
            SGCL_API void _fail(errc code, size_t end, const std::string& why);

            // Whether the object is met the first time as one of the type
            SGCL_API bool _first(const void* object, const ValueOps* type);

            GraphHeld _held;
            GraphPairTable _seen;                              // the objects checked
            const ViewLink* _cur = nullptr;                    // the views over the values _begin is given
            GraphPath _path;                                   // the live levels' paths
            sgcl::detail::SmallVector<GraphItem, 16> _items;   // the levels' parts
            std::vector<Fail> _fails;                          // their fields' failures, found ahead
            std::string _keys;                                 // the kept maps' keys
            bool _by_places = false;                           // graph_walks_by_places, read where the call began
            sgcl::detail::FrameStack<Frame, 8> _frames;
        };
    }

    template<class T>
    bool deep_equal(const T& a, const T& b) {
        detail::GraphEqual e;
        return e.same(std::addressof(a), std::addressof(b), detail::value_ops<T>());
    }

    template<class T>
    size_t deep_hash(const T& value) {
        detail::GraphHeld held;
        detail::GraphHash h(held);
        return h.hash(std::addressof(value), detail::value_ops<T>());
    }

    template<class T>
    string debug_string(const T& value) {
        detail::GraphText t;
        return string(t.text(std::addressof(value), detail::value_ops<T>()));
    }

    template<class T>
    vector<field_change> diff_fields(const T& before, const T& after) {
        detail::GraphDiff d;
        d.diff(std::addressof(before), std::addressof(after), detail::value_ops<T>());
        return std::move(d.changes);
    }

    template<class T>
    T clone(const T& value) {
        static_assert(std::is_default_constructible_v<T>, "clone: T needs a default constructor");
        T copy{};
        detail::GraphClone c;
        c.copy(std::addressof(copy), std::addressof(value), detail::value_ops<T>());
        c.fill();
        return copy;
    }

    template<class T>
    vector<error> validate(const T& value) {
        detail::GraphValidate v;
        v.root(std::addressof(value), detail::value_ops<T>());
        v.walk(std::addressof(value), detail::value_ops<T>());
        return std::move(v.errors);
    }

    template<class V, class T>
    bool deep_equal(const V& a, const V& b, const mapper_view<T>& view) {
        detail::GraphEqual e;
        e.views.use(detail::MapperAccess::call(view));
        return e.same(std::addressof(a), std::addressof(b), detail::value_ops<V>());
    }

    template<class V, class T>
    size_t deep_hash(const V& value, const mapper_view<T>& view) {
        detail::GraphHeld held;
        detail::GraphHash h(held);
        h.views.use(detail::MapperAccess::call(view));
        return h.hash(std::addressof(value), detail::value_ops<V>());
    }

    template<class V, class T>
    string debug_string(const V& value, const mapper_view<T>& view) {
        detail::GraphText t;
        t.views.use(detail::MapperAccess::call(view));
        return string(t.text(std::addressof(value), detail::value_ops<V>()));
    }

    template<class V, class T>
    vector<field_change> diff_fields(const V& before, const V& after, const mapper_view<T>& view) {
        detail::GraphDiff d;
        d.views.use(detail::MapperAccess::call(view));
        d.diff(std::addressof(before), std::addressof(after), detail::value_ops<V>());
        return std::move(d.changes);
    }

    template<class V, class T>
    V clone(const V& value, const mapper<T>& m) {
        static_assert(std::is_default_constructible_v<V>, "clone: the type copied needs a default constructor");
        V copy{};
        detail::GraphClone c;
        c.views.use(detail::MapperAccess::call(m));
        c.copy(std::addressof(copy), std::addressof(value), detail::value_ops<V>());
        c.fill();
        return copy;
    }

    template<class V, class T>
    vector<error> validate(const V& value, const mapper_view<T>& view) {
        detail::GraphValidate v;
        v.views.use(detail::MapperAccess::call(view));
        v.root(std::addressof(value), detail::value_ops<V>());
        v.walk(std::addressof(value), detail::value_ops<V>());
        return std::move(v.errors);
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::encoding::field_change) == 24);
    static_assert(alignof(sgcl::encoding::field_change) == 8);
}
#endif
// ABI layout end
