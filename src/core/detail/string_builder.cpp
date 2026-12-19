//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/core/detail/string_builder.h: per growth and per
// string, not per character (RULES 5 "Inline")
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/maker.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/string_data.h>
#include <sgcl/core/string.h>
#include <src/core/detail/string_builder.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace sgcl::inline v1::detail {
    namespace {
        // What a string's object holds past its characters: the header and the terminator
        constexpr size_t Overhead = sizeof(StringHeader) + 1;

        // The first room: a slot of 32 bytes
        constexpr size_t FirstRoom = 32 - Overhead;

        // The most characters a string holds (its 32-bit length)
        constexpr size_t MostRoom = UINT32_MAX;

        // What a room past the classes costs beyond its characters: the
        // buffer's header and the string's, the terminator, with room to
        // spare (IngressString's measure)
        constexpr size_t PagesOver = 64;

        // The string classes past 256 bytes, their sizes in bytes (string_data.h)
        constexpr auto LargeClasses = [] {
            std::array<size_t, StringLargeClasses> c{};
            for (size_t i = 0; i < StringLargeClasses; ++i) {
                c[i] = string_large_class(i);
            }
            return c;
        }();

        // The room for at least n characters (0 < n <= MostRoom), all of
        // the slot StringMaker::make_unfilled takes for it: the size class
        // that holds n, whole; past the classes a buffer of whole pages,
        // all of them room (its last page never mostly empty slack)
        size_t room_for(size_t n) noexcept {
            const size_t bytes = Overhead + n;
            if (bytes <= 256) {
                return ((bytes + 3) & ~size_t(3)) - Overhead;
            }
            for (size_t c : LargeClasses) {
                if (bytes <= c) {
                    return c - Overhead;
                }
            }
            // a buffer of one page is the last buffer class, whole; a
            // longer one a range of pages, all but its headers' share
            constexpr size_t OnePage = buffer_classes.back();
            if (bytes <= OnePage) {
                return OnePage - Overhead;
            }
            constexpr size_t Page = config::page_size;
            const size_t pages = (bytes + PagesOver + Page - 1) / Page;
            return std::min(pages * Page - PagesOver, MostRoom);
        }

        [[noreturn]] SGCL_COLD void past_most() {
            throw length_error("sgcl::basic_string");
        }
    }

    StringBuilder& StringBuilder::operator=(StringBuilder&& other) noexcept {
        if (this != &other) {
            _room = std::move(other._room);   // the room held before given back
            _chars = std::exchange(other._chars, nullptr);
            _size = std::exchange(other._size, 0);
            _capacity = std::exchange(other._capacity, 0);
        }
        return *this;
    }

    void StringBuilder::reserve(size_t n) {
        if (n <= _capacity) {
            return;
        }
        if (n > MostRoom) {
            past_most();
        }
        char* chars = nullptr;
        const size_t room = room_for(n);
        Room bigger = StringMaker::make_unfilled<char>(room, chars);
        copy_bytes(chars, _chars, _size);
        _room = std::move(bigger);   // the old room given back now
        _chars = chars;
        _capacity = uint32_t(room);
    }

    void StringBuilder::_grow(size_t need) {
        if (need > MostRoom) {
            past_most();
        }
        const size_t doubled = _capacity ? std::min(size_t(_capacity) * 2, MostRoom) : FirstRoom;
        reserve(std::max(need, doubled));
    }

    void StringBuilder::_append_slow(const char* p, size_t n) {
        const size_t need = size_t(_size) + n;
        if (need > MostRoom) {
            past_most();
        }
        const size_t doubled = _capacity ? std::min(size_t(_capacity) * 2, MostRoom) : FirstRoom;
        const size_t room = room_for(std::max(need, doubled));
        char* chars = nullptr;
        Room bigger = StringMaker::make_unfilled<char>(room, chars);
        copy_bytes(chars, _chars, _size);
        copy_bytes(chars + _size, p, n);   // before the old room goes: p may lie in it
        _room = std::move(bigger);
        _chars = chars;
        _capacity = uint32_t(room);
        _size = uint32_t(need);
    }

    namespace {
        // The shortest form, as format's {} writes a floating value: the
        // longest it takes is 24 characters for a double, 15 for a float
        // ("-2.2250738585072014e-308", "-1.17549435e-38"), 29 for an
        // 80-bit long double; room for 32 more is taken (and 64 for a
        // long double of any width), so the conversion never runs short
        template<class F>
        uint32_t write_floating(char* chars, uint32_t size, uint32_t capacity, F v) noexcept {
            auto r = std::to_chars(chars + size, chars + capacity, v);
            return uint32_t(r.ptr - chars);
        }
    }

    void StringBuilder::append(float v) {
        if (size_t(_capacity - _size) < 32) {
            _grow(size_t(_size) + 32);
        }
        _size = write_floating(_chars, _size, _capacity, v);
    }

    void StringBuilder::append(double v) {
        if (size_t(_capacity - _size) < 32) {
            _grow(size_t(_size) + 32);
        }
        _size = write_floating(_chars, _size, _capacity, v);
    }

    void StringBuilder::append(long double v) {
        if (size_t(_capacity - _size) < 64) {
            _grow(size_t(_size) + 64);
        }
        _size = write_floating(_chars, _size, _capacity, v);
    }

    string StringBuilder::finish() noexcept {
        if (_size == 0) {
            return string();
        }
        if (_size < _capacity - _size) {
            // Less than half the room used: a copy into the exact class
            // (string's own rule, StringMaker::finish), the room kept for
            // the next text. The length is within a string's (the room's)
            string s(view());
            _size = 0;
            return s;
        }
        // The room is the string's object: its header and terminator in
        // place, the slot released straight into the string's word
        StringMaker::seal<char>(_room.get(), _size);
        _chars = nullptr;
        _size = 0;
        _capacity = 0;
        return StringAccess::adopt<string>(std::move(_room));
    }
}
