//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/detail/small_vector.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>
#include <type_traits>
#include <typeinfo>
#include <vector>

// The operations of the types and their tables are core's (core/detail/value_ops.h)
namespace sgcl::inline v1::encoding::detail {
    using namespace sgcl::detail;
}

// The walk of a value of a described type as a graph, what the CBOR of object
// graphs and the tools over describe (deep_equal, deep_hash, debug_string,
// diff_fields, clone) share: a value's direct parts by its kind, and the
// objects tracked pointers reach counted, each once, so that a shared object
// and a cycle are told from a tree.
namespace sgcl::inline v1::encoding::detail {
    class GraphGiven;   // src/encoding/detail/graph_given.h

    struct GivenEnd {
        SGCL_API void operator()(GraphGiven* g) const noexcept;
    };

    // What a walk holds to its end (DESIGN 1504): every object a pointer led
    // it to, from the first meeting, and the values the getters of views
    // gave. A holder on the stack of the call (a walker's member, or a
    // local of the tool's template where the walker may live in memory of
    // new: deep_equal's hasher of a set's elements, in a frame of the heap,
    // holds into its walk's): the walks keep the objects' places in frames
    // and side buffers past the first eight, in memory the collector does
    // not read, and key them by their addresses for the whole call, while
    // the program's code (a getter, a value form, a to_json) runs and may let
    // go of the last pointer to one
    //
    // The first sixteen in the holder itself (a walk of a small value
    // allocates nothing for them), the rest in a library vector, made at 64
    // and doubled. The holder lies where its walker lies: on the stack of
    // the call
    class GraphHeld {
    public:
        GraphHeld() noexcept = default;
        GraphHeld(const GraphHeld&) = delete;
        GraphHeld& operator=(const GraphHeld&) = delete;

        // the copies' own memory given back here, not at their block's sweep
        SGCL_INLINE_HOT ~GraphHeld() {
            if (!_copied.empty()) [[unlikely]] {
                _give_back();
            }
        }

        SGCL_INLINE_HOT void push_back(const tracked_ptr<const void>& p) {
            if (_n < Inline) [[likely]] {
                _first[_n++] = p;
                return;
            }
            _spill(p);
        }

        // A block of n copies of elements of ops (graph_copies), held to the
        // walk's end and then emptied
        SGCL_API SGCL_NOINLINE void copies(const tracked_ptr<const void>& owner, void* first, size_t n, size_t stride, const ValueOps* ops);

    private:
        static constexpr size_t Inline = 16;

        struct Copied {
            unsigned char* first;   // kept alive by the holder's own pointer to the block
            size_t n;
            size_t stride;
            const ValueOps* ops;
        };

        SGCL_API SGCL_NOINLINE void _spill(const tracked_ptr<const void>& p);
        SGCL_API SGCL_NOINLINE void _give_back() noexcept;

        tracked_ptr<const void> _first[Inline];
        size_t _n = 0;
        vector<tracked_ptr<const void>> _more;
        std::vector<Copied> _copied;
    };

    // The values by value a walk has open, and what tells each is where it
    // was (DESIGN 1514): an element of a vector, a deque or a fixed array
    // (its container, index, place and the container's count), an
    // optional's value (the optional engaged, the value's place), a
    // variant's (its alternative and place), an element of a list, a set or
    // a map core's checked walk hands out with its node (the node linked:
    // held_in; DESIGN 1568); a barrier where the walk
    // entered an object a pointer led it to, which it holds. Every call
    // into the program's code counts (ran: a getter, a value form, a
    // describe, a to_text, a to_json, a map's keys' text); before the walk
    // reads again under an open value (check: every step of a frame, every
    // field of a record, every return into a container's iteration) the
    // open values from the nearest barrier up are read again, at most
    // Guarded of them (those under a barrier once the walk leaves its
    // object, if the program's code ran inside it), and the Newest ones,
    // whatever the depth, and past them down to the nearest two elements
    // (an optional's value and a variant's alternative between counted
    // with them, at most Extension more): the values the walk reads next
    // and what holds them (in a walk of two values the pair it compares,
    // the wrappers that hold it and the nearest element pair). One moved,
    // erased or reset throws std::logic_error: the walk never reads it
    // again. Between the two, past Guarded open values under one object and
    // below the newest, nothing is read again while the walk is deeper;
    // when it closes back to one of them, the next test reads again, an
    // object entered between included (the barrier keeps what the test
    // left unread), and no open value but a node is closed before a test
    // read it after the program's code last ran (a node `drop` closes with
    // no test when its callback returns: the test after the element's last
    // getter read it, and core's held walk passes over an element erased
    // later): a stated limit for a change made in place
    // there; one the program's code destroys there (an element erased at or
    // before the open one, a container emptied or moved, an optional reset,
    // a variant switched) leaves the newest inside destroyed objects, which
    // the next test reads through: undefined behaviour, a stated limit too
    // (core's change gives each level a hold of its buffer and makes the
    // test one step; a longer test does not lift it). The cost of a
    // test stays constant, at most Guarded + Newest + Extension values. A
    // node an element is opened by is read where it lies among them and
    // counted apart: each range holds at most as many nodes as values, so
    // the bounds above count values alone and a test reads at most twice
    // them (DESIGN 1568). Nested walks of one tool share it
    class GraphOpen {
    public:
        // The open values by value under one object that are read again
        // after the program's code ran
        static constexpr size_t Guarded = 16;

        // The newest open values, read again after the program's code ran
        // whatever the depth
        static constexpr size_t Newest = 4;

        // Past the newest, the values read down to the nearest two elements
        // at most (a chain of optionals and variants longer than this
        // between a leaf and its element is reached only through a map's,
        // a list's or a set's values, whose node holds the place)
        static constexpr size_t Extension = 16;

        explicit GraphOpen(const char* tool) noexcept
            : _tool(tool) {}

        GraphOpen(const GraphOpen&) = delete;
        GraphOpen& operator=(const GraphOpen&) = delete;

        const char* tool() const noexcept {
            return _tool;
        }

        void set_tool(const char* tool) noexcept {
            _tool = tool;
        }

        // The program's code was called: counted only while a value is open
        // (a value opened later is opened after it), inside an object too:
        // the values under it are read again once the walk leaves it
        SGCL_INLINE_HOT void ran() noexcept {
            _ran += !_open.empty();
        }

        // Before a read under the open values: the ones under the nearest
        // object read again when the program's code ran since the last test
        SGCL_INLINE_HOT void check() {
            if (_ran != _checked) [[unlikely]] {
                _check();
            }
        }

        SGCL_INLINE_HOT size_t size() const noexcept {
            return _open.size();
        }

        // The calls of the program's code counted so far (ran()): equal at
        // two moments when none was counted between them
        SGCL_INLINE_HOT uint64_t epoch() const noexcept {
            return _ran;
        }

        // An element by value of an indexed container opened (count: the
        // container's count read for it)
        SGCL_INLINE_HOT void element(const void* in, const ValueOps* ops, size_t index, const void* at, size_t count) {
            _open.push_back(Entry{in, ops, {.at = at}, index, count, Element});
        }

        // An optional's value opened
        SGCL_INLINE_HOT void optional(const void* in, const ValueOps* ops, const void* at) {
            _open.push_back(Entry{in, ops, {.at = at}, 0, 0, Optional});
        }

        // A variant's alternative opened
        SGCL_INLINE_HOT void variant(const void* in, const ValueOps* ops, size_t index, const void* at) {
            _open.push_back(Entry{in, ops, {.at = at}, index, 0, Variant});
        }

        // An element of a list, a set or a map (an entry) that core's checked
        // walk hands out with the node it holds it by (ValueOps::
        // for_each_checked, for_each_entry_checked; DESIGN 1568), opened
        // while the callback walks it: the test asks held_in of the
        // container, whose word keeps the node's memory for the call, and an
        // element the program's code erased throws before another of its
        // parts is read (DESIGN 1514), its last part's included (the test
        // after a getter), as a vector's element. Taken back by drop when
        // the callback returns, with no test of its own: core's test after
        // the callback passes over an element erased then
        SGCL_INLINE_HOT void node(const void* in, const ValueOps* ops, const void* node) {
            _open.push_back(Entry{in, ops, {.at = node}, 0, 0, Node});
        }

        // Back to n open values with no test (an element a node opened, its
        // callback returned: n the count before it was opened)
        SGCL_INLINE_HOT void drop(size_t n) noexcept {
            _open.resize(n);
            if (_gap) [[unlikely]] {
                _uncovered();
            }
        }

        // Whether the open value at the top is the element index of the
        // container in (the one a walk by index opened last)
        SGCL_INLINE_HOT bool top_element(const void* in, size_t index) const noexcept {
            if (_open.empty()) {
                return false;
            }
            const Entry& e = _open[_open.size() - 1];
            return e.kind == Element && e.in == in && e.index == index;
        }

        // An object a pointer led the walk to, held: the values under it
        // are not read again while the walk is inside it, and are read
        // again once it leaves it if the program's code ran meanwhile (the
        // barrier keeps the count they were last read at, and where the
        // last test left them unread: _gap, back when it is closed)
        // (false: none open above the nearest barrier, so none is needed)
        SGCL_INLINE_HOT bool object() {
            if (_open.size() == _barrier && !(_passing && _passing->barrier == _barrier)) [[likely]] {
                return false;
            }
            _open.push_back(Entry{nullptr, nullptr, {.gap = _gap}, _barrier, size_t(_checked), Barrier});
            _barrier = _open.size();
            _gap = 0;
            return true;
        }

