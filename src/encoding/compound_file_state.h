//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/encoding/compound_file.h, which the programs see declared only
// (DESIGN 571 point 2), and the name order of [MS-CFB] 2.6.4 both sides use
#include <sgcl/core/aliases.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/compound_file.h>
#include <sgcl/encoding/error.h>
#include <sgcl/io/file.h>
#include <src/core/detail/counted_memory.h>

#include <cstddef>
#include <cstdint>
#include <map>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::encoding::detail {
    // [MS-CFB] 2.1 and 2.6.1: the special sector numbers and stream ids
    inline constexpr uint32_t CfbMaxRegular = 0xFFFFFFFA;
    inline constexpr uint32_t CfbDifSect = 0xFFFFFFFC;
    inline constexpr uint32_t CfbFatSect = 0xFFFFFFFD;
    inline constexpr uint32_t CfbEndOfChain = 0xFFFFFFFE;
    inline constexpr uint32_t CfbFree = 0xFFFFFFFF;
    inline constexpr uint32_t CfbNoStream = 0xFFFFFFFF;
    inline constexpr uint32_t CfbMiniCutoff = 4096;
    inline constexpr uint32_t CfbMiniSector = 64;
    inline constexpr size_t CfbMaxNameUnits = 31;   // 32 UTF-16 units with the terminator

    // A stream's place: its first sector in the FAT or the mini FAT
    struct CfbStream {
        uint64_t size = 0;
        uint32_t start = 0;
        bool mini = false;
        bool storage = false;
    };

    // The order of two paths (UTF-8, '/' between the names) by 2.6.4 level
    // by level: a shorter name (in UTF-16 units) first, then the units
    // uppercased by Unicode's simple mapping (a surrogate as it is); a path
    // that is a prefix of the other first. <0, 0 or >0; `bad` set for a
    // path that is not UTF-8
    int cfb_compare(std::string_view a, std::string_view b, bool& bad) noexcept;

    // The order of cfb_compare for a map of paths (the writer's)
    struct CfbPathLess {
        using is_transparent = void;   // a path looked for as a view: no key made per lookup

        bool operator()(std::string_view a, std::string_view b) const noexcept {
            bool bad = false;
            return cfb_compare(a, b, bad) < 0;
        }
    };

    // A name's UTF-16 units into out (at most CfbMaxNameUnits + 1 kept);
    // the units' count, or SIZE_MAX for a name that is not UTF-8
    size_t cfb_units(std::string_view name, char16_t* out, size_t room) noexcept;
}

namespace sgcl::inline v1::encoding::detail {
    struct CfbData {
        // the source: the caller's bytes (read), the file's own bytes
        // (load), or a file read when asked (open)
        slice<const byte> memory;
        vector<byte> owned;
        optional<io::file> file;
        uint64_t file_size = 0;
        uint32_t shift = 9;                   // sector size 1 << shift
        uint32_t sectors = 0;                 // the sectors the file holds after the header (a partial last one counted)
        // the tables in managed memory, as the state (DESIGN 886)
        vector<uint32_t> fat;                 // one entry a sector of the file
        vector<uint32_t> mini_fat;            // one entry a mini sector of the mini stream
        vector<uint32_t> mini_sectors;        // the mini stream's sectors in order
        uint64_t mini_size = 0;
        compound_file::limits lim;
        slice<const compound_file::entry> entries; // sorted by cfb_compare; a vector's buffer taken over, a slice of them outlives the file (detail::VectorRelease, DESIGN 1069)
        vector<detail::CfbStream> streams;    // beside entries
    };

    struct CfbWriterData {
        struct Node {
            string path;                      // its full path
            uint32_t parent = 0;              // the node of its storage (0: the root)
            bool storage = false;
            vector<byte> data;
        };
        vector<Node> nodes;                   // [0] the root
        // a path's node (the format's order: one name in two cases is one):
        // one entry a node the program adds, beside the node's managed path
        // and data; counted plain memory, the map's nodes and their keys
        // (the writer's state is one the collector destroys; RULES 3.6 e,
        // DESIGN 1418), so that writers let go of with many nodes bring
        // their cycle; 64 bytes an entry, a path past 22 bytes in a block
        // of its own beside it, freed with the writer's state
        // (EncodingCountedHolders.ACompoundFileWritersIndexIsCounted)
        using PathIndex = std::map<sgcl::detail::CountedString, uint32_t, detail::CfbPathLess,
                                   sgcl::detail::CountedAllocator<std::pair<const sgcl::detail::CountedString, uint32_t>>>;
        PathIndex index;
    };
}

namespace sgcl::inline v1::encoding {
    struct compound_file::State : detail::CfbData {
    };

    struct compound_file_writer::State : detail::CfbWriterData {
    };
}

namespace sgcl::inline v1::encoding::detail {
    // The bytes [offset, offset + n) of the file into out; false with e set
    // when the file fails, or holds fewer than n bytes from offset (it ended
    // there, or shrank since it was opened: errc::unexpected_end), no byte
    // made up
    bool cfb_read(const CfbData& s, uint64_t offset, byte* out, size_t n, error& e) noexcept;
}
