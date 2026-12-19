//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): a compiled XML Schema set,
// its components as data (names, indices into its tables; the State of
// xml_schema keeps the patterns, which are handles, in a vector of its own
// and these refer to them by index). Its lists and indexes are managed, as
// the set that holds them: a set let go of keeps nothing the collector's
// trigger does not count (DESIGN 919).
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>

namespace sgcl::inline v1::encoding::detail {
    constexpr uint64_t XsdUnbounded = UINT64_MAX;

    // A component's name: managed strings, as the set that holds it (a
    // namespace's URI is long: a std::string's would be plain past its
    // short form)
    struct XsdName {
        string ns;
        string local;

        friend bool operator==(const XsdName&, const XsdName&) = default;

        // "{ns}local", or "local" without a namespace
        std::string key() const {
            std::string_view n = ns.as_string_view(), l = local.as_string_view();
            std::string k;
            k.reserve(n.empty() ? l.size() : n.size() + l.size() + 2);
            if (!n.empty()) {
                k += '{';
                k += n;
                k += '}';
            }
            k += l;
            return k;
        }
    };

    // The primitive types of Part 2, 3.2 (and anySimpleType)
    enum class XsdPrim : uint8_t {
        any_simple,
        string,
        boolean,
        decimal,
        float_,
        double_,
        duration,
        date_time,
        time,
        date,
        g_year_month,
        g_year,
        g_month_day,
        g_day,
        g_month,
        hex_binary,
        base64_binary,
        any_uri,
        qname,
        notation
    };

    enum class XsdWs : uint8_t {
        preserve,
        replace,
        collapse
    };

    // What a built-in type derived from string or decimal adds to its
    // primitive's lexical space (its pattern facet, checked in code)
    enum class XsdLexical : uint8_t {
        none,
        integer,     // no '.': [\-+]?[0-9]+
        language,
        nmtoken,
        name,
        ncname
    };

    // The special meanings a type derived from a built-in carries
    enum class XsdSpecial : uint8_t {
        none,
        id,
        idref,
        entity
    };

    // A date, a time or both, with what the type has of them; seconds as
    // whole seconds and the fraction's digits (no trailing zeros)
    struct XsdDateTime {
        int64_t year = 0;   // as written: no year 0 (XML Schema 1.0); -1 is 1 BCE
        int32_t month = 0;
        int32_t day = 0;
        int32_t hour = 0;
        int32_t minute = 0;
        int32_t second = 0;
        std::string fraction;
        bool has_tz = false;
        int32_t tz = 0;     // minutes east of UTC
    };

    // A duration: months and seconds (with the fraction's digits), signed
    struct XsdDuration {
        bool negative = false;
        int64_t months = 0;
        int64_t seconds = 0;
        std::string fraction;
    };

    // A value of a simple type: what its facets and equality need
    struct XsdValue {
        XsdPrim prim = XsdPrim::any_simple;
        std::string text;        // the string family: the normalized value; decimal: its canonical digits; binary: the octets; anyURI
        double number = 0;       // float and double
        bool flag = false;       // boolean
        XsdDateTime dt;
        XsdDuration du;
        std::string ns, local;   // QName, NOTATION
        bool list = false;
        std::vector<XsdValue> items;   // a list's (a value is the validation's working type too)
        uint64_t length = 0;     // in characters, octets or items, as the type counts

        // A key of the value's equality (XML Schema 1.0 identity: the same
        // primitive and an equal value give the same key)
        std::string key() const;
    };

    // -1 less, 0 equal, 1 greater, 2 incomparable (Part 2, 3.2: the partial orders)
    int xsd_compare(const XsdValue& a, const XsdValue& b);

    // A key of xsd_compare's equality: two values compare equal (0) exactly
    // when their keys are equal (the string family's primitives one, a
    // duration of zero unsigned), for an enumeration's binary search
    std::string xsd_equality_key(const XsdValue& v);

    // The facets a restriction gave a simple type, with its base's it kept
    // (Part 2, 4.3): an entry of XsdSchema::facets, shared by every type
    // that adds none of its own (most types: a named restriction of a
    // built-in, a derivation that only names its base). The parts that
    // grow with the schema are entries of their own tables, shared the
    // same way: a type that adds a pattern refers to its base's steps, one
    // that keeps its base's enumeration or bounds refers to them
    struct XsdFacets {
        std::optional<uint64_t> length, min_length, max_length;
        std::optional<uint32_t> total_digits, fraction_digits;
        int32_t patterns = -1;      // the last derivation step's patterns (XsdSchema::pattern_steps); -1 none
        int32_t enumeration = -1;   // XsdSchema::enumerations; -1 none
        int32_t bounds[4] = {-1, -1, -1, -1};   // minInclusive, minExclusive, maxInclusive, maxExclusive (XsdSchema::bounds)
    };