        // The last n open values closed, one at a time, each read again
        // first if the program's code ran since the last test (check):
        // none is closed unread, so a change made to it while the walk was
        // deeper is seen before it goes; closing one that leaves a value
        // the last test left unread among the newest makes the next test
        // read again (_uncovered)
        SGCL_INLINE_HOT void close(size_t n) {
            for (; n; --n) {
                check();
                const Entry& e = _open[_open.size() - 1];
                if (e.kind == Barrier) {
                    _barrier = e.index;
                    _checked = e.count;   // the values under it last read at its entry
                    _gap = e.gap;         // and what the test before it left unread
                }
                _open.resize(_open.size() - 1);
                if (_gap) [[unlikely]] {
                    _uncovered();
                }
            }
        }

        // Back to n open values (a walk's frame unwound to its level)
        SGCL_INLINE_HOT void close_to(size_t n) {
            close(_open.size() - n);
        }

        // The element under way lies at no place of its own, or at one that
        // goes when its container's walk does (a temporary of the program's
        // iterator or the iterator itself, a copy core destroys): no place in
        // it is known by its address past the callback, down to the first
        // object a pointer in it leads to (held: places of their own again).
        // Stands on the stack around the callback that is given the element.
        // Whether a program's iterator does so is asked of the container when
        // the first place is asked about (graph_places), and never in a walk
        // that keeps nothing by a place
        class Passing {
        public:
            // in: the container whose element it is; null where the place is
            // known to go
            SGCL_API Passing(GraphOpen& open, const void* in, const ValueOps* ops) noexcept;
            SGCL_API ~Passing();

            Passing(const Passing&) = delete;
            Passing& operator=(const Passing&) = delete;

            const size_t barrier;   // of the object it lies in

        private:
            friend class GraphOpen;

            GraphOpen& _open;
            const void* _in;   // null: asked, or known
            const ValueOps* _ops;
            Passing* const _outer;
            bool _lasts = false;   // its container's element does; perhaps none it lies in
        };

        SGCL_INLINE_HOT bool passing() {
            return _passing && _passing->barrier == _barrier && _asked();
        }

        // std::logic_error: a container changed while it was walked
        [[noreturn]] void changed() {
            _changed(0);
        }

        // The tests' counter: open values read again (a scaling test counts
        // them, not time), counted only while counting is set
        SGCL_API static std::atomic<uint64_t> reads;
        SGCL_API static std::atomic<bool> counting;

        // What graph_places said last, and of which container: asked again
        // before any of the program's code ran, as the walks that ask before
        // they keep do, the answer stands
        struct AskedPlaces {
            const void* in = nullptr;
            const ValueOps* ops = nullptr;
            uint64_t epoch = 0;
            uint8_t places = 0;   // a GraphPlaces
        };
        AskedPlaces asked;

    private:
        enum Kind : uint8_t {
            Element,
            Optional,
            Variant,
            Barrier,
            Node   // at: the node core holds the element by
        };

        struct Entry {
            const void* in;
            const ValueOps* ops;
            union {
                const void* at;   // a value's place
                size_t gap;       // a barrier: _gap when the walk entered the object
            };
            size_t index;   // a barrier: the barrier before it
            size_t count;   // a barrier: the count of calls the values under it were last read at
            Kind kind;
        };

        SGCL_API SGCL_NOINLINE bool _asked();
        SGCL_API SGCL_NOINLINE void _check();
        SGCL_API static bool _same(const Entry& e);
        [[noreturn]] SGCL_API SGCL_NOINLINE void _changed(size_t read);

        // After a close: a value the last test left unread (past Guarded,
        // below the Newest) is among the newest now, so the next test reads
        // again (the Newest counted by values, the nodes among them passed
        // over: _check's ranges). Called only while _gap is set, the rare
        // part of close and drop, out of line
        SGCL_API SGCL_NOINLINE void _uncovered() noexcept;

        sgcl::detail::SmallVector<Entry, Guarded> _open;
        size_t _barrier = 0;   // the open values from here on lie under the nearest object
        size_t _gap = 0;       // the last test left the values from the end of Guarded to here unread (0: none)
        Passing* _passing = nullptr;   // the innermost element that lies at a place that perhaps goes
        uint64_t _ran = 0;
        uint64_t _checked = 0;
        const char* _tool;
    };

    // How a walk by calls goes through a container's elements
    // (graph_walk_code): core's walk, where nothing of the program's code
    // runs in it; core's checked walk; or, for a node container of std's
    // whose elements a view in force reads (its value form, the program's
    // code), under any order, hash, equality or allocator, the elements
    // copied first and the callback run on the copies, the container read
    // no more once it begins (review O6): a sequence's and a set's, a map's
    // walked in its own order with keys of the library's kinds; in its keys'
    // order a map is walked by core's checked key order, each entry found
    // again by its key, a composite value copied before its parts are read
    // (graph_for_each_entry; DESIGN 1567)
    enum class GraphWalk : uint8_t {
        core,
        checked,
        gathered
    };

    // The types of the objects a call meets, numbered from 0 in the order
    // met. An object is known to a walk by its address and its type: one
    // object reached by a pointer to its base and by one to its own type, or
    // a first member and its owner, is one address and two objects, each
    // with the fields of its own description, so every table of objects keeps
    // the type's number beside the address, in bits its slot had to spare.
    // Two tables of one type (two images: same_ops) have one number. 2^20
    // types: more than a program can hold
    class GraphTypes {
    public:
        static constexpr unsigned Bits = 20;
        static constexpr uint32_t None = UINT32_MAX;

        GraphTypes() noexcept = default;
        GraphTypes(const GraphTypes&) = delete;
        GraphTypes& operator=(const GraphTypes&) = delete;

        SGCL_INLINE_HOT uint32_t of(const ValueOps* ops) {
            const Slot& s = _at(ops);
            return s.ops == ops ? s.index : _add(ops);
        }

        // The operations of the type of that number
        SGCL_API const ValueOps* ops_of(uint32_t index) const noexcept;

        // The number of the type of an object made as type, None where the
        // call met no such object
        SGCL_API uint32_t find(const std::type_info& type) const noexcept;

    private:
        static constexpr size_t Inline = 8;

        struct Slot {
            const ValueOps* ops = nullptr;
            uint32_t index = 0;
        };

        // The slot of ops, or the empty one where it goes
        SGCL_INLINE_HOT Slot& _at(const ValueOps* ops) noexcept {
            const uintptr_t a = reinterpret_cast<uintptr_t>(ops);
            size_t i = ((a >> 4) ^ (a >> 9)) & (_cap - 1);
            while (_slots[i].ops && _slots[i].ops != ops) {
                i = (i + 1) & (_cap - 1);
            }
            return _slots[i];
        }

        SGCL_API SGCL_NOINLINE uint32_t _add(const ValueOps* ops);

        Slot _first[Inline];
        Slot* _slots = _first;
        size_t _cap = Inline;
        size_t _n = 0;        // the slots taken
        uint32_t _next = 0;   // the types numbered
        std::unique_ptr<Slot[]> _more;
    };

    // Pairs of objects of one type by their addresses and the type's
    // number (GraphTypes), or single objects (y null), with a word of
    // Bits bits each: an open-addressed table (linear probing, at most
    // three quarters full, an erased slot's run shifted back over it),
    // 24 bytes a slot, the type's number beside the word: 32 to 64 a
    // pair. The objects are reached from the values walked, or held
    class GraphPairTable {
    public:
        static constexpr size_t npos = SIZE_MAX;
        static constexpr unsigned Bits = 64 - GraphTypes::Bits;

        GraphPairTable() noexcept = default;
        GraphPairTable(const GraphPairTable&) = delete;
        GraphPairTable& operator=(const GraphPairTable&) = delete;

        // The slot of (x, y), made with the word v when it was not there
        // (fresh); x is never null
        SGCL_INLINE_HOT size_t emplace(const void* x, const void* y, uint32_t type, uint64_t v, bool& fresh) {
            if ((_n + 1) * 4 > _cap * 3) {
                _grow();
            }
            const size_t i = _probe(x, y, type);
            fresh = !_slots[i].x;
            if (fresh) {
                _slots[i] = Slot{x, y, v, type};
                ++_n;
            }
            return i;
        }

        // The slot of (x, y), npos when it is not there
        SGCL_INLINE_HOT size_t find(const void* x, const void* y, uint32_t type) const noexcept {
            if (!_n) {
                return npos;
            }
            const size_t i = _probe(x, y, type);
            return _slots[i].x ? i : npos;
        }

        // The word of a slot (a slot's place: until the next emplace or erase)
        SGCL_INLINE_HOT uint64_t word(size_t i) const noexcept {
            return _slots[i].v;
        }

        SGCL_INLINE_HOT void set(size_t i, uint64_t v) noexcept {
            _slots[i].v = v;
        }

        SGCL_INLINE_HOT size_t size() const noexcept {
            return _n;
        }

        SGCL_API void erase(size_t i) noexcept;

        SGCL_API void clear() noexcept;

        // How many objects the pairs are of, those that are x in one and
        // those that are y in one counted apart: a sixteenth too few as a
        // rule, never too many, in one pass over the table and 16 to 32 bits
        // a pair
        SGCL_API size_t objects() const;

    private:
        struct Slot {
            const void* x;
            const void* y;
            uint64_t v : Bits;
            uint64_t type : GraphTypes::Bits;
        };

        SGCL_INLINE_HOT size_t _home(const void* x, const void* y) const noexcept {
            uint64_t h = uint64_t(reinterpret_cast<uintptr_t>(x)) * 0x9E3779B97F4A7C15ull + uint64_t(reinterpret_cast<uintptr_t>(y));
            h ^= h >> 32;
            h *= 0xff51afd7ed558ccdull;
            h ^= h >> 33;
            return size_t(h) & (_cap - 1);
        }

        SGCL_INLINE_HOT size_t _probe(const void* x, const void* y, uint32_t type) const noexcept {
            size_t i = _home(x, y);
            while (_slots[i].x && (_slots[i].x != x || _slots[i].y != y || _slots[i].type != type)) {
                i = (i + 1) & (_cap - 1);
            }
            return i;
        }

        SGCL_API SGCL_NOINLINE void _grow();

