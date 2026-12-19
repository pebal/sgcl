//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/encoding/cbor.h>   // included at the end of cbor.h, after what it builds on (a header of its own compiles too)

// Included by cbor.h after the class: cbor::encode and cbor::decode, a
// program's value as CBOR with its object graph whole.
//
// The form: a type with describe() a map, its fields keyed by their numbers
// (number()) or else by their names; a container an array, a map a map (an
// integer key as an integer), a pair or a tuple an array, an optional or a
// pointer null or the value, a string a text, a vector<byte> a byte string,
// an enum its integer, a variant [its alternative, the value] — the
// alternative by its oneof() number, its tagged() name, or its index. An
// object a tracked_ptr reaches more than once (shared, or in a cycle) is
// written once with tag 28 (shareable, from the value-sharing tags of the IANA
// registry) and every other time as tag 29 and its index among the shareable
// ones in the order they were written; one reached once is written as it is.
// So a graph comes back the graph it was: shared objects one object, cycles
// cycles.
//
// Read: a key the type has no field of skipped, a field that is not there
// left as the default (required(): missing_field), so a type may gain and
// lose fields between the writer and the reader; tags 28 and 29 around any
// value; other tags skipped to their content; definite lengths only (what
// encode writes); every length weighed against the bytes left before a
// container is filled, the nesting bounded by options::max_depth.
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/detail/graph.h>
#include <sgcl/encoding/detail/held_store.h>
#include <sgcl/encoding/detail/kept_way.h>
#include <sgcl/encoding/detail/text_block.h>
#include <sgcl/encoding/error.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::encoding {
    namespace detail {
        SGCL_INLINE_HOT void cg_head(TextBlock& out, uint8_t major, uint64_t n) {
            const uint8_t m = uint8_t(major << 5);
            if (n < 24) {
                out += char(m | uint8_t(n));
            } else if (n <= 0xFF) {
                out += char(m | 24);
                out += char(n);
            } else if (n <= 0xFFFF) {
                out += char(m | 25);
                out += char(n >> 8);
                out += char(n);
            } else if (n <= 0xFFFFFFFFu) {
                out += char(m | 26);
                for (int s = 24; s >= 0; s -= 8) {
                    out += char(n >> s);
                }
            } else {
                out += char(m | 27);
                for (int s = 56; s >= 0; s -= 8) {
                    out += char(n >> s);
                }
            }
        }

        SGCL_INLINE_HOT void cg_int(TextBlock& out, int64_t v) {
            if (v >= 0) {
                cg_head(out, 0, uint64_t(v));
            } else {
                cg_head(out, 1, uint64_t(-(v + 1)));
            }
        }

        // A double in the preferred serialization: the shortest of half,
        // single and double that holds it exactly (NaN the half 7e00)
        SGCL_API void cg_double(TextBlock& out, double d);

        class CborGraphWriter {
        public:
            explicit CborGraphWriter(TextBlock& out) noexcept
            : _out(out) {
            }

            // The levels written by calls, the code a shallow value has
            // always run; below them a value goes by frames (_by_frames)
            static constexpr uint32_t CallLevels = 32;

            optional<error> failure;

            // The views of the call and of the entries the writer is in
            ViewSet views;

            // The call's view, for the writer and its count of shared objects
            SGCL_API void use(CallView view) noexcept;

            SGCL_API bool write(const void* p, const ValueOps* ops);

        private:
            SGCL_API SGCL_NOINLINE bool _fail(const char* words);

            // A level goes through _value and _record (and _record_of):
            // their frames hold only what the level below needs, a kind's
            // own work out of line; an optional or a pointer a loop (a level
            // of the depth each, as the count has them), not a call. From
            // CallLevels down a value goes to _by_frames, but inside a set's,
            // a map's or a getter's value written by calls (_within), where
            // a level asks for the stack left
            SGCL_API bool _value(const void* p, const ValueOps* ops, const MapperTable* list, const MapperEntry* f, uint32_t depth);

            // A value from CallLevels down: the calls' walk a level a frame
            // (its records' entries, its vectors', deques', fixed arrays' and
            // tuples' elements by their index), what the calls write in the
            // same order; a set's, a map's, a list's elements, and a getter's
            // value that cannot be copied, inside their own calls
            SGCL_API SGCL_NOINLINE bool _by_frames(const void* p, const ValueOps* ops, const MapperTable* list, const MapperEntry* f, uint32_t depth);

            // A record's map head: the count of the entries written (an
            // entry omitted when empty, through its getter, passed over);
            // true when a getter ran
            SGCL_API bool _record_head(const MapperTable& fields, const void* p, const KeptWay::Place& here);

            // A variant's head and its alternative's key; the alternative's
            // value and operations in v and a (false: valueless)
            SGCL_API bool _variant_head(const void* p, const ValueOps* ops, const MapperTable* list, const MapperEntry* f, const void*& v, const ValueOps*& a);

            // A shared object: a reference when it was written before
            // (true), else its tag of a shareable value written, numbered
            SGCL_API SGCL_NOINLINE bool _shared_head(const void* object, const ValueOps* type);

            SGCL_API SGCL_NOINLINE bool _scalar(const void* p, const ValueOps* ops);

            // A value of a kind that holds no pointer (a number, a text),
            // under no view, within the depth: what _value hands to
            // _scalar, handed there at once by a record or a sequence
            SGCL_INLINE_HOT bool _leaf(const ValueOps* ops, uint32_t depth) const noexcept {
                return graph_leaf(ops) && views.empty() && depth <= GraphCount::MaxDepth;
            }

            SGCL_API SGCL_NOINLINE bool _sequence(const void* p, const ValueOps* ops, const MapperTable* list, const MapperEntry* f, uint32_t depth);

            // A list's, a set's of std's (std_node_container) whose
            // elements' writing runs the program's code: from copies of its
            // elements made first (DESIGN 1564); 1 written, 0 failed, -1 an
            // element the copy cannot take, nothing written
            SGCL_API SGCL_NOINLINE int _copied(const void* p, const ValueOps* ops, const MapperTable* list, const MapperEntry* f, uint32_t depth);

            // A vector's, a deque's or a fixed array's elements by their
            // index, the container found again through the way after each
            // whose writing may run the program's code; standard: a std
            // vector's or deque's, its elements found again outside any
            // noexcept function (the closed list's second class)
            SGCL_API SGCL_NOINLINE bool _indexed(const void* p, const ValueOps* ops, size_t told, const MapperTable* list, const MapperEntry* f, uint32_t depth, bool standard);

            // A list's or a set's of the library's node containers
            // (elements_held) whose elements' writing may run the program's
            // code: each element's node held, one the code erased passed
            // over, one it erased while open a std::logic_error (DESIGN 1514,
            // package 1576); the array's head at head, written with the
            // count told, made the count of the elements written
            SGCL_API SGCL_NOINLINE bool _held_elements(const void* p, const ValueOps* ops, size_t head, size_t told, const MapperTable* list, const MapperEntry* f,
                                                       uint32_t depth);

            // The array's head at head, written with the count told, made
            // written; the bytes after it and the staged marks among them
            // moved where its length changes
            SGCL_API SGCL_NOINLINE void _recount(size_t head, size_t told, size_t written);

            // Whether writing the elements of such a container may run the
            // program's code: false for numbers, strings, enums and records
            // of them alone in place (plain_record), with no view of the call
            // over their types, decided once from the first element's table
            SGCL_API SGCL_NOINLINE bool _elements_run_code(const void* p, const ValueOps* ops, uint32_t depth);

            SGCL_API SGCL_NOINLINE bool _map(const void* p, const ValueOps* ops, const MapperTable* list, const MapperEntry* f, uint32_t depth);

            // A hashed map in the order of its keys' texts: each entry
            // written where it lies in the map's own order (by its held
            // nodes where the entries run the program's code, _held_staged;
            // else inside the map's own iteration), then the entries' bytes
            // moved into that order (_map_order; a sorted or ordered map
            // walked held keeps its order, keep_order), the
            // head the count of the entries written. A shared object with no
            // number yet met inside the entries (_staged) is not written there
            // but marked and held, and written where its mark falls once the
            // outermost staged map's entries are in order (_place): the
            // shareable objects are numbered in the order the bytes hold
            // them, as the base wrote them. The entries, keys and marks of
            // the maps open, and the maps open themselves, lie in one scratch
            // of the writing's (Staging, lent by the thread to the outermost
            // map: _sorted_map_lent), each map's above those of the map
            // around it, so that a level of maps keeps little more of the
            // stack than an unsorted map's (_staged_entry, an entry, holds
            // the rest)
            // keep_order: a map of the library's node containers that is not
            // hashed, whose entries run the program's code, staged in the
            // same way and written in its own order, its head the entries
            // written (DESIGN 1558); by_keys: a map of std's _map found
            // written from copies of its entries (written_by_keys, package
            // 1576), not decided again (DESIGN 1567)
            SGCL_API SGCL_NOINLINE bool _sorted_map(const void* p, const ValueOps* ops, const MapperTable* list, const MapperEntry* f, uint32_t depth, bool keep_order = false, bool by_keys = false);

            SGCL_API SGCL_NOINLINE bool _sorted_map_lent(const void* p, const ValueOps* ops, const MapperTable* list, const MapperEntry* f, uint32_t depth, bool keep_order, bool by_keys);

            struct StagedMap;
            struct StagedMark;

            SGCL_API SGCL_NOINLINE bool _staged_entry(std::string_view key, const void* v);

            // A map of the library's node containers whose entries run the
            // program's code (a value's, a key's to_text): every entry's
            // node held, an entry the code erased meanwhile passed over, one
            // it added not given, each staged by _staged_write (DESIGN 1558)
            // A map of std's whose values' writing runs the program's code,
            // staged from copies of its entries made first (PlainEntries,
            // package 1576), out of line so that the copies lie in no frame
            // a level of maps keeps; -1: a value the copy cannot take,
            // nothing staged (the map's own iteration then); else whether
            // every entry was staged
            SGCL_API SGCL_NOINLINE int _sorted_copied(const void* p, const ValueOps* ops);

            SGCL_API SGCL_NOINLINE bool _held_staged(const void* p, const ValueOps* ops);

            // A held entry staged and written: node, where its value runs
            // the program's code, its way's link (KeptWay::HeldEntry from
            // the map at container); the map's own iteration's entries are
            // _staged_entry's, which stages them inline
            SGCL_API SGCL_NOINLINE bool _staged_write(std::string_view key, const void* v, const void* container, const void* node);

            // The innermost map open closed: its entries put in order (ok),
            // taken off the scratch
            SGCL_API SGCL_NOINLINE bool _map_close(bool ok);

            SGCL_API SGCL_NOINLINE bool _map_order(const StagedMap& m);

            SGCL_API SGCL_NOINLINE bool _place(const StagedMark& m);

            // A shared object met while a hashed map's entries are staged,
            // with no number yet: marked (true), written once the entries
            // are in order; false: it has its number
            SGCL_API bool _marked(const void* pointer, const ValueOps* ops, const void* object, const MapperTable* list, const MapperEntry* f, uint32_t depth);

            SGCL_API SGCL_NOINLINE bool _tuple(const void* p, const ValueOps* ops, const MapperTable* list, const MapperEntry* f, uint32_t depth);

            SGCL_API SGCL_NOINLINE bool _variant(const void* p, const ValueOps* ops, const MapperTable* list, const MapperEntry* f, uint32_t depth);

            // A record's entries: its table (the view in force, or the
            // type's: a type described object by object in the list of its
            // depth, on the heap), or its value form
            SGCL_API bool _record(const void* p, const ValueOps* ops, uint32_t depth);

            SGCL_API bool _record_of(const MapperTable& t, const void* p, uint32_t depth);

            // A scalar through a view: the map of the representation
            // written_representation decides alone, or with none the scalar
            // as its kind writes it under the entry list/entry (DESIGN 1538,
            // 1528)
            SGCL_API bool _representation_of(const MapperTable& t, const void* p, const ValueOps* ops, const MapperTable* list, const MapperEntry* entry, uint32_t depth);

            // A record of a type described object by object: its place
            // found again after its describe()
            SGCL_API SGCL_NOINLINE bool _record_by_object(const void* p, const ValueOps* ops, uint32_t depth);

            // The link to an optional's value, or the anchor of an object
            // a pointer leads to, out of _value()'s frame
            SGCL_API SGCL_NOINLINE void _pass_way(const void* p, const void* v, const ValueOps* ops);


            // An entry through its getter or its view
            SGCL_API SGCL_NOINLINE bool _entry(const MapperTable& t, const MapperEntry& f, const void* p, uint32_t depth);

            // The value of a view's unnamed entry, written as it is
            SGCL_API SGCL_NOINLINE bool _value_form(const void* p, const ValueOps* ops, const MapperTable& t, uint32_t depth);
            // a container its own iteration writes, found again after an
            // element's code: true where it stays, false with its new place
            // where it moved, a std::logic_error where it is gone
            SGCL_API bool _container_stays(const void*& container, const KeptWay::Place& place);
            // a container found again after a count not the library's (a
            // program's size(), std's over an allocator's pointer), which may
            // move it: where it lies now
            SGCL_API SGCL_NOINLINE const void* _counted_again(const void* p);

            TextBlock& _out;
            GraphCount _count;
            GraphPairTable _index;   // the shared objects written, each by its address and type, with their numbers
            FieldFrames _frames;
            uint32_t _calls = CallLevels;   // CallLevels, or 0 under the tests' hook (write())
            bool _within = false;           // inside a value written by calls below CallLevels
            struct Staging;
            Staging* _staging = nullptr;    // the hashed maps' scratch, lent while one is open
            uint32_t _staged = 0;           // the hashed maps whose iteration is open: a shared object met is marked
            vector<tracked_ptr<const void>> _held;   // the marked objects, until the outermost staged map writes them
            KeptWay _way;                   // the way to the places of the levels open, found again after the program's code
            HeldStore _held_store;          // the entries of the held maps open (walk_held, DESIGN 1558)
        };

        class CborGraphReader {
        public:
            CborGraphReader(const uint8_t* begin, const uint8_t* end, const cbor::options& o) noexcept
            : _p(begin), _begin(begin), _end(end), _o(o) {
            }

            // The levels read by calls; below them a value goes by frames
            static constexpr uint32_t CallLevels = 32;

            optional<error> failure;

            // A step of the path to the value read: an index, a field's
            // name (a literal), a map's key; added only as a failure goes
            // back up through the levels (innermost first), made text
            // only for the error
            struct PathPart {
                uint64_t index = 0;
                std::string_view name;
                std::string key;
                uint8_t kind = 0;   // 0 index, 1 name, 2 key
            };
            std::vector<PathPart> path;

            // The views of the call and of the entries the reader is in
            ViewSet views;

            SGCL_API bool read(void* p, const ValueOps* ops);

            SGCL_API std::string path_text() const;

        private:
            struct Head {
                uint8_t major;
                uint8_t info;
                uint64_t n;
                const uint8_t* at;
            };

            SGCL_API bool _fail(errc code, const uint8_t* at, std::string words);

            // A head: one of a value below 24 (most of them) here, a
            // longer one or an error out of line
            SGCL_INLINE_HOT bool _head(Head& h) {
                h.at = _p;
                if (_p < _end && (*_p & 31) < 24) [[likely]] {
                    const uint8_t b = *_p++;
                    h.major = b >> 5;
                    h.info = b & 31;
                    h.n = h.info;
                    return true;
                }
                return _head_long(h);
            }

            SGCL_API SGCL_NOINLINE bool _head_long(Head& h);

            // A whole item stepped over, its nesting bounded
            SGCL_API bool _skip(uint32_t depth);

            bool _null_next() const noexcept {
                return _p < _end && *_p == 0xf6;
            }

            SGCL_API bool _integer(const Head& h, bool& negative, uint64_t& n);

            // A level goes through _value and _record (and _record_of):
            // their frames hold only what the level below needs, a kind's
            // own work out of line; an optional or a pointer a loop (a level
            // of the depth each), not a call
            SGCL_API bool _value(void* p, const ValueOps* ops, const MapperTable* list, const MapperEntry* f, uint32_t depth);

            // A value from CallLevels down: the calls' walk a level a frame,
            // reading the bytes in the order the calls read them and failing
            // where and as they fail (the same code, place, path and words)
            SGCL_API SGCL_NOINLINE bool _by_frames(void* p, const ValueOps* ops, const MapperTable* list, const MapperEntry* f, uint32_t depth);

            // The place of an array's or a map's head and its items whole
            // before the walk would stop (Counts)
            struct Count {
                const uint8_t* head;
                uint64_t done;
            };

            // One value's structure from q, read as _skip reads it and
            // failing nowhere: for each array or map of two items or more,
            // its head's place and the items of it whole before the end of
            // the input, a head or a length the reader refuses, or the
            // depth where the walk refuses (depth and the containers open
            // past max_depth). What the frames make of a container before
            // they read it is that many and one, so that a length the bytes
            // do not hold makes no more than the calls make
            SGCL_API SGCL_NOINLINE void _count(const uint8_t* q, uint32_t depth, std::vector<Count>& out) const;

            // The checks the calls make of a container's head before its
            // items, out of line, shared by the calls and the frames
            SGCL_API bool _array_head(const ValueOps* ops, const Head& h);

            SGCL_API bool _tuple_head(const ValueOps* ops, const Head& h);

            SGCL_API bool _map_head(const Head& h);

            SGCL_API bool _record_head(const Head& h);

            // A map's key, its text into key (an integer's digits)
            SGCL_API bool _key(std::string& key);

            // A variant's alternative read and made; its value and
            // operations in v and a
            SGCL_API bool _variant_head(void* p, const ValueOps* ops, const Head& h, const MapperTable* list, const MapperEntry* f, void*& v, const ValueOps*& a);

            SGCL_NOINLINE bool _too_deep() {
                return _fail(errc::depth_limit, _p, "nesting deeper than " + std::to_string(_o.max_depth));
            }

            // A value of a kind with no value of a described type inside it
            // but a tuple's: read out of line
            SGCL_API SGCL_NOINLINE bool _scalar(void* p, const ValueOps* ops, const Head& h, const MapperTable* list, const MapperEntry* f, uint32_t depth);

            // A value of a kind that holds no pointer (a number, a text),
            // under no view, within the depth, its item no tag: what
            // _value hands to _scalar, read there at once by a record or
            // an array (a tag, the end of the input or a deeper value go
            // through _value)
            SGCL_INLINE_HOT bool _leaf(const ValueOps* ops, uint32_t depth) const noexcept {
                return graph_leaf(ops) && views.empty() && depth <= _o.max_depth && _p < _end && (*_p >> 5) != 6;
            }

            SGCL_INLINE_HOT bool _leaf_value(void* p, const ValueOps* ops, const MapperTable* list, const MapperEntry* f, uint32_t depth) {
                Head h;
                return _head(h) && _scalar(p, ops, h, list, f, depth);
            }

            SGCL_API bool _shared(void* p, const ValueOps* ops, const MapperTable* list, const MapperEntry* f, uint32_t depth);

            SGCL_API bool _bytes(void* p, const ValueOps* ops, const Head& h);

            SGCL_API bool _array(void* p, const ValueOps* ops, const Head& h, const MapperTable* list, const MapperEntry* f, uint32_t depth);

            SGCL_API bool _map(void* p, const ValueOps* ops, const Head& h, const MapperTable* list, const MapperEntry* f, uint32_t depth);

            SGCL_API bool _record(void* p, const ValueOps* ops, const Head& h, uint32_t depth);

            SGCL_API bool _record_of(const MapperTable& fields, void* p, const Head& h, uint32_t depth);

            // An entry read through its setter or its view
            SGCL_API SGCL_NOINLINE bool _entry(const MapperTable& fields, const MapperEntry& f, void* p, uint32_t depth);

            // A value of a type whose view has a value form: from an item
            // that is no map of fields (or any item, for a form of json)
            SGCL_API SGCL_NOINLINE bool _value_form(void* p, const ValueOps* ops, const MapperTable& t, uint32_t depth);

            SGCL_API bool _variant(void* p, const ValueOps* ops, const Head& h, const MapperTable* list, const MapperEntry* f, uint32_t depth);

            // A value a view of named entries stands over, from a map: a
            // pair, a tuple, a container read as a record of the entries
            // (_viewed_entries), a scalar from one of its representations, a
            // map of exactly one key (DESIGN 1528)
            SGCL_API SGCL_NOINLINE bool _viewed_entries(void* p, const ValueOps* ops, const MapperTable& t, uint32_t depth);
            SGCL_API SGCL_NOINLINE bool _representation(void* p, const ValueOps* ops, const MapperTable& t, uint32_t depth);

            struct Share {
                tracked_ptr<const void> object;
                const ValueOps* type;
            };

            const uint8_t* _p;
            const uint8_t* _begin;
            const uint8_t* _end;
            const cbor::options& _o;
            vector<Share> _shares;
            FieldFrames _frames;
            uint32_t _calls = CallLevels;   // CallLevels, or 0 under the tests' hook (read())
            // inside a sequence the frames read by calls: a vector's, a
            // deque's or a list's of values by value, a list's of pointers,
            // read inside its own read_elements (each element made apart and
            // added whole); _value goes on by calls there, the stack left
            // asked a level from CallLevels down
            bool _within = false;

            // The way to the places of the levels open, found again where
            // the program's code ran (a setter, a value form, a from_text, a
            // from_json, a program's container, a key of the program's text,
            // a record described object by object); _ran counts those runs
            // (DESIGN 1528)
            KeptWay _way;
            uint32_t _ran = 0;

            // A level's place found again: what it lay in gone, a
            // std::logic_error; _stays, where core keeps the place, found
            // elsewhere as well
            SGCL_API SGCL_NOINLINE void* _found_again(const KeptWay::Place& here);
            SGCL_API SGCL_NOINLINE void _stays(const KeptWay::Place& here, const void* p);
        };
    }

    namespace detail {
        template<class T>
        expected<vector<byte>, cbor::error> cbor_encode(const T& value, CallView view) {
            TextBlock out;
            CborGraphWriter w(out);
            w.use(view);
            if (!w.write(std::addressof(value), value_ops<T>())) {
                return unexpected<cbor::error>(std::move(*w.failure));
            }
            vector<byte> bytes;
            VectorOverwrite::resize(bytes, out.size());
            copy_bytes(bytes.data(), out.data(), out.size());
            return bytes;
        }

        template<class T>
        expected<T, cbor::error> cbor_decode(span<const byte> data, const cbor::options& o, CallView view) {
            static_assert(std::is_default_constructible_v<T>, "cbor::decode<T>: T needs a default constructor");
            T value{};
            const uint8_t* p = reinterpret_cast<const uint8_t*>(data.data());
            CborGraphReader r(p, p + data.size(), o);
            r.views.use(view);
            if (!r.read(std::addressof(value), value_ops<T>())) {
                cbor::error e = *r.failure;
                e.set_path(string(r.path_text()));
                return unexpected<cbor::error>(std::move(e));
            }
            return value;
        }
    }

    template<class T>
    SGCL_INLINE_HOT expected<vector<byte>, cbor::error> cbor::encode(const T& value) {
        return detail::cbor_encode(value, {});
    }

    template<class V, class T>
    SGCL_INLINE_HOT expected<vector<byte>, cbor::error> cbor::encode(const V& value, const mapper_view<T>& view) {
        return detail::cbor_encode(value, detail::MapperAccess::call(view));
    }

    template<class T>
    expected<T, cbor::error> cbor::decode(span<const byte> data) {
        return decode<T>(data, options());
    }

    template<class T>
    SGCL_INLINE_HOT expected<T, cbor::error> cbor::decode(span<const byte> data, const options& o) {
        return detail::cbor_decode<T>(data, o, {});
    }

    template<class T>
    SGCL_INLINE_HOT expected<T, cbor::error> cbor::decode(span<const byte> data, const mapper<T>& m) {
        return detail::cbor_decode<T>(data, options(), detail::MapperAccess::call(m));
    }

    template<class T>
    SGCL_INLINE_HOT expected<T, cbor::error> cbor::decode(span<const byte> data, const mapper<T>& m, const options& o) {
        return detail::cbor_decode<T>(data, o, detail::MapperAccess::call(m));
    }

    template<class V, class T>
    requires (!std::is_same_v<V, T>)
    SGCL_INLINE_HOT expected<V, cbor::error> cbor::decode(span<const byte> data, const mapper<T>& m) {
        return detail::cbor_decode<V>(data, options(), detail::MapperAccess::call(m));
    }
}
