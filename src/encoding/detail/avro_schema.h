//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): an Avro schema as a graph of
// nodes (a named type is one node, reached from wherever it is named, so a
// recursive type is a cycle), and the codecs over it. Every walk of a datum
// goes by an explicit stack: the data, not the program, chooses the depth
// of a recursive type (DESIGN 545/549). The graph lies in managed memory,
// as the schema's state that holds it: a schema let go of keeps nothing the
// collector's trigger does not count (DESIGN 919).
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/avro.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/json.h>
#include <src/encoding/detail/plain_copies.h>   // TestCount

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::encoding::detail {
    // The held walks avro::encode made over a list's or a set's elements of
    // the library's (TypedEncoder::_held_items, package 1576) while a test
    // armed the count (TestCount: silent in a program): the decision's
    // tests read it (a white-box program on the static library,
    // plain_copies_decision.cpp)
    extern constinit TestCount avro_held_walks;

    enum class AvroType : uint8_t {
        null,
        boolean,
        int_,
        long_,
        float_,
        double_,
        bytes,
        string,
        record,
        enum_,
        array,
        map,
        union_,
        fixed
    };

    enum class AvroLogical : uint8_t {
        none,
        decimal,
        uuid,
        date,
        time_millis,
        time_micros,
        timestamp_millis,
        timestamp_micros,
        timestamp_nanos,
        local_timestamp_millis,
        local_timestamp_micros,
        local_timestamp_nanos,
        duration
    };

    struct AvroField {
        string name;
        vector<string> aliases;
        // The default in the binary encoding (a union's value of the first
        // branch its kind matches), encoded once when the schema is parsed:
        // bytes, kept as a string of them
        string default_bin;
        uint32_t type = 0;
        uint32_t default_fault = 0;   // 0: default_bin holds the default; else 1 + its index in AvroSchemaData::faults (it does not encode)
        bool has_default = false;
    };

    // Why a field's default does not encode: where inside it ("/" itself) and why
    struct AvroFault {
        string path;
        string why;
    };

    // A record field's alias in AvroNode::alias_order
    struct AvroAlias {
        uint32_t field = 0;
        uint32_t alias = 0;
    };

    // The most entries searched by a scan; past them by the sorted index
    inline constexpr size_t AvroScan = 16;

    inline constexpr size_t AvroTypes = 14;

    // A union of more than AvroScan branches: its branches' indexes in two
    // orders, and each type's first branch, so that a value finds its
    // branch by a binary search or at once, not by a scan of the branches
    struct AvroUnionIndex {
        uint32_t first[AvroTypes];   // each AvroType's first branch (UINT32_MAX: none)
        uint32_t first_decimal_fixed = UINT32_MAX;   // the first fixed with the logical type decimal
        vector<uint32_t> by_name;    // by the JSON encoding's name (avro_branch_key)
        vector<uint32_t> by_match;   // by (type, unqualified name, a fixed's size, index): resolution's match
    };

    struct AvroNode {
        AvroType type = AvroType::null;
        AvroLogical logical = AvroLogical::none;
        uint32_t size = 0;          // fixed: its bytes
        int32_t precision = 0;      // decimal
        int32_t scale = 0;
        uint64_t min_size = 0;      // the fewest bytes a datum of it takes (0: null, an empty record...)
        // The values a datum of it walks whatever it holds: a record 1 and its
        // fields' walks, any other type 1 (a union's branch, an array's items
        // are charged where they are chosen); UINT64_MAX (saturated) for a
        // record that holds itself through records alone (no finite datum)
        uint64_t walk = 1;
        string name;           // a named type's full name
        vector<string> aliases;        // full names
        vector<uint32_t> children;     // array: [items]; map: [values]; union: the branches
        vector<AvroField> fields;      // record
        vector<string> symbols;        // enum
        string enum_default;           // enum: its default symbol
        bool has_enum_default = false;
        // Past AvroScan entries (else empty, a scan): enum: its symbols'
        // indexes sorted by symbol; record: its fields' sorted by name
        vector<uint32_t> order;
        // record, past AvroScan aliases in all: its fields' aliases sorted by the alias, then the field
        vector<AvroAlias> alias_order;
        tracked_ptr<const AvroUnionIndex> branches;   // a union past AvroScan branches (made once, never changed)
    };

    // The name of a branch in the JSON encoding: a named type's full name,
    // a primitive's name, "array", "map"
    inline std::string_view avro_branch_key(const AvroNode& n) noexcept {
        if (!n.name.empty()) {
            return n.name;
        }
        switch (n.type) {
            case AvroType::null: return "null";
            case AvroType::boolean: return "boolean";
            case AvroType::int_: return "int";
            case AvroType::long_: return "long";
            case AvroType::float_: return "float";
            case AvroType::double_: return "double";
            case AvroType::bytes: return "bytes";
            case AvroType::string: return "string";
            case AvroType::array: return "array";
            case AvroType::map: return "map";
            default: return "union";
        }
    }

    inline std::string_view avro_unqualified(std::string_view name) noexcept {
        size_t dot = name.rfind('.');
        return dot == std::string_view::npos ? name : name.substr(dot + 1);
    }

    // The index of the enum's symbol s, or -1
    inline int64_t avro_symbol(const AvroNode& n, std::string_view s) noexcept {
        if (n.order.empty()) {
            for (size_t i = 0; i < n.symbols.size(); ++i) {
                if (n.symbols[i] == s) {
                    return int64_t(i);
                }
            }
            return -1;
        }
        auto it = std::lower_bound(n.order.begin(), n.order.end(), s, [&](uint32_t i, std::string_view k) { return std::string_view(n.symbols[i]) < k; });
        return it != n.order.end() && n.symbols[*it] == s ? int64_t(*it) : -1;
    }

    // The index of the record's field named s, or -1
    inline int64_t avro_field(const AvroNode& n, std::string_view s) noexcept {
        if (n.order.empty()) {
            for (size_t i = 0; i < n.fields.size(); ++i) {
                if (n.fields[i].name == s) {
                    return int64_t(i);
                }
            }
            return -1;
        }
        auto it = std::lower_bound(n.order.begin(), n.order.end(), s, [&](uint32_t i, std::string_view k) { return std::string_view(n.fields[i].name) < k; });
        return it != n.order.end() && n.fields[*it].name == s ? int64_t(*it) : -1;
    }

    // The first of the record's fields with the alias s, or -1
    inline int64_t avro_field_alias(const AvroNode& n, std::string_view s) noexcept {
        if (n.alias_order.empty()) {
            for (size_t i = 0; i < n.fields.size(); ++i) {
                for (const auto& a : n.fields[i].aliases) {
                    if (a == s) {
                        return int64_t(i);
                    }
                }
            }
            return -1;
        }
        auto text = [&](const AvroAlias& a) { return std::string_view(n.fields[a.field].aliases[a.alias]); };
        auto it = std::lower_bound(n.alias_order.begin(), n.alias_order.end(), s, [&](const AvroAlias& a, std::string_view k) { return text(a) < k; });
        return it != n.alias_order.end() && text(*it) == s ? int64_t(it->field) : -1;
    }

    struct AvroSchemaData {
        vector<AvroNode> nodes;   // the compiled nodes
        uint32_t root = 0;
        string text;        // the JSON as given
        string canonical;   // the canonical form
        uint64_t fingerprint = 0;
        vector<AvroFault> faults;   // the defaults that do not encode (AvroField::default_fault)
        // The part of the root's walk a datum (a container: its first record)
        // walks free of its bytes: the walk, at most 1024 and 16 a byte of the
        // text (a tree of types walks fewer values than its text has bytes; a
        // named type used twice a level doubles the walk a level, 2^k from k
        // levels of text, and is charged past this to the data's bytes)
        uint64_t free_walk = 0;
        // Every named type's alias (field: the node, alias: its index), by
        // the alias's unqualified name, then the node: the types a writer's
        // name is read as through an alias (schema resolution)
        vector<AvroAlias> aliases;

        static const AvroSchemaData& of(const avro_schema& s) noexcept {
            return *s._s;
        }

        static avro_schema make(tracked_ptr<const AvroSchemaData> d) noexcept {
            avro_schema s;
            s._s = std::move(d);
            return s;
        }
    };

    // The schema of a JSON text: its graph, canonical form and fingerprint
    expected<avro_schema, error> avro_parse(const string& text);

    // A field's default as it was given, while the schema is parsed
    struct AvroDefault {
        uint32_t node = 0;
        uint32_t field = 0;
    };

    // Every field's default encoded once (AvroField::default_bin or
    // default_fault), values[i] the JSON of defaults[i]; false when they
    // would encode past 16 bytes a byte of the schema's text and 4096 (a
    // default made of other fields' defaults doubling at every level)
    bool avro_encode_defaults(AvroSchemaData& d, const std::vector<AvroDefault>& defaults, const vector<json>& values);

    // CRC-64-AVRO (the spec's Rabin fingerprint) of bytes
    uint64_t avro_crc64(std::string_view bytes) noexcept;

    // The JSON encoding's name of a branch: a primitive's name, a named type's full name, "array", "map"
    std::string avro_branch_name(const AvroSchemaData& s, uint32_t node);
}