        std::unique_ptr<Slot[]> _slots;
        size_t _cap = 0;
        size_t _n = 0;
    };

    // How often the objects of pairs are met again (GraphEqual::_masked):
    // the first value's of every pair given, and the
    // second's of those given with both. The pairs are only noted, and
    // counted some 256 at a time (meet() says when): a look into a table
    // among the steps of each comparison was 7 to 10 % of it. An object is
    // its address and its type's number (GraphTypes) in one word, 11 to 21
    // bytes in a table at most three quarters full. (Two objects of one word
    // would count for one met again, one too many; there are none below 1 449
    // types, the words of one address lying further apart than the addresses)
    class GraphMeetings {
    public:
        static constexpr size_t Most = 256;   // what is asked for: so many first objects met again (again())

        GraphMeetings() noexcept = default;
        GraphMeetings(const GraphMeetings&) = delete;
        GraphMeetings& operator=(const GraphMeetings&) = delete;

        // One pair more, y null where it is not looked at; whether it is time
        // to count()
        SGCL_INLINE_HOT bool meet(const void* x, const void* y, uint32_t type) {
            if (!_of) [[unlikely]] {
                _begin();
            }
            Counts& c = *_of;
            const uint64_t t = type * 0x9E3779B97F4A7C15ull;
            c.noted[c.count++] = (uint64_t(reinterpret_cast<uintptr_t>(x)) + t) << Low;
            if (y) {
                c.noted[c.count++] = (uint64_t(reinterpret_cast<uintptr_t>(y)) + t) << Low | Second;
            }
            return c.count >= c.due;
        }

        SGCL_API void count();

        // As counted last: the pairs' first objects, and how often one of
        // them was met again
        size_t firsts() const noexcept {
            return _of ? _of->pairs - _of->again : 0;
        }

        // The pairs' second objects, a pair given with none as one of its own
        size_t seconds() const noexcept {
            return _of ? _of->pairs - _of->second_again : 0;
        }

        size_t again() const noexcept {
            return _of ? _of->again : 0;
        }

        // Of the pairs given with both: whether those of two objects that were
        // each met T times before are more than 4 for each object met so often
        // and Most, at any T to 14. Between two equal values of sets of up to
        // 8, whose elements are tried with several, they are fewer than the 4
        // at every T; where new objects stand beside some met often, and are
        // met fewer than 14 times each, the others are past it at the first T
        // the new ones do not come to. One T alone is not enough: an object
        // made anew, given twice in a list against two others, is met again
        // itself. Where new ones are met as often as that it says nothing of
        // the others, and is no bound: that is GraphEqual::_outgrown
        SGCL_API bool often() const noexcept;

        SGCL_API void clear() noexcept;

    private:
        // the low bits of a word: how often the object was met, to 15, and
        // that it is the second value's
        static constexpr uint64_t Met = 15, Second = 16;
        static constexpr int Low = 5;

        // Made at the first pair: a call that gives none has a pointer alone
        struct Counts {
            size_t count = 0;                // the words noted
            size_t due = Most;               // at how many to count them: no more than it takes to come to Most
            size_t cap = 0;                  // the table's slots,
            size_t n = 0;                    // and the objects there
            size_t pairs = 0;
            size_t again = 0;                // how often their first objects were met again,
            size_t second_again = 0;         // and the second ones
            size_t both[Met + 1] = {};       // the pairs given with both, by how often the one met less was met before
            size_t reached[Met + 1] = {};    // how many objects were met again when they had been so often
            std::unique_ptr<uint64_t[]> slots;
            uint64_t noted[Most + 1];

            SGCL_INLINE_HOT size_t slot(uint64_t word) const noexcept {
                const uint64_t h = word * 0xff51afd7ed558ccdull;
                size_t i = size_t(h >> 32) & (cap - 1);
                while (slots[i] && (slots[i] & ~Met) != word) {
                    i = (i + 1) & (cap - 1);
                }
                return i;
            }

            size_t meet(uint64_t word) noexcept;
        };

        SGCL_API SGCL_NOINLINE void _begin();

        std::unique_ptr<Counts> _of;
    };

    // What a walk by frames keeps of the views of a call (DESIGN 529): the
    // call's view, the links of the entries' views and of a view's own
    // values (a link where one is made: they grow with the entries of views
    // the walk passes, never with the rest); the values the getters of views
    // gave and the objects pointers led to go to the walk's holds (held).
    //
    // A view of the call applies to every value of its type, an entry's
    // view to the entry's value down to the first pointer: an object a
    // tracked_ptr reaches is one node of the graph whatever path leads to
    // it (it is counted, compared, hashed, written and copied once), so it
    // is walked under the call's view alone
    class GraphViews {
    public:
        GraphViews() noexcept = default;
        GraphViews(const GraphViews&) = delete;
        GraphViews& operator=(const GraphViews&) = delete;

        // The call's view: the views at the top and below every pointer
        const ViewLink* root = nullptr;

        // The walk's holds (set by the walker before it walks)
        GraphHeld* held = nullptr;

        // The walk's open values (DESIGN 1514): its own, or the outer
        // walk's for a tool's walk inside a tool's
        GraphOpen* open = &_open;

        // The types of the objects met, by which the walk's tables know
        // them: its own, or the outer walk's
        GraphTypes* types = &_types;

        // A getter, a value form or a range of the program's that gives its
        // elements by value gave a value of a type that may lead to an object
        // (leads): one made at the call, perhaps, which nobody meets twice
        // (GraphEqual::_masked, GraphDiff::_resume)
        bool gave = false;

        // What the getters and the value forms gave, where the call keeps
        // it (deep_equal's, once it has turned to classes, or may never see
        // that it should: GraphEqual::_remember; diff_fields' in what an
        // object met again holds: GraphDiff::_resume): graph_entry,
        // graph_value_form and the copies of a container's elements give it
        // again at the same place
        GraphGiven* given = nullptr;

        // The same for a place that is the value's own to the call's end:
        // null where the element under way has none (GraphOpen::Passing).
        // It may ask the element's container by the program's iteration
        // (graph_places): what that throws, and the test of the open values
        // after it, goes to the caller
        SGCL_INLINE_HOT GraphGiven* kept() const {
            return given && !open->passing() ? given : nullptr;
        }

        // Whether a value of the type, at v, may lead to an object by what it
        // holds: a pointer in it, however deep. What its own getters and
        // value forms give says so itself when they run. viewed: an entry's
        // view is over it. By the type's table, a limited number of its
        // parts read (true past them); the last types that do not lead to
        // any are kept
        SGCL_API bool leads(const ValueOps* ops, const void* v, bool viewed);

        // With given: whether a container's elements are walked as kept
        // parts (graph_keep), by the copies' places kept with it, for a walk
        // of the container itself would give them at places that are not
        // theirs to the call's end (a temporary, the one scratch of a
        // gathering), or at others than the walks that keep copies of them
        SGCL_INLINE_HOT bool apart(const void* p, const ValueOps* ops, const ViewLink* chain) {
            return given && _apart(p, nullptr, ops, chain);
        }

        // The same of two containers walked side by side
        SGCL_INLINE_HOT bool apart(const void* a, const void* b, const ValueOps* ops, const ViewLink* chain) {
            return given && _apart(a, b, ops, chain);
        }

        // The same whatever given is, for a walk that may be given it while
        // it is in the containers (diff_fields')
        SGCL_INLINE_HOT bool placeless(const void* a, const void* b, const ValueOps* ops, const ViewLink* chain) {
            return (chain || ops->elements_by_value || ops->key_order == KeyOrderForm::copied) && _apart(a, b, ops, chain);
        }

        // graph_walk_code's answers in this call, by the container's type,
        // the views in force and flat: a type's tables answer the same for
        // the whole call, so a value of many small containers decides once a
        // type (review O3). Fixed, in the walk's own object, which lives for
        // the call (RULES 3.6 d); the oldest answer replaced when full
        struct WalkAnswer {
            const ValueOps* ops = nullptr;
            const ViewLink* views = nullptr;
            bool flat = false;
            GraphWalk walk = GraphWalk::core;
        };
        static constexpr size_t Answers = 8;
        WalkAnswer answers[Answers];
        uint8_t answered = 0;

        // Whether a value form of the views in force (at, not null) stands
        // over a field of the record at p or over its elements, worked out
        // once a type and kept in a place of the type's own (two types of
        // one place in turn: worked out at each turn), so that a record no
        // form touches asks once, not once a field (DESIGN 1653)
        SGCL_INLINE_HOT bool formed(const void* p, const ValueOps* ops, const ViewLink* at) {
            const Formed& a = _formed_at(ops);
            return a.of == ops && (a.under & ~uintptr_t(1)) == reinterpret_cast<uintptr_t>(at) ? (a.under & 1) != 0 : _ask_formed(p, ops, at);
        }

        SGCL_INLINE_HOT void use(CallView v) noexcept {
            if (v.table) {
                _root = ViewLink{v.of, v.table, nullptr};
                root = &_root;
            }
        }

        // The call's view of another walk (a tool's walk inside a tool's),
        // and its open values: the inner walk reads under them
        SGCL_INLINE_HOT void inherit(const GraphViews& other) noexcept {
            if (other.root) {
                _root = *other.root;
                root = &_root;
            }
            open = other.open;
            types = other.types;
            given = other.given;
        }

        // The walk's holds, and the tool its open values name when one moved
        SGCL_API void bind(GraphHeld& h, const char* tool) noexcept;

        // A link kept for the walk
        SGCL_API const ViewLink* link(const ValueOps* of, const MapperTable* table, const ViewLink* up);

        // A value kept for the walk: its place
        SGCL_API const void* keep(tracked_ptr<const void> value);

        // The object of the pointer at p (of a pointer's ops), held to the
        // walk's end
        SGCL_INLINE_HOT void hold(const void* p, const ValueOps* ops) {
            held->push_back(ops->pointer_of(p));
        }

