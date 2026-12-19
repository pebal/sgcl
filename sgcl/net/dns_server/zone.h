//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/dns.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::net {
    namespace detail {
        struct ZoneData;     // src/net/dns_server/detail/zone_index.h (the library's alone)
        struct ZoneAccess;   // src/net/dns_server/detail/zone_index.h

        // dns::zone::options, defined here: a default member initializer of a
        // nested struct is not usable in the enclosing class's default arguments
        struct ZoneOptions {
            size_t max_generated = 65536;   // the records $GENERATE makes in a file and its $INCLUDEs together, and the names above their owners
        };
    }

    // A zone (RFC 1034 §4.2): the records under one origin, down to the cuts
    // where it delegates, with the SOA at its apex. Immutable: a change makes
    // a new version (apply), so a server answers from a version whole and a
    // transfer streams one. A handle of one word: copies share the version
    class dns::zone {
    public:
        // None: every operation but operator bool and == throws std::logic_error
        zone() noexcept = default;

        // How a master file is read: the records $GENERATE may make in it and
        // its $INCLUDEs together (65536, BIND's limit), each new name above a
        // record's owner counted as one more; lower for untrusted text
        using options = detail::ZoneOptions;

        // The zone of the records, names relative to the origin; an SOA is made
        // when none is given (origin. 3600 SOA origin. hostmaster.origin. 1 3600
        // 600 86400 3600: a zone of local names); invalid_argument with the
        // record's index and the reason for a bad one
        SGCL_API zone(string_view origin, const vector<record>& records);

        // A master file's text; the origin from the argument, else $ORIGIN,
        // else the first record's owner; net::errc::malformed_zone with the
        // line and the reason
        SGCL_API static expected<zone, io::error> parse(string_view text, string_view origin = {}, const options& o = {});

        // A master file on disk, its $INCLUDEs relative to it
        // `load(...)` on this thread, `co_await async_load(...)` in a task
        SGCL_API static expected<zone, io::error> load(string_view path, string_view origin = {}, const options& o = {});

        SGCL_API static async::task<expected<zone, io::error>> async_load(string path, string origin = {}, options o = {}) noexcept;

        // The origin, absolute ("example.com.")
        SGCL_API string origin() const;

        // The SOA's serial
        SGCL_API uint32_t serial() const;

        // The records (the SOA counted)
        SGCL_API size_t size() const;

        // Every record in canonical order (RFC 4034 §6.1), names absolute
        SGCL_API vector<record> records() const;

        // The RRset of the name (absolute, or relative to the origin) and the type; empty when none
        SGCL_API vector<record> find(string_view name, dns::type t) const;

        // A master file of the version: $ORIGIN, then a line per record, its
        // names relative to the origin ("@" the origin, absolute outside it),
        // a record of the owner before it with a blank owner (RFC 1035 §5.1)
        SGCL_API string to_string() const;

        // What apply changes: the records taken out (each one exact: name,
        // type, data; its TTL ignored), the records put in, the new serial
        // (0: the current one plus one, RFC 1982); names relative to the origin
        struct changes {
            vector<record> remove;
            vector<record> add;
            uint32_t serial = 0;
        };

        // A new version with the changes; net::errc::malformed_zone for a
        // record out of the zone, one to remove that is not there, CNAME beside
        // other data...; this version unchanged
        SGCL_API expected<zone, io::error> apply(const changes& c) const;

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return (bool)_z;
        }

        // The same version
        SGCL_INLINE_HOT friend bool operator==(const zone& a, const zone& b) noexcept {
            return a._z == b._z;
        }

    private:
        friend struct detail::ZoneAccess;
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT zone(sgcl::detail::FromWord, const tracked_ptr<detail::ZoneData>& w) noexcept
        : _z(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::ZoneData>& _handle_word() noexcept {
            return _z;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::ZoneData>& _handle_word() const noexcept {
            return _z;
        }

        tracked_ptr<detail::ZoneData> _z;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::dns::zone) == 8);
    static_assert(alignof(sgcl::net::dns::zone) == 8);
    static_assert(sizeof(sgcl::net::dns::zone::changes) == 56);
    static_assert(alignof(sgcl::net::dns::zone::changes) == 8);
    static_assert(sizeof(sgcl::net::detail::ZoneOptions) == 8);
    static_assert(alignof(sgcl::net::detail::ZoneOptions) == 8);
}
#endif
// ABI layout end
