//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// stacktrace and stacktrace_entry (DESIGN 538, 611); not in sgcl/core.h.
// Always the library's own (the owner's decision of 2026-10-18: libc++ has
// no std::stacktrace, libstdc++'s needs a library of its own). The frames
// of the calling thread are taken as addresses alone; what an address is —
// its function, its image, its source file and line — is read the first
// time it is asked: the names from the image's symbol table (the system's
// dladdr where the table has none), the file and line from the image's
// DWARF by the library's own reader (a dSYM beside a Mach-O image, or the
// object files its debug map names; an ELF image's sections or its
// separate debug file), kept per image for the process (at most 64 MB of
// indexes and decompressed sections in all, the least used image dropped
// first, room made before an index or a line table is made).
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/settings.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>

#include <compare>
#include <cstddef>
#include <cstdint>
#include <iterator>

namespace sgcl::inline v1 {
    class stacktrace;

    // One frame: its address (a return address: the instruction after the
    // call), and what it is, read when asked
    class stacktrace_entry {
    public:
        // Empty: no frame
        constexpr stacktrace_entry() noexcept = default;

        constexpr uintptr_t native_handle() const noexcept {
            return _address;
        }

        constexpr explicit operator bool() const noexcept {
            return _address != 0;
        }

        // The function's name, demangled; "" when unknown
        SGCL_API string description() const;

        // The source file and line of the call, from the image's DWARF; ""
        // and 0 when the image has none (a build without -g)
        SGCL_API string source_file() const;
        SGCL_API uint32_t source_line() const;

        // The path of the executable or library holding the frame
        SGCL_API string image() const;

        friend constexpr bool operator==(const stacktrace_entry&, const stacktrace_entry&) noexcept = default;
        friend constexpr std::strong_ordering operator<=>(const stacktrace_entry&, const stacktrace_entry&) noexcept = default;

    private:
        friend class stacktrace;

        constexpr explicit stacktrace_entry(uintptr_t address) noexcept
        : _address(address) {
        }

        uintptr_t _address = 0;
    };

    // The frames of the calling thread, innermost first: the caller of
    // current() is frame 0. A handle of one word; copies share the frames,
    // which never change
    class stacktrace {
        struct State;   // src/core/stacktrace/stacktrace.cpp (the library's alone)

    public:
        using value_type = stacktrace_entry;
        using size_type = size_t;
        using difference_type = ptrdiff_t;

        // An iterator over the entries (made from the addresses as read)
        class const_iterator {
        public:
            using iterator_category = std::random_access_iterator_tag;
            using value_type = stacktrace_entry;
            using difference_type = ptrdiff_t;
            using pointer = void;
            using reference = stacktrace_entry;

            const_iterator() noexcept = default;

            stacktrace_entry operator*() const noexcept {
                return (*_trace)[_index];
            }

            stacktrace_entry operator[](difference_type n) const noexcept {
                return (*_trace)[size_t(difference_type(_index) + n)];
            }

            const_iterator& operator++() noexcept { ++_index; return *this; }
            const_iterator operator++(int) noexcept { auto old = *this; ++_index; return old; }
            const_iterator& operator--() noexcept { --_index; return *this; }
            const_iterator operator--(int) noexcept { auto old = *this; --_index; return old; }
            const_iterator& operator+=(difference_type n) noexcept { _index = size_t(difference_type(_index) + n); return *this; }
            const_iterator& operator-=(difference_type n) noexcept { _index = size_t(difference_type(_index) - n); return *this; }
            friend const_iterator operator+(const_iterator i, difference_type n) noexcept { return i += n; }
            friend const_iterator operator+(difference_type n, const_iterator i) noexcept { return i += n; }
            friend const_iterator operator-(const_iterator i, difference_type n) noexcept { return i -= n; }
            friend difference_type operator-(const const_iterator& a, const const_iterator& b) noexcept { return difference_type(a._index) - difference_type(b._index); }
            friend bool operator==(const const_iterator& a, const const_iterator& b) noexcept { return a._index == b._index; }
            friend auto operator<=>(const const_iterator& a, const const_iterator& b) noexcept { return a._index <=> b._index; }

        private:
            friend class stacktrace;

            const_iterator(const stacktrace* trace, size_t index) noexcept : _trace(trace), _index(index) {}

            const stacktrace* _trace = nullptr;
            size_t _index = 0;
        };

        using iterator = const_iterator;

        // Empty: no frames
        stacktrace() noexcept = default;

        // The calling thread's frames: the caller of current() first, `skip`
        // frames left out before it, at most `max_depth` (up to 1024) taken
        SGCL_API static stacktrace current(size_t skip = 0, size_t max_depth = 64);

        SGCL_API size_t size() const noexcept;

        bool empty() const noexcept {
            return size() == 0;
        }

        // Frame i, 0 the innermost; an empty entry past the end
        SGCL_API stacktrace_entry operator[](size_t i) const noexcept;

        // The same, out_of_range past the end
        SGCL_API stacktrace_entry at(size_t i) const;

        const_iterator begin() const noexcept {
            return const_iterator(this, 0);
        }

        const_iterator end() const noexcept {
            return const_iterator(this, size());
        }

        // A line per frame: "#0 0x0000000100003f2c name at file:line" (the
        // parts not known left out)
        SGCL_API string to_string() const;

        // Equal frames, in the same order
        friend bool operator==(const stacktrace& a, const stacktrace& b) noexcept;

    private:
        tracked_ptr<State> _s;
    };

    SGCL_API bool operator==(const stacktrace& a, const stacktrace& b) noexcept;
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::stacktrace) == 8);
    static_assert(alignof(sgcl::stacktrace) == 8);
    static_assert(sizeof(sgcl::stacktrace_entry) == 8);
    static_assert(alignof(sgcl::stacktrace_entry) == 8);
}
#endif
// ABI layout end