    private:
        static constexpr size_t Block = 32;
        static constexpr size_t Forms = 4;

        struct Formed {
            const ValueOps* of = nullptr;
            uintptr_t under = 0;   // the views' link, its low bit whether any field has a form
        };

        SGCL_INLINE_HOT Formed& _formed_at(const ValueOps* ops) noexcept {
            const uintptr_t a = reinterpret_cast<uintptr_t>(ops);
            return _forms[((a >> 4) ^ (a >> 9)) % Forms];
        }

        SGCL_INLINE_HOT const ValueOps*& _leadless_at(const ValueOps* ops) noexcept {
            const uintptr_t a = reinterpret_cast<uintptr_t>(ops);
            return _leadless[((a >> 4) ^ (a >> 9)) % Forms];
        }

        SGCL_API SGCL_NOINLINE bool _leads(const ValueOps* ops, const void* v, bool viewed);
        SGCL_API SGCL_NOINLINE bool _apart(const void* a, const void* b, const ValueOps* ops, const ViewLink* chain);
        SGCL_API SGCL_NOINLINE bool _ask_formed(const void* p, const ValueOps* ops, const ViewLink* at);

        Formed _forms[Forms];
        const ValueOps* _leadless[Forms] = {};
        GraphOpen _open{"the walk"};
        GraphTypes _types;
        ViewLink _root{};
        std::vector<std::unique_ptr<ViewLink[]>> _blocks;
        size_t _used = Block;
    };

    // The table of a record at a place of a walk; invalid_argument naming
    // the type when it has none (no describe, no view given)
    SGCL_API const MapperTable& graph_table(const void* p, const ValueOps* ops, const ViewLink* views, field_list& scratch);

    // The same, the call counted in the walk's open values (DESIGN 1514)
    // when it runs the type's describe
    SGCL_API const MapperTable& graph_table(GraphViews& gv, const void* p, const ValueOps* ops, const ViewLink* views, field_list& scratch);

    // A record's table, or nullptr (record_table), counted so
    SGCL_API const MapperTable* graph_record_table(GraphViews& gv, const void* p, const ValueOps* ops, const ViewLink* views, field_list& scratch);

    // The value of an entry of the object at p as a walk by frames keeps
    // it: in place, at its member's place, or a copy of what its getter
    // gives, kept by the walk; ops its type
    SGCL_API const void* graph_through(GraphViews& gv, const MapperTable& t, const MapperEntry& e, const void* p, const ValueOps*& ops);

    SGCL_INLINE_HOT const void* graph_entry(GraphViews& gv, const MapperTable& t, const MapperEntry& e, const void* p, const ValueOps*& ops) {
        if (!(e.flags & GetsThrough)) [[likely]] {
            ops = e.ops;
            return e.at(p);
        }
        return graph_through(gv, t, e, p, ops);
    }

    // The views below an entry: its view in front, when it has one
    SGCL_INLINE_HOT const ViewLink* graph_below(GraphViews& gv, const ViewLink* views, const MapperTable& t, const MapperEntry& e) {
        if (!(e.flags & Viewed)) [[likely]] {
            return views;
        }
        const MapperAccessor& a = t.accessors[e.accessor - 1];
        return gv.link(a.view_of, a.view, views);
    }

    // The value of a record's value form (writes_value_form(t)) kept; ops
    // its type, views the views below it (the record's type plain there)
    SGCL_API const void* graph_value_form(GraphViews& gv, const MapperTable& t, const void* p, const ValueOps* record, const ValueOps*& ops, const ViewLink*& views);

    // A direct part of a value: the part, its operations, and how it is
    // named under the value — a field's name, an element's index, a map's
    // key's text, a variant's alternative's index — and the views in force
    // over it
    struct GraphPart {
        const void* value;
        const ValueOps* ops;
        std::string_view name;   // a field's or a key's (valid during the call)
        size_t index;            // an element's, an alternative's; SIZE_MAX for a field or a key
        const MapperEntry* field;  // a record's entry, or nullptr
        const ViewLink* views = nullptr;
    };

    // A record's entries as parts (the readable ones: a mapper's write-only
    // entries have no value), or its value form's value as its one part,
    // its field list given
    template<class F>
    bool graph_record_parts(GraphViews& gv, field_list& list, const void* p, const ValueOps* ops, const ViewLink* views, F& f) {
        const MapperTable& t = graph_table(gv, p, ops, views, list);
        if (writes_value_form(t)) [[unlikely]] {
            const ValueOps* o = nullptr;
            const ViewLink* below = views;
            gv.open->check();
            const void* v = graph_value_form(gv, t, p, ops, o, below);
            gv.open->check();
            return f(GraphPart{v, o, {}, SIZE_MAX, nullptr, below});
        }
        for (const MapperEntry& fi : t) {
            if (fi.flags & NoGet) [[unlikely]] {
                continue;
            }
            const ValueOps* o = nullptr;
            gv.open->check();   // the record's place: under the open values (DESIGN 1514)
            const void* v = graph_entry(gv, t, fi, p, o);
            gv.open->check();
            if (!f(GraphPart{v, o, fi.name, SIZE_MAX, &fi, graph_below(gv, views, t, fi)})) {
                return false;
            }
        }
        return true;
    }

    // The same with its field list on the stack: in a function of its own,
    // so that the frame of its caller has no room for it (2 KB). The walks
    // that use it are iterative: one such list at a time
    template<class F>
    SGCL_NOINLINE bool graph_record_parts_in_place(GraphViews& gv, const void* p, const ValueOps* ops, const ViewLink* views, F& f) {
        field_list list;
        return graph_record_parts(gv, list, p, ops, views, f);
    }

    // The open values' test core's checked forms call after a call of the
    // program's code they make (a key's text, a find, an iteration, a take's
    // add, fn), open a GraphOpen: the call counted, the open values read
    // again, a logic_error where one moved; never false (package 1560)
    SGCL_API bool graph_open_check(void* open);

    // (below)
    SGCL_API GraphWalk graph_walk_code(GraphViews& gv, const void* p, const ValueOps* container, const ViewLink* views, bool flat);
    SGCL_API bool graph_for_each(GraphOpen& open, const void* p, const ValueOps* ops, void* ctx, ElementFn fn, GraphWalk walk);
    SGCL_API bool graph_for_each_entry(GraphOpen& open, const void* p, const ValueOps* ops, void* ctx, EntryFn fn, bool sorted, GraphWalk walk);

    // A map's walk whose fn may keep a part's place past its call
    // (graph_parts; no tool gives it a map today): never the copy of a
    // composite value in key order, a scratch filled again for each entry,
    // so a gathered map is walked checked there, each entry found again by
    // its key and given in place, as before package 1567
    SGCL_INLINE_HOT GraphWalk graph_kept_walk(GraphWalk w) noexcept {
        return w == GraphWalk::gathered ? GraphWalk::checked : w;
    }

    // Each direct part of a value, to f (false stops): an optional's or a
    // pointer's value, a container's elements, a map's values, a tuple's
    // elements, a record's entries, a variant's alternative. Scalars and the
    // json kinds have none. A map's key (part.name) and a record's field
    // (part.field) are valid during the call only. views: the views in
    // force over the value; a pointer's object under the call's alone
    template<class F>
    bool graph_parts(GraphViews& gv, const void* p, const ValueOps* ops, const ViewLink* views, F&& f) {
        switch (ops->kind) {
            case ValueKind::optional:
                if (ops->has_value(p)) {
                    return f(GraphPart{ops->value(p), ops->inner(), {}, 0, nullptr, views});
                }
                return true;
            case ValueKind::pointer:
                if (ops->has_value(p)) {
                    return f(GraphPart{ops->value(p), ops->inner(), {}, 0, nullptr, gv.root});
                }
                return true;
            case ValueKind::sequence:
            case ValueKind::fixed:
            case ValueKind::set: {
                struct Ctx {
                    std::remove_reference_t<F>* f;
                    const ValueOps* in;
                    size_t i;
                    const ViewLink* views;
                } ctx{&f, ops->inner(), 0, views};
                // f may run the program's code: core's checked walk, but where
                // the table shows that no read of these elements runs any (no
                // tool gives graph_parts a container today; package 1560)
                return graph_for_each(*gv.open, p, ops, &ctx, [](void* c, const void* e) {
                    auto* x = static_cast<Ctx*>(c);
                    return (*x->f)(GraphPart{e, x->in, {}, x->i++, nullptr, x->views});
                }, graph_walk_code(gv, p, ops, views, false));
            }
            case ValueKind::map: {
                struct Ctx {
                    std::remove_reference_t<F>* f;
                    const ValueOps* in;
                    const ViewLink* views;
                } ctx{&f, ops->inner(), views};
                return graph_for_each_entry(*gv.open, p, ops, &ctx, [](void* c, std::string_view key, const void* v) {
                    auto* x = static_cast<Ctx*>(c);
                    return (*x->f)(GraphPart{v, x->in, key, SIZE_MAX, nullptr, x->views});
                }, true, graph_kept_walk(graph_walk_code(gv, p, ops, views, false)));
            }
            case ValueKind::tuple:
                for (size_t i = 0; i < ops->fixed_count; ++i) {
                    const ValueOps* e = nullptr;
                    const void* v = ops->element_of(p, i, &e);
                    if (!f(GraphPart{v, e, {}, i, nullptr, views})) {
                        return false;
                    }
                }
                return true;
            case ValueKind::record:
                return graph_record_parts_in_place(gv, p, ops, views, f);
            case ValueKind::variant: {
                const ValueOps* a = nullptr;
                const void* v = ops->alternative(p, &a);
                if (v) {
                    return f(GraphPart{v, a, {}, ops->index(p), nullptr, views});
                }
                return true;
            }
            default:
                return true;
        }
    }

