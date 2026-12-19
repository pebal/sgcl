//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/codec/error.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/dynamic_array.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/reader.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1::codec::detail {
    // Where a decoder's bytes come from, one shape for memory and for a
    // stream, so that a decoder is written once over it:
    //   peek(want, at, got)  up to `want` bytes readable in place at `at`
    //                        (fewer when fewer are at hand; got 0 only at
    //                        the end); false when the source failed, the
    //                        error in failure
    //   consume(n)           the first n of them taken
    //   offset()             the bytes taken so far, for an error's offset
    //   ahead(n, there)      whether n bytes are there from here on: what a
    //                        decoder checks before it sets aside memory a
    //                        header claims, so that a claim is trusted only
    //                        as far as the data can hold it (DESIGN 548 a);
    //                        when they are not, the input is left at its
    //                        end, where an error's offset belongs; false
    //                        when the source failed
    // Memory is read in place, never copied; a stream through one block of
    // its own, a larger one as ahead() asks, grown as the bytes come.

    struct MemoryInput {
        const uint8_t* begin;
        const uint8_t* at;
        const uint8_t* end;
        optional<error> failure;   // never set: memory does not fail

        SGCL_INLINE_HOT explicit MemoryInput(span<const byte> data) noexcept
        : begin(reinterpret_cast<const uint8_t*>(data.data()))
        , at(begin)
        , end(begin + data.size()) {
        }

        SGCL_INLINE_HOT bool peek(size_t want, const uint8_t*& p, size_t& got) noexcept {
            p = at;
            got = std::min<size_t>(want, size_t(end - at));
            return true;
        }

        SGCL_INLINE_HOT void consume(size_t n) noexcept {
            at += n;
        }

        SGCL_INLINE_HOT uint64_t offset() const noexcept {
            return uint64_t(at - begin);
        }

        SGCL_INLINE_HOT bool ahead(uint64_t n, bool& there) noexcept {
            there = uint64_t(end - at) >= n;
            if (!there) {
                at = end;
            }
            return true;
        }

        // The first bytes, for sniffing: what there is, up to n
        SGCL_INLINE_HOT span<const byte> head(size_t n) noexcept {
            return span<const byte>(reinterpret_cast<const byte*>(at), std::min<size_t>(n, size_t(end - at)));
        }
    };

    // The block a stream is read into: managed, a type of its own, whole
    // pages; a read is given a span of it and keeps nothing of it past the
    // call (io's contract, DESIGN 833)
    struct InputBlock {
        static constexpr size_t Size = 32768;
        static_assert(config::page_size % Size == 0, "a block of whole pages");
        byte bytes[Size];
    };

    struct ReaderInput {
        io::reader in;
        tracked_ptr<InputBlock> block;
        dynamic_array<byte> wide;   // ahead()'s buffer, once it asked past the block
        uint8_t* bytes;             // the buffer in use: the block's or wide's
        size_t capacity = InputBlock::Size;
        size_t pos = 0;
        size_t len = 0;
        uint64_t base = 0;   // the offset of the buffer's first byte
        bool eof = false;
        optional<error> failure;

        SGCL_INLINE_HOT explicit ReaderInput(const io::reader& r) noexcept
        : in(r)
        , block(make_tracked<InputBlock>())
        , bytes(reinterpret_cast<uint8_t*>(block->bytes)) {
        }

        SGCL_API bool peek(size_t want, const uint8_t*& p, size_t& got);

        SGCL_INLINE_HOT void consume(size_t n) noexcept {
            pos += n;
        }

        SGCL_INLINE_HOT uint64_t offset() const noexcept {
            return base + pos;
        }

        // Read until n bytes past pos are held or the stream ends; the
        // buffer grows only as the bytes come (doubling, never past n), so
        // a claim past what the stream holds costs twice what it held
        SGCL_API bool ahead(uint64_t n, bool& there);

        // The first bytes, for sniffing, read until n are held or the
        // stream ends; nullopt when it failed
        SGCL_API optional<span<const byte>> head(size_t n);

    private:
        // The bytes held moved to the front of the buffer
        SGCL_API void _front() noexcept;

        // A buffer of n bytes (more than the one in use), the bytes held
        // copied over
        SGCL_API void _grow(size_t n);

        // More bytes after the len held: false when the stream failed
        SGCL_API bool _read_more();
    };

    // What a decoder asks ahead() for when the least its pixels take is the
    // pixels themselves (BMP, PNM, PFM stored as they are): all of it from
    // memory, where ahead() only looks; a sixteenth from a stream, where it
    // reads ahead and keeps what it read for the decode, so that the read
    // ahead is a sixteenth of the data at most and a claim past what the
    // stream holds is trusted 16 times what came at most (a stream that
    // ends before then fails as it reads, after the image is made)
    template<class Input>
    SGCL_INLINE_HOT constexpr uint64_t pixels_ahead(uint64_t least) noexcept {
        if constexpr (std::is_same_v<Input, MemoryInput>) {
            return least;
        } else {
            return least / 16;
        }
    }

    // The bytes the module's decoders set aside on this thread for what they
    // produce (an image, the pixels or rows gathered before it is made: the
    // first sixteenth of a large image, DESIGN 561 (3)), for the fuzzing's
    // memory mode: a decode that fails returns no image, and its harness
    // reports these in its place (tests/fuzz/memory.h, quality-1 Q11). An
    // add where such room is made, never per pixel; a harness sets it to 0
    // before a decode
    SGCL_API size_t& output_made() noexcept;

    SGCL_INLINE_HOT void note_output(size_t bytes) noexcept {
        output_made() += bytes;
    }

    // Whether reading an input can throw: memory's peek cannot, a stream's
    // reaches the program's io::reader. A decoder over an input is
    // noexcept(NothrowInput<Input>) where reading is its only throw
    template<class Input>
    inline constexpr bool NothrowInput = noexcept(std::declval<Input&>().peek(size_t(), std::declval<const uint8_t*&>(), std::declval<size_t&>()));
}

