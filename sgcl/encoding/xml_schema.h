//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/encoding/error.h>
#include <sgcl/encoding/xml.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/map.h>
#include <sgcl/core/mixin/text.h>   // detail::array_text
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/virtual_fs.h>

#include <cstddef>
#include <cstdint>
#include <string>   // std::char_traits

// XML Schema 1.0 (W3C, Second Edition: Part 1 Structures, Part 2
// Datatypes): a set of schema documents compiled once — their includes,
// imports and redefinitions found through a file tree, every reference
// resolved, every content model made an automaton with a counter for each
// repetition, every pattern a txt::regex — then any number of documents
// validated against it, from any number of threads, as a tree, as text or
// as a stream read once.
namespace sgcl::inline v1::encoding {
    // One problem a validation found: where (line and column from 1 in the
    // text or stream validated, 0 for a tree; the elements' path), and what
    // the schema asks against what the document holds
    struct schema_violation {
        uint32_t line = 0;
        uint32_t column = 0;
        string path;      // "/Faktura/Fa/FaWiersz[3]/P_8B": [n] from the second sibling of a name on
        string message;   // "P_8B: '12,5' is not a valid xs:decimal"
    };

    struct schema_options {
        // Where xs:include, xs:import and xs:redefine find their documents:
        // a file tree, locations resolved against the document that names
        // them. None: only the documents given (and the XML namespace's
        // attributes, built in; a document of that namespace in the set,
        // a copy of xml.xsd, declares them instead). A location of a
        // network (scheme://) is never fetched: an import of one is taken
        // as an import of its namespace alone
        optional<io::fs> resolve;
        map<string, string> locations;     // namespace -> location, for an import with no schemaLocation (a catalog)
        size_t max_documents = 256;        // schema documents in one set
        size_t max_components = 1u << 20;  // declarations, definitions and particles in one set
    };

    struct validate_options {
        size_t max_violations = 100;       // kept at most (0 acts as 1): the one past them stops the validation,
                                           // a last violation of its own saying so ("the validation stopped: 101
                                           // violations against max_violations 100")
        bool lax_unknown_root = false;     // a root element the schema does not declare: skipped, not a violation
        uint32_t max_depth = 512;          // elements nested deeper: a violation, the rest unread
    };

    // The model handed to tools (a WSDL's types, a form generator): value
    // types, names resolved and written "{namespace}local" ("local" with no
    // namespace), built-in types "xs:decimal"
    struct schema_attribute {
        string namespace_uri;
        string name;
        string type;
        bool required = false;
        optional<string> fixed;
        optional<string> default_value;
    };

    struct schema_particle {
        enum class term : uint8_t {
            element,
            sequence,
            choice,
            all,
            any
        };

        term kind = term::element;
        string element;                    // an element's name, a wildcard's namespaces ("##any", "##other", a list), a named model group's name
        uint64_t min = 1;
        uint64_t max = 1;                  // UINT64_MAX: unbounded
        vector<schema_particle> children;  // a group's particles (a named model group's written once a model, none where it comes again)
    };

    struct schema_type {
        enum class variety : uint8_t {
            simple,
            complex_simple_content,
            complex_element_only,
            complex_mixed,
            complex_empty
        };

        string namespace_uri;
        string name;                       // empty: anonymous
        variety kind = variety::simple;
        string base;                       // "xs:decimal", "{urn:x}Address"
        optional<schema_particle> content; // a complex type's model
        vector<schema_attribute> attributes;
        // a simple type's (or a simple content's) facets
        vector<string> enumeration;
        vector<string> patterns;           // every pattern, the type's own and its bases'
        optional<uint64_t> length;
        optional<uint64_t> min_length;
        optional<uint64_t> max_length;
        optional<string> min_inclusive;
        optional<string> min_exclusive;
        optional<string> max_inclusive;
        optional<string> max_exclusive;
        optional<uint32_t> total_digits;
        optional<uint32_t> fraction_digits;
        string item_type;                  // a list's item type
        vector<string> member_types;       // a union's member types
    };

    struct schema_element {
        string namespace_uri;
        string name;
        string type;
        bool nillable = false;
        bool abstract = false;
        string substitution_group;
    };

    // A compiled schema set: immutable, shared by copying (one word), safe
    // across threads
    class xml_schema {
    public:
        using error = encoding::error;

        // An empty set: it declares nothing (every document's root is a violation)
        SGCL_API xml_schema() noexcept;

        // One schema document's text (its includes and imports through the options' tree)
        SGCL_API static expected<xml_schema, error> parse(string_view text, const schema_options& o = {});

        // The document of that name in the tree, and what it includes and imports
        SGCL_API static expected<xml_schema, error> load(const io::fs& tree, const string& name, const schema_options& o = {});

        // Documents given together (an import of a namespace one of them declares needs no location)
        SGCL_API static expected<xml_schema, error> parse_all(const vector<string>& texts, const schema_options& o = {});

        // The literal form: a schema written in the program, refused with
        // bad_expected_access<encoding::error> carrying parse's error;
        // a null pointer and a literal 0 refused at compile time (a view takes both in C++20)
        SGCL_API explicit xml_schema(string_view text);

        // A char array is read up to its first NUL or its end, never past
        // (RULES 4, DESIGN 980): the better match for an array, which never
        // decays into the view's strlen
        template<size_t N>
        explicit xml_schema(const char (&text)[N])
        : xml_schema(sgcl::detail::array_text<char, std::char_traits<char>>(text)) {
        }

        xml_schema(std::nullptr_t) = delete;

        // A document validated: nothing, or every problem found (up to max_violations, and past them a last
        // violation marking the stop).
        // A tree's characters as read: one read with default options has dropped white space beside a
        // processing instruction (a length=1 value ' <?p?>5' is '5' there); read with keep_whitespace for the text's verdict
        SGCL_API expected<void, vector<schema_violation>> validate(const xml& document, const validate_options& o = {}) const;
        SGCL_API expected<void, vector<schema_violation>> validate(const string& text, const validate_options& o = {}) const;
        SGCL_API expected<void, vector<schema_violation>> validate(const io::reader& in, const validate_options& o = {}) const;

        // The model: the global element declarations, a named type, the first document's target namespace
        SGCL_API vector<schema_element> elements() const;
        SGCL_API optional<schema_type> type(const string& namespace_uri, const string& name) const;
        SGCL_API string target_namespace() const;

    private:
        struct State;   // src/encoding/xml_schema_state.h (the library's alone)
        SGCL_API explicit xml_schema(tracked_ptr<const State> s) noexcept;
        tracked_ptr<const State> _s;
    };
}