    // The count of each object reached: an open-addressed table of the
    // objects' addresses (a node of an unordered_map allocated for each
    // object was a seventh of cbor::encode's time), the type's number
    // (GraphTypes) in the count's upper bits: 12 bytes a slot. The objects
    // are reached from the value walked, which keeps them
    class GraphCounts {
    public:
        // An object reached once more: how often it was before (once, or
        // more often: past Most it counts no further)
        SGCL_INLINE_HOT uint32_t meet(const void* k, uint32_t type) {
            if ((_n + 1) * 4 > _cap * 3) {
                _grow();
            }
            const size_t i = _slot(k, type);
            if (!_keys[i]) {
                _keys[i] = k;
                _vals[i] = type << CountBits | 1;
                ++_n;
                return 0;
            }
            const uint32_t n = _vals[i] & Most;
            _vals[i] += n < Most;
            return n;
        }

        SGCL_INLINE_HOT uint32_t get(const void* k, uint32_t type) const noexcept {
            if (!_cap) {
                return 0;
            }
            const size_t i = _slot(k, type);
            return _keys[i] ? _vals[i] & Most : 0;
        }

    private:
        SGCL_INLINE_HOT static size_t _hash(const void* k) noexcept {
            uint64_t x = uint64_t(reinterpret_cast<uintptr_t>(k));
            x ^= x >> 33;
            x *= 0xff51afd7ed558ccdull;
            x ^= x >> 33;
            return size_t(x);
        }

        static constexpr unsigned CountBits = 32 - GraphTypes::Bits;
        static constexpr uint32_t Most = (uint32_t(1) << CountBits) - 1;

        SGCL_INLINE_HOT size_t _slot(const void* k, uint32_t type) const noexcept {
            size_t i = _hash(k) & (_cap - 1);
            while (_keys[i] && (_keys[i] != k || _vals[i] >> CountBits != type)) {
                i = (i + 1) & (_cap - 1);
            }
            return i;
        }

        SGCL_API void _grow();

        std::unique_ptr<const void*[]> _keys;
        std::unique_ptr<uint32_t[]> _vals;
        size_t _cap = 0;
        size_t _n = 0;
    };

    // Whether values of a kind hold no tracked pointer: what the count does
    // not walk into
    SGCL_INLINE_HOT bool graph_leaf(const ValueOps* ops) noexcept {
        switch (ops->kind) {
            case ValueKind::boolean:
            case ValueKind::signed_integer:
            case ValueKind::unsigned_integer:
            case ValueKind::floating:
            case ValueKind::string:
            case ValueKind::text:
            case ValueKind::enumeration:
            case ValueKind::json:
            case ValueKind::custom_json:
                return true;
            default:
                return false;
        }
    }
    // Whether a value of a leaf's kind is read through the program's code
    // (its own to_text or to_json): a call counted in the open values
    SGCL_INLINE_HOT bool graph_runs_program(const ValueOps* ops) noexcept {
        return ops->kind == ValueKind::text || ops->kind == ValueKind::custom_json;
    }

    // The table of a value form in force over a type that is no record (a
    // number, a text, an enum, a pair), whose getter gives what a walk goes
    // into instead of the value; else nullptr. A leaf, and a container of
    // leaves, under one is no value without parts: the form may give a
    // record, a list, a pointer. What every shortcut over leaves asks first
    // (DESIGN 1653); a record's form is asked with its table
    SGCL_INLINE_HOT const MapperTable* graph_form(const ViewLink* views, const ValueOps* ops) noexcept {
        if (!views || ops->kind == ValueKind::record || ops->kind == ValueKind::optional || ops->kind == ValueKind::pointer) [[likely]] {
            return nullptr;
        }
        const MapperTable* t = find_view(views, ops);
        return t && writes_value_form(*t) ? t : nullptr;
    }

    // Whether a value form is in force over a value's type or, for a
    // container, over its elements': what a shortcut over a value without
    // parts, or a container of such, asks, in one pass over the views in
    // force (views not null). The types alone are looked at: no type is
    // asked for its elements' but a container's
    SGCL_INLINE_HOT bool graph_formed(const ViewLink* views, const ValueOps* ops) noexcept {
        const bool container = ops->kind == ValueKind::sequence || ops->kind == ValueKind::fixed || ops->kind == ValueKind::set || ops->kind == ValueKind::map;
        const ValueOps* in = container ? ops->inner() : ops;
        for (const ViewLink* l = views; l; l = l->up) {
            if (same_ops(l->of, in) || same_ops(l->of, ops)) [[unlikely]] {
                return graph_form(views, ops) || graph_form(views, in);
            }
        }
        return false;
    }

    // The same where what the form gives may hold a record or a pointer: what
    // a walk that looks for those alone goes into (the count of the shared
    // objects, validate). A form that gives a number, a text or a container
    // of them holds neither, and its getter, the program's code, is not run
    // by such a walk
    SGCL_INLINE_HOT const MapperTable* graph_form_inside(const ViewLink* views, const ValueOps* ops) noexcept {
        const MapperTable* t = graph_form(views, ops);
        if (!t) [[likely]] {
            return nullptr;
        }
        const ValueOps* o = t->value_form->value_ops;
        if (o->kind == ValueKind::sequence || o->kind == ValueKind::fixed || o->kind == ValueKind::set || o->kind == ValueKind::map || o->kind == ValueKind::optional) {
            o = o->inner();
        }
        // (the type the form stands over is plain inside what it gives)
        return graph_leaf(o) && (same_ops(o, ops) || !graph_form(views, o)) ? nullptr : t;
    }

    // The entries of one key text numbered as a hash meets them (GraphKeys,
    // src/encoding/graph.cpp): the entries met of the maps under way, the
    // inner ones' above the outer's, with their texts, and past 16 of a map a
    // table of them. Plain memory of one call, kept between its maps: none
    // for 16 short texts, then 32 bytes an entry, 8 to 16 of the table and
    // the characters, in buffers that double
    struct GraphKeyTexts {
        struct Entry {
            size_t hash;
            size_t end;   // of its text in chars, where the next one's begins
            size_t met;   // entries of the text so far
            size_t next;  // in the table: the entry before it there
        };

        SmallVector<Entry, 16> entries;
        SmallVector<char, 256> chars;
        std::vector<uint64_t> slots;
    };

    // Whether a map's keys' texts are the program's code (a key type of its
    // own text): a call counted in the open values at each entry
    SGCL_INLINE_HOT bool graph_keys_run_program(const ValueOps* map) noexcept {
        return map->kind == ValueKind::map && map->key && graph_runs_program(map->key());
    }

    // Whether a value of in, reached by value (an element, an optional's
    // value, a variant's alternative), is opened while the walk is in it,
    // so that it is read again after the program's code may have run: not
    // a pointer (its object is held, the pointer read once) nor a leaf that
    // runs none of the program's code (read once, by the library alone). A
    // leaf of a type's own text or JSON is opened: deep_equal and
    // diff_fields read the second value's leaf after the first's code ran,
    // and diff_fields a leaf's text after its comparison; the walks of one
    // value close it before they read again (DESIGN 1504, 1514)
    SGCL_INLINE_HOT bool graph_reread(const ValueOps* in) noexcept {
        return in->kind != ValueKind::pointer && (!graph_leaf(in) || graph_runs_program(in));
    }

    // The same for two values side by side under the views in force: a
    // value form's getter run on the first is the program's code too, before
    // the second is read
    SGCL_INLINE_HOT bool graph_reread_pair(const ViewLink* views, const ValueOps* in) noexcept {
        return graph_reread(in) || graph_form(views, in);
    }

    // Whether a container's elements are reached by their index (a vector, a
    // deque, a fixed array): what a walk visits by index, the count read
    // again at each element, never by a place kept past the call that gave
    // it, the open element's place read again after the program's code ran
    // (DESIGN 1480, 1504, 1514)
    SGCL_INLINE_HOT bool graph_indexed(const ValueOps* ops) noexcept {
        return (ops->kind == ValueKind::sequence || ops->kind == ValueKind::fixed) && ops->element_of;
    }

    // The graph tools walk a list's, a set's and a map's elements by core's
    // checked walk (package 1560), each by a call, while the thread's
    // stack lasts, and by kept places on a stack of their own on the heap
    // past it (DESIGN 1504; RULES 5 "Small stack": no depth limit of their
    // own). The tests' hook: true, and every such walk keeps places from its
    // first level, so that the kept places meet the shallow values the calls
    // meet (read once, where a walk begins)
    SGCL_API extern constinit bool graph_walks_by_places;

    // The bits kept of the hashes a large set's elements are matched by and
    // the classes of objects are parted by (GraphEqual, GraphClasses), all
    // of them but in the tests that make hashes meet
    SGCL_API extern constinit unsigned graph_class_hash_bits;

    // What diff_fields and validate bound their results by, as their pages
    // state it; the tests cut them
    struct GraphBounds {
        size_t met_again = 65536;             // what the objects met again may come to past those gone through (GraphDiff)
        size_t whole_path = 256;              // a path of so many characters is whole,
        size_t long_paths = size_t(1) << 20;  // and the longer ones while they come to so many (GraphPath)
    };
    SGCL_API extern constinit GraphBounds graph_bounds;

    // A kept element: a pointer element by its object, held from the moment
    // it is kept (graph_kept), never by its place: the node of a list, a set
    // or a map that holds the place may be erased while the walk goes on, so
    // only the elements by value keep a place (the tools' stated limit). The
    // operations of a pointer element's object part are tagged in their low
    // bit (graph_object_part): a walk's _begin takes the tag off first
    struct GraphKeptPart {
        const void* at;           // the element's place, or a pointer element's object (null: none)
        const ValueOps* ops;      // its operations, tagged for an object
    };

    SGCL_INLINE_HOT const ValueOps* graph_object_part(const ValueOps* pointer) noexcept {
        return reinterpret_cast<const ValueOps*>(reinterpret_cast<uintptr_t>(pointer) | 1);
    }

