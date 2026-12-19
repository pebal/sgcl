//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the snapshot's graph and its
// JSON, read and written by collector.cpp (DESIGN 571 addendum).
#include <src/core/detail/collector.h>

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/heap.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/detail/page.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <typeinfo>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#if __has_include(<cxxabi.h>) && !defined(_MSC_VER)
#include <cxxabi.h>
#endif

namespace sgcl::inline v1::detail {
    // A heap snapshot in the format of V8 and Chrome DevTools (a
    // .heapsnapshot: the JSON of HeapSnapshotGenerator, read by Memory →
    // Load), built in two steps (collector.h: write_heap_snapshot). First
    // the visitor of Collector::visit_heap, under the collector's pause:
    // every live object a node, given its index in `nodes` in the order it
    // comes, every word that points into a live object an edge, every root
    // an edge from a synthetic group; all of it in plain memory (std
    // containers), never the managed heap, which the paused collector could
    // not collect. Then, the pause over, write(): the JSON, from numbers
    // and strings alone, no address read again.
    //
    // The nodes: [0] the synthetic root, [1] "(GC roots)", [2..4] the
    // groups of the roots ("(Stack roots)", "(unique_ptr objects)",
    // "(root_ptr cells)"), then the objects. An object is an `object` named
    // by its type, a buffer an `array` named by its type (T[]), a block of
    // root_ptr cells and a weak cell `native` nodes of names of their own.
    // The edges: a member word a `property` named by its byte offset
    // ("+8"); a word of a buffer an `element` with the element's index when
    // it is the element's first word, else a `property` "[i]+k"; a cell of
    // a block an `element` by the cell's index; a weak cell's target a
    // `weak` edge; a root an `element` of its group (unique_ptr, cells) or
    // a `property` named by the thread whose stack holds it (one edge per
    // thread and object, however many words of the stack hold it).
    class HeapSnapshot {
    public:
        // `strings`: a string's node named by its text (its first 1024
        // bytes), else "(string)"
        SGCL_API explicit HeapSnapshot(bool strings);

        // Room for `objects` nodes, the live objects get_live_objects counted
        void reserve(size_t objects) {
            _nodes.reserve(objects + 5);
            _edges.reserve(objects + 4);
        }

        // The visitor of Collector::visit_heap
        SGCL_API void object(const Collector::HeapObject& o);

        SGCL_API void edge(const void* from, size_t offset, const void* to);

        SGCL_API void root(const Collector::Referrer& r, const void* to);

