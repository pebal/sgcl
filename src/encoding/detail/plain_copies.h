//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>   // SGCL_INLINE_HOT
#include <sgcl/core/detail/settings.h>   // config::cache_line_size
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/mapper.h>   // ViewSet
#include <sgcl/core/tracked_ptr.h>

#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// The elements of a container of std's that core walks on std's own
// iteration, holding none of them (DESIGN 1564, 1567): a list, a
// forward_list, a set, a multiset, a map, the unordered ones (core's
// own_iteration with ElementHold::calls). Where an element's reading runs
// the program's code (a view in force over the element's type or a type
// inside it: its value form's getter), that code may erase the element
// std's iteration stands on, and the iteration would step from a freed
// node. The one decision (viewed_inside) and the one copier (PlainCopies,
// PlainEntries) of the writers and of the graph tools: such a container's
// elements are copied first, by core's plain walk, which runs nothing of
// the program's for std's containers (their elements are plain: numbers,
// enums, std::string, and optional, pair, tuple, array and vector of them,
// by core's IsPlain), and the program's code then runs on the copies, with
// no iterator of std's alive. The copies are what the container held when
// the walk began; the program's code cannot reach them. A std map's entries
// are copied the same way, its keys' texts beside its values
// (PlainEntries), and given in the map's own order or, for the graph tools'
// walks in key order, in the order of the keys' texts (package 1576: core's
// found form, each entry found again by its key, no longer used for them).
// The library's range over a program's iterator is none of these: its
// iteration is that iterator's code, core answers own_iteration false for it
// (DESIGN 1653), and it is walked as a range of the program's own
namespace sgcl::inline v1::encoding::detail {
    using namespace sgcl::detail;
}

namespace sgcl::inline v1::encoding::detail {
    // A sequence, a set or a map of std's that core holds no element of
    SGCL_INLINE_HOT bool std_node_container(const ValueOps* ops) noexcept {
        return ops->own_iteration && ops->element_hold == ElementHold::calls
            && (ops->kind == ValueKind::sequence || ops->kind == ValueKind::set || ops->kind == ValueKind::map);
    }

    // How a walk tells whether a view of its own is in force over a type:
    // the writers' ViewSet, the graph tools' chain of views
    using ViewFind = bool (*)(const void* views, const ValueOps* o) noexcept;

    // What viewed_inside answers: no view over the element's type or a type
    // inside it; one (or a type it cannot rule out); or an empty container,
    // whose answer says nothing of its type
    enum class ViewedInside : uint8_t {
        no,
        yes,
        empty
    };

    // The one decision of the writers and the graph tools: whether a view
    // of the walk is in force over the element type of a container (a map's
    // value type) or a type inside it (an optional's, an array's, a vector's
    // element, a pair's and a tuple's parts, the parts' types read from one
    // element core's walk gives: a tuple's are reached through an object),
    // at most PlainViewDepth levels and PlainViewSteps parts in all; past
    // them, for a tuple with no object to read it from (inside an empty
    // optional or vector of the element looked at, or a map whose key's text
    // is the program's), and for a kind no container of std's holds (a
    // record, a variant, a pointer, a set or a map), yes. No code of the program runs for a
    // container of std's: std's count, its iteration to the first element
    // (a map's whose key is a type of the program's, whose text would be its
    // code, is not looked at), std's has_value, size and element
    ViewedInside viewed_inside(const void* container, const ValueOps* ops, const void* views, ViewFind find);

    // The same over the writers' views, empty answering false
    bool plain_viewed_inside(const void* container, const ValueOps* ops, const ViewSet& views);

    // Whether writing an element of such a container may run the
    // program's code where the element is of a plain kind: a view of the
    // call in force over its type, or, for an optional, a pair, a tuple, an
    // array or a vector, over a type inside it (viewed_inside; no view at
    // all: none). Another kind (a record, a variant, a text type of the
    // program's) is no element of std's, and the writers have no copy of it
    SGCL_INLINE_HOT bool plain_runs_code(const void* container, const ValueOps* ops, const ViewSet& views) {
        if (views.empty()) {
            return false;
        }
        const ValueOps* eo = ops->inner();
        switch (eo->kind) {
            case ValueKind::boolean:
            case ValueKind::signed_integer:
            case ValueKind::unsigned_integer:
            case ValueKind::floating:
            case ValueKind::string:
            case ValueKind::enumeration:
                return views.find(eo) != nullptr;
            case ValueKind::optional:
            case ValueKind::tuple:
            case ValueKind::fixed:
            case ValueKind::sequence:
                return plain_viewed_inside(container, ops, views);
            default:
                return false;
        }
    }

    // Whether a container's elements are written from copies: one of std's
    // that core holds no element of, a sequence or a set, whose elements'
    // writing may run the program's code
    SGCL_INLINE_HOT bool written_from_copies(const void* container, const ValueOps* ops, const ViewSet& views) {
        return ops->kind != ValueKind::map && std_node_container(ops) && plain_runs_code(container, ops, views);
    }