    // One derivation step's patterns: a value matches one of them (any one
    // of a step), and every step on the way to the primitive
    struct XsdPatternStep {
        vector<int32_t> patterns;     // indices into the State's patterns
        vector<string> texts;         // as written (the model's)
        int32_t parent = -1;               // the step before (the base's)
    };

    // An enumeration's values: a value is one of them when its equality key
    // is (xsd_equality_key: equal values, equal keys), found by a binary
    // search among the sorted keys
    struct XsdEnumeration {
        vector<string> texts;    // as written, in order (the model's and the messages')
        vector<string> keys;     // sorted, each once
    };

    // A bound's value and its text as written (the model's)
    struct XsdBound {
        // plain: past the short form, the value's texts (at most its text as
        // written beside it); an XsdValue is the validation's working type,
        // made per value checked, where a managed one would cost an
        // allocation a value; measured 96 B a unit of a schema whose units
        // each have a bound and a fixed value (tests/encoding/
        // xml_schema_memory.cpp: 32 B a set without them, 90 912 B while
        // the components were plain)
        XsdValue value;
        string text;
    };

    enum XsdFacetBit : uint32_t {
        FacetLength = 1,
        FacetMinLength = 2,
        FacetMaxLength = 4,
        FacetMinInclusive = 8,
        FacetMinExclusive = 16,
        FacetMaxInclusive = 32,
        FacetMaxExclusive = 64,
        FacetTotalDigits = 128,
        FacetFractionDigits = 256,
        FacetWhiteSpace = 512
    };

    enum XsdDerivation : uint8_t {
        DeriveExtension = 1,
        DeriveRestriction = 2,
        DeriveSubstitution = 4,
        DeriveList = 8,
        DeriveUnion = 16
    };

    enum class XsdVariety : uint8_t {
        atomic,
        list,
        union_
    };

    enum class XsdContent : uint8_t {
        empty,
        simple,
        element_only,
        mixed
    };

    struct XsdWildcard {
        enum class Kind : uint8_t {
            any,
            other,   // not the namespace in `other` and not absent
            list
        } kind = Kind::any;
        vector<string> namespaces;   // list: the namespaces allowed ("" absent)
        string other;
        enum class Process : uint8_t {
            strict,
            lax,
            skip
        } process = Process::strict;

        bool allows(std::string_view ns) const noexcept {
            switch (kind) {
                case Kind::any: return true;
                case Kind::other: return !ns.empty() && ns != other;
                case Kind::list:
                    for (auto& n : namespaces) {
                        if (n == ns) return true;
                    }
                    return false;
            }
            return false;
        }

        std::string describe() const;
    };

    struct XsdAttributeUse {
        int32_t attribute = -1;     // the declaration
        int32_t value = -1;         // default or fixed (the use's, else the declaration's): XsdSchema::texts
        int32_t fixed_value = -1;   // a fixed one's value: XsdSchema::values
        bool required = false;
        bool prohibited = false;
        bool fixed = false;
    };

    // A type definition: what every type has inline, the rest by index
    // (facets, a union's flattened members, the attribute wildcard), so
    // that a type costs its few words whatever kind it is
    struct XsdType {
        XsdName name;              // empty local: anonymous
        int32_t base = -1;
        // simple
        int32_t item = -1;
        int32_t facets = -1;       // XsdSchema::facets; -1: none
        int32_t flat = -1;         // a union's members, transitively, unions without facets of their own opened (XsdSchema::unions)
        uint16_t fixed = 0;        // the facets fixed by a base (bits: XsdFacetBit)
        XsdWs ws = XsdWs::preserve;
        XsdVariety variety = XsdVariety::atomic;
        XsdPrim prim = XsdPrim::any_simple;
        XsdLexical lexical = XsdLexical::none;
        XsdSpecial special = XsdSpecial::none;
        bool simple = true;
        bool builtin = false;
        uint8_t derivation = DeriveRestriction;   // how it came from its base
        uint8_t final = 0;
        uint8_t block = 0;
        bool abstract = false;
        bool resolved = false;       // the compiler's: derivation done
        // complex
        XsdContent content = XsdContent::empty;
        int32_t simple_type = -1;    // simple content: its type
        int32_t particle = -1;       // element-only and mixed: the model
        int32_t attribute_wildcard = -1;           // XsdSchema::wildcards; -1: none
        vector<int32_t> members;               // a union's, as written (the model's)
        vector<XsdAttributeUse> attributes;    // sorted by their declarations' name ids
    };

