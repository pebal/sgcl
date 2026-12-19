//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/family.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/family.h>
#include <sgcl/net/mixin/field_map.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace sgcl::inline v1::net::grpc {
    namespace detail {
        // A key of metadata (PROTOCOL-HTTP2: Custom-Metadata): 0-9 a-z _ - .,
        // lower case; one the program writes in capitals is taken lower.
        // Checks the key (invalid_argument for an empty one or a byte outside
        // the alphabet, A-Z taken as a-z) and answers whether it has a
        // capital: a key without one is stored as the caller's string itself
        // (no copy), one with capitals as lowered_metadata_key's string
        // (DESIGN 990)
        SGCL_API bool metadata_key_has_capitals(std::string_view name);

        // The lowered form of a key with capitals, a new string made once
        SGCL_API string lowered_metadata_key(std::string_view name);

        // A key ending in -bin, its letters in either case (a key in capitals
        // is tested before it is lowered)
        SGCL_INLINE_HOT bool binary_key(std::string_view k) noexcept {
            const size_t n = k.size();
            return n > 4 && k[n - 4] == '-' && (uint8_t(k[n - 3]) | 0x20) == 'b' && (uint8_t(k[n - 2]) | 0x20) == 'i' && (uint8_t(k[n - 1]) | 0x20) == 'n';
        }

        // A value of a key that is not -bin: printable ASCII, the space included
        SGCL_API void check_metadata_value(std::string_view v);

        // A -bin value read: base64 with its padding or without, as the
        // protocol lets a sender choose
        SGCL_API optional<vector<byte>> decode_binary(std::string_view text);

        struct MetadataAccess;
    }

    // The metadata of a call: the fields of its head (and of its trailer),
    // keys and values as gRPC has them. A key is lower case (one given in
    // capitals is taken lower), of 0-9 a-z _ - .; a key that ends in -bin
    // carries bytes, base64 on the wire (written without padding, read
    // either way), which add_binary and binary give as they are. A value,
    // as Go's metadata.MD, in the order added, several to a key. A value
    // of the library: a copy is a copy.
    //
    // The keys the protocol keeps for itself (grpc-*, content-type, te,
    // and a key that begins with ':') are not sent from a program's
    // metadata, and are not given to it from a call's
    class metadata
    : public net::mixin::field_map<metadata> {
    public:
        using families = sgcl::families<net::family::field_map>;

        metadata() noexcept = default;

        // A value appended to the key's; invalid_argument for a key outside
        // the alphabet, a -bin key (add_binary), or a value outside
        // printable ASCII
        SGCL_API metadata& add(const string& key, const string& value);

        // The key's values replaced by this one
        SGCL_API metadata& set(const string& key, const string& value);

        // Bytes under a key that ends in -bin
        SGCL_API metadata& add_binary(const string& key, span<const byte> value);

        SGCL_API metadata& set_binary(const string& key, span<const byte> value);

        // The first value of the key, nullopt when there is none (for a
        // -bin key, its base64 as it came)
        SGCL_API optional<string> get(string_view key) const;

        vector<string> get_all(string_view key) const {
            return _fields.get_all(key);
        }

        // The first value of a -bin key as bytes; nullopt when there is
        // none, or it is not base64
        SGCL_API optional<vector<byte>> binary(string_view key) const;

        bool contains(string_view key) const noexcept {
            return _fields.contains(key);
        }

        SGCL_API metadata& erase(string_view key) noexcept;

        // empty(): mixin::field_map
        SGCL_INLINE_HOT size_t size() const noexcept {
            return _fields.size();
        }

        // The pairs of key and value in their order (a -bin value in base64)
        SGCL_INLINE_HOT http::headers::iterator begin() const noexcept {
            return _fields.begin();
        }

        SGCL_INLINE_HOT http::headers::iterator end() const noexcept {
            return _fields.end();
        }

    private:
        friend struct detail::MetadataAccess;
        http::headers _fields;
    };

    namespace detail {
        // A key the protocol keeps: never sent from a program's metadata,
        // never given to it from a call's
        SGCL_INLINE_HOT bool reserved_key(std::string_view k) noexcept {
            auto lower_is = [&](std::string_view w) {
                return http::detail::iequal(k, w);
            };
            if (k.empty() || k[0] == ':') {
                return true;
            }
            if (k.size() >= 5 && http::detail::iequal(k.substr(0, 5), "grpc-")) {
                return true;
            }
            return lower_is("content-type") || lower_is("te") || lower_is("content-length") || lower_is("transfer-encoding")
                   || lower_is("connection") || lower_is("host") || lower_is("accept-encoding") || lower_is("content-encoding")
                   || lower_is("x-grpc-web");
        }

        struct MetadataAccess {
            SGCL_INLINE_HOT static http::headers& fields(metadata& m) noexcept {
                return m._fields;
            }

            SGCL_INLINE_HOT static const http::headers& fields(const metadata& m) noexcept {
                return m._fields;
            }

            // The program's fields from a head or a trailer as they came: the
            // keys the protocol keeps left out, the names lower case
            SGCL_API static metadata from(const http::headers& h);

            // Into the fields of a head or a trailer, the reserved keys left out
            SGCL_API static void into(const metadata& m, http::headers& h);
        };
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::grpc::metadata) == 24);
    static_assert(alignof(sgcl::net::grpc::metadata) == 8);
}
#endif
// ABI layout end