    // Whether a map is written from copies of its entries (PlainEntries,
    // package 1576): one of std's whose values' writing may run the
    // program's code
    SGCL_INLINE_HOT bool written_by_keys(const void* map, const ValueOps* ops, const ViewSet& views) {
        return ops->kind == ValueKind::map && std_node_container(ops) && plain_runs_code(map, ops, views);
    }

    // A count of the library's a test arms (package 1576): silent in a
    // program, where the counted step reads one word no thread writes
    // (armed) and writes nothing; a test arms it on the thread that runs the
    // step and disarms it before it ends. Its two words share one cache
    // line between two pads, a line apart from the library's other data
    // (RULES 6): the read of armed meets no data the library writes, and
    // the count, written only while a test armed it, beside armed alone
    struct TestCount {
        [[maybe_unused]] unsigned char _pad_before[config::cache_line_size] = {};
        std::atomic<bool> armed{false};
        std::atomic<uint64_t> count{0};
        [[maybe_unused]] unsigned char _pad_after[config::cache_line_size] = {};
    };

    // The containers PlainCopies copied (gather, and start for the graph
    // tools) while a test armed the count: the decision's tests read it (a
    // white-box program on the static library)
    extern constinit TestCount plain_copies_gathered;

    // One plain element copied over `to` (a default value of the same
    // type) by its table alone: the one copy of a plain element the writers
    // and the graph tools make (C14 on the core list would be core's copy
    // constructor in a member). Nested by the type, never by the data;
    // false only for a type nested past the depth budget or a kind no
    // container of std's holds
    bool copy_plain(void* to, const void* from, const ValueOps* ops, uint32_t& depth);

    // A copy of an element copy_plain does not take (nested past its depth
    // budget: the graph tools' by their GraphClone): the caller's, run
    // inside the gathering's walk
    struct OtherCopy {
        void* ctx = nullptr;
        void (*copy)(void* ctx, void* dst, const void* src, const ValueOps* ops) = nullptr;
    };

    // The elements of one container as a walk gives them to the program's
    // code, a local of a walk's call (it holds a tracked word: the stack
    // scans it). A string, a number, a boolean, an enum (almost every use):
    // their values gathered into plain buffers of the call (the texts' bytes
    // end to end in one string grown by doubling, at most twice what it
    // holds; the numbers as values, 8 bytes each, reserved once), no object
    // and no allocation per element, and one scratch element of the type,
    // filled again for each element at() asks for (a string's assignment
    // into it keeps its capacity). An optional, a pair, a tuple, an array
    // or a vector of plain values: each copied whole by copy_plain into a
    // block of n elements core's stage makes; any other element by the
    // caller's OtherCopy into the same block
    class PlainCopies {
    public:
        PlainCopies() = default;

        // the scratch's, or each copy's, own memory given back (put to its
        // default value) when the walk ends, not at the block's sweep
        ~PlainCopies();

        PlainCopies(const PlainCopies&) = delete;
        PlainCopies& operator=(const PlainCopies&) = delete;

        // The container's elements gathered, in its own order (start, then
        // add inside core's plain walk); false: an element's type the copy
        // cannot take (copy_plain: a record inside an optional, a pair or a
        // vector of a container of the library's), where the writer then
        // keeps the container's own iteration. No code of the program runs
        // for a container of std's
        bool gather(const void* container, const ValueOps* ops);

        // The same in steps, for a walk that iterates the container itself
        // (the graph tools: a std map's values beside their keys): start
        // with the container's table and its count n (the most add takes),
        // then add each element (a map's value) in turn; add answers false
        // where the copy cannot take the element's type and other has no
        // copy, or past n
        void start(const ValueOps* container, size_t n, OtherCopy other = {});

        // per element: a string's characters and a number's value inline
        // (almost every use), a composite out of line
        SGCL_INLINE_HOT bool add(const void* e) {
            if (_values && _n < _cap) [[likely]] {
                if (_strings) {
                    // the characters of a std::string or the library's string, where they lie: no code of the program
                    _texts.append(reinterpret_cast<const char*>(_eo->byte_data(e)), _eo->count(e));
                    _ends.push_back(_texts.size());
                } else {
                    _bits.push_back(_number_of(e));
                }
                ++_n;
                return true;
            }
            return _add_composite(e);
        }

        SGCL_INLINE_HOT size_t size() const noexcept {
            return _n;
        }

