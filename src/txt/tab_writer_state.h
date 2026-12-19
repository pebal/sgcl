//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/txt/tab_writer.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/detail/api.h>
#include <sgcl/txt/tab_writer.h>
#include <src/txt/detail/text_out.h>
#include <sgcl/core/detail/byte_class.h>
#include <src/core/detail/counted_memory.h>

#include <array>
#include <cstddef>
#include <string_view>
#include <vector>

namespace sgcl::inline v1::txt {
    namespace detail {
        struct TabCell {
            size_t size = 0;      // bytes of its text in the buffer
            long width = 0;       // columns (an unclosed escape may take it below zero, as in Go)
            bool htab = false;    // ended by '\t', not '\v'
        };

        // The columns of a piece of a cell: a code point below U+0080 one
        // (a control too, as Go counts it), the rest as a terminal shows it
        SGCL_API long tab_text_width(std::string_view s) noexcept;

        // The vectors a TabCore keeps its block in: the ordinary
        // allocator's where it is a call's own (align_tabs: freed before
        // the call returns, RULES 3.6 d), the counted allocator's where a
        // writer's state holds it (TabState: a writer let go of mid-table
        // keeps its block until the sweep, counted by the collector's
        // trigger, RULES 3.6 e; DESIGN 1419)
        template<class T>
        using TabCallVector = std::vector<T>;
        template<class T>
        using TabHeldVector = sgcl::detail::CountedVector<T>;

        template<template<class> class Vector>
        class TabCoreOf {
        public:
            SGCL_API explicit TabCoreOf(const tab_options& o);

            SGCL_API void write(std::string_view text, TextOut& out);

            // the lines held, aligned, and a fresh block
            SGCL_API void flush(TextOut& out);

            // The bytes each of the three blocks asked its allocator for
            // (the text, the cells, the lines' starts; 0: no block): a
            // test holds a writer's counted figure against these of a
            // TabCore fed the same text (TabWriter_Tests)
            std::array<size_t, 3> block_bytes() const noexcept {
                return {_buf.capacity(), _cells.capacity() * sizeof(TabCell), _line_start.capacity() * sizeof(size_t)};
            }

        private:
            tab_options _o;
            sgcl::detail::ByteClass _special;   // the bytes that end a cell or start an escape, a tag, an entity
            // the block held until a flush: the text of its cells, the cells
            // and the first cell of each line, grown by doubling with what is
            // written and given back past 64 KiB at each flush (flush below);
            // a writer's in counted plain memory (TabHeldVector), so that a
            // writer let go of mid-table is counted by the collector's
            // trigger and goes with its sweep
            // (TabWriter_Tests.AWriterLetGoOfMidTableIsCounted, a let-go
            // loop at n and 4n; DESIGN 1419)
            Vector<char> _buf;                  // its size the block's, the text in its first _used bytes
            size_t _used = 0;
            size_t _pos = 0;                    // the start of the text not yet measured
            TabCell _cell;                      // the cell being read
            unsigned char _end = 0;             // the byte that ends an escape, a tag or an entity; 0 outside
            Vector<TabCell> _cells;             // of every line, in order
            Vector<size_t> _line_start;         // the first cell of each line

            SGCL_API void append(std::string_view s);

            SGCL_API void update_width();

            SGCL_API void end_escape();

            SGCL_API size_t terminate_cell(bool htab);

            // the padding of a cell of `text` columns to `cell`: tabs, or the pad character
            SGCL_API size_t pad_size(long text, long cell, bool tabs) const noexcept;

            // Go's format, without its recursion: the block of column j is
            // a run of consecutive lines with a tab-ended cell at j (a
            // line's last cell ends at its line break and is in no column),
            // as wide as its widest cell and the padding
            SGCL_API void format(TextOut& out);
        };

        // A call's own (align_tabs) and a writer's (TabState); both
        // instantiated in tab_writer.cpp
        using TabCore = TabCoreOf<TabCallVector>;
        using HeldTabCore = TabCoreOf<TabHeldVector>;
        extern template class TabCoreOf<TabCallVector>;
        extern template class TabCoreOf<TabHeldVector>;

        struct TabState {
            HeldTabCore core;

            explicit TabState(const tab_options& o)
            : core(o) {
            }
        };
    }
}