    struct XsdParticle {
        enum class Kind : uint8_t {
            element,
            sequence,
            choice,
            all,
            any
        } kind = Kind::sequence;
        uint64_t min = 1;
        uint64_t max = 1;
        int32_t element = -1;
        int32_t wildcard = -1;
        vector<int32_t> children;
        string group;                // a named model group's particle: its name (the model's)
        // the matcher's tables (xsd_compile.cpp builds them, xsd_validate.cpp reads them)
        bool term_nullable = false;  // the term matches nothing (its own min aside)
        bool nullable = false;       // min 0 or the term nullable
        // a group whose restart may take an element that a particle inside
        // may also go on with, the same particle either way (UPA-valid,
        // Part 1, 3.8.6): the counts may split two ways, which the matcher
        // follows as a set of counts (xsd_validate.cpp)
        bool splits = false;
        // a group: (name id, child position) of every element its children
        // may start with, sorted; an element: (name id, declaration) of the
        // element and the members of its substitution group that may stand
        // for it, sorted
        vector<std::pair<int32_t, int32_t>> names;
        // a group: (wildcard, child position) of the wildcards its children
        // may start with, by position
        vector<std::pair<int32_t, int32_t>> wildcards;
        // a sequence: [k] the first child at or after k that is not
        // nullable (children.size() when none), children.size() + 1 entries
        vector<uint32_t> next_required;
    };

    // XML Schema's restricted XPath (Part 1, 3.11.6): a path an alternative
    struct XsdPathStep {
        enum class Kind : uint8_t {
            self,       // .
            name,       // a QName
            any,        // *
            ns_any      // prefix:*
        } kind = Kind::self;
        string ns, local;
    };

    struct XsdPath {
        bool descendant = false;            // .//
        vector<XsdPathStep> steps;     // child steps
        bool attribute = false;             // a field's last step is @...
        XsdPathStep attr;
    };

    struct XsdIdentity {
        enum class Kind : uint8_t {
            unique,
            key,
            keyref
        } kind = Kind::unique;
        XsdName name;
        vector<XsdPath> selector;
        vector<vector<XsdPath>> fields;
        int32_t refer = -1;
    };

    struct XsdElement {
        XsdName name;
        int32_t name_id = -1;
        int32_t type = -1;
        bool global = false;
        bool nillable = false;
        bool abstract = false;
        int32_t value = -1;                  // default or fixed: XsdSchema::texts
        int32_t fixed_value = -1;            // a fixed one's value: XsdSchema::values
        bool fixed = false;
        int32_t head = -1;                   // its substitution group's head
        vector<int32_t> substitutes;    // the elements that may stand for it, transitively (itself not)
        uint8_t block = 0;
        uint8_t final = 0;
        vector<int32_t> identities;
    };

    struct XsdAttribute {
        XsdName name;
        int32_t name_id = -1;
        int32_t type = -1;
        int32_t value = -1;          // default or fixed: XsdSchema::texts
        int32_t fixed_value = -1;    // XsdSchema::values
        bool fixed = false;
    };

    // a managed map of managed keys, as the set that holds it: the keys the
    // input's names, under the string's keyed hash, looked up by a view
    using XsdIndex = map<string, int32_t>;
    // the same in plain memory, a compile's working index, freed when the
    // compile returns (DESIGN 681)
    using XsdWorkIndex = std::unordered_map<std::string, int32_t, sgcl::detail::KeyedHash, std::equal_to<>>;

    // A compiled set
    struct XsdSchema {
        string target_namespace;
        vector<XsdType> types;
        vector<XsdElement> elements;
        vector<XsdAttribute> attributes;
        vector<XsdParticle> particles;
        vector<XsdWildcard> wildcards;
        vector<XsdIdentity> identities;
        // what types, uses and declarations refer to by index
        vector<XsdFacets> facets;
        vector<XsdPatternStep> pattern_steps;
        vector<XsdEnumeration> enumerations;
        vector<XsdBound> bounds;
        vector<vector<int32_t>> unions;
        vector<string> texts;          // value constraints as written
        // fixed values; plain: their texts past the short form, as
        // XsdBound's value (the reason and the figure there)
        vector<XsdValue> values;
        XsdIndex global_elements, global_attributes, global_types, notations;   // by "{ns}local"
        XsdIndex global_groups, global_attribute_groups;                         // the compiler's
        // every name an element or attribute declaration has: "{ns}local" -> id
        XsdIndex names;
        vector<XsdName> name_list;
        vector<string> documents;   // the documents' locations, in the order read (the model's)
        int32_t any_type = -1;
        int32_t any_simple_type = -1;
        // the built-in types by local name, for the model's names
        vector<int32_t> builtin_ids;
    };
}
