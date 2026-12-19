//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>   // SGCL_INLINE_HOT
#include <sgcl/core/detail/value_ops.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace sgcl::inline v1::encoding::detail {
    using namespace sgcl::detail;

    // The objects two values reach, parted into classes of equal ones
    // (DESIGN 1656): what deep_equal and diff_fields turn to where comparing
    // pair by pair costs more than the objects (GraphEqual::_weigh).
    //
    // Each object is read once, by deep_hash's walk (GraphHash::nodes), into
    // a node: the hash of all in its value that is no pointer, and a link for
    // each pointer, to the object's node, with the hash of the pointer's
    // place: its index in a list, its key in a map with its number among the
    // entries of that key's text, and for an element of a set nothing but
    // what stands beside it in that element. A value inside
    // an object with two links or more is a node of its own, so that a set
    // of values that hold pointers is, as a set of pointers, a multiset of
    // links, each of one place and one node. No code of the program runs
    // after that.
    //
    // Two nodes are of one class at first where their types and hashes are
    // the same. A class S parts another where two of its nodes have not the
    // same links into S; it is asked of every class, and of every part a
    // class falls into but the largest (what the whole and the others
    // answered, it does not change). A node is so read through its links in
    // only when its class has halved: links * log n steps, whatever the
    // links of one object, and a sort of each class's nodes met. What is
    // left is the largest relation no difference refutes: a cycle and its
    // unrolling are one class.
    //
    // Equal values are always of one class, unequal ones of two but for
    // hashes that meet by chance. So a difference of classes is sure, and
    // equality is checked: GraphEqual compares each object with one of its
    // class, pointers by their classes, and what differs goes out of the
    // class, all its kinds at once (part()). Asked again are then only the
    // objects that lead to one whose class has another number since, whatever
    // the others are: the largest part of a class keeps its number, so that
    // is at most log n times a link, and k kinds of one hash cost k
    // comparisons for each object of that hash, none for another's.
    //
    // Memory of one call, no tracked word in it: the objects are held by the
    // call (GraphHeld). The numbers are 32 bits: std::length_error past
    // 2^32 - 2 nodes or links
    class GraphClasses {
    public:
        static constexpr uint32_t None = UINT32_MAX;

        // tool: what an error names
        explicit GraphClasses(const char* tool) noexcept
            : _tool(tool) {}

        struct Node {
            const void* object;   // null: a value inside one, or one of the two values
            size_t hash;
            uint32_t type;        // its number (GraphTypes); None: no object
            uint32_t links;       // its links: _links from here,
            uint32_t count;       // so many
            bool second;          // reached from the second value
        };

        // --- the reading: the walk of one value at a time ---

        // A pointer to an object of the type: a link of the part under way.
        // Whether the object was met the first time (to be held, and read)
        bool link(const void* object, uint32_t type, const ValueOps* ops);

        // A part of the value begun, its links those made from now on
        SGCL_INLINE_HOT void part() {
            _parts.push_back(_open.size());
        }

        // The part's links made one, the part hashed as h: the part's hash
        // from now on. With two links or more the part is a node, its one
        // link to that
        SGCL_INLINE_HOT size_t join(size_t h) {
            return _open.size() - _parts.back() > 1 ? _joined(h) : h;
        }

        // The part's one link, if any, is at the place hashed as t
        void place(size_t t);

        SGCL_INLINE_HOT void done() noexcept {
            _parts.pop_back();
        }

        // The value walked is done, hashed as h, the links of its part its
        // node's: a node of its own for one of the two values, or that of an
        // object met before
        uint32_t value(size_t h);
        void object(uint32_t node, size_t h);

        // The first value and all it reaches are read: what is met from now
        // on is the second's
        void second() noexcept;

        // --- the parting ---

        // The classes from the nodes' hashes, then by their links until
        // none parts
        void begin();

        // An object found unequal to its class's first: which of the kinds
        // of its class that are not the first's it is of, from 1
        struct Kind {
            uint32_t node;
            uint32_t kind;
        };

        // The objects to be compared with one of their class, class by
        // class: all of them first, then those that lead to one whose class
        // has changed since they were. Not those of a class with no object of
        // the second value's, which nobody asks for
        std::vector<uint32_t> asked() const;

        // One of the class that is not asked, so that has been compared; None
        uint32_t compared(uint32_t c) const noexcept;

        // The ones asked are compared: the kinds out of their classes, and
        // the parting gone on with
        void part(const std::vector<Kind>& kinds);

        // --- the classes ---

        // The class of an object, None of one not read
        SGCL_INLINE_HOT uint32_t of(const void* object, uint32_t type) const noexcept {
            const uint32_t at = _cap ? _slots[_slot(object, type)] : 0;
            return at ? _class[at - 1] : None;
        }

        SGCL_INLINE_HOT uint32_t of(uint32_t node) const noexcept {
            return _class[node];
        }

        size_t size() const noexcept {
            return _nodes.size();
        }

        // The objects met so far
        size_t objects() const noexcept {
            return _objects;
        }

        const Node& node(uint32_t i) const noexcept {
            return _nodes[i];
        }

        const ValueOps* ops(const Node& n) const noexcept {
            return _ops[n.type];
        }

        // Whether the node was reached from the first value
        bool first(uint32_t i) const noexcept {
            return i < _seconds;
        }

        // What only the parting needs given back: the classes stay
        void settle();

        // The links followed and the nodes sorted so far (the tests' count)
        uint64_t steps = 0;

    private:
        struct Link {
            size_t place;
            uint32_t to;
            uint32_t from;   // the node it is of
        };

        size_t _joined(size_t h);
        uint32_t _add(const void* object, size_t h, uint32_t type);
        void _take(uint32_t node);   // the links of the part under way given to the node
        void _seen_again(uint32_t node);
        void _grow();

        SGCL_INLINE_HOT size_t _slot(const void* object, uint32_t type) const noexcept {
            uint64_t h = uint64_t(reinterpret_cast<uintptr_t>(object));
            h ^= h >> 33;
            h *= 0xff51afd7ed558ccdull;
            h ^= h >> 33;
            size_t i = size_t(h) & (_cap - 1);
            while (_slots[i] && (_nodes[_slots[i] - 1].object != object || _nodes[_slots[i] - 1].type != type)) {
                i = (i + 1) & (_cap - 1);
            }
            return i;
        }

        void _touch(uint32_t node);
        void _part(uint32_t c);
        void _part_touched();
        void _ask(uint32_t node);   // of every object that leads to the node
        void _run();

        const char* _tool;
        std::vector<Node> _nodes;
        std::vector<Link> _links;
        std::vector<const ValueOps*> _ops;    // by a type's number
        std::unique_ptr<uint32_t[]> _slots;   // the objects' nodes by address and type, each and 1 (0: none), at most three quarters full
        size_t _cap = 0;
        size_t _objects = 0;
        std::vector<Link> _open;              // the links of the parts under way
        std::vector<size_t> _parts;           // where each part's links begin
        std::vector<uint32_t> _again;         // nodes of the first value met by the second, their links to be followed
        size_t _seconds = SIZE_MAX;           // the first node met by the second value alone

        std::vector<uint32_t> _class;         // a node's class
        std::vector<uint32_t> _order;         // the nodes, class by class
        std::vector<uint32_t> _at;            // a node's place there
        std::vector<uint32_t> _first;         // a class's first place,
        std::vector<uint32_t> _size;          // how many nodes it has,
        std::vector<uint32_t> _met;           // and how many of them, at its front, the class under way has links from
        std::vector<size_t> _sum;             // what links a node has into the class under way
        std::vector<uint32_t> _in;            // the links by the nodes they lead to
        std::vector<uint32_t> _in_from;       // a node's first there
        std::vector<uint32_t> _queue;         // the classes to part the others by
        std::vector<uint32_t> _split;         // the classes the one under way has links from
        std::vector<uint32_t> _second;        // how many of a class the second value reaches
        std::vector<uint32_t> _asked;         // the nodes to be compared, and the values inside them passed on the way,
        std::vector<uint8_t> _stale;          // each with its mark here
        bool _checking = false;               // the first parting is done: what moves from now on is asked for
    };
}
