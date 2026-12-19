//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/string.h>
#include <sgcl/core/unique_ptr.h>
#include <sgcl/core/utf8.h>

#include <charconv>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>

namespace sgcl::inline v1::detail {
    // The integer types a StringBuilder writes as numbers: every standard
    // integer type up to 64 bits but bool and the character types, which
    // are no numbers (a char is a character, append(char); a char32_t a
    // code point, append(char32_t); the others refused)
    template<class T>
    concept StringBuilderInteger = std::integral<T> && sizeof(T) <= 8
        && !std::same_as<T, bool> && !std::same_as<T, char> && !std::same_as<T, wchar_t>
        && !std::same_as<T, char8_t> && !std::same_as<T, char16_t> && !std::same_as<T, char32_t>;

    // The library's own (RULES 5 "The compiled library": no public header
    // needs it, so it lies in src/, its sources and tests include it here).
    //
    // Text of a length not known before it is made, built straight into the
    // object of the string it becomes (RULES 4 "Text out", 5 "Helpers"): the
    // characters are written once, into a slot of a string's size class with
    // its bytes left unwritten (StringMaker::make_unfilled, string_data.h),
    // and finish() makes that slot the string of what was written, its
    // header and terminator set in place: no std::string between, no copy
    // of the characters at the end.
    //
    // The room: none until the first append; then 23 characters (a slot of
    // 32 bytes), doubled whenever an append needs more (the room the
    // append needs, when that is more than twice), the characters so far
    // copied once into the new room by copy_bytes and the old room given
    // back at once (its unique_ptr's delete). A room is all of the size
    // class it falls in (every 4 bytes up to 256, then the string classes
    // by about half again up to a page), and past the classes a buffer of
    // whole pages, all of them room. reserve(n) takes room for n
    // characters at once, exactly as many as the class or the pages give,
    // so that a caller that knows a bound makes no growth up to it. A
    // build of n characters takes rooms that add up to less than 4n (the
    // last at most 2n) and copies fewer than 2n characters on the way.
    //
    // finish(): a string of exactly the characters built. When they fill
    // at least half of the room, the room is the string's object: its
    // header and terminator written in place (StringMaker::seal) and the
    // slot released straight into the string's word (StringAccess::adopt);
    // its slack is the rest of the room, at most as large as the string,
    // the rule of string's own bounded form (StringMaker::finish). When they
    // fill less (a reserve() larger than the text, or a short text in the
    // first room), they are copied into an object of their exact class
    // and the room stays with the builder for the next text. The builder
    // is empty after it, and usable again; an empty one gives the empty
    // string and keeps its room.
    //
    // Costs: append(char) is an inline test of the room and a store, as
    // std::string::push_back; append(string_view) a test and copy_bytes;
    // a growth (a call into the library) only past the room. Numbers are
    // written by std::to_chars straight into the room (core has no number
    // writer of its own; txt::format's digit tables are above core): an
    // integer in decimal and a floating value in its shortest form that
    // reads back as itself, as format's {} writes them ("inf", "nan",
    // "-0"). A code point (char32_t) is written as UTF-8; a value that is
    // no scalar value (a surrogate, past U+10FFFF) as U+FFFD, as
    // utf8::encode does.
    //
    // view() is the text built so far, valid until the next append,
    // reserve, clear or finish (a growth moves it; clear and finish let the
    // room be written over). An append of a piece of the builder's own text
    // (append(b.view()), a substring of it) works: the piece is copied
    // before the old room goes.
    //
    // A string holds at most 4 G - 1 characters (a 32-bit length): an
    // append or a reserve past that throws length_error, as string's
    // constructors do; the text built before it stays as it was.
    //
    // A value of three words: the room (a unique_ptr of the slot: a root
    // by its state, wherever the builder lies, holding no pointer), the
    // address of its characters and the two counts. It may lie anywhere a
    // unique_ptr may; in a managed object the room is one more root the
    // collector finds by state until the builder lets it go. Move-only: a
    // moved-from builder is empty, as a default-constructed one, with no
    // room. Not for two threads at once.
    class StringBuilder {
    public:
        StringBuilder() noexcept = default;

        StringBuilder(const StringBuilder&) = delete;
        StringBuilder& operator=(const StringBuilder&) = delete;

        StringBuilder(StringBuilder&& other) noexcept
        : _room(std::move(other._room)), _chars(std::exchange(other._chars, nullptr)),
          _size(std::exchange(other._size, 0)), _capacity(std::exchange(other._capacity, 0)) {
        }

        SGCL_API StringBuilder& operator=(StringBuilder&& other) noexcept;

        // The room goes back at once (its unique_ptr), and the address of
        // its characters is zeroed with a volatile store, so a dead builder
        // in memory the collector reads (a frame's dead slot) roots nothing
        // (RULES 3.5)
        ~StringBuilder() {
            *static_cast<char* volatile*>(&_chars) = nullptr;
        }

        // The characters built so far
        SGCL_INLINE_HOT size_t size() const noexcept {
            return _size;
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return _size == 0;
        }