    SGCL_INLINE_HOT bool graph_is_object_part(const ValueOps* ops) noexcept {
        return (reinterpret_cast<uintptr_t>(ops) & 1) != 0;
    }

    SGCL_INLINE_HOT const ValueOps* graph_untagged(const ValueOps* ops) noexcept {
        return reinterpret_cast<const ValueOps*>(reinterpret_cast<uintptr_t>(ops) & ~uintptr_t(1));
    }

    // The operations a kept element of in goes with (graph_kept)
    SGCL_INLINE_HOT const ValueOps* graph_part_ops(const ValueOps* in) noexcept {
        return in->kind == ValueKind::pointer ? graph_object_part(in) : in;
    }

    // An element kept while its container's iteration gives it
    SGCL_INLINE_HOT GraphKeptPart graph_kept(GraphViews& views, const void* e, const ValueOps* in) {
        if (in->kind != ValueKind::pointer) {
            return GraphKeptPart{e, in};
        }
        if (!in->has_value(e)) {
            return GraphKeptPart{nullptr, graph_object_part(in)};
        }
        views.hold(e, in);
        return GraphKeptPart{in->value(e), graph_object_part(in)};
    }

    // A map's entries given to fn, in its keys' order when sorted (in its
    // own order otherwise: graph_entries_own(walk)). Where nothing of the
    // program's code can run in the walk (GraphWalk::core: graph_walk_code),
    // core's key order with no test, its cost and frame. Otherwise, a std
    // map whose values a view in force reads (GraphWalk::gathered) included
    // (each entry found again by its key, so an entry the value form erases
    // is passed over, never read; review R1-D1; a composite value, an
    // optional, a pair, a tuple, an array or a vector, copied into one
    // scratch value before fn reads a part of it, which fn finishes before it
    // returns: the first part's value form may erase the entry; DESIGN
    // 1567), the key order is core's
    // checked walk (ValueOps::for_each_entry_checked), the open values' test after each
    // fn and, where the keys' texts or a find are the program's code, after
    // each key's text and each such find, before core touches the map again:
    // a key's to_text or an fn that changes an open holder throws that test's
    // logic_error before the map is read again (package 1560). Each
    // entry is kept across the program's code fn runs as core's form for
    // the map keeps it (ValueOps::key_order): a node map's nodes held, an
    // entry given only while its node is in the map (one the program's code
    // erased is passed over); an immutable map's version held whole; std's
    // and a program's map with find found again by its keys; a program's map
    // without find given from copies, or refused with core's logic_error
    // before any key's text where its entries cannot be copied (DESIGN 1562)
    SGCL_API bool graph_for_each_entry(GraphOpen& open, const void* p, const ValueOps* ops, void* ctx, EntryFn fn, bool sorted, GraphWalk walk);

    struct GraphCopied;   // (below)

    // A map's entry as a walk that keeps it takes it (graph_keep)
    using KeptEntryFn = void (*)(void* ctx, std::string_view key, const GraphKeptPart& value);

    // A map's entries in its keys' order for a walk that keeps each value
    // past the call (graph_keep), each taken (graph_kept; its copy where
    // copied is given) while the map's iteration is at it:
    // graph_for_each_entry's, but a program's map without find is taken by
    // core's walk in its own order (keys of the program's text each followed
    // by the test of the open values) and sorted here, never by the places
    // of copies core's key order destroys when it returns, and is not
    // refused; a place kept is read after the program's code as every kept
    // place is
    SGCL_API void graph_entries_kept(GraphViews& views, const void* p, const ValueOps* ops, GraphCopied* copied, void* ctx, KeptEntryFn fn);

    // Where the elements of a container of the program's own lie (a map's
    // values), which its iterator alone can tell
    enum class GraphPlaces : uint8_t {
        unknown,   // it has none
        lasting,   // in the container, until it is changed
        passing    // in a temporary of its iterator or in the iterator: gone with the step
    };

    // Asked by the first elements of two iterations alive at once: at one
    // place they lie in the container, at two in the iterators. What the
    // tools require of the container makes that enough
    // (docs/sgcl/core/field_list/README.md): it gives all of its elements in
    // one of the two ways, and iterating it refills no place of its own. Two
    // elements at one place say nothing: a table with an index an element
    // has them
    SGCL_API GraphPlaces graph_places(GraphOpen& open, const void* p, const ValueOps* ops);

    // Whether such a map's entries can be had only as core's copies of them,
    // which last while its walk does: a map without find whose entries are
    // passing and hold more than a pointer, which is kept by its object
    SGCL_API SGCL_NOINLINE bool graph_entries_copied(GraphOpen& open, const void* p, const ValueOps* ops);

    // Such a map's entries in its keys' order, each to take (its value valid
    // until this returns), and then, with all of them valid, then, once. The
    // places in them are passing in both (GraphOpen::Passing)
    SGCL_API SGCL_NOINLINE void graph_with_entries(GraphOpen& open, const void* p, const ValueOps* ops, void* ctx, EntryFn take, void (*then)(void* ctx));

    // A map's entries in its own order. A std map of the library's keys
    // (under any order, hash or equality) whose values a view in force
    // reads (GraphWalk::gathered): copied first
    // in the map's own order by core's walk, the keys' texts into one plain
    // string and the values as graph_for_each copies elements
    // (graph_gathered_entries), then fn over the copies, the open values'
    // test after each. Where fn may run the program's code
    // (GraphWalk::checked; a gathered std map whose keys' texts are the
    // program's too), the keys' texts are the program's or the map is a program's
    // own (its iteration its code): core's checked walk, a node map's nodes
    // held for the call (an entry erased meanwhile, by its own key's text
    // too, passed over; one added not given), the open values' test after
    // each call of the program's code core makes and after each fn, before
    // core touches the map again (DESIGN 1562, package 1560). Otherwise, an fn
    // that runs none of the program's code over a map of the library's or
    // std's with keys of the library's kinds: core's walk in the map's own
    // order, its cost and frame, nothing run while it holds its iterator
    SGCL_API bool graph_entries_own(GraphOpen& open, const void* p, const ValueOps* ops, void* ctx, EntryFn fn, GraphWalk walk);

    // Whether a walk by calls of a container's elements (a map's entries)
    // under views may run the program's code, from core's marks alone (DESIGN
    // 1511): false where the container's calls_program is false (the
    // library's or std's container of such elements, a map of the library's
    // keys under the default hash, equality and order) and its elements are
    // values whose reads run none either: the library's scalars and strings,
    // json, an optional or a container of such, and a record read by a
    // table made once (the view in force, else its default view) that is
    // plain (MapperTable::plain: no getter, setter or value form, no entry
    // of the program's code) and has no text of its own, each entry such a
    // value below the same views. A pointer (the tools walk its object at
    // once, under the call's views), a variant, a tuple, a record described
    // object by object, a view of a scalar or a container, an entry with a
    // view of its own: the program's code may run. flat (clone, which writes
    // as it reads): the element a leaf, or a record whose every entry is a
    // leaf, so that no constructor or destructor of the program's types runs
    // inside the walk (the copy's elements are made before it, moved in
    // after it). Bounded: 8 levels, 64 entries in all (a type holding
    // itself, a wide one: the program's code, which the checked walk then
    // takes). Asking a record type's default view runs the program's code
    // the first time (its default constructor and describe, which build the
    // type's table), inside whatever element of an enclosing walk is open:
    // where it asked one, the call counted in gv's open values (ran) and
    // their test before it returns, so a change that code made throws before
    // the container is walked (package 1560, review D1). The answer is kept
    // in gv for the call (GraphViews::answers), looked up first, so it is
    // worked out once a container type and views (an empty container's
    // answer is not kept). GraphWalk::checked where the program's code
    // may run, GraphWalk::core where it cannot, and GraphWalk::gathered for
    // a node container of std's (own_iteration, ElementHold::calls) whose
    // element type, or a type inside it, a view in force reads (the
    // writers' decision, viewed_inside of src/encoding/detail/plain_copies.h,
    // over p: a pair's and a tuple's parts read through its first element):
    // its value form is the program's code, which may erase the element its
    // iteration stands on, and std's iteration holds nothing (review O6).
    // The answer comes first for every kind, a map's included, whatever the
    // container's order, hash, equality or allocator (which make
    // calls_program true; core's plain for_each runs none of them; review
    // R1-D1); a map's walk in its own order copies (keys of the library's
    // kinds), its walk in its keys' order finds each entry again by its key
    // and copies a composite value (graph_for_each_entry)
    SGCL_API GraphWalk graph_walk_code(GraphViews& gv, const void* p, const ValueOps* container, const ViewLink* views, bool flat);

    // A list's, a set's or a fixed array's elements to an fn. A node
    // container of std's whose elements a view in force reads
    // (GraphWalk::gathered): its elements copied first, by core's walk
    // (graph_gathered_elements, the writers' PlainCopies: a number, a bool,
    // an enum or a string into plain memory of the call, given through one
    // scratch element of the type refilled for each; any other element whole
    // into a block), then
    // fn over the copies, the open values' test after each, the element
    // given valid until fn returns: an element the program's code erases
    // meanwhile is still given, one it adds is not. Where fn may run the
    // program's code (GraphWalk::checked: graph_walk_code, or a leaf's own
    // text): core's checked walk (ValueOps::for_each_checked),
    // a node container's nodes held for the call (an element erased
    // meanwhile passed over, never read; one added not given), a vector, a
    // deque or std's random-access container by index with the count read
    // again, an immutable one's version held, std's node containers, a
    // concurrent one and a program's own range on their own iteration, the
    // open values' test after each fn (package 1560). A fixed array, whose
    // elements stay where they lie, by core's walk. Otherwise
    // graph_for_each_plain
    SGCL_API bool graph_for_each(GraphOpen& open, const void* p, const ValueOps* ops, void* ctx, ElementFn fn, GraphWalk walk);