        // The JSON, in pieces of about a megabyte to out(std::string_view)
        template<class Out>
        void write(Out&& out) const {
            // a buffer of a chunk and the room of a record past it, written
            // by position: the numbers by to_chars straight into it, a
            // record never split by a check
            std::unique_ptr<char[]> buffer(new char[Chunk + Slack]);
            char* const begin = buffer.get();
            char* const limit = begin + Chunk;
            char* p = begin;
            auto flush = [&] {
                out(std::string_view(begin, size_t(p - begin)));
                p = begin;
            };
            auto text = [&](std::string_view t) {   // any length, in pieces
                while (!t.empty()) {
                    size_t n = std::min(t.size(), size_t(limit + Slack - p));
                    copy_bytes(p, t.data(), n);
                    p += n;
                    t.remove_prefix(n);
                    if (p >= limit) {
                        flush();
                    }
                }
            };
            auto number = [&](uint64_t v) {
                p = std::to_chars(p, p + 20, v).ptr;
            };
            text("{\"snapshot\":{\"meta\":{"
                 "\"node_fields\":[\"type\",\"name\",\"id\",\"self_size\",\"edge_count\",\"trace_node_id\",\"detachedness\"],"
                 "\"node_types\":[[\"hidden\",\"array\",\"string\",\"object\",\"code\",\"closure\",\"regexp\",\"number\",\"native\",\"synthetic\","
                 "\"concatenated string\",\"sliced string\",\"symbol\",\"bigint\",\"object shape\"],"
                 "\"string\",\"number\",\"number\",\"number\",\"number\",\"number\"],"
                 "\"edge_fields\":[\"type\",\"name_or_index\",\"to_node\"],"
                 "\"edge_types\":[[\"context\",\"element\",\"property\",\"internal\",\"hidden\",\"shortcut\",\"weak\"],\"string_or_number\",\"node\"],"
                 "\"trace_function_info_fields\":[\"function_id\",\"name\",\"script_name\",\"script_id\",\"line\",\"column\"],"
                 "\"trace_node_fields\":[\"id\",\"function_info_index\",\"count\",\"size\",\"children\"],"
                 "\"sample_fields\":[\"timestamp_us\",\"last_assigned_id\"],"
                 "\"location_fields\":[\"object_index\",\"script_id\",\"line\",\"column\"]},"
                 "\"node_count\":");
            number(_nodes.size());
            text(",\"edge_count\":");
            number(_edges.size());
            text(",\"trace_function_count\":0},\n\"nodes\":[");
            for (size_t i = 0; i < _nodes.size(); ++i) {   // a record: at most 5 numbers of 20 digits, 13 more characters
                auto& n = _nodes[i];
                if (i) {
                    *p++ = ',';
                    *p++ = '\n';
                }
                number(n.type);
                *p++ = ',';
                number(n.name);
                *p++ = ',';
                number(n.id);
                *p++ = ',';
                number(n.size > UINT32_MAX ? UINT32_MAX : n.size);
                *p++ = ',';
                number(n.edges);
                *p++ = ',';
                *p++ = '0';
                *p++ = ',';
                *p++ = '0';
                if (p >= limit) {
                    flush();
                }
            }
            text("],\n\"edges\":[");
            // by the node they leave, in the order of the nodes: a counting
            // sort (the objects' edges come in that order already, the
            // roots' after them)
            std::vector<uint32_t> first(_nodes.size() + 1, 0);
            for (auto& e : _edges) {
                ++first[e.from + 1];
            }
            for (size_t i = 1; i < first.size(); ++i) {
                first[i] += first[i - 1];
            }
            std::vector<uint32_t> order(_edges.size());
            for (uint32_t k = 0; k < _edges.size(); ++k) {
                order[first[_edges[k].from]++] = k;
            }
            for (size_t i = 0; i < order.size(); ++i) {
                auto& e = _edges[order[i]];
                if (i) {
                    *p++ = ',';
                    *p++ = '\n';
                }
                number(e.type);
                *p++ = ',';
                number(e.name);
                *p++ = ',';
                number(uint64_t(e.to) * NodeFields);
                if (p >= limit) {
                    flush();
                }
            }
            text("],\n\"trace_function_infos\":[],\"trace_tree\":[],\"samples\":[],\"locations\":[],\n\"strings\":[");
            std::string quoted;
            for (size_t i = 0; i < _strings.size(); ++i) {
                quoted.clear();
                if (i) {
                    quoted += ",\n";
                }
                _quote(quoted, _strings[i]);
                text(quoted);
            }
            text("]}\n");
            if (p != begin) {
                flush();
            }
        }

        size_t node_count() const noexcept {
            return _nodes.size();
        }

        size_t edge_count() const noexcept {
            return _edges.size();
        }

        // The id of an object: from its offset in the managed heap, so that
        // an object keeps it in every snapshot of the run (DevTools matches
        // the objects of two snapshots by it); even, from 2 up, and unique
        // within 16 GB of the heap (V8's ids are 32-bit; the synthetic
        // nodes have the odd 1 to 9)
        static uint32_t id_of(const void* p) noexcept {
            return uint32_t(((uintptr_t)p - Heap::base()) / 4 + 2);
        }

        static constexpr unsigned NodeFields = 7;

    private:
        static constexpr size_t Chunk = 1 << 20;
        static constexpr size_t Slack = 256;   // past the chunk: one record of nodes or edges whole
        static constexpr uint32_t Root = 0, GcRoots = 1, StackRoots = 2, UniqueRoots = 3, CellRoots = 4;
        static constexpr uint32_t Array = 1, String = 2, Object = 3, Native = 8, Synthetic = 9;   // node_types
        static constexpr size_t TextBytes = 1024;   // a string's name: its first bytes, as V8 cuts its names
        static constexpr uint32_t Element = 1, Property = 2, Weak = 6;                         // edge_types

        struct Node {
            uint32_t type;
            uint32_t name;
            uint64_t id;
            uint64_t size;
            uint32_t edges;
            Collector::Referrer::Kind kind;
            size_t element;
        };

