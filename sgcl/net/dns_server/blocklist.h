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
        struct BlocklistData;     // src/net/dns_server/detail/blocklist.h (the library's alone)
        struct BlocklistAccess;   // src/net/dns_server/detail/blocklist.h

        // dns::blocklist::action and ::options, outside the class: a default
        // member initializer of a nested struct is not usable in the
        // enclosing class's default arguments
        enum class BlocklistAction : uint8_t {
            null_address,
            nxdomain,
            refused
        };

        struct BlocklistOptions {
            BlocklistAction blocked = BlocklistAction::null_address;
            uint32_t ttl = 10;   // a blocked answer's TTL, seconds
        };
    }

    // A set of names a server answers as blocked, with their exceptions, in
    // the forms the public lists come in: hosts files ("0.0.0.0 ads.example"),
    // lists of names, AdBlock's DNS rules ("||tracker.example^", exceptions
    // "@@||ok.tracker.example^") and wildcards ("*.example"). Immutable, so a
    // reload is a new list given to the server at once
    // (name_server::set_blocklist). A handle of one word: copies share it
    class dns::blocklist {
    public:
        // How a blocked name is answered: 0.0.0.0 and :: for A and AAAA,
        // NODATA for the other types (Pi-hole's default); NXDOMAIN; REFUSED.
        // Each with EDE 15 Blocked (RFC 8914) and the entry as its text
        using action = detail::BlocklistAction;

        // The action and a blocked answer's TTL in seconds (10)
        using options = detail::BlocklistOptions;

        // Blocks nothing
        SGCL_API blocklist();

        // The entries in the list syntax, one per string; one in no form is counted in invalid()
        SGCL_API explicit blocklist(const vector<string>& entries, const options& o = {});

        // A list's text, its lines in any of the forms (mixed is fine); a line
        // in none of them is skipped and counted in invalid()
        SGCL_API static blocklist parse(string_view text, const options& o = {});

        // Files: one, or several made into one list
        // `load(...)` on this thread, `co_await async_load(...)` in a task
        SGCL_API static expected<blocklist, io::error> load(string_view path, const options& o = {});

        SGCL_API static expected<blocklist, io::error> load(const vector<string>& paths, const options& o = {});

        SGCL_API static async::task<expected<blocklist, io::error>> async_load(string path, options o = {}) noexcept;

        SGCL_API static async::task<expected<blocklist, io::error>> async_load(vector<string> paths, options o = {}) noexcept;

        // Whether the name is blocked: an entry matches it and no exception does
        SGCL_API bool contains(string_view name) const noexcept;

        // The entry that blocks the name, as written ("||tracker.example^");
        // nullopt when it is not blocked
        SGCL_API optional<string> match(string_view name) const;

        // Entries that block
        SGCL_API size_t size() const noexcept;

        // Entries that allow
        SGCL_API size_t exceptions() const noexcept;

        // Lines parse took no form of
        SGCL_API size_t invalid() const noexcept;

        // The same list
        SGCL_INLINE_HOT friend bool operator==(const blocklist& a, const blocklist& b) noexcept {
            return a._d == b._d;
        }

    private:
        friend struct detail::BlocklistAccess;
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT blocklist(sgcl::detail::FromWord, const tracked_ptr<detail::BlocklistData>& w) noexcept
        : _d(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::BlocklistData>& _handle_word() noexcept {
            return _d;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::BlocklistData>& _handle_word() const noexcept {
            return _d;
        }

        tracked_ptr<detail::BlocklistData> _d;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::dns::blocklist) == 8);
    static_assert(alignof(sgcl::net::dns::blocklist) == 8);
    static_assert(sizeof(sgcl::net::detail::BlocklistOptions) == 8);
    static_assert(alignof(sgcl::net::detail::BlocklistOptions) == 4);
}
#endif
// ABI layout end
