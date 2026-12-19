//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The library's own (src/, never installed): the object files a
// stacktrace's DWARF is found in. Mach-O (Apple's published format:
// <mach-o/loader.h>, <mach-o/nlist.h>, <mach-o/reloc.h>, <mach-o/fat.h> as
// documented; the structures are read here by their offsets, the system's
// headers are not used) and ELF (the System V ABI, gABI chapters 4 and 5),
// 64-bit, little-endian: their DWARF sections, a Mach-O's UUID, the base
// address of its __TEXT, its debug map (the N_OSO and N_FUN stabs of a
// program linked without dsymutil), its symbols, the relocations of a
// relocatable object's DWARF; an ELF's build id and .gnu_debuglink, its
// compressed sections. Every offset and size is checked against the file:
// a section that does not lie inside it is not taken.
#pragma once

#include <src/core/stacktrace/dwarf.h>
#include <sgcl/core/detail/api.h>   // SGCL_API

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

namespace sgcl::inline v1::detail::object {
    struct Bytes {
        const uint8_t* data = nullptr;
        size_t size = 0;
    };

    // The CPU of a Mach-O slice
    inline constexpr uint32_t CpuArm64 = 0x0100000c;
    inline constexpr uint32_t CpuX86_64 = 0x01000007;

    // One function of a debug map: its address in the program, its size,
    // its name (the symbol to look up in the object file)
    struct MapFunction {
        uint64_t address;
        uint64_t size;
        std::string_view name;
        uint32_t object;   // its object file: an index of DebugMap::objects
    };

    struct DebugMap {
        std::vector<std::string_view> objects;   // the N_OSO paths
        std::vector<MapFunction> functions;      // sorted by address
    };

    // A section of the file by its name (Mach-O's sectname is up to 16
    // bytes; ELF's names with their leading dot)
    struct SectionInfo {
        std::string_view name;
        std::string_view segment;   // Mach-O only
        uint64_t address = 0;
        uint64_t offset = 0;
        uint64_t size = 0;
        uint64_t relocation_offset = 0;   // Mach-O's reloff, ELF's index of its .rela section
        uint64_t relocation_count = 0;
        bool compressed = false;          // ELF's SHF_COMPRESSED
        uint32_t index = 0;               // the section's number (Mach-O: 1-based ordinal; ELF: its index)
    };

    // A symbol of the file's table, in the table's order (relocations name
    // them by their index): Mach-O's stabs included
    struct Symbol {
        std::string_view name;
        uint64_t value = 0;
        uint8_t type = 0;
        uint16_t section = 0;
    };

    enum class Kind { none, macho, elf };

    // What the readers find in one file (or one slice of a fat file)
    struct File {
        Kind kind = Kind::none;
        Bytes bytes;                 // the slice
        uint32_t file_type = 0;      // Mach-O's MH_EXECUTE, MH_OBJECT...; ELF's e_type
        uint32_t cpu = 0;
        bool has_uuid = false;
        uint8_t uuid[16] = {};
        uint64_t text_address = 0;   // Mach-O's __TEXT vmaddr; ELF: 0 (dl_iterate_phdr gives the bias)
        std::vector<SectionInfo> sections;
        std::vector<Symbol> symbols;
        DebugMap map;
        std::string_view build_id;   // ELF: NT_GNU_BUILD_ID's bytes
        std::string_view debuglink;  // ELF: .gnu_debuglink's file name
    };

    // The file read: Mach-O (thin, or the slice of `cpu` in a fat file) or
    // ELF; kind none when it is neither, or malformed
    File read_file(Bytes bytes, uint32_t cpu);

    // A section's bytes made by decompression, and what keeps them (the
    // library's vector in a box: managed memory held from unmanaged), its
    // one owner: the box in plain memory, which a move of the section
    // hands over without moving the bytes, and the function that deletes
    // it (this header names no type of the library)
    struct OwnedSection {
        using Keep = std::unique_ptr<const void, void (*)(const void*) noexcept>;

        const uint8_t* data = nullptr;
        size_t size = 0;
        Keep keep{nullptr, +[](const void*) noexcept {}};
    };

    // The decompressed bytes of an ELF compressed section's data (after its
    // header): kind 1 zlib, 2 zstd; false when they cannot be had or are not
    // `size` bytes
    struct Inflate {
        bool (*call)(int kind, Bytes data, uint64_t size, OwnedSection& out) = nullptr;
    };

    // What all the compressed sections of one file may decompress to: the
    // stacktrace cache's whole budget
    inline constexpr uint64_t MaxInflate = uint64_t(64) << 20;

    // The DWARF sections of a file (the Mach-O __DWARF segment's, ELF's
    // .debug_*), with the relocations of a relocatable object resolved into
    // `relocations` (which the sections point into, one run per section): a
    // section's relocation table taken once, never one whose bytes another
    // section's table took already (an ELF .rela section of each section, the
    // first that names it), so that the relocations are at most one per 8
    // bytes of the file; a compressed ELF section through `inflate` into
    // `owned`, all of them together at most `inflate_limit` bytes
    bool dwarf_sections(const File& f, dwarf::Sections& out, std::vector<dwarf::Relocation>& relocations,
                        std::vector<OwnedSection>& owned, Inflate inflate, uint64_t inflate_limit = MaxInflate);

    // compress's zlib and zstd, as the stacktrace's reader takes them. core
    // is below compress (RULES §4 "Placement"), so compress installs them
    // here at its static initialisation when a program links them
    // (src/compress/stacktrace_hooks.cpp, which sgcl/compress/compress.h
    // references); without them `call` is null, and a compressed section is
    // not read: no file and line from it, as for a section past the budget
    using SectionDecompress = bool (*)(int kind, Bytes data, uint64_t size, OwnedSection& out);

    SGCL_API void set_section_decompress(SectionDecompress f) noexcept;

    // The installed one, or nullptr
    SGCL_API SectionDecompress section_decompress() noexcept;

    // The reader's decompression: the installed one, null without it
    Inflate library_inflate() noexcept;

    // A symbol of the file by its name (an object file's, for a debug
    // map's function); nullptr when there is none
    const Symbol* find_symbol(const File& f, std::string_view name);

    // The host's CPU for the Mach-O slices
    uint32_t host_cpu() noexcept;
}
