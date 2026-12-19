//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/checked.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/string.h>

#include <cstddef>

namespace sgcl::inline v1::detail {
    // A string of a size the peer declared (a Content-Length, a content
    // header's body size), made as its bytes come, in pieces: the string's
    // own object is the buffer, so the message is never gathered in a
    // buffer of the connection and copied out. Its room is what
    // IngressReserve allows (DESIGN 560): at first the declared size or
    // what has arrived plus 64 KiB, whichever is less, then doubling, never
    // past the declared size, each step's bytes copied once into the next
    // room and the old room given back at once. A peer that declares a
    // gigabyte and sends ten bytes costs 64 KiB; a message of n bytes costs
    // rooms that add up to under 2n, and finish() makes the string with no
    // copy (the last room is the declared size). A room past a page is a
    // range of whole pages, all of them its room (64 KiB of slack and the
    // headers take one page, not two), and a declared size within one page
    // more than a room is taken at once, as the last room. Nothing
    // stays between messages: finish() and reset() leave no room. Lives
    // where a string may (a managed object, a stack): the room is a
    // managed object.
    class IngressString {
    public:
        // A message of `declared` bytes, `arrived` of them here already
        // (in the caller's buffer, appended next). Throws length_error for
        // a size past what a string holds (4 GiB - 1): the caller refuses
        // such a size before
        SGCL_API void begin(size_t declared, size_t arrived);

        SGCL_INLINE_HOT size_t size() const noexcept {
            return _have;
        }

        // The room held now (0 when no message is being made)
        SGCL_INLINE_HOT size_t capacity() const noexcept {
            return _room.bound;
        }

        SGCL_INLINE_HOT size_t declared() const noexcept {
            return size_t(_reserve.declared);
        }

        // What is left of the declared size
        SGCL_INLINE_HOT size_t missing() const noexcept {
            return size_t(_reserve.declared) - _have;
        }

        // n more bytes of the message, at most missing() (the caller's
        // framing cuts them there; bytes past it are not taken)
        SGCL_API void append(const char* p, size_t n);

        // The room past the bytes made, for a reader that writes into it
        // (a read straight into the message, no buffer between): grown
        // first when it is full, as append grows it; `n` is what may be
        // written there, at most missing(). The bytes written are told
        // with added()
        SGCL_API char* room(size_t& n);

        // n bytes written into room(), at most the n it gave
        SGCL_INLINE_HOT void added(size_t n) noexcept {
            _have += n;
        }

        // The message (its bytes so far: all of them once missing() is 0);
        // nothing is held after
        SGCL_API string finish() noexcept;

        // The message dropped, its room given back
        SGCL_API void reset() noexcept;

    private:
        // What a room of a page and more costs past its characters: the
        // buffer's and the string's headers and the terminator, with room
        // to spare
        static constexpr size_t Over = 64;

        // The room for `asked` characters: as asked up to a page. Past it
        // a room is whole pages, so it takes all the pages it pays for; a
        // room that would reach only a few bytes into its last page (at
        // most an eighth of one: 64 KiB of slack and the headers) is cut to
        // the pages below. The declared size, when it is within one page
        // more, is taken at once: its last room, a step saved
        SGCL_API size_t _fit(size_t asked) const noexcept;

        SGCL_API void _grow();

        StringAccess::Unfilled<string> _room;
        size_t _have = 0;
        IngressReserve _reserve;
    };
}
