//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/tracked_ptr.h>
#include <sgcl/net/dns.h>
#include <src/net/detail/dns_message.h>
#include <src/net/dns_server/detail/rdata.h>
#include <sgcl/core/vector.h>
#include <sgcl/net/dns_server/blocklist.h>

#include <cstddef>
#include <cstdint>
#include <string_view>

// The blocklist's insides: its entries in one open-addressed table of the
// hashes of their lowercased wire names, each with the kinds it is (a name
// exactly, the name and everything under it, only what is under it, the
// exceptions of the first two), the lines as written in one arena for
// match(): a line kept once, whatever the number of its names (a hosts
// line of many names), each entry its offset and size. A lookup hashes
// each suffix of the name, the name itself first, one probe a label.
namespace sgcl::inline v1::net::detail {
    // The most bytes the arenas of names and of lines hold, their offsets
    // 32 bits: a line whose entries would pass it is refused and counted in
    // invalid(). A test lowers it to reach the refusal (one definition, in
    // the library)
    SGCL_API extern constinit uint64_t blocklist_arena_max;

    // Where the lines' arena holds a line once an entry of it has needed
    // it: what the line's other entries share
    struct BlocklistLine {
        uint32_t at = 0;
        bool kept = false;
    };

    namespace block_kind {
        inline constexpr uint8_t exact = 1;            // "ads.example.com", a hosts line
        inline constexpr uint8_t subtree = 2;          // "||example.com^"
        inline constexpr uint8_t under = 4;            // "*.example.com"
        inline constexpr uint8_t allow_exact = 8;      // "@@example.com"
        inline constexpr uint8_t allow_subtree = 16;   // "@@||example.com^"
        inline constexpr uint8_t blocks = exact | subtree | under;
    }

    struct BlocklistData {
        struct Entry {
            uint64_t hash = 0;
            uint32_t name_at = 0;      // the lowercased wire name in names
            uint16_t name_size = 0;
            uint8_t kinds = 0;
            uint32_t text_at[3] = {};    // the line that made the block entry, the exact one, the exception (by kind group)
            uint32_t text_size[3] = {};  // 0: none (a line kept is never empty); 32 bits cost the entry nothing (40 B either way)
        };

        // the list's entries, index, names and lines in managed memory, as the
        // state that holds them: a list replaced is counted by the
        // collector's trigger until the sweep takes it (DESIGN 886)
        vector<Entry> entries;
        vector<uint32_t> slots;        // entry + 1, 0 empty
        vector<uint8_t> names;
        vector<char> texts;
        size_t blocks = 0;
        size_t exceptions = 0;
        size_t invalid = 0;
        uint8_t action = 0;            // dns::blocklist::action
        uint32_t ttl = 10;

        SGCL_API int64_t find(const uint8_t* lower, size_t size, uint64_t h) const noexcept;

        SGCL_API void grow();

        // An entry of the name (lowercased wire) and kind, the line kept for
        // match(): appended to texts by the first entry that needs it, shared
        // by the line's other entries. False, nothing added, when the names or
        // the lines would pass blocklist_arena_max
        SGCL_API bool add(const DnsName& lower, uint8_t kind, std::string_view text, BlocklistLine& line);

        // Whether the name (lowercased wire) is blocked: the entry that blocks
        // it (its line in `line`), -1 when none does or an exception allows it
        SGCL_API int64_t lookup(const DnsName& lower, std::string_view* line = nullptr) const noexcept;
    };

    // A hosts file's lines of its own (every hosts file starts with them): no entries
    inline bool block_preamble(std::string_view n) noexcept {
        return dns_ascii_iequal(n, "localhost") || dns_ascii_iequal(n, "localhost.localdomain") || dns_ascii_iequal(n, "local") ||
               dns_ascii_iequal(n, "broadcasthost") || (n.size() > 4 && dns_ascii_iequal(n.substr(0, 4), "ip6-")) || n == "0.0.0.0";
    }

    // A list's name: lowercased wire form; a name outside ASCII through
    // IDNA (UTS 46); false for one that is no name
    SGCL_API bool block_name(std::string_view text, DnsName& out);

    // One line of a list into the data; false when it takes no form (counted invalid by the caller)
    SGCL_API bool block_line(std::string_view line, BlocklistData& d);

    SGCL_API void block_text(std::string_view text, BlocklistData& d);

    // ------------------------------------------------------------ dns::blocklist's state (sgcl/net/dns_server/blocklist.h)
    struct BlocklistAccess {
        static const tracked_ptr<BlocklistData>& data(const dns::blocklist& b) noexcept {
            return b._d;
        }
    };
}
