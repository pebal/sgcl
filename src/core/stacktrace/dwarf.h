//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The library's own (src/, never installed): the DWARF a stacktrace's
// source_file and source_line are read from (DWARF 2 to 5, the DWARF 5
// standard, dwarfstd.org): the compile units' address ranges (.debug_info's
// unit headers and their first entry, .debug_abbrev, .debug_ranges,
// .debug_rnglists, .debug_addr, .debug_str_offsets) and the line programs
// (.debug_line, .debug_line_str, .debug_str), run to rows of address, file
// and line. The data is read from files an attacker may have placed: every
// offset and length is checked against its section, a LEB128 takes at most
// 10 bytes, a line program runs at most 4 operations per byte of its own,
// an abbreviation table holds codes up to 65535, and no entry is read below
// a unit's first (the units' children are skipped by the unit's length: no
// nesting is walked). Nothing is copied: the readers take views of the
// sections as the file mapping holds them.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace sgcl::inline v1::detail::dwarf {
    // A section's bytes, as mapped; and the addresses its relocations set
    // (an object file's .o, whose DWARF names its symbols' places through
    // relocations): the value at each offset, sorted by offset
    struct Relocation {
        uint64_t offset;
        uint64_t value;
    };

    struct Section {
        const uint8_t* data = nullptr;
        size_t size = 0;
        const Relocation* relocations = nullptr;
        size_t relocation_count = 0;
    };

    struct Sections {
        Section info, abbrev, line, line_str, str, str_offsets, addr, ranges, rnglists;
    };

    // A bounded reader of one section (little-endian, as every target the
    // library reads: arm64, x86-64): a read past the end returns 0 and
    // leaves the reader failed, never reads out of the section
    class Cursor {
    public:
        Cursor() = default;

        Cursor(const Section& s, uint64_t offset = 0) noexcept;

        bool ok() const noexcept { return _ok; }
        uint64_t offset() const noexcept { return _at; }
        uint64_t size() const noexcept { return _section.size; }
        bool at_end() const noexcept { return _at >= _section.size; }
        void fail() noexcept { _ok = false; }

        uint8_t u8() noexcept;
        uint16_t u16() noexcept;
        uint32_t u24() noexcept;
        uint32_t u32() noexcept;
        uint64_t u64() noexcept;
        uint64_t uleb() noexcept;   // at most 10 bytes, a longer one fails
        int64_t sleb() noexcept;
        uint64_t sized(unsigned bytes) noexcept;   // 1, 2, 3, 4 or 8 bytes
        uint64_t address(unsigned bytes) noexcept;   // a relocated value where the section has one
        std::string_view cstr() noexcept;   // up to the NUL, which must be in the section
        void skip(uint64_t n) noexcept;
        void seek(uint64_t offset) noexcept;

        // An initial length: 4 bytes, or 0xffffffff and 8 (64-bit DWARF)
        uint64_t initial_length(bool& dwarf64) noexcept;

        // An offset of 4 or 8 bytes
        uint64_t offset_field(bool dwarf64) noexcept {
            return dwarf64 ? u64() : u32();
        }

    private:
        Section _section;
        uint64_t _at = 0;
        bool _ok = true;
    };

    // The string at an offset of a string section: empty when out of it
    std::string_view string_at(const Section& s, uint64_t offset) noexcept;

    // The work a reader may do: operations counted against a budget fixed
    // from the bytes it reads (4 per byte of a line program)
    struct Budget {
        uint64_t left = 0;

        bool spend(uint64_t n = 1) noexcept {
            if (left < n) {
                left = 0;
                return false;
            }
            left -= n;
            return true;
        }
    };

    // One compile unit: what its first entry says
    struct Unit {
        uint64_t info_offset = 0;   // of the unit header in .debug_info
        uint16_t version = 0;
        uint8_t address_size = 8;
        bool dwarf64 = false;
        bool has_line = false;
        uint64_t line_offset = 0;   // DW_AT_stmt_list
        std::string_view name;      // DW_AT_name
        std::string_view comp_dir;  // DW_AT_comp_dir
        uint64_t str_offsets_base = 0;
        uint64_t addr_base = 0;
        uint64_t rnglists_base = 0;
    };

    // An address range [low, high) of a unit (its index in the units)
    struct Range {
        uint64_t low;
        uint64_t high;
        uint32_t unit;
    };

    // The units of .debug_info, and the ranges of their code, sorted by
    // address, without overlaps (a range that overlaps one before it is cut
    // to what lies past it). A range list several units name is read for the
    // first of them only. False when the section is malformed past its
    // first units (those read are kept)
    bool read_units(const Sections& s, std::vector<Unit>& units, std::vector<Range>& ranges, Budget& budget);

    // A row of a line table: an address and the file and line its code
    // came from; a row with line 0 and file EndFile ends a sequence (the
    // address past its code). 16 bytes a row
    struct LineRow {
        uint64_t address;
        uint32_t file;
        uint32_t line;
    };

    inline constexpr uint32_t EndFile = 0xffffffffu;

    // The file names of a line program: the directory's index and the name
    struct LineFile {
        std::string_view name;
        uint64_t directory = 0;
    };

    // A sequence of rows: the address it starts at, its first row and its
    // EndFile row
    struct Sequence {
        uint64_t low;
        uint32_t first;
        uint32_t end;
    };

    struct LineTable {
        uint16_t version = 0;
        std::vector<std::string_view> directories;
        std::vector<LineFile> files;
        std::vector<LineRow> rows;            // sequence by sequence, each ascending, each ending with an EndFile row
        std::vector<Sequence> sequences;      // sorted by their low address
        bool over = false;                    // stopped at max_bytes (read_line_table)
    };

    // The line program at `offset` of .debug_line run to its rows (the unit
    // gives the string bases of DWARF 5's forms and the comp_dir of the
    // older versions). A sequence whose addresses go backwards is dropped;
    // false when the program is malformed or the table would hold more than
    // max_bytes (the rows of the sequences ended before that are kept). A
    // count of file or directory entries is held to the bytes its entry
    // formats take, an entry of no bytes refused
    bool read_line_table(const Sections& s, uint64_t offset, const Unit* unit, LineTable& out, Budget& budget, size_t max_bytes = SIZE_MAX);

    // The row whose code holds `address`: the last row at or before it in a
    // sequence that goes past it; nullptr when none does
    const LineRow* find_row(const LineTable& t, uint64_t address) noexcept;

    // The file's path: its directory joined to its name (absolute names as
    // they are; DWARF 4's directory 0 and a relative directory under the
    // unit's comp_dir)
    std::string file_path(const LineTable& t, uint32_t file, std::string_view comp_dir);
}