        struct Edge {
            uint32_t from;
            uint32_t type;
            uint32_t name;   // a string's index, or the index of an element
            uint32_t to;     // a node's index
        };

        static constexpr uint32_t None = UINT32_MAX;

        // The node of the object at `p` (its first byte), by its page and
        // slot: a table per page seen, the last page kept (an object's
        // edges lead mostly to the same pages); `add` makes the page's
        // table, else null for a page without one
        uint32_t* _slot(const void* p, bool add) {
            auto page = Page::page_of(p);
            if (page != _last_page) {
                auto at = _pages.find(page);
                if (at == _pages.end()) {
                    if (!add) {
                        return nullptr;
                    }
                    at = _pages.emplace(page, uint32_t(_slot_nodes.size())).first;
                    _slot_nodes.resize(_slot_nodes.size() + page->object_count, None);
                }
                _last_page = page;
                _last_page_slots = at->second;
            }
            return &_slot_nodes[_last_page_slots + page->index_of(p)];
        }

        SGCL_API uint32_t _string(const std::string& s);

        // "+8": the name of a member word by its byte offset, kept by the
        // word for the first 32 KB of an object (the string looked up once)
        SGCL_API uint32_t _offset_name(size_t offset);

        SGCL_API uint32_t _thread_name(std::thread::id id);

        // The name of a type as the source spells it: demangled where the
        // ABI has a demangler, libc++'s and libstdc++'s inline namespaces
        // dropped
        SGCL_API uint32_t _type_name(const std::type_info* type);

        SGCL_API uint32_t _type_name_of(const std::type_info* type);

        SGCL_API static void _quote(std::string& out, const std::string& s);

        // A string's object: a slot of a size class (its type says so,
        // Metadata::is_string) or a buffer of StringByte
        SGCL_API static bool _is_string(const Collector::HeapObject& o) noexcept;

        // Its text, read now (the collector paused, the object live): the
        // length from its header, no more than the object holds, the first
        // TextBytes bytes of it as valid UTF-8 (a byte that is not, and a
        // sequence cut at the end, as U+FFFD). A wide string's units show
        // as their bytes: the object does not say its character type
        SGCL_API static std::string _text_of(const Collector::HeapObject& o);

    public:
        // The first `limit` bytes or fewer of `n` as valid UTF-8, a
        // sequence cut by the limit left out
        SGCL_API static std::string utf8_prefix(const unsigned char* p, size_t n, size_t limit);

        // A type's name as a program knows it: the strings of the library
        // by their aliases (sgcl::string), the library's own types inside
        // its containers by what they are ("(hash table node of int)",
        // "(coroutine frame)"), and no detail:: namespace left in any
        // name (one the table does not know: "(sgcl internal X)")
        SGCL_API static std::string readable(std::string name);

    private:
        // The name without the qualifier of any detail namespace
        // (sgcl::detail::X, sgcl::immutable::detail::X: X)
        SGCL_API static std::string _undetailed(std::string s);

        std::vector<Node> _nodes;
        std::vector<Edge> _edges;
        std::vector<std::string> _strings;
        // keyed by the texts of strings on the heap, which may come from outside
        // (DESIGN 547): KeyedHash, so that colliding texts cannot be chosen
        std::unordered_map<std::string, uint32_t, KeyedHash, std::equal_to<>> _string_index;
        std::unordered_map<const Page*, uint32_t> _pages;              // a page: where its slots begin in _slot_nodes
        std::vector<uint32_t> _slot_nodes;                              // a slot of a page seen: its object's node, or None
        const Page* _last_page = nullptr;
        uint32_t _last_page_slots = 0;
        const std::type_info* _last_type = nullptr;
        uint32_t _last_type_name = 0;
        uint32_t _cell_block_name = 0, _weak_cell_name = 0, _target_name = 0, _string_name = 0;
        bool _strings_text = true;
        std::unordered_map<const std::type_info*, uint32_t> _type_names;
        std::unordered_map<std::thread::id, uint32_t> _thread_names;
        std::unordered_set<uint64_t> _stack_seen;                       // a thread's name and a node: one edge each
        std::vector<uint32_t> _offset_names;                            // "+8" by the word, 0 when not made yet
        const void* _last_from = nullptr;
        uint32_t _last_index = 0;
    };
}