    // The same for an fn that runs none of the program's code: core's walk
    // in the container's own order, its cost and frame, for a container of
    // the library's or std's (its iteration runs nothing of the program
    // either); a program's own range (its begin(), size() and iterator its
    // code) by the checked walk, the test after each element
    SGCL_API bool graph_for_each_plain(GraphOpen& open, const void* p, const ValueOps* ops, void* ctx, ElementFn fn);

    // A range whose iterator gives its elements by value
    // (ValueOps::elements_by_value): its elements copied by core
    // (copy_elements, the open values' test after its begin(), its end()
    // and each copy), the block held in the walk's holds to its end; first
    // and n the copies (stage_stride bytes apart), n 0 where the test
    // stopped the copy; std::logic_error where the elements cannot be
    // copied (no copy constructor: no place of them can be kept) (DESIGN
    // 1624, round 2)
    SGCL_API void graph_copied_elements(GraphViews& views, const void* p, const ValueOps* ops, const void*& first, size_t& n);

    // The copies a walk that keeps the places of a container's elements
    // keeps instead, where a value form in force reads them (a number, a
    // text, an enum, or an optional, a pair, an array or a vector of them:
    // the types whose copy runs none of the program's code): the form's
    // getter, run on one of them, may erase another, whose place would be
    // read after it (DESIGN 1653); and of such elements of a container of the
    // program's own that gives them at passing places (GraphPlaces)
    struct GraphCopied {
        unsigned char* next = nullptr;
        size_t left = 0;
        size_t stride = 0;
        const ValueOps* ops = nullptr;
        // With GraphViews::given: the places of the count elements, to be
        // filled here (made: false), or a walk's before this one, given again
        const void** places = nullptr;
        size_t count = 0;
        size_t at = 0;
        bool made = false;
        bool passing = false;   // no place of its own to fall back to

        // The copy of e, the next element; its own place where it cannot be
        // copied (a record inside a pair: the stated limit of a kept place)
        // or lies past the count (a concurrent container another thread adds
        // to), std::logic_error where that is passing
        SGCL_API const void* of(const void* e);

        // No copy of an element at a passing place, and no place: std::logic_error
        [[noreturn]] SGCL_API SGCL_NOINLINE static const void* none();

    private:
        SGCL_API const void* _copy(const void* e);
    };

    // Whether a container's elements are kept as copies under the views in
    // force: the block made for its count, held to the walk's end.
    // std::logic_error for elements of the program's own container at passing
    // places that can be neither copied here nor kept by an object: core has
    // no copy of them to give (as graph_copied_elements, where it has not)
    SGCL_API SGCL_NOINLINE bool graph_copies(GraphViews& views, const void* p, const ValueOps* ops, const ViewLink* chain, GraphCopied& to);

    // A list's, a set's or a map's elements kept, each given to f(part,
    // key) in the container's order (a map's in its keys' order when
    // sorted; key empty for the others). A range whose iterator gives its
    // elements by value gives the places of the walk's copies: the place of
    // a temporary is gone when its step ends (DESIGN 1624, round 2); so do
    // elements a value form of chain, the views in force over them, reads,
    // and those another container of the program's own gives at passing
    // places (graph_copies)
    template<class F>
    void graph_keep(GraphViews& views, const void* p, const ValueOps* ops, const ViewLink* chain, bool sorted, F& f) {
        struct Ctx {
            GraphViews* views;
            const ValueOps* in;
            F* f;
            bool keys;
            GraphCopied* copied;
        } ctx{&views, ops->inner(), &f, graph_keys_run_program(ops), nullptr};
        GraphCopied copied;
        if ((chain || !ops->own_iteration) && graph_copies(views, p, ops, chain, copied)) [[unlikely]] {
            ctx.copied = &copied;
        }
        if (ops->kind == ValueKind::map) {
            if (sorted) {
                graph_entries_kept(views, p, ops, ctx.copied, &ctx, [](void* c, std::string_view key, const GraphKeptPart& value) {
                    (*static_cast<Ctx*>(c)->f)(value, key);
                });
            } else {
                graph_entries_own(*views.open, p, ops, &ctx, [](void* c, std::string_view key, const void* e) {
                    auto* x = static_cast<Ctx*>(c);
                    if (x->keys) [[unlikely]] {
                        x->views->open->ran();   // a key's text: the program's to_text
                        x->views->open->check();   // the entry's place: under the open values the key's code may have moved
                    }
                    (*x->f)(graph_kept(*x->views, x->copied ? x->copied->of(e) : e, x->in), key);
                    return true;
                }, GraphWalk::core);   // it runs none of the program's code
            }
        } else if (ops->elements_by_value) [[unlikely]] {
            const void* first = nullptr;
            size_t n = 0;
            graph_copied_elements(views, p, ops, first, n);
            const auto* e = static_cast<const unsigned char*>(first);
            for (size_t i = 0; i < n; ++i, e += ops->stage_stride) {
                f(graph_kept(views, e, ctx.in), std::string_view());   // a copy the walk holds: its place stays
            }
        } else {
            graph_for_each_plain(*views.open, p, ops, &ctx, [](void* c, const void* e) {
                auto* x = static_cast<Ctx*>(c);
                (*x->f)(graph_kept(*x->views, x->copied ? x->copied->of(e) : e, x->in), std::string_view());   // f keeps the place: no code of the program
                return true;
            });
        }
    }

    // Whether a walk goes into a list's, a set's or a map's elements by
    // calls here: not under the tests' hook (by_places, read where the walk
    // began), nor where the thread's stack runs low
    SGCL_API bool graph_by_calls(bool by_places) noexcept;

    // The objects the texts of one side of a diff wrote (diff_fields), so
    // that their sum stays linear: each text reads by itself, the same object
    // whole in each that reaches it, while the characters of the objects
    // written again are at most Free more than those written a first time;
    // from the text that would take them past it, an object an earlier change
    // wrote is written as a reference to that change. An object's own
    // characters are those of no other object in it, so an object counts once
    // a text however deep. The objects are held by their holder
    class GraphWritten {
    public:
        static constexpr size_t Free = 65536;
        static constexpr size_t None = SIZE_MAX;

        // A text begun: whole until admit() says otherwise
        SGCL_API void begin(size_t change) noexcept;

        // Whether the count goes into an object it meets the first time in
        // this text: not into one written before where the text is written
        // by references, nor once the objects written before are too many
        SGCL_API bool enters(const void* object, uint32_t type) noexcept;

        // Whether the text under way may write those objects again; where
        // not, what is left is spent, so that the next texts do not count
        // them again in vain, and the text is counted anew by references
        SGCL_API bool admit() noexcept;

        // The earlier change whose text wrote the object, None for none
        SGCL_API size_t change_of(const void* object, uint32_t type) const noexcept;

        // An object's contents written: its own characters, at least one (an
        // object whose value form gives another has none of its own, and is
        // walked all the same). again: it lies in an object an earlier text
        // wrote, which did not write this one: a getter gives it, perhaps at
        // each call another, so its characters are written again like those
        // of the object it lies in (DESIGN 1657)
        SGCL_API void wrote(const void* object, uint32_t type, size_t own, bool again);

        // The text done, of n characters
        SGCL_API void end(size_t n) noexcept;

        bool references = false;

    private:
        // An object written: 24 bytes, and a slot of four in a table of
        // their places (from 1; 0: none) at most three quarters full
        struct Entry {
            const void* object;
            uint64_t type : GraphTypes::Bits;
            uint64_t change : 64 - GraphTypes::Bits;
            size_t own;
        };

        SGCL_API size_t _slot(const void* object, uint32_t type) const noexcept;
        SGCL_API const Entry* _find(const void* object, uint32_t type) const noexcept;

        size_t _left() const noexcept {
            return _first + Free - _spent;   // (_spent never past the two)
        }

        std::unique_ptr<uint32_t[]> _slots;
        size_t _cap = 0;
        std::vector<Entry> _entries;
        size_t _change = 0;
        size_t _first = 0;   // characters written a first time, by the texts done
        size_t _spent = 0;   // characters of objects written again
        size_t _again = 0;   // of the text under way
    };

    // The path of the value a walk is in (diff_fields, validate): the steps
    // from the value given to it, each behind a '/', escaped as a JSON
    // Pointer's (RFC 6901: '~' as ~0, '/' as ~1), the value itself the empty
    // text. A level of the walk knows its own by where it ends.
    //
    // The paths of a result are bounded (DESIGN 1657): one is whole while it
    // has at most GraphBounds::whole_path characters, or while the longer ones
    // of the call come to at most long_paths; one that would take them past
    // that begins at the path given before it, "#(change 12, 2 up)#/next/v":
    // the path of change 12 without its last two steps, then /next/v. So of
    // each step of the walk such paths write the characters once
    class GraphPath {
    public:
        GraphPath() noexcept = default;
        GraphPath(const GraphPath&) = delete;
        GraphPath& operator=(const GraphPath&) = delete;

        // The path of a part of the value whose path ends at end: where it ends
        SGCL_INLINE_HOT size_t at(size_t end, std::string_view step) {
            if (end < _common) [[unlikely]] {
                _leave(end);
            }
            _text.resize(end);
            _text.push_back('/');
            _text.append(step.data(), step.size());
            unsigned odd = 0;
            for (const char c : step) {
                odd |= unsigned(c == '/') | unsigned(c == '~');
            }
            if (odd) [[unlikely]] {
                _escape(end, step);
            }
            return _text.size();
        }

        // The same of an element by its index
        SGCL_API size_t at(size_t end, size_t index);

        // The path up to end for the result's entry `index`, which the
        // paths after it call `what`
        SGCL_API string named(size_t end, std::string_view what, size_t index);

    private:
        SGCL_API SGCL_NOINLINE void _leave(size_t end) noexcept;
        SGCL_API SGCL_NOINLINE void _escape(size_t end, std::string_view step);

