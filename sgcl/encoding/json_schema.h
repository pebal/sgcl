//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/frame_stack.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/mapper.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/json.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/detail/work_budget.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/mixin/text.h>   // detail::array_text
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/txt/regex.h>

#include <bit>
#include <cassert>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace sgcl::inline v1::encoding {
    namespace detail {
        struct JsonSchemaData;
        class JsonSchemaValidator;
    }

    // A JSON Schema of draft 2020-12, compiled: its resources, anchors and
    // references indexed and its patterns compiled once, then any number of
    // instances validated, from any number of threads (it never changes).
    // One word shared by copying. valid answers yes or no; validate gives
    // every failed keyword with where it failed in the instance and in the
    // schema, in the specification's "basic" output.
    class json_schema {
    public:
        using error = encoding::error;

        // A keyword an instance failed
        struct violation {
            string instance_location;   // a JSON Pointer into the instance: "/items/3/name"
            string keyword_location;    // the path through the schema, $refs included: "/properties/items/items/$ref/required"
            string absolute_location;   // the schema resource's URI and the keyword's pointer in it
            string message;
            // what failed: invalid_value, a keyword the value fails;
            // depth_limit, schemas nested past max_depth or a $ref cycle that
            // reads nothing; limit_exceeded, the validation stopped by its
            // work budget or max_violations (options), the last violation
            errc code = errc::invalid_value;
        };

        // What compile does
        struct options {
            bool format_assertion = false;   // "format" asserts (2020-12: an annotation unless asked)
            // schemas inside one another while validating, $refs counted. A
            // level is a frame on the heap past the first eight, not a call
            // (DESIGN 545): the depth is bounded by memory, not by the
            // thread's stack, and the default bounds the memory of one walk
            // (under 0.5 KB a level: 100 000 levels, under 50 MB). A cycle of
            // references that reads nothing is refused where it closes
            uint32_t max_depth = 100000;
            // The steps one validation may take: a step a schema object
            // entered ($refs and applicators re-entering it counted each
            // time), and the steps of a keyword's work over the value where
            // it is done, each about a schema object's time (enum and const
            // a step a pair of values compared and one more for every 64
            // bytes of strings, an enum of more than 16 values looked up by
            // its values' hashes; uniqueItems twice the array's units;
            // maxLength and minLength a step and one for every 64 bytes;
            // pattern and patternProperties a step and one for every 64
            // bytes (times 1 + the length of the run of bytes every match
            // contains, when it is 2 or more), and one for every 32 steps
            // the regex's run took (each instruction it stood on and each
            // thread it stepped;
            // patternProperties a member and pattern tried, and a step and
            // one for every 16 patterns where it is entered); format a step and
            // one for every 8 bytes ("regex" a step a unit of the program
            // too, each string of the instance compiled once a run);
            // type a step a type it lists; required
            // and dependentRequired a step a name; properties a step and one
            // for every 16 members, dependentSchemas one for every 16 keys;
            // additionalProperties, unevaluatedProperties and
            // unevaluatedItems a step a member or item; a resource entered a
            // step for every 16 of its $dynamicAnchor names; the
            // annotations merged a step a name or item).
            // Past it the validation stops, valid() is false and validate()'s
            // last violation is a limit_exceeded naming the bound. 0: 16 a
            // unit of the schema and of the instance (a unit a value and a
            // byte of each string and key: about a byte of their compact
            // text) and 65 536, which a schema of fan-outs (k references to a
            // target holding k, a subschema of k branches applied to every
            // item) passes only for a small k; work_budget(instance) answers
            // the number in effect (DESIGN 955)
            uint64_t work_budget = 0;
            // validate() holds so many violations at most: the one past them
            // that no applicator can drop any more stops the validation, its
            // last violation a limit_exceeded naming the count and the
            // option (0 acts as 1). Under an open anyOf, oneOf, not, if or
            // contains, whose failing subschemas' violations go when it
            // holds, the ones past the cap are counted, not kept: a value
            // gives no violation exactly when valid() is true (but at the
            // work budget's stop)
            size_t max_violations = 100;   // stop after this many (1: the first alone)
        };

        // The schema true: every instance valid
        SGCL_API json_schema() noexcept;

        // compile(schema).value(): a schema written in the program. A json
        // exactly: a text reaches the text form below and constructs the
        // schema it spells (json's own constructors from a string, a slice
        // or a char pointer, a JSON string value, never a schema, are not
        // taken), and a value that is no json is spelled json(...)
        template<class J>
        requires std::same_as<J, json>
        explicit json_schema(const J& schema)
        : json_schema(compile(schema).value()) {
        }

        // parse(text).value(): a schema written in the program as text,
        // bad_expected_access<encoding::error> with parse's error
        explicit json_schema(string_view text);

        // A char array is read up to its first NUL or its end, never past
        // (RULES 4, DESIGN 980): the better match for an array, which never
        // decays into the view's strlen, and the exact match for a literal,
        // which json's const char* form would otherwise take as a string
        template<size_t N>
        explicit json_schema(const char (&text)[N])
        : json_schema(sgcl::detail::array_text<char, std::char_traits<char>>(text)) {
        }

        // A null pointer is no text (a std::string_view would take it and
        // read address 0), nor a schema (json's null): refused at compile
        // time, as a literal 0 is
        json_schema(std::nullptr_t) = delete;

        // The schema, and the other documents its $refs reach (each by its
        // $id). An error for what is no schema: a keyword of the wrong type,
        // a $ref no resource has, a pattern txt::regex refuses (a
        // backreference or a lookaround: unsupported_value), a $schema of
        // another draft
        SGCL_API static expected<json_schema, error> compile(const json& schema) noexcept;
        SGCL_API static expected<json_schema, error> compile(const json& schema, const options& o) noexcept;
        SGCL_API static expected<json_schema, error> compile(const json& schema, const vector<json>& resources) noexcept;
        SGCL_API static expected<json_schema, error> compile(const json& schema, const vector<json>& resources, const options& o) noexcept;

        // The schema of the JSON json::stringify writes of a T, made from T's
        // description (describe(field_list&)): its fields and their options
        // and constraints; a type met inside itself under $defs
        // (detail/json_schema_of.h). The walk goes into T 64 levels at most
        // (a field, an element, an optional, a pointer, an alternative or a
        // value form a level; a type met again is a $ref, no level more):
        // std::invalid_argument for a type nested past them
        template<class T>
        static json of();

        // The schema of what json::stringify(v, view) writes of a T: the
        // view's readable entries; the same 64 levels
        template<class T>
        static json of(const mapper_view<T>& view);

        // json::parse of the text, then compile
        SGCL_API static expected<json_schema, error> parse(string_view text) noexcept;

        // The schema of a file
        SGCL_API static expected<json_schema, error> load(string_view path);

        // Whether the instance is valid: the first failure ends the walk
        SGCL_API bool valid(const json& instance) const noexcept;

        // Every keyword the instance fails, in the schema's order; empty
        // when it is valid
        SGCL_API vector<violation> validate(const json& instance) const;

        // The root's $id resolved, or the base URI given to a schema
        // without one (https://schema.invalid/root.json)
        SGCL_API string id() const noexcept;

        // The schema objects a validation of the instance may enter
        // (options::work_budget, or the bound it stands for when 0): a walk
        // of the instance when the option is 0
        SGCL_API uint64_t work_budget(const json& instance) const noexcept;

    private:
        friend class detail::JsonSchemaValidator;

        tracked_ptr<const detail::JsonSchemaData> _data;
    };

    namespace detail {
        // --- URIs (RFC 3986 §5.2) ---

        struct UriParts {
            std::string scheme, authority, path, query, fragment;
            bool has_scheme = false, has_authority = false, has_query = false, has_fragment = false;
        };

        SGCL_API UriParts uri_split(std::string_view s);

        SGCL_API std::string uri_remove_dots(std::string_view in);

        SGCL_API std::string uri_join(const UriParts& u);

        // The reference resolved against the base
        SGCL_API std::string uri_resolve(std::string_view base, std::string_view ref);

        SGCL_API std::string uri_without_fragment(std::string_view u);

        // %xx in a fragment read
        SGCL_API std::string uri_unpercent(std::string_view s);

        SGCL_API std::string pointer_token(std::string_view key);

        // No URI of the compiled schema's list (SchemaPlace, the validator's frames)
        inline constexpr uint32_t NoUri = UINT32_MAX;

        struct SchemaPlace {
            json node;
            string base;       // the base URI in force at the node
            string resource;   // the URI of the resource holding it (no fragment)
            string pointer;    // the node's pointer inside that resource
            // base and resource as places of the compiled schema's list of
            // distinct URIs (JsonSchemaData::uris, one a text), or NoUri: a
            // URI is told from another by its place, not by its characters
            uint32_t base_id = NoUri, resource_id = NoUri;
        };

        // A schema object's keywords, found once at compile: by index, no
        // lookup of a name while validating
        enum SchemaKw : uint8_t {
            K_d_dynamicRef,
            K_d_id,
            K_d_ref,
            K_additionalProperties,
            K_allOf,
            K_anyOf,
            K_const,
            K_contains,
            K_dependentRequired,
            K_dependentSchemas,
            K_else,
            K_enum,
            K_exclusiveMaximum,
            K_exclusiveMinimum,
            K_format,
            K_if,
            K_items,
            K_maxContains,
            K_maxItems,
            K_maxLength,
            K_maxProperties,
            K_maximum,
            K_minContains,
            K_minItems,
            K_minLength,
            K_minProperties,
            K_minimum,
            K_multipleOf,
            K_not,
            K_oneOf,
            K_pattern,
            K_patternProperties,
            K_prefixItems,
            K_properties,
            K_propertyNames,
            K_required,
            K_then,
            K_type,
            K_unevaluatedItems,
            K_unevaluatedProperties,
            K_uniqueItems,
            K_count
        };

        inline constexpr const char* SchemaKwNames[] = {"$dynamicRef", "$id", "$ref", "additionalProperties", "allOf", "anyOf", "const", "contains", "dependentRequired", "dependentSchemas", "else", "enum", "exclusiveMaximum", "exclusiveMinimum", "format", "if", "items", "maxContains", "maxItems", "maxLength", "maxProperties", "maximum", "minContains", "minItems", "minLength", "minProperties", "minimum", "multipleOf", "not", "oneOf", "pattern", "patternProperties", "prefixItems", "properties", "propertyNames", "required", "then", "type", "unevaluatedItems", "unevaluatedProperties", "uniqueItems"};

        // The values of the keywords it has, in SchemaKw's order, are the
        // compiled schema's list of keyword values (JsonSchemaData::values)
        // from first on: a keyword's is at first + the number of keywords
        // before it that the node has. 48 bytes a schema object and 24 a
        // keyword it holds, where a slot for every keyword made 1 KB of an
        // object of one (DESIGN 955)
        struct SchemaNode {
            uint64_t has = 0;
            uint32_t first = 0;
            // its $id resolved once, at compile: the URI's place in the list
            // and the base's it was resolved against (a level of that base
            // takes it as it is; another, a tree shared under two bases,
            // resolves it)
            uint32_t uri = NoUri, uri_from = NoUri;
            // the targets of its $ref (JsonSchemaData::ref_places) and of its
            // $dynamicRef (JsonSchemaData::dynamic_targets), found at compile
            // against the base ref_base: a level of that base follows them
            // with no lookup (a table by the reference's address was an
            // entry and a lookup a reference)
            uint32_t ref = NoUri, dynamic_ref = NoUri, ref_base = NoUri;
            optional<txt::regex> pattern;   // the compiled "pattern", when there is one

            SGCL_INLINE_HOT bool contains(SchemaKw k) const noexcept {
                return has >> k & 1;
            }

            // where the value of a keyword it has is in the list
            SGCL_INLINE_HOT size_t slot(SchemaKw k) const noexcept {
                return first + size_t(std::popcount(has & ((uint64_t(1) << k) - 1)));
            }
        };

        struct JsonSchemaData;   // src/encoding/json_schema_state.h (the library's alone)

        inline const char* const SchemaDraft = "https://json-schema.org/draft/2020-12/schema";

        // --- the formats (format_assertion) ---

        SGCL_API bool fmt_digits(std::string_view s, size_t at, size_t n) noexcept;

        SGCL_API int fmt_num(std::string_view s, size_t at, size_t n) noexcept;

        SGCL_API bool fmt_date(std::string_view s) noexcept;

        // RFC 3339's full-time: HH:MM:SS[.frac](Z|±HH:MM); a leap second only at 23:59:60 UTC
        SGCL_API bool fmt_time(std::string_view s) noexcept;

        inline bool fmt_datetime(std::string_view s) noexcept {
            return s.size() > 11 && (s[10] == 'T' || s[10] == 't') && fmt_date(s.substr(0, 10)) && fmt_time(s.substr(11));
        }

        // ISO 8601 durations as RFC 3339 appendix A writes them
        SGCL_API bool fmt_duration(std::string_view s) noexcept;

        SGCL_API bool fmt_ipv4(std::string_view s) noexcept;

        SGCL_API bool fmt_ipv6(std::string_view s) noexcept;

        SGCL_API bool fmt_hostname(std::string_view s) noexcept;

        SGCL_API bool fmt_email(std::string_view s) noexcept;

        SGCL_API bool fmt_uri_chars(std::string_view s) noexcept;

        SGCL_API bool fmt_uri_reference(std::string_view s) noexcept;

        inline bool fmt_uri(std::string_view s) noexcept {
            return fmt_uri_reference(s) && uri_split(s).has_scheme;
        }

        SGCL_API bool fmt_uuid(std::string_view s) noexcept;

        SGCL_API bool fmt_json_pointer(std::string_view s) noexcept;

        SGCL_API bool fmt_relative_json_pointer(std::string_view s) noexcept;

        // An unknown format passes: formats are open (2020-12 §7.2.3)
        SGCL_API bool fmt_check(std::string_view format, std::string_view s) noexcept;

        // --- numbers ---

        // A number's decimal digits and exponent: value = digits * 10^exp;
        // the exponent in 64 bits, a literal's own within 2^61 either way,
        // so that no sum or difference of two overflows (past that, false:
        // the callers compare the doubles, as for any number this does not
        // hold)
        SGCL_API bool schema_decimal(const json& n, __int128& digits, int64_t& exp) noexcept;

        // Whether a is a multiple of b: exactly by the decimal digits when
        // they fit 128 bits, else by the doubles
        SGCL_API bool schema_multiple(const json& a, const json& b) noexcept;

        // A number of no fraction: "integer" (1.0 is one)
        SGCL_API bool schema_integer(const json& n) noexcept;

        SGCL_API int schema_compare(const json& a, const json& b) noexcept;

        // Names from an instance (its properties): under the keyed hash
        using SchemaNames = std::unordered_set<std::string, sgcl::detail::KeyedHash, std::equal_to<>>;

        // A number kept as text by its value: sign, significant digits and
        // the power of ten of the first, as == compares two such
        SGCL_API std::string schema_number_key(std::string_view literal) noexcept;

        // The first two items of an array that are equal (json's ==), for
        // uniqueItems. A number's json::hash is its double's, so numbers
        // that share a double share a bucket: numbers kept as text (past 64
        // bits, or keep_number_text: 50 000 integers of 24 digits are one
        // double) and integers past 2^53 (1024 to 2048 of them a double)
        // would each be compared with all of their double before them. Those
        // ("wide" numbers) are kept by their exact value instead, and
        // compared with the others as == compares them: with a double as
        // doubles (the double's bucket of the table, or the first wide
        // number of a double for a double that comes after), with an integer
        // by its digits. The table by hash holds the rest: non-numbers,
        // doubles and integers within 2^53, each double one of them
        SGCL_API optional<pair<size_t, size_t>> schema_equal_items(const json& a) noexcept;

        // --- compiling ---

        class JsonSchemaCompiler {
        public:
            JsonSchemaCompiler(JsonSchemaData& d) noexcept
            : _d(d) {
            }

            SGCL_API bool add_document(const json& doc, const std::string& base, error& e);

            // Every $ref and $dynamicRef resolves
            SGCL_API bool check_refs(error& e);

        private:
            JsonSchemaData& _d;
            bool _late = false;   // a scan of a $ref's target no keyword reads as a schema: its $id and anchors name no resource
            // A $ref or $dynamicRef met: its text (the characters of the
            // schema's string, which the schema keeps), its base and its
            // node, resolved one at a time by check_refs (a resolved URI
            // kept per reference was the base's length each: 250
            // references under a $id of 3000 bytes held 750 KB); a
            // fragment alone is looked up in the base's resource by its
            // place, the base never copied (DESIGN 955)
            struct Ref {
                std::string_view text;
                uint32_t base;      // JsonSchemaData::uris[base]
                std::string where;  // its keyword's pointer, for an error
                bool dynamic = false;   // a $dynamicRef
                uint32_t node = 0;      // its object's node (JsonSchemaData::nodes), which keeps its target
            };
            std::vector<Ref> _refs;

            // The compile's budget of URIs (DESIGN 955): every URI a compile
            // resolves ($ids, references past a fragment, the $ids a
            // pointer passes) is the length of its base and more, so a base
            // of L bytes under n of them is L x n bytes made and kept from
            // L + n bytes of text. The bytes resolved are held to 32 bytes
            // a byte of the $id, $ref and $dynamicRef strings met and of the
            // documents' base URIs, and 64 KiB; past it the compile fails
            // with limit_exceeded. 32, not the fuzzing's 64 a byte: the URIs
            // kept are some of those resolved, and the text and its parse
            // are a few bytes a byte more
            static constexpr size_t UriBudgetRatio = 32;
            size_t _uri_budget = size_t(64) << 10;
            size_t _uri_spent = 0;

            // n bytes of URI resolved: false (e set) past the budget
            SGCL_API bool _spend(size_t n, const std::string& where, error& e);

            // A schema object being scanned: its place, and how far its
            // members have been read (member, and sub: the subschema of a
            // member's array or object). Its pointer in its resource, where
            // it was met, is _sp from p_start to p_end (a level's pointer is
            // its parent's and one step more: the buffer holds every live
            // level's at once); with an $id of its own, its parts' pointers
            // start anew past p_end
            // The base and the resource are places in the compiled schema's
            // list of distinct URIs (JsonSchemaData::uris), a new one only
            // where an $id makes it: an $id of 4 KiB under 64 levels is held
            // once, not twice a level
            struct ScanFrame {
                const json* s = nullptr;
                uint32_t base = 0, resource = 0;
                size_t p_start = 0;
                size_t p_end = 0;
                bool own = false;
                size_t member = 0;
                size_t sub = 0;
            };

            sgcl::detail::FrameStack<ScanFrame, 4> _frames;
            std::string _sp;

            SGCL_API bool _fail(errc code, const std::string& where, const std::string& why, error& e);

            static bool _is_schema(const json& j) noexcept {
                return j.is_object() || j.type() == json::kind::boolean;
            }

            // The schema s and every subschema inside it, depth first in the
            // order of their members (a later $id or anchor of a name
            // replaces an earlier one): each keyword's type checked, the
            // resources, anchors and references noted. A level is a frame of
            // _frames, not a call (DESIGN 545): a schema of any depth on a
            // thread of any stack
            SGCL_API bool _scan(const json& s, uint32_t base, uint32_t resource, const std::string& pointer, error& e);

            // A URI's place in the schema's list, added when it is new (have:
            // a string of it to keep, else one is made)
            SGCL_API uint32_t _uri(std::string_view uri, const string* have = nullptr);

            // A schema met: what it is checked and noted, and an object
            // pushed for its members (its place in the resource: _sp from
            // p_start to p_end)
            SGCL_API bool _enter(const json& s, uint32_t base_in, uint32_t resource_in, size_t p_start, size_t p_end, error& e);

            // The type of each keyword's value, up to the next subschema
            // inside one: 1 with child set and its place in the resource
            // written into _sp from start to the end, 0 at the end of the
            // members, -1 for an error
            SGCL_API int _next(ScanFrame& f, const json*& child, size_t& start, error& e);

            SGCL_API void _index_node(const json& s);

            SGCL_API bool _regex(const string& pattern, const std::string& where, error& e);
        };

        // The node a URI names: a resource and a fragment (a JSON Pointer or
        // an anchor's name); nullptr for none. place gets its place
        SGCL_API bool schema_lookup(const JsonSchemaData& d, const std::string& uri, SchemaPlace& place) noexcept;

        // The same of a resource by its place in the list (a fragment
        // resolved against a base: the base's own resource) and the
        // fragment's text after '#'; resolved gets the bytes of the URIs the
        // $ids on a pointer's way made
        SGCL_API bool schema_lookup_at(const JsonSchemaData& d, uint32_t resource, std::string_view fragment, SchemaPlace& place, size_t* resolved = nullptr) noexcept;

        // --- validating ---

        // The walk of a schema over an instance (DESIGN 545, 546): a level of
        // the evaluation — one schema on one instance — is a frame of an
        // explicit stack, not a call, so a schema and an instance of any depth
        // are validated on a thread of any stack, the depth bounded by
        // options::max_depth and the memory of the frames alone. A level's
        // keywords are evaluated in the order of the specification's
        // vocabularies, as before; a keyword whose subschemas are evaluated
        // pushes the first one and goes on from where it was when its result
        // comes back (Frame::stage and the indexes).
        class JsonSchemaValidator {
        public:
            JsonSchemaValidator(const JsonSchemaData& d, bool collect) noexcept
            : _d(d), _collect(collect) {
            }

            // The violations collected so far: each a place of _places (its
            // level's, made when it was reported) and its keyword and message
            // in _texts. Kept so, not as strings: a violation's paths are as
            // deep as its level, and the ones an applicator drops (anyOf,
            // oneOf, not, if, contains) cost no copy of them (DESIGN 560);
            // violations() makes the strings of the ones that are left.
            // texts and places: the sizes of _texts and _places before it,
            // what dropping it gives back
            struct Pending {
                uint32_t place = 0;
                uint32_t places = 0;
                uint32_t serial = 0;   // its number among the violations reported (a cycle's, OpenRef::reported)
                errc code = errc::invalid_value;   // violation::code
                size_t texts = 0;
                size_t kw_b = 0, kw_e = 0;
                size_t msg_b = 0, msg_e = 0;
            };
            std::vector<Pending> errors;

            // The violations left at the end of a run, their strings made
            SGCL_API vector<json_schema::violation> violations() const;

            SGCL_API static json_schema make(tracked_ptr<JsonSchemaData> d) noexcept;

            // What an evaluation saw: valid or not, and what it evaluated
            // (for unevaluatedItems and unevaluatedProperties)
            struct Result {
                SchemaNames props;
                size_t items = 0;          // the first items evaluated
                std::unique_ptr<std::unordered_set<size_t>> item_set;   // by contains, made when an unevaluatedItems asks for them
                bool ok = true;
                bool all_items = false;    // every item

                SGCL_API void merge(const Result& r);

                // A frame's result made anew for its next use (the sets keep their room)
                SGCL_INLINE_HOT void reset() noexcept {
                    ok = true;
                    if (!props.empty()) {
                        props.clear();
                    }
                    items = 0;
                    all_items = false;
                    if (item_set && !item_set->empty()) {
                        item_set->clear();
                    }
                }
            };

            SGCL_API Result run(const json& instance);

        private:
            // What a level's step did: pushed a level below (its result
            // comes back to the same stage), went on to the next stage, or
            // ended the level (a failure that ends the walk, or its last keyword)
            enum class Act : uint8_t {
                push,
                next,
                end
            };

            // Where a level is: the keyword (or the part of one) evaluated
            // next, or whose subschema's result it waits for
            enum Stage : uint8_t {
                S_ref,
                S_dynamic_ref,
                S_assertions,
                S_all_of,
                S_any_of,
                S_one_of,
                S_not,
                S_if,
                S_arrays,
                S_prefix_items,
                S_items,
                S_contains,
                S_arrays_end,
                S_objects,
                S_properties,
                S_pattern_properties,
                S_additional_properties,
                S_property_names,
                S_dependent_schemas,
                S_unevaluated,
                S_unevaluated_items,
                S_unevaluated_properties,
                S_done
            };

            // A level's own URIs
            struct Uris {
                std::string base, res;
            };

            // No place kept (Frame::place, Place::parent)
            static constexpr uint32_t NoPlace = UINT32_MAX;

            // One schema evaluated against one instance: the state of a level.
            // The strings a level shares with its parent (the base, the
            // resource) are pointers to the parent's, which stays where it is
            // (FrameStack). Its paths are where they end in the walk's path
            // buffers (_ip, _kp, _pp: a level's path is its parent's and one
            // step more, so a buffer holds every live level's at once, and a
            // walk 10 000 deep keeps 10 000 steps, not 10 000 paths), made
            // only when violations are collected
            struct Frame {
                const json* inst = nullptr;
                const SchemaNode* nd = nullptr;
                // the base URI in force and the resource's URI: the parent's,
                // a reference's target's (the compiled schema's strings), or
                // the level's own (own: an $id resolved, a target looked up
                // past the cache, made the first time the frame needs it)
                std::string_view base;
                std::string_view res_uri;
                // their places in the compiled schema's list (NoUri: the
                // level's own, not in it): two URIs compared by place, the
                // characters only where one has none
                uint32_t base_id = NoUri;
                uint32_t res_id = NoUri;
                std::unique_ptr<Uris> own;
                size_t i_end = 0;     // the instance's place: _ip up to i_end
                size_t k_end = 0;     // the path through the schema, $refs included: _kp up to k_end
                size_t p_start = 0;   // the schema's pointer in its resource: _pp from p_start to p_end
                size_t p_end = 0;
                uint32_t depth = 0;
                uint32_t place = NoPlace;   // its place in _places once a violation below it is reported
                Stage stage = S_done;
                bool fast = false;       // nothing collected and no annotations: anyOf ends at its first match
                bool pushed = false;     // its resource entered the dynamic scope
                bool ref_open = false;   // an entry of _refs_open taken back when the target's result comes
                bool any = false;        // anyOf: a subschema matched; if: then or else under way
                size_t i = 0;            // the item, member or subschema under way
                size_t mark = 0;         // the violations before an applicator whose own are dropped
                size_t count = 0;        // contains: the matches; oneOf: the matches
                // The fields of one keyword at a time, in one place: the
                // stages that use them never overlap within a level, and
                // each writes its own before it reads them (oneOf: first
                // and second, written as the first two matches come and
                // read past them; prefixItems and items: prefix, from the
                // arrays' stage; patternProperties: j and re, from the
                // properties' stage). 16 bytes, not 40, a level
                union Keyword {
                    struct {
                        size_t first;    // oneOf: the first two matches
                        size_t second;
                    } one_of;
                    size_t prefix;       // the items prefixItems took
                    struct {
                        size_t j;                 // patternProperties: the pattern under way
                        const txt::regex* re;     // and its regex
                    } patterns;
                } k = {.one_of = {0, 0}};
                Result res;
                // the fields of a few keywords, made the first time the frame
                // meets one: a level holds what every level needs
                std::unique_ptr<Result> kept;        // oneOf: the annotations of the matches
                std::unique_ptr<SchemaNames> local;  // properties and patternProperties matched here (for additionalProperties and the annotations)
            };

            SGCL_API static Uris& _own(Frame& f);

            // A level's place kept for the violations below it (made only
            // when one is reported, once a level, its parent's first): its
            // parent's place and the steps it adds to the instance's and the
            // keywords' paths; its pointer in its resource, the parent's and
            // a step more, or (fresh) its own with the resource's URI (a
            // $ref's target, an $id). Ranges of _texts.
            struct Place {
                uint32_t parent = NoPlace;
                bool fresh = false;
                size_t i_b = 0, i_e = 0, k_b = 0, k_e = 0, p_b = 0, p_e = 0, u_b = 0, u_e = 0;
            };
            std::vector<Place> _places;
            std::string _texts;

            SGCL_API std::string_view _text(size_t b, size_t e) const noexcept;

            SGCL_API pair<size_t, size_t> _keep(std::string_view t);

            // The place of the top level, made with the places of its
            // ancestors that have none: each level's made once, so the
            // places of a walk are as many as its levels, not as the
            // violations times their depth
            SGCL_API uint32_t _place();

            // The violations from mark on dropped (an applicator's that
            // matched, or whose result reverses them), and with them the
            // texts and the places made for them but the places of the live
            // levels: the applicator's level (the top) and its ancestors.
            // Those were made first of all after the mark (a report makes
            // the places of a chain from its outermost level without one),
            // so they are kept by cutting after the top's, and the next
            // violation below costs its own levels, not the chain again
            SGCL_API void _drop(size_t mark);

            const JsonSchemaData& _d;
            bool _collect;
            sgcl::detail::FrameStack<Frame, 8> _frames;
            // The work (DESIGN 955): a step a schema object entered (_start)
            // and the steps of a keyword's work over the value where it is
            // done (_charge: the values enum and const compare, the items
            // uniqueItems reads, the bytes the string keywords read, the
            // names and members the object keywords look up, the annotations
            // merged), the budget's steps left after the ones charged, and
            // the count at which the budget is next charged (its steps left
            // past it): one addition and one comparison a charge, the budget
            // settled only at that count. The instance's share of the default
            // bound is counted (a walk of it) only once the schema's and the
            // floor are spent, so a run that stays within them never walks
            // the instance twice
            uint64_t _steps = 0;
            uint64_t _charged = 0;
            uint64_t _check_at = 0;
            sgcl::detail::WorkBudget _budget{0};
            bool _instance_counted = false;
            bool _stopped = false;
            bool _unlimited = false;   // steps_of: counted, never stopped (neither budget nor max_violations)
            const json* _instance = nullptr;
            // the stop's violation, made when it happened (no applicator
            // drops it: the last of validate())
            std::string _stop_ip, _stop_kp, _stop_ap, _stop_message;

            // At _check_at: true while the budget lasts; false once it is
            // spent, the run stopped (its violation made, nothing collected
            // past it)
            SGCL_API bool _settle(const Frame& c, std::string_view kw = {});

            // n steps of a keyword's work over the value, charged where it is
            // done: false once the budget is spent (the level failed, the run
            // stopped there, of the keyword kw)
            SGCL_INLINE_HOT bool _charge(Frame& c, uint64_t n, std::string_view kw) {
                _steps += n;
                if (_steps > _check_at) [[unlikely]] {
                    if (!_settle(c, kw)) {
                        c.res.ok = false;
                        return false;
                    }
                }
                return true;
            }

            // A pattern asked of a text (pattern, a patternProperties key),
            // charged by the work its run does (fix round 5): a step and one
            // for every 64 bytes where it starts, times 1 + the regex's
            // required run when it is 2 bytes or more (the scans to where a
            // match may begin, which the machine counts nothing for, a
            // candidate compared up to the run's length; fix round 6), then one for
            // every 32 steps the machine took (RegexAccess::contains), the
            // run capped at the budget left. 1 a match, 0 none, -1 the
            // budget spent (the level failed, the run stopped there)
            SGCL_API int _pattern(Frame& c, const txt::regex& re, std::string_view text, std::string_view kw);

            // The run stopped at c (the work budget, max_violations): its
            // violation made there, of the keyword kw
            SGCL_API void _stop(const Frame& c, std::string_view kw, const std::string& message);
            // A violation kept (_report past its checks): its Pending made
            SGCL_API void _record(const Frame& f, std::string_view kw, std::string_view message, errc code);
            size_t _max_violations = 100;   // options::max_violations, at least 1
            // max_violations counts the violations an applicator cannot drop
            // any more (DESIGN 955): while one that drops what fails below it
            // is open (anyOf, oneOf, not, if, contains: one entry of
            // _held_at each), a violation past the cap is held as a count
            // (_held, saved in _held_at as the applicator opens, with its
            // mark, and restored with its drop), not kept; past the cap with
            // none open, the run stops. A stack of its own, not a field of
            // Frame: a level of the walk stays 232 bytes (EncodingMemory.
            // DeepJsonSchemaValidation); a collecting walk closes every
            // applicator it opens (one that ends early collects nothing)
            size_t _held = 0;
            sgcl::detail::FrameStack<size_t, 8> _held_at;
            SGCL_INLINE_HOT void _open_drop(Frame& f) {
                f.mark = errors.size();
                _held_at.push() = _held;
            }
            // drop: what failed below the applicator is dropped (else kept)
            SGCL_API void _close_drop(Frame& f, bool drop);

            // A Pending's paths
            SGCL_API void _paths_of(const Pending& e, std::string& ip, std::string& kp, std::string& ap) const;

        public:
            // The schema objects a run enters (no budget: tests count a
            // fan-out's work by it)
            SGCL_API static uint64_t steps_of(const json_schema& s, const json& instance, bool collect);

            bool stopped() const noexcept {
                return _stopped;
            }

        private:
            std::vector<std::string_view> _scope;   // the dynamic scope: the resources entered, outermost first (the frames' URIs)
            std::vector<uint32_t> _scope_ids;       // and their places in the list (NoUri: a level's own)
            // the dynamic scope indexed (only for a schema with a $dynamicRef):
            // by a $dynamicAnchor name's id, 1 + the outermost entry of _scope
            // whose resource has one of it (0: none), sized to the schema's
            // names when a resource of names is first entered; the ids each
            // entry set, in order, and where each entry's begin: entering and
            // leaving cost an index a name, no allocation (DESIGN 955)
            std::vector<uint32_t> _outer;
            std::vector<uint32_t> _outer_names;
            std::vector<size_t> _outer_marks;

            // A resource entered: the names of its dynamic anchors that no
            // resource further out has are its; the number of its names
            // (each one a lookup now and, if added, an erase at the leave)
            SGCL_API size_t _enter_scope(std::string_view resource, uint32_t id);

            SGCL_API void _leave_scope();
            // the $refs and $dynamicRefs being followed: the target's members,
            // the instance, and the place of the entry in its run (the entries
            // of one instance, which lie together at the top: a step into the
            // instance starts a run, and a run ends before its instance's
            // parent goes on), for a cycle of references that reads nothing
            // A cycle closing while its target is open on its instance is
            // reported once: reported, the serial of the violation that
            // reported it (0: none), while that violation stands (an
            // applicator may drop it); the closings after it add none, so
            // k references to an open target report k, not k^2 (DESIGN 955)
            struct OpenRef {
                const void* target;
                const json* inst;
                uint32_t run;
                uint32_t reported;
            };

            struct OpenRefHash {
                SGCL_API size_t operator()(const pair<const void*, const json*>& k) const noexcept;
            };

            // the first entries of a run are scanned; the rest, past them, in a
            // table, so that a chain of n references costs n, not n^2
            static constexpr size_t RunScan = 16;
            std::vector<OpenRef> _refs_open;
            // the entries past RunScan: their places in _refs_open (one
            // entry a pair: a run's targets are distinct, its instance its own)
            std::unordered_map<pair<const void*, const json*>, size_t, OpenRefHash> _refs_long;
            uint32_t _serial = 0;   // the violations reported so far (Pending::serial)
            // format "regex": the verdict of each string of the instance
            // checked, by its node's address, and of each property name
            // propertyNames checks, by its member's address in the instance
            // (DESIGN 1378): at most the instance's strings and members, each
            // compiled once a run
            std::unordered_map<const void*, bool> _regex_verdicts;
            // propertyNames' instance: a property's name as a string, and the
            // member it is the name of. One at a time: below it nothing is an
            // object, so no propertyNames is met
            json _name;
            const void* _name_member = nullptr;
            // the paths of the live levels (Frame): the instance's, the
            // keywords', the schema pointers'
            std::string _ip, _kp, _pp;

            SGCL_API static const std::string& _empty() noexcept;

            // The levels run until the first one ends: each step either
            // pushes a level below, whose result comes back to it when that
            // one ends, or ends its own
            SGCL_API Result _walk();

            // A level's keywords from its stage on, until it pushes a level
            // below (true) or ends (false). below: the result of the level it
            // pushed, back at the stage that pushed it
            SGCL_API bool _step(Frame& f, const Result* below);

            SGCL_INLINE_HOT static Act _to(Frame& f, Stage s) noexcept {
                f.stage = s;
                return Act::next;
            }

            // A violation at a level, of its keyword kw (none: of the level
            // itself). message a view: valid() collects nothing, and a literal
            // makes no string for it
            //
            // f is the top level. Its place and its ancestors' are kept, not
            // its paths: those strings are made for the violations left at
            // the end (violations())
            SGCL_API void _report([[maybe_unused]] const Frame& f, std::string_view kw, std::string_view message, errc code = errc::invalid_value);

            // A value as a message shows it: its JSON, cut at 80 characters
            // ("..." at the end), written only so far (an instance of
            // 10 MB is not written whole for its first 80 characters)
            SGCL_API static std::string _text(const json& j) noexcept;

            SGCL_API static std::string _type_of(const json& j);

            SGCL_API static bool _type_ok(const json& j, std::string_view t);

            // A keyword failed; the message (a callable) made only when
            // violations are collected: valid() asks for none, and a message
            // writes the values it names
            template<class M>
            void _fail(Frame& f, const char* kw, M&& message) {
                f.res.ok = false;
                if (_collect) {
                    if (errors.size() >= _max_violations && _held_at.size()) [[unlikely]] {
                        ++_held;   // past the cap under an open applicator: counted, its message never made
                        return;
                    }
                    _report(f, kw, std::string(message()));
                }
            }

            SGCL_INLINE_HOT bool _done(const Frame& f) const noexcept {
                return !f.res.ok && !_collect;
            }

            // A subschema's result merged into the level's: true when the
            // evaluation stops (it failed and nothing is collected)
            SGCL_API bool _merge(Frame& f, const Result& r);

            // A subschema of a keyword pushed: on the level's own instance
            // (step: nullptr) or on inst at the place step() names under the
            // level's; kw() its place under the schema ("allOf/2"). The paths
            // are made only when violations are collected
            template<class K>
            void _sub(Frame& f, const json& schema, K&& kw) {
                Frame& c = _frames.push();
                c.inst = f.inst;
                c.i_end = f.i_end;
                _sub_paths(f, c, kw);
                _sub_start(f, c, schema);
            }

            template<class K, class S>
            void _sub(Frame& f, const json& schema, const json& inst, K&& kw, S&& step) {
                Frame& c = _frames.push();
                c.inst = &inst;
                c.i_end = f.i_end;
                if (_collect) {
                    _ip.resize(f.i_end);
                    _ip += '/';
                    _ip += step();
                    c.i_end = _ip.size();
                }
                _sub_paths(f, c, kw);
                _sub_start(f, c, schema);
            }

            template<class K>
            void _sub_paths(const Frame& f, Frame& c, K&& kw) {
                if (_collect) {
                    const std::string rel = kw();
                    _kp.resize(f.k_end);
                    _kp += '/';
                    _kp += rel;
                    c.k_end = _kp.size();
                    _pp.resize(f.p_end);
                    _pp += '/';
                    _pp += rel;
                    c.p_start = f.p_start;
                    c.p_end = _pp.size();
                } else {
                    c.k_end = c.p_start = c.p_end = 0;
                }
            }

            SGCL_INLINE_HOT void _sub_start(const Frame& f, Frame& c, const json& schema) {
                c.base = f.base;
                c.res_uri = f.res_uri;
                c.base_id = f.base_id;
                c.res_id = f.res_id;
                c.depth = f.depth + 1;
                _start(c, schema, false);
            }

            // The target of a $ref or a $dynamicRef pushed, on the level's
            // instance: its own base, resource and pointer; a URI of the
            // compiled schema's list read where it lies, another copied
            SGCL_API void _sub_ref(Frame& f, const SchemaPlace& p, const char* kw);

            // A level's base and resource set from a place: views of the
            // list's URIs where p has places, else copies of its own
            SGCL_API void _uris_of(Frame& c, const SchemaPlace& p);

            // Whether two URIs of levels are the same: by their places, by
            // the characters only where one has none
            SGCL_INLINE_HOT static bool _same_uri(std::string_view a, uint32_t ia, std::string_view b, uint32_t ib) noexcept {
                return ia != NoUri && ib != NoUri ? ia == ib : a == b;
            }

            // A level begun: a boolean schema and a level past max_depth end
            // at once, an object's base, resource and scope set. own_base:
            // c.base is the node's own (a place looked up), its $id already in it
            SGCL_API void _start(Frame& c, const json& s, bool own_base);

            // A level ended: its resource out of the scope, and a failed
            // schema gives no annotations. Its place, when it is the last
            // one made and no violation kept holds it or one below it (a
            // drop kept it for the violations to come below it), goes with
            // its texts: the places a walk keeps are those of its live
            // levels and of the violations kept, not one for every item an
            // applicator dropped a violation in (cut as each parent ends)
            SGCL_API void _leave(Frame& f);

            SGCL_API const SchemaNode& _node(const json& s) const noexcept;

            // The value of a keyword the node has (contains(k)); defined
            // where JsonSchemaData is, the library's unit
            const json& _kw(const SchemaNode& n, SchemaKw k) const noexcept;

            // Whether the target (its members) is being followed on the
            // instance with no step into the instance between: a cycle of
            // references that reads nothing (2020-12: an error), refused
            // where it closes, not after max_depth levels of it
            // the place in _refs_open of the open entry it closes, or NoOpen
            SGCL_API size_t _cycle(const void* target, const json* inst) const;
            static constexpr size_t NoOpen = SIZE_MAX;

            SGCL_API void _open_ref(const void* target, const json* inst);

            SGCL_API void _close_ref();

            static const void* _target(const SchemaPlace& p) noexcept {
                return p.node.is_object() && !p.node.empty() ? static_cast<const void*>(p.node.members().data()) : nullptr;
            }

            // A reference's target pushed, or the cycle it closes failed;
            // kw: "$ref" or "$dynamicRef"
            SGCL_API Act _follow(Frame& f, const SchemaPlace& p, const char* kw, Stage next);

            // A reference's target's result
            SGCL_API Act _followed(Frame& f, const Result& r, Stage next);

            // --- references ---
            SGCL_API Act _ref(Frame& f, const Result* below);

            SGCL_API Act _dynamic_ref(Frame& f, const Result* below);

            // --- assertions of any type ---
            SGCL_API SGCL_NOINLINE bool _any_type(Frame& e);
            // enum: 1 the value is one of the enum's, 0 it is not, -1 the
            // budget ran out comparing (the run stopped)
            SGCL_API int _in_enum(Frame& e, const SchemaNode& nd);

            // --- numbers ---
            SGCL_API SGCL_NOINLINE bool _numbers(Frame& e);

            // --- strings ---
            SGCL_API SGCL_NOINLINE bool _strings(Frame& e);

            // --- in-place applicators ---
            SGCL_API Act _all_of(Frame& f, const Result* below);

            SGCL_API Act _any_of(Frame& f, const Result* below);

            SGCL_API Act _one_of(Frame& f, const Result* below);

            SGCL_API Act _not(Frame& f, const Result* below);

            SGCL_API Act _if(Frame& f, const Result* below);

            // --- arrays ---
            SGCL_API Act _arrays(Frame& f);

            // maxItems, minItems, uniqueItems: nothing that recurses
            SGCL_API SGCL_NOINLINE void _array_counts(Frame& e);

            // A level below that failed: true when the evaluation stops there
            // (nothing collected)
            SGCL_INLINE_HOT bool _item_failed(Frame& f, const Result& r) noexcept {
                if (!r.ok) {
                    f.res.ok = false;
                    return !_collect;
                }
                return false;
            }

            SGCL_API Act _prefix_items(Frame& f, const Result* below);

            SGCL_API Act _items(Frame& f, const Result* below);

            SGCL_API Act _contains(Frame& f, const Result* below);

            // --- objects ---
            SGCL_API Act _objects(Frame& f);

            // maxProperties, minProperties, required, dependentRequired: nothing that recurses
            SGCL_API SGCL_NOINLINE bool _object_counts(Frame& e);

            // properties, patternProperties and additionalProperties: the
            // properties the first two match are no additional ones
            SGCL_API Act _properties(Frame& f, const Result* below);

            SGCL_API Act _pattern_properties(Frame& f, const Result* below);

            SGCL_API Act _additional_properties(Frame& f, const Result* below);

            // A property properties or patternProperties matched, kept for
            // additionalProperties and the annotations when one reads it
            SGCL_API void _matched(Frame& f, const string& key);

            // The properties matched here are the level's evaluated ones
            // (for unevaluatedProperties)
            SGCL_API void _evaluated(Frame& f);

            SGCL_API Act _property_names(Frame& f, const Result* below);

            SGCL_API Act _dependent_schemas(Frame& f, const Result* below);

            // --- unevaluated: after every other keyword of this schema ---
            SGCL_API Act _unevaluated(Frame& f);

            SGCL_API Act _unevaluated_items(Frame& f, const Result* below);

            SGCL_API Act _unevaluated_properties(Frame& f, const Result* below);
        };
    }

    inline json_schema::json_schema(string_view text)
    : json_schema(parse(text).value()) {
    }
}

// json_schema::of<T>: the schema of a described type
#include <sgcl/encoding/detail/json_schema_of.h>   // IWYU pragma: export (json_schema::of<T>, declared here: one API)

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::encoding::json_schema) == 8);
    static_assert(alignof(sgcl::encoding::json_schema) == 8);
}
#endif
// ABI layout end
