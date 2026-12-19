//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/encoding/json_schema.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/aliases.h>
#include <sgcl/core/map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/json.h>
#include <sgcl/encoding/json_schema.h>
#include <sgcl/txt/regex.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::encoding {
    namespace detail {
        struct JsonSchemaData {
            json root;
            string base;
            json_schema::options o;
            bool annotations = false;            // an unevaluated* keyword somewhere: annotations tracked
            uint64_t units = 0;                  // the documents' units (value_units): the schema's share of a validation's work budget
            // The tables by places of the list of URIs (uris), each URI's
            // characters kept once: a table keyed by a URI's text made a
            // key of the base's length an anchor (DESIGN 955)
            map<uint32_t, SchemaPlace> resources;   // a resource's URI: its root
            // $anchor and $dynamicAnchor: a base's names, each its place and
            // whether a $dynamicAnchor named it
            struct Anchor {
                SchemaPlace place;
                bool dynamic = false;
            };
            map<uint32_t, map<string, Anchor>> anchors;
            // each resource's $dynamicAnchor names (a resource's URI: its
            // names' ids), for the validator's index of the dynamic scope; a
            // name's id, one a distinct name (the index's place of it); whether
            // the schema has a $dynamicRef at all. The indexes are managed, as
            // the state is: a schema let go of keeps nothing the collector's
            // trigger does not count (DESIGN 919)
            map<uint32_t, vector<uint32_t>> dynamic_names;
            map<string, uint32_t> dynamic_name_ids;
            bool dynamic_refs = false;
            map<string, txt::regex> regexes;     // every pattern and patternProperties key
            // An enum of more than EnumInline values, by its value's slot in
            // values: each value's keyed hash (json::hash, equal values equal
            // hashes) and its place in the enum, sorted: a value is looked
            // up by its hash's range and compared with those alone, O(log m)
            // and not m comparisons an entry (DESIGN 955)
            static constexpr size_t EnumInline = 16;
            struct EnumKey {
                size_t hash;
                size_t at;
            };
            map<size_t, vector<EnumKey>> enum_index;
            // each patternProperties' regexes by its value's slot in values,
            // in the order of its members (nullopt: a key txt::regex refuses,
            // which fails the compile): a node's patterns are one lookup an
            // entry, not one lookup of each key (DESIGN 955)
            map<size_t, vector<optional<txt::regex>>> pattern_props;
            vector<string> uris;   // the distinct bases and resources the compile met (each $id's, each document's), shared by its places
            map<string, uint32_t> uri_ids;   // a URI's place in uris: one place a text
            vector<SchemaPlace> ref_places;   // the target of each $ref and $dynamicRef the compile met (SchemaNode::ref)
            // a $dynamicRef's static target (ref_places[place]) and the name
            // of the $dynamicAnchor it names (empty: none, the static target
            // is the target; SchemaNode::dynamic_ref)
            struct DynamicTarget {
                size_t place;
                string name;
            };
            vector<DynamicTarget> dynamic_targets;
            // every schema object's keywords, by its members' address (the
            // tree is root's: an address, never the reference that keeps it)
            map<const void*, uint32_t> node_index;
            vector<SchemaNode> nodes;   // nodes[0]: an object of no keywords, every such object's
            vector<json> values;        // values[0] null (an absent keyword's), then the nodes' keywords' values, each node's in a run (SchemaNode::slot)
        };
    }
}
