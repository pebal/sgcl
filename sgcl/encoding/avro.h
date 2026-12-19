//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/json.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>
#include <type_traits>

// Apache Avro 1.12: schemas (their Parsing Canonical Form and CRC-64-AVRO
// fingerprint), a datum in the binary and the JSON encodings, a datum
// written with one schema read as another (schema resolution), single
// object encoding. The object container files are office's (avro_file.h).
namespace sgcl::inline v1::encoding {
    class avro_schema;
    struct avro_options;

    namespace detail {
        struct AvroSchemaData;   // src/encoding/detail/avro_schema.h (the library's alone)

        // The typed forms' bodies, compiled once: a value through its type's
        // operations and the call's view, against a schema's root
        SGCL_API vector<byte> avro_encode_value(const void* value, const ValueOps* ops, CallView view, const avro_schema& s);
        SGCL_API expected<void, error> avro_decode_value(void* value, const ValueOps* ops, CallView view, span<const byte> data, const avro_schema& writer,
                                                         const avro_schema* reader, const avro_options& o);
        SGCL_API avro_schema avro_schema_of(const void* probe, const ValueOps* ops, CallView view, std::string_view name);

        // A container's records read one after another (office::avro_file_reader):
        // the bytes of its blocks so far, and what its records took of what they
        // allow (items of no bytes, values walked), so that the records share one
        // bound and not each its own
        struct AvroWork {
            uint64_t bytes = 0;
            uint64_t zero_items = 0;
            uint64_t visits = 0;
        };

        // A resolution's plan (src/encoding/avro.cpp): the pairs of the
        // writer's and the reader's types a datum reached, each checked once,
        // kept for the next datum (a container's records)
        struct AvroPlan;
        SGCL_API tracked_ptr<AvroPlan> avro_plan(const avro_schema& writer, const avro_schema& reader);

        // The same at the start of data, more after it (a container's block
        // of records): the bytes the datum took; with a reader, plan (of
        // avro_plan(writer, *reader)) reused, else one made for the datum
        SGCL_API expected<size_t, error> avro_decode_prefix(void* value, const ValueOps* ops, CallView view, span<const byte> data, const avro_schema& writer,
                                                            const avro_schema* reader, const avro_options& o, AvroPlan* plan = nullptr, AvroWork* work = nullptr);
        SGCL_API expected<pair<json, size_t>, error> avro_json_prefix(span<const byte> data, const avro_schema& writer, const avro_options& o,
                                                                      AvroWork* work = nullptr);
    }

    // A schema: parsed from its JSON, or made from a type's view.
    // Immutable, a handle of one word; named types are resolved once, when
    // it is made
    class avro_schema {
    public:
        avro_schema() noexcept = default;

        SGCL_API static expected<avro_schema, error> parse(const string& json_text);

        // The same, throwing bad_expected_access<encoding::error> with
        // parse's error for a text that is no schema
        SGCL_API explicit avro_schema(const string& json_text);

        // The schema of T's view: a record named name (T's own name when
        // empty) of its readable entries, the schema of what encode writes
        // through the view (a value a view gives a value form the type of
        // its getter's value; a record whose view has no named entries that
        // type at its place, at the top too); std::invalid_argument for an
        // entry Avro has no type for (a variant, a tuple, a json) and for
        // types nested past 64 levels (a value form a level)
        template<class T>
        static avro_schema of(const mapper_view<T>& v = mapper_view<T>(), string_view name = {}) {
            static_assert(std::is_default_constructible_v<T>, "avro_schema::of<T>: T needs a default constructor (its view is read from one)");
            T probe{};
            return detail::avro_schema_of(std::addressof(probe), sgcl::detail::value_ops<T>(), sgcl::detail::MapperAccess::call(v), name);
        }

        // The Parsing Canonical Form (spec, "Parsing Canonical Form for Schemas")
        SGCL_API string canonical() const;

        // CRC-64-AVRO of the canonical form (spec, "Schema Fingerprints");
        // SHA-256 or MD5 are crypto's over canonical()
        SGCL_API uint64_t fingerprint() const noexcept;

        // The schema's JSON, as it was given (or made)
        SGCL_API string to_string() const;

        // The full name of a named type at the root ("org.example.User"); empty otherwise
        SGCL_API string full_name() const;

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return bool(_s);
        }