        // The characters the room holds without a growth (0 before the first append)
        SGCL_INLINE_HOT size_t capacity() const noexcept {
            return _capacity;
        }

        // The text built so far: valid until the next append, reserve,
        // clear or finish
        SGCL_INLINE_HOT string_view view() const noexcept {
            return string_view(_chars, _size);
        }

        // Room for n characters in all, at once: no growth up to n. Less
        // than the room held changes nothing. Throws length_error past
        // what a string holds
        SGCL_API void reserve(size_t n);

        // The text dropped, the room kept for the next one
        SGCL_INLINE_HOT void clear() noexcept {
            _size = 0;
        }

        // The text cut to its first n characters (nothing when it is no
        // longer), the room kept: what a writer that takes back what it
        // wrote last (a trailing space, a line cut at a limit) needs
        // (DESIGN 1028)
        SGCL_INLINE_HOT void truncate(size_t n) noexcept {
            if (n < _size) {
                _size = uint32_t(n);
            }
        }

        // One character: an inline test of the room and a store
        SGCL_INLINE_HOT void append(char c) {
            if (_size < _capacity) [[likely]] {
                _chars[_size++] = c;
                return;
            }
            _append_slow(&c, 1);
        }

        // Characters: the view's (a string, a slice of text, a std::string,
        // a std::string_view)
        SGCL_INLINE_HOT void append(string_view s) {
            const size_t n = s.size();
            if (n <= size_t(_capacity - _size)) [[likely]] {
                copy_bytes(_chars + _size, s.data(), n);
                _size += uint32_t(n);
                return;
            }
            _append_slow(s.data(), n);
        }

        // An array of characters (a literal): up to its first NUL or its
        // end, never past it. A pointer: up to its NUL, a null pointer no
        // characters. nullptr itself does not compile
        template<size_t N>
        SGCL_INLINE_HOT void append(const char (&s)[N]) {
            append(array_text<char, std::char_traits<char>>(s));
        }

        template<class P>
        requires std::same_as<P, const char*> || std::same_as<P, char*>
        SGCL_INLINE_HOT void append(P s) {
            if (s) {
                append(string_view(s));
            }
        }

        void append(std::nullptr_t) = delete;

        // The characters of a span (a template, so that nothing converts to
        // it: a string, a std::string or a literal is a view's, above)
        template<class S>
        requires std::same_as<S, span<const char>> || std::same_as<S, span<char>>
        SGCL_INLINE_HOT void append(S s) {
            append(string_view(s.data(), s.size()));
        }

        // A code point, as UTF-8 (U+FFFD for a value that is no scalar value)
        SGCL_INLINE_HOT void append(char32_t c) {
            if (c < 0x80) {
                append(char(c));
                return;
            }
            if (size_t(_capacity - _size) < utf8::max_width) {
                _grow(size_t(_size) + utf8::max_width);
            }
            _size += uint32_t(utf8::encode(c, _chars + _size));
        }

        // An integer in decimal, as format's {} writes it
        template<StringBuilderInteger T>
        SGCL_INLINE_HOT void append(T v) {
            constexpr size_t Most = std::numeric_limits<T>::digits10 + 2;   // every digit and a sign
            if (size_t(_capacity - _size) < Most) {
                _grow(size_t(_size) + Most);
            }
            auto r = std::to_chars(_chars + _size, _chars + _capacity, v);
            _size = uint32_t(r.ptr - _chars);
        }

        // A floating value in its shortest form that reads back as it, as
        // format's {} writes it
        SGCL_API void append(float v);
        SGCL_API void append(double v);
        SGCL_API void append(long double v);

        // Not text, not numbers: a bool, and the other character types
        // (UTF-16 units, wide characters, char8_t)
        template<class T>
        requires std::same_as<T, bool> || std::same_as<T, wchar_t> || std::same_as<T, char8_t> || std::same_as<T, char16_t>
        void append(T) = delete;

        // The string of the characters built, the builder empty after it
        // and usable again (the room kept when the string is a copy, above)
        SGCL_API string finish() noexcept;

    private:
        using Room = unique_ptr<void>;   // StringMaker::Slot

        // Room for `need` characters (more than the room held): twice the
        // room, or `need` when that is more, the characters so far moved
        // into it once
        SGCL_API void _grow(size_t need);

        // n characters at p, past the room: the room grown and the
        // characters copied before the old room goes (p may lie in it)
        SGCL_API void _append_slow(const char* p, size_t n);

        Room _room;                 // the slot of the string to be, null before the first append
        char* _chars = nullptr;     // its characters, past the string's header
        uint32_t _size = 0;         // the characters built
        uint32_t _capacity = 0;     // the characters the room holds (its terminator past them)
    };

    // One word of the room (a unique_ptr with no state of its deleter), the
    // address of its characters, the two counts
    static_assert(sizeof(StringBuilder) == 3 * sizeof(void*) && sizeof(unique_ptr<void>) == sizeof(void*),
                  "a StringBuilder is the room's word, its characters' address and two 32-bit counts");
}