        // Element i: the scratch filled with it (valid until the next call),
        // or its copy in the block
        SGCL_INLINE_HOT const void* at(size_t i) {
            if (!_values) {
                return _block + i * _stride;
            }
            const ValueOps* o = _eo;
            void* s = _block;
            const uint64_t b = _strings ? 0 : _bits[i];
            switch (o->kind) {
                case ValueKind::string: {
                    const size_t from = i ? _ends[i - 1] : 0;
                    (void)o->set_text(s, std::string_view(_texts.data() + from, _ends[i] - from));   // its capacity kept
                    break;
                }
                case ValueKind::boolean:
                    o->set_bool(s, b != 0);
                    break;
                case ValueKind::unsigned_integer:
                    (void)o->set_uint(s, b);
                    break;
                case ValueKind::floating:
                    o->set_double(s, std::bit_cast<double>(b));
                    break;
                case ValueKind::signed_integer:
                    (void)o->set_int(s, int64_t(b));
                    break;
                default:   // an enum: its underlying type signed or not, the one that takes it
                    if (!o->set_int(s, int64_t(b))) {
                        (void)o->set_uint(s, b);
                    }
                    break;
            }
            return s;
        }

        SGCL_INLINE_HOT const ValueOps* ops() const noexcept {
            return _eo;
        }

    private:
        // the block core's stage makes (n copies, or the one scratch
        // element): managed, since stage is the table's one typed
        // allocation (RULES 3.6 d asks plain memory of the call; DESIGN
        // 1564, C14 on the core list)
        tracked_ptr<const void> _owner;
        char* _block = nullptr;   // the block's first element, kept alive by _owner
        size_t _n = 0;
        size_t _cap = 0;          // the count start was given: no more are added
        size_t _stride = 0;
        const ValueOps* _eo = nullptr;
        OtherCopy _other;
        bool _values = false;     // a scalar kind: gathered into the buffers, given through the scratch
        bool _strings = false;    // of those, a string

        bool _add_composite(const void* e);

        // a number's value by the table's reads, nothing of the program's
        SGCL_INLINE_HOT uint64_t _number_of(const void* e) const {
            switch (_eo->kind) {
                case ValueKind::boolean:
                    return _eo->get_bool(e) ? 1 : 0;
                case ValueKind::unsigned_integer:
                    return _eo->get_uint(e);
                case ValueKind::floating:
                    return std::bit_cast<uint64_t>(_eo->get_double(e));   // a float or a double (core's floating kinds): exact
                default:   // a signed integer, an enum
                    return uint64_t(_eo->get_int(e));
            }
        }
        // plain: the call's working memory, freed when it returns (3.6 d)
        std::string _texts;            // a string's bytes, end to end
        std::vector<size_t> _ends;     // where each text ends in _texts
        std::vector<uint64_t> _bits;   // a number's, a boolean's, an enum's value
    };

    // The entries of a std map whose values' reading may run the program's
    // code (written_by_keys; package 1576), copied first, a local of a
    // walk's call (it holds a tracked word: the stack scans it): the keys'
    // texts end to end in one plain string, each by its end, the values by
    // PlainCopies, all in one pass of core's plain walk over std's own
    // iteration, which runs nothing of the program's; a map whose key's text
    // is the program's (a type's to_text) is gathered by core's walk in the
    // keys' order instead, which runs that text on a copy of each key and
    // finds the entry again by it, so no code of the program runs inside
    // std's iteration (the entries then in that order). The program's
    // code then runs on the copies, with no iterator of std's alive: an
    // entry it erases meanwhile is still given, as it stood when the walk
    // began; one it adds is not. Given in the map's own order, or in the
    // order of the keys' texts (sort_by_keys: the graph tools' order)
    class PlainEntries {
    public:
        PlainEntries() = default;

        PlainEntries(const PlainEntries&) = delete;
        PlainEntries& operator=(const PlainEntries&) = delete;

        // The map's entries gathered in its own order (in the order of the
        // keys' texts where a key's text is the program's); false: a
        // value's type the copy cannot take (copy_plain: past its depth
        // budget)
        bool gather(const void* map, const ValueOps* ops);

        // The entries put in the order of their keys' texts (as
        // std::string_view orders them, bytes as unsigned char; equal
        // keys of a multimap in the map's own order)
        void sort_by_keys();

        SGCL_INLINE_HOT size_t size() const noexcept {
            return _ends.size();
        }

        // Entry i's key's text, valid while the entries live
        SGCL_INLINE_HOT std::string_view key(size_t i) const noexcept {
            const size_t k = _order.empty() ? i : _order[i];
            const size_t from = k ? _ends[k - 1] : 0;
            return std::string_view(_keys.data() + from, _ends[k] - from);
        }

        // Entry i's value: its copy (a scalar's through one scratch value,
        // valid until the next call)
        SGCL_INLINE_HOT const void* value(size_t i) {
            return _values.at(_order.empty() ? i : _order[i]);
        }

        // fn over every entry in turn, until it answers false
        bool each(void* ctx, EntryFn fn);

    private:
        PlainCopies _values;
        // plain: the call's working memory, freed when it returns (3.6 d)
        std::string _keys;             // the keys' texts, end to end
        std::vector<size_t> _ends;     // where each key's text ends in _keys
        std::vector<size_t> _order;    // sort_by_keys: the entries' order; empty: the map's own
    };
}
