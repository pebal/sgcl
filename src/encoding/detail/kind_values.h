//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): a value of a document read as
// the protocols of the library read it, by its kind. A document's
// conversions (mixin::document_ops, DESIGN 857) convert wherever a cast
// exists — "8080".as_int() is 8080, 1.5 is 1, true is 1, a number is a
// boolean — while its questions is_x() ask the kind; a protocol whose field
// is a JSON or CBOR number or boolean (JOSE, COSE, ACME, OAuth, JSON-RPC,
// NATS, TLS-RPT, Avro, a protobuf's JSON) takes the kind it names and
// nothing else, as it did before DESIGN 785: a number of the kind (is_x())
// and its value. nullopt for any other kind or a value the type does not
// hold exactly. An integer of CBOR (and of
// MessagePack, read as cbor) is of its integer kind, major types 0 and 1:
// a float of a whole value (1.0) is no integer there (COSE's labels and
// values, RFC 9052 section 7; WebAuthn's alg); a JSON number has no such
// kind, and 1.0 is the integer 1, as json read it before.
#include <sgcl/core/aliases.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/encoding/family.h>

#include <concepts>
#include <cstdint>

namespace sgcl::inline v1::encoding {
    class cbor;
}

namespace sgcl::inline v1::encoding::detail {
    // The format's integer kind, where it has one apart from its floats
    template<class D>
    bool integer_kind(const D& v) noexcept {
        if constexpr (std::same_as<D, cbor>) {
            return v.type() == D::kind::integer;
        } else {
            return v.value_kind() == encoding::value_kind::number;
        }
    }

    template<class D>
    optional<int64_t> number_int(const D& v) noexcept {
        if (!integer_kind(v) || !v.is_int()) {
            return nullopt;
        }
        return v.as_int();
    }

    template<class D>
    optional<uint64_t> number_uint(const D& v) noexcept {
        if (!integer_kind(v) || !v.is_uint()) {
            return nullopt;
        }
        return v.as_uint();
    }

    template<class D>
    optional<double> number_double(const D& v) noexcept {
        if (v.value_kind() != encoding::value_kind::number || !v.is_double()) {
            return nullopt;
        }
        return v.as_double();
    }

    template<class D>
    optional<bool> boolean_of(const D& v) noexcept {
        if (v.value_kind() != encoding::value_kind::boolean) {
            return nullopt;
        }
        return v.as_bool();
    }

    template<class D>
    optional<string> string_of(const D& v) {
        if (!v.is_string()) {
            return nullopt;
        }
        return v.as_string();
    }

    // A string node's characters, else the fallback (the form the document
    // classes had as as_string(fallback) before DESIGN 857)
    template<class D>
    string string_or(const D& v, const string& fallback = string()) {
        return v.is_string() ? v.as_string() : fallback;
    }

    // A byte string's bytes (a cbor's: of an extension too)
    template<class D>
    optional<slice<const byte>> byte_string_of(const D& v) noexcept {
        if (!v.is_bytes()) {
            return nullopt;
        }
        return v.as_bytes();
    }
}
