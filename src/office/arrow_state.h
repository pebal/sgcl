//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the states of the types of
// sgcl/office/arrow.h (DESIGN 571 point 2) and the IPC's shapes: a batch's
// columns as nodes in the order of the schema's fields (depth first), each
// with its buffers viewed where they lie
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/office/arrow.h>
#include <sgcl/io/mapping.h>
#include <sgcl/office/error.h>
#include <src/encoding/detail/flatbuffers.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::office::detail {
    using encoding::detail::FbBuffer;
    using encoding::detail::FbBuilder;
    using encoding::detail::FbTable;
    using encoding::detail::FbVector;

    struct ArrowBuf {
        const uint8_t* p = nullptr;
        uint64_t n = 0;
    };

    // One array of a batch: a column or a child of one
    struct ArrowNode {
        const arrow_field* field = nullptr;
        uint64_t length = 0;
        uint64_t nulls = 0;
        ArrowBuf validity;
        ArrowBuf b1;                        // data, offsets, type ids, views
        ArrowBuf b2;                        // a binary's data, a dense union's offsets, a list view's sizes
        vector<ArrowBuf> variadic;          // a view type's data buffers
        vector<uint32_t> children;          // nodes
        int32_t dictionary = -1;            // a dictionary-encoded column's dictionary (BatchData::dictionaries)
        int32_t branches = -1;              // a union's ids to its branches (SchemaData::unions), -1 for none
    };

    // A union field's type ids to its branches, made once a schema for a
    // union of more than UnionScanBranches branches, so that a row's id finds
    // its branch at once (package 1313, the peer stores' K1: a scan of all the
    // ids a row was rows x branches, both the file's choice). An
    // id of a row is an int8 (Schema.fbs); the schema's ids are int32s. The
    // branch of an id is the last place j of the ids naming it, j below
    // `limit`, the lesser of the ids' and the children's counts: an id outside
    // int8 names nothing a row can hold, ids past the children name none, and
    // no ids at all are 0, 1, ... up to the children's count
    struct ArrowUnionMap {
        const arrow_field* field = nullptr;   // the union field (SchemaData's own: fields or dictionary_values)
        uint32_t from = 0;                    // its (id, branch) pairs in SchemaData::union_ids, by id
        uint8_t limit = 0;                    // the branches an id may name (127 at most, children_ok)
        uint8_t count = 0;                    // its pairs
        bool identity = false;                // the ids 0, 1, ... limit - 1: an id is its branch, no pairs
    };

    // An id of a union whose ids are not 0, 1, ... and the branch it names
    struct ArrowUnionId {
        int8_t id;
        uint8_t branch;
    };

    // The branches of the 256 int8 ids, a row's id at [uint8_t(id) ^ 0x80]
    // (-128 first); -1 where an id names no branch (a branch is below 127,
    // children_ok): 256 bytes, made by a column check of a union whose ids
    // are not 0, 1, ... only over more rows than UnionTableRows
    struct ArrowUnionTable {
        int8_t branch[256];
    };

    // The rows past which a column check makes a union's table rather than
    // a binary search of its pairs a row (package 1313, fix round 1: 256
    // bytes filled for a union of 4 rows cost more than its searches)
    inline constexpr uint64_t UnionTableRows = 16;

    // The branches a union's id may name: the lesser of its ids' and its
    // children's counts, its children's with no ids
    inline uint32_t arrow_union_limit(const arrow_field& f) noexcept {
        const size_t ids = f.type_ids.size(), children = f.children.size();
        return uint32_t(ids == 0 || children < ids ? children : ids);
    }

    // The branches up to which a union has no map and a row's id is found by
    // a scan of its ids, 8 compares a row at most, linear in the rows as the
    // map's lookups are (package 1313, fix round 1: a map made, kept and
    // looked up for each of thousands of unions of 2 branches cost 5 % of
    // reading their file, more than such a scan)
    inline constexpr uint32_t UnionScanBranches = 8;

    // The branch of a row's id in a union of UnionScanBranches at most: the
    // last of the first `limit` ids naming it, the id itself with no ids
    inline int64_t arrow_union_scan(const arrow_field& f, uint32_t limit, int8_t id) noexcept {
        if (f.type_ids.empty()) {
            return uint8_t(id) < limit ? int64_t(id) : -1;
        }
        const int32_t* given = f.type_ids.data();
        int64_t k = -1;
        for (uint32_t j = 0; j < limit; ++j) {
            k = given[j] == id ? int64_t(j) : k;
        }
        return k;
    }

    struct SchemaData {
        vector<arrow_field> fields;
        sorted_map<string, string> metadata;
        // the schema's indexes in managed memory, as the state (DESIGN 886)
        vector<const arrow_field*> dictionary_fields;        // the dictionary-encoded fields in pre-order (fields above holds them)
        vector<int64_t> dictionary_ids;                      // their ids
        vector<arrow_field> dictionary_values;                // a field of each one's values (not dictionary-encoded)
        vector<std::pair<int64_t, uint32_t>> id_index;       // (id, place in dictionary_fields), by id: a binary search
        vector<std::pair<const arrow_field*, uint32_t>> field_index;   // (field, place), by address: a binary search
        vector<ArrowUnionMap> unions;                        // every union field's of more than UnionScanBranches branches,
                                                             // fields and dictionary_values, by address
        vector<ArrowUnionId> union_ids;                      // (id, branch) of the unions whose ids are not 0, 1, ...: each
                                                             // distinct int8 id of the first min(ids, children), 127 at most a
                                                             // union, by id, 2 bytes each (4 of the file's)

        // A dictionary's place by its id (a message's), or -1
        int64_t place_of_id(int64_t id) const noexcept;

        // A dictionary-encoded field's place, or -1
        int32_t place_of_field(const arrow_field* f) const noexcept;

        // A union field's place in unions, or -1: `hint` when it holds the
        // field (a batch's walk meets the unions in the order union_maps
        // made them, mostly their order by address), else a binary search
        int32_t place_of_union(const arrow_field* f, int32_t hint) const noexcept;

        // The union's map at a place, or null for a place of none
        const ArrowUnionMap* union_at(int32_t place) const noexcept;

        // The branch a row's id names in a union, or -1: O(1) for ids 0, 1,
        // ..., a binary search of its pairs (127 at most) otherwise
        int64_t branch_of(const ArrowUnionMap& m, int8_t id) const noexcept;
        int64_t branch_of(int32_t place, int8_t id) const noexcept;

        // The branches of every id of a union whose ids are not 0, 1, ...:
        // 256 bytes and the union's pairs
        void branch_table(const ArrowUnionMap& m, ArrowUnionTable& t) const noexcept;
    };

    struct BatchData;

    // The dictionaries a batch reads through, a place each (SchemaData::dictionary_fields):
    // one set shared by every batch read while no dictionary changed (a batch holds a word of it, not a copy)
    struct DictionarySet {
        vector<tracked_ptr<const BatchData>> items;
    };

    // The bytes a message read from a file holds, the base of to_json's bounds: what it takes in the file
    // (its metadata and body as stored) and what decompression added to it, at most 16 times what it
    // takes (RULES §5 "The group rules": a budget from the bytes present; review D1: a column of zeros
    // the value never reads, 30 MiB decompressed of a 2258-byte file, raised the bounds of every
    // column's values: 300 MiB of text made). An uncompressed message holds what it takes
    constexpr uint64_t ArrowHeldGrowth = 16;

    constexpr uint64_t arrow_held(uint64_t stored, uint64_t grown) noexcept {
        if (stored > UINT64_MAX / (ArrowHeldGrowth + 1)) {
            return UINT64_MAX;
        }
        return stored + (grown < ArrowHeldGrowth * stored ? grown : ArrowHeldGrowth * stored);
    }

    struct BatchData {
        tracked_ptr<const SchemaData> schema;
        tracked_ptr<const void> owner;                       // what keeps the body's bytes alive (a mapping, a buffer)
        optional<io::mapping> mapping;
        vector<vector<byte>> owned;                          // buffers read, decompressed or made here: managed, so the collector
                                                             // weighs them; their bytes stay put
        vector<ArrowNode> nodes;                             // managed, as the batch (DESIGN 886)
        vector<uint32_t> roots;                              // a node a column
        uint64_t rows = 0;
        uint64_t held_bytes = 0;                             // the bytes the batch holds, to_json's bounds' base (arrow_held)
        tracked_ptr<const DictionarySet> dictionaries;       // a dictionary a batch of one column (none: no dictionary-encoded column)
        // A column's values checked once, when it is first taken (record_batch::column, a typed read):
        // 0 not yet, 1 checked; the layout's sizes are checked when the batch is read
        std::unique_ptr<std::atomic<uint8_t>[]> checked;   // plain: one byte a column, beside the column's node (managed, above 100 B) (DESIGN 886)
        bool full_offsets = true;                            // arrow_read_options::validate_offsets: every offset, or the first and last

        // The dictionary at a place, or nullptr
        const BatchData* dictionary(int32_t k) const noexcept {
            return dictionaries && k >= 0 && size_t(k) < dictionaries->items.size() ? dictionaries->items[size_t(k)].get() : nullptr;
        }

        const tracked_ptr<const BatchData>& dictionary_ptr(int32_t k) const noexcept {
            return dictionaries->items[size_t(k)];
        }
    };

    // A column's values checked (its nodes' offsets, indices, type ids, runs,
    // views), once: a failure is the column's (corrupt), every time it is taken
    optional<error> arrow_check_column(const BatchData& d, size_t column);

    // The same for every column (a dictionary batch, checked when it is read)
    optional<error> arrow_check_all(const BatchData& d);

    // A string or binary node's offsets never decreasing (arrow_column::texts
    // over a batch read without validate_offsets)
    bool arrow_offsets_ordered(const ArrowNode& n) noexcept;

    // A buffer kept by a batch: its bytes moved in, or copied
    inline ArrowBuf arrow_keep(BatchData& d, vector<byte>&& v) {
        d.owned.push_back(std::move(v));
        const vector<byte>& b = d.owned.back();
        return ArrowBuf{reinterpret_cast<const uint8_t*>(b.data()), b.size()};
    }

    inline ArrowBuf arrow_keep(BatchData& d, const uint8_t* p, size_t n) {
        return arrow_keep(d, vector<byte>(reinterpret_cast<const byte*>(p), reinterpret_cast<const byte*>(p) + n));
    }

    struct ArrowAccessData {
        tracked_ptr<const BatchData> batch;
        uint32_t node = 0;
    };

    // The width in bytes of a fixed-width type's value (0: none; booleans' bits are 1/8)
    uint32_t arrow_width(const arrow_field& f) noexcept;

    // ---- reading (arrow_read.cpp)

    // How many of a batch's buffers a node of the field takes (a view's data buffers besides);
    // a union's go to b1 and b2, the others' to validity, b1, b2
    uint32_t arrow_buffer_count(const arrow_field& f) noexcept;

    // A message's FlatBuffer read: its header's kind and table
    struct ArrowMessage {
        int16_t version = 0;
        uint8_t header = 0;     // 1 Schema, 2 DictionaryBatch, 3 RecordBatch
        FbTable table;
        int64_t body = 0;
        sorted_map<string, string> metadata;
    };

    // The schema of a Schema table (iterative over the fields' nesting)
    expected<void, error> arrow_schema(FbTable schema, uint32_t max_depth, SchemaData& out);

    // A RecordBatch table's nodes over a body: buffers viewed (or
    // decompressed into owned), checked against the fields' types; the
    // columns' fields given (the schema's, or a dictionary's one field)
    expected<void, error> arrow_load_batch(FbTable batch, const uint8_t* body, uint64_t body_size, const arrow_read_options& o, const SchemaData& schema,
                                           span<const arrow_field> columns, const tracked_ptr<const DictionarySet>& dictionaries, BatchData& out);

    // ---- writing (arrow_write.cpp)

    // The dictionary-encoded fields in pre-order: their ids are their places in it
    void arrow_dictionary_pre_order(const vector<arrow_field>& fields, std::vector<const arrow_field*>& out);

    // A schema's Schema table built
    FbBuilder::Ref arrow_put_schema(FbBuilder& b, const vector<arrow_field>& fields, const sorted_map<string, string>& metadata);

    error arrow_error(error::reason why, std::string_view where, std::string_view words);
}

namespace sgcl::inline v1::office {
    struct record_batch::State : detail::BatchData {
    };

    struct arrow_column::State : detail::ArrowAccessData {
    };
}

namespace sgcl::inline v1::office::detail {
    struct ArrowAccess {
        static tracked_ptr<BatchData> new_batch() {
            tracked_ptr<record_batch::State> s = make_tracked<record_batch::State>();
            return static_pointer_cast<BatchData>(s);
        }

        static record_batch batch(const tracked_ptr<BatchData>& s) noexcept {
            record_batch b;
            b._s = static_pointer_cast<record_batch::State>(s);
            return b;
        }

        static tracked_ptr<const BatchData> state(const record_batch& b) noexcept {
            return static_pointer_cast<const BatchData>(b._s);
        }

        static arrow_column column(const tracked_ptr<const BatchData>& batch, uint32_t node) {
            tracked_ptr<arrow_column::State> s = make_tracked<arrow_column::State>();
            s->batch = batch;
            s->node = node;
            arrow_column c;
            c._s = s;
            return c;
        }

        static const ArrowAccessData& state(const arrow_column& c) noexcept {
            return *c._s;
        }
    };
}
