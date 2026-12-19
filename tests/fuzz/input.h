//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bytes a harness hands to a parser, in a buffer of exactly their size
// outside the managed heap. ASan sees a read past the end of a malloc'd
// buffer (its redzone follows it), not one past a managed string, vector or
// array: the collector's slots lie side by side on its own pages, and a
// string's terminator follows its characters, so an overread there reads
// the next object or nothing at all and shows, if ever, as a random SEGV.
// Nor one past a std::string, whose capacity and small buffer go beyond its
// size. libFuzzer's own data is a buffer of the input's size, so a piece of
// it that ends where the input ends needs no copy for a parser that only
// reads it (a span); a parser that keeps its input takes a slice, which
// needs an owner, and gets the input copied into one of these, as does a
// piece that ends earlier (a part split at a NUL, the input less a trailing
// byte of options, a prefix) and bytes the harness made (a std::string
// grown in steps, an sgcl::string):
//
//   sgcl_fuzz::exact part(in.substr(at, nul - at));
//   auto r = parser::parse(part.bytes());       // or part.chars(), part.view()
//
// A slice always holds its owner (DESIGN 682, 825), and the owner of these
// bytes is a small managed object of this header's own, Block, which holds
// the malloc'd buffer and frees it in its destructor (the collector's sweep,
// once neither the exact nor any slice of it holds the block): bytes() and
// chars() hand out slices with that owner through slice's constructor from
// detail::OutsideOwner, as io::mapping does with a mapped region (DESIGN
// 832; test-only, the library gets no path of its own). The parse still
// reads from the buffer of exactly the input's size, so a read past its end
// is still ASan's to see; a slice of it may be kept past the exact (a sample
// in a vector, a parser's result). An exact holds a tracked_ptr: it lives
// on a stack or in a managed object (RULES 3.1), never in a std container.
//
// The memory mode (tests/fuzz/memory.cpp) does not count an exact: the
// buffer and its block are made under sgcl_fuzz::unmetered, so neither
// they nor their frees (in a later sweep) are the input's. They are the
// harness's copy of its input, not the library's memory, and they now live
// until a sweep, not to the end of the exact's scope: a harness that copies
// many pieces of one input (the prefixes of h2_frame_fuzz, the pieces of
// http_chunked_fuzz) would otherwise be charged their sum, 32.6 MiB for the
// 64 prefixes of a 1 MiB frame against at most 1 MiB at once before the
// block (the review of slice-own-core, F2). What the parser makes of the
// bytes is counted as before.
#pragma once

#include <sgcl/core/slice.h>
#include <sgcl/core/tracked_ptr.h>
#include <tests/fuzz/memory.h>

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string_view>

namespace sgcl::inline v1::detail {
    // slice's constructor from detail::OutsideOwner, for the exact buffer
    // below alone: the friend slice names (test-only, DESIGN 832)
    struct FuzzInputAccess {
        template<class T>
        static slice<const T> outside(const tracked_ptr<const void>& owner, const T* first, const T* last) noexcept {
            return slice<const T>(owner, first, last, OutsideOwner());
        }
    };
}

namespace sgcl_fuzz {
    namespace exact_detail {
        // The managed owner of an exact buffer: the malloc'd block, freed
        // when the collector destroys the owner (a destructor in the sweep
        // that only frees plain memory, RULES 3.8)
        class Block {
        public:
            explicit Block(char* p) noexcept
            : _p(p) {
            }

            Block(const Block&) = delete;
            Block& operator=(const Block&) = delete;

            ~Block() {
                std::free(_p);
            }

        private:
            char* _p;
        };
    }

    class exact {
    public:
        exact(const void* p, size_t n)
        : _p(nullptr), _n(n) {
            sgcl_fuzz::unmetered off;   // the harness's copy of its input: neither counted nor its free later
            _p = static_cast<char*>(std::malloc(n));
            if (n) {
                std::memcpy(_p, p, n);
            }
            _block = sgcl::make_tracked<exact_detail::Block>(_p);   // from here on the block frees the buffer
        }

        explicit exact(std::string_view s)
        : exact(s.data(), s.size()) {
        }

        exact(const exact&) = delete;
        exact& operator=(const exact&) = delete;

        const char* data() const noexcept {
            return _p;
        }

        const uint8_t* u8() const noexcept {
            return reinterpret_cast<const uint8_t*>(_p);
        }

        size_t size() const noexcept {
            return _n;
        }

        std::string_view view() const noexcept {
            return std::string_view(_p, _n);
        }

        // The bytes and the characters as slices that hold the block
        sgcl::slice<const std::byte> bytes() const noexcept {
            auto first = reinterpret_cast<const std::byte*>(_p);
            return sgcl::detail::FuzzInputAccess::outside(_block, first, first + _n);
        }

        sgcl::string_slice chars() const noexcept {
            return sgcl::detail::FuzzInputAccess::outside<char>(_block, _p, _p + _n);
        }

    private:
        char* _p;
        size_t _n;
        sgcl::tracked_ptr<const void> _block;
    };
}