    private:
        friend struct detail::AvroSchemaData;
        tracked_ptr<const detail::AvroSchemaData> _s;
    };

    // What decoding accepts
    struct avro_options {
        size_t max_depth = 64;                       // records, arrays, maps and unions inside one another (decode<T>: at most 128)
        uint64_t max_items = uint64_t(1) << 24;      // the elements of one array or map
        uint64_t max_bytes = uint64_t(1) << 28;      // one bytes or string value
    };

    // A datum: encoded and decoded, typed through a mapper or as a json
    struct avro {
        // A value of T in the binary encoding of s. Its view is checked
        // against the schema as it is walked: a mismatch (a text where s
        // has an int, an empty optional where s has no null) is
        // std::invalid_argument naming the field. A value a view gives a
        // value form is written as its getter gives it (an entry's view over
        // that entry's values, in its containers). The program's code the
        // walk runs (a getter, a to_text, a describe, a program's own
        // container) that changes a container or an optional the walk is
        // inside is std::logic_error. Not caught: an element erased from its
        // own set, list or map (a flat_set's aside) while it is written, or
        // that container cleared or assigned then, is read after it was
        // destroyed: the library's iteration of those containers hands out
        // an element with no owner; it stands until that iteration keeps
        // its element (DESIGN 1521)
        template<class T>
        static vector<byte> encode(const T& value, const avro_schema& s, const mapper_view<T>& v = mapper_view<T>()) {
            return detail::avro_encode_value(std::addressof(value), sgcl::detail::value_ops<T>(), sgcl::detail::MapperAccess::call(v), s);
        }

        // A value of T from the binary encoding of writer, a value form's
        // setter given its value read by the schema's type. The program's
        // code the walk runs (a setter, a from_text, a describe, a
        // program's own container) that empties an optional the walk reads
        // into, or changes what holds it, is std::logic_error before another
        // field is read into it. Not caught: a text value whose own
        // from_text destroys an object that holds the value's place (its
        // optional, an optional or a pointer's object above the record it
        // lies in, a container's element above it) is assigned into the
        // destroyed place (the library sets the place as soon as from_text
        // returns), the logic_error coming after it; it stands until that
        // setting lets the walk look between the two (DESIGN 1521)
        template<class T>
        static expected<T, error> decode(span<const byte> data, const avro_schema& writer, const mapper<T>& m = mapper<T>(), const avro_options& o = {}) {
            static_assert(std::is_default_constructible_v<T>, "avro::decode<T>: T needs a default constructor");
            T value{};
            auto r = detail::avro_decode_value(std::addressof(value), sgcl::detail::value_ops<T>(), sgcl::detail::MapperAccess::call(m), data, writer, nullptr, o);
            if (!r) {
                return unexpected<error>(r.error());
            }
            return value;
        }

        // Written with writer, read as reader (spec, "Schema Resolution");
        // the program's code and its limit as in the decode above
        template<class T>
        static expected<T, error> decode(span<const byte> data, const avro_schema& writer, const avro_schema& reader, const mapper<T>& m = mapper<T>(),
                                         const avro_options& o = {}) {
            static_assert(std::is_default_constructible_v<T>, "avro::decode<T>: T needs a default constructor");
            T value{};
            auto r = detail::avro_decode_value(std::addressof(value), sgcl::detail::value_ops<T>(), sgcl::detail::MapperAccess::call(m), data, writer, &reader, o);
            if (!r) {
                return unexpected<error>(r.error());
            }
            return value;
        }

        // A json in the JSON encoding of s (records as objects, a union's
        // value as {"type": value} or null, bytes and fixed as strings of
        // code points 0-255) in the binary encoding; type_mismatch at the
        // path where it does not match
        SGCL_API static expected<vector<byte>, error> encode_json(const json& value, const avro_schema& s);

        // The binary encoding of writer as a json of the JSON encoding
        SGCL_API static expected<json, error> decode_json(span<const byte> data, const avro_schema& writer, const avro_options& o = {});

        // Written with writer, read as reader: a json of the reader's JSON encoding
        SGCL_API static expected<json, error> decode_json(span<const byte> data, const avro_schema& writer, const avro_schema& reader,
                                                          const avro_options& o = {});

        // The same as JSON text
        SGCL_API static expected<string, error> to_json_text(span<const byte> data, const avro_schema& writer);

        // Single object encoding: C3 01, the schema's fingerprint (8 bytes,
        // little-endian), the datum
        SGCL_API static vector<byte> single_object(span<const byte> datum, const avro_schema& s);

        // A single object's fingerprint and its datum (a view of message)
        SGCL_API static expected<pair<uint64_t, slice<const byte>>, error> split_single_object(const slice<const byte>& message) noexcept;

        // Whether data of writer can be read as reader: the resolution's
        // rules checked on the schemas alone; the first reason why not
        SGCL_API static expected<void, string> can_read(const avro_schema& reader, const avro_schema& writer);
    };
}