        SmallVector<char, 128> _text;
        size_t _common = 0;   // the characters that are the last path's given too,
        size_t _up = 0;       // and the steps that one has past them
        size_t _long = 0;     // the characters of the paths longer than whole_path, given whole
    };

    // The objects of each of two values a walk has gone through side by side
    // (diff_fields), known by the pair each was first gone through in: 24
    // bytes a pair, and for each value 8 bytes a slot of a table at most
    // three quarters full. The first twelve pairs lie in the object itself.
    // The objects are held by their holder
    class GraphPassed {
    public:
        static constexpr size_t None = SIZE_MAX;

        struct Pair {
            const void* x;
            const void* y;
            uint32_t type;   // its number (GraphTypes)
            bool of_x;       // whether x was gone through the first time here,
            bool of_y;       // and y
        };

        // The places of the pairs x and y were first gone through in, None
        // where they were not
        struct Found {
            size_t x;
            size_t y;
        };

        GraphPassed() noexcept = default;
        GraphPassed(const GraphPassed&) = delete;
        GraphPassed& operator=(const GraphPassed&) = delete;

        SGCL_INLINE_HOT Found find(const void* x, const void* y, uint32_t type) {
            if ((_pairs.size() + 1) * 4 > _cap * 3) [[unlikely]] {
                _grow();
            }
            return Found{_find(0, x, type), _find(1, y, type)};
        }

        // The pair gone through, found the last one asked for, at least one
        // object of it the first time
        SGCL_INLINE_HOT void add(const void* x, const void* y, uint32_t type, const Found& found) {
            const bool of_x = found.x == None, of_y = found.y == None;
            _pairs.push_back(Pair{x, y, type, of_x, of_y});
            const uint64_t place = _pairs.size();
            if (of_x) {
                _slots[_at[0]] = _word[0] | place;
            }
            if (of_y) {
                _slots[_at[1]] = _word[1] | place;
            }
            _objects += size_t(of_x) + size_t(of_y);
        }

        size_t size() const noexcept {
            return _pairs.size();
        }

        const Pair& operator[](size_t i) const noexcept {
            return _pairs[i];
        }

        // The objects gone through, of both values
        size_t objects() const noexcept {
            return _objects;
        }

    private:
        static constexpr size_t Inline = 16;                    // the slots of each value in the object itself
        static constexpr uint64_t Place = (uint64_t(1) << 40) - 1;   // of a slot: the pair's place from 1 (0: free); above it bits of the object's hash

        SGCL_INLINE_HOT static uint64_t _hash(const void* object, uint32_t type) noexcept {
            const uint64_t h = (uint64_t(reinterpret_cast<uintptr_t>(object)) + (uint64_t(type) << 48)) * 0x9E3779B97F4A7C15ull;
            return h ^ h >> 32;
        }

        // The slots of value side: _slots from side * _cap
        SGCL_INLINE_HOT size_t _find(size_t side, const void* object, uint32_t type) noexcept {
            const uint64_t h = _hash(object, type);
            const uint64_t* const slots = _slots + side * _cap;
            size_t i = size_t(h) & (_cap - 1);
            for (; slots[i]; i = (i + 1) & (_cap - 1)) {
                if (((slots[i] ^ h) & ~Place) == 0) {
                    const Pair& p = _pairs[size_t(slots[i] & Place) - 1];
                    if ((side ? p.y : p.x) == object && p.type == type) {
                        return size_t(slots[i] & Place) - 1;
                    }
                }
            }
            _at[side] = side * _cap + i;
            _word[side] = h & ~Place;
            return None;
        }

        SGCL_API SGCL_NOINLINE void _grow();

        SmallVector<Pair, Inline / 4 * 3> _pairs;
        uint64_t* _slots = _first;
        size_t _cap = 0;
        size_t _objects = 0;
        size_t _at[2];        // the free slots the last find() ended at,
        uint64_t _word[2];    // and the hash's bits to go there
        std::unique_ptr<uint64_t[]> _more;
        uint64_t _first[2 * Inline];   // written when the first pair comes
    };

    // The objects the tracked pointers under a value reach, each counted by
    // the pointers that reach it: an object counted twice is shared, or in a
    // cycle. The values left to walk on a stack of their own (the counts do
    // not depend on the order), not a call a level (DESIGN 545): a value of
    // any depth on a thread of any stack. Each object reached is held to the
    // walk's end (DESIGN 1504): the stack keeps places past its first 32 in
    // memory the collector does not read while the getters and the value
    // forms run, and the walk after the count asks it by address. A
    // vector's, a deque's and a fixed array's elements are visited by index,
    // the count read again, the open element read again after the
    // program's code ran (GraphOpen, DESIGN 1514); a list's, a set's and a
    // map's by core's checked walk (graph_for_each, graph_entries_own: a node
    // container's nodes held, an element the program's code erased passed
    // over, the open values' test after each), each by a call, while the
    // thread's stack lasts, and by kept places past it (graph_by_calls; a
    // pointer element by its object, counted and held at once)
    class GraphCount {
    public:
        GraphCount() noexcept {
            views.bind(_held, "cbor::encode");
        }

        GraphCounts counts;

        // The views of the call, as the walk the count is for has them
        GraphViews views;

        SGCL_API void walk(const void* p, const ValueOps* ops);

        // The value at the walk's top, when it is no pointer, counted as
        // reached once: a pointer inside it back to it (the value is the
        // object of a tracked_ptr, given as *p) makes it shared
        SGCL_API void walk_root(const void* p, const ValueOps* ops);

        // The same of a value inside another walk's, under the views over it
        // there (chain), or of an object that walk kept for a pointer
        // element (graph_is_object_part): what diff_fields writes
        SGCL_API void walk_part(const void* p, const ValueOps* ops, const ViewLink* chain);

        // What the texts before this one wrote (diff_fields), or null
        GraphWritten* written = nullptr;

        // Whether more than one pointer reaches the object of the type
        bool shared(const void* object, const ValueOps* type) const {
            return counts.get(object, views.types->of(type)) > 1;
        }

        // The depth of CBOR's writer of object graphs (detail/cbor_graph.h):
        // a limit of the data, 1000 levels, which the writer's frames below
        // its first 32 levels of calls take on any thread's stack (a set's, a
        // map's or a list's elements, written by calls, refused where the
        // stack runs low)
        static constexpr uint32_t MaxDepth = 1000;

    private:
        // A value to visit (index Whole; Object: one a pointer led to, held,
        // its parts walked under a barrier of the open values), a vector's,
        // a deque's or a fixed array's elements from index on (its element
        // under way an open value while it is the top one, DESIGN 1514), or
        // the end of what a visit opened (index Close: the open values it
        // opened, their count in p, closed when the todos above it are done)
        struct Todo {
            const void* p;
            const ValueOps* ops;
            const ViewLink* views;
            size_t index;
        };

        static constexpr size_t Whole = SIZE_MAX;
        static constexpr size_t Close = SIZE_MAX - 1;
        static constexpr size_t Object = SIZE_MAX - 2;

        // One value: a chain of pointers and optionals followed (an object
        // counted, held and walked the first time it is reached), then its
        // parts (_part)
        SGCL_API void _visit(const void* p, const ValueOps* ops, const ViewLink* views, bool object = false);

        // The stack down to bottom
        SGCL_API void _run(size_t bottom);

        // A list's, a set's or a map's elements by core's checked walk, each
        // walked by a call (_run over what it pushed), or, past the stack
        // (graph_by_calls), each put on the stack (_part)
        SGCL_API SGCL_NOINLINE void _inside(const void* p, const ValueOps* ops, const ViewLink* views);

        bool _by_places = false;   // graph_walks_by_places, read where the walk began

        // A value's parts but a pointer's and an optional's (_visit follows
        // those): a container's elements, a record's fields, a variant's
        // alternative, a tuple's elements
        SGCL_API void _parts_of(const void* p, const ValueOps* ops, const ViewLink* views);

        // A record's fields, from its field list on the stack of this call
        // only (no callback a field)
        SGCL_API SGCL_NOINLINE void _record(const void* p, const ValueOps* ops, const ViewLink* views);

        // A part where it is met: nothing for one that holds no pointer (a
        // number, a text, a container of them), a pointer's object counted
        // at once, held and put on the stack the first time only, a vector's
        // elements by index, anything else put on the stack whole (a part
        // pushed only to be dropped when it came off cost deep_hash's and
        // debug_string's tree a tenth)
        SGCL_INLINE_HOT void _part(const void* p, const ValueOps* ops, const ViewLink* chain) {
            switch (ops->kind) {
                case ValueKind::pointer: {
                    if (!ops->has_value(p)) {
                        return;
                    }
                    const void* object = ops->value(p);
                    const uint32_t type = views.types->of(ops->inner());
                    if (counts.meet(object, type) > 0) {
                        return;   // seen: shared or a cycle, not walked again
                    }
                    if (written && !written->enters(object, type)) [[unlikely]] {
                        return;
                    }
                    views.hold(p, ops);
                    _todo.push_back(Todo{object, ops->inner(), views.root, Object});   // an object: under the call's view alone
                    return;
                }
                case ValueKind::sequence:
                case ValueKind::fixed:
                case ValueKind::set:
                case ValueKind::map:
                    if (graph_leaf(ops->inner()) && !graph_form_inside(chain, ops->inner())) {
                        return;
                    }
                    if (graph_indexed(ops)) {
                        _todo.push_back(Todo{p, ops, chain, 0});
                        return;
                    }
                    break;
                default:
                    if (graph_leaf(ops) && !graph_form_inside(chain, ops)) {
                        return;
                    }
            }
            _todo.push_back(Todo{p, ops, chain, Whole});
        }

        GraphHeld _held;
        sgcl::detail::SmallVector<Todo, 32> _todo;   // a shallow value's parts without a block of the heap
    };
}
