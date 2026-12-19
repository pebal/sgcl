//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed). The writers of txt that built
// their text in a std::string and copied it into a string at the end (css,
// html_to_text, markdown, html, diff, message_format, spell; DESIGN 1028,
// the module review's item 11) write through this instead: the text goes
// straight into the object of the string it becomes (core's
// detail::StringBuilder, RULES 4 "Text out", 5 "Helpers to use"), with no
// std::string between and no copy at the end. A view of the builder under
// the names of the std::string operations those writers use, so that a
// writer's body reads as it did; nothing of it is a builder of its own.
#include <sgcl/core/detail/os.h>
#include <sgcl/core/string.h>
#include <src/core/detail/string_builder.h>

#include <cstddef>
#include <string_view>

namespace sgcl::inline v1::txt::detail {
    class StringOut {
    public:
        StringOut() noexcept = default;
        StringOut(const StringOut&) = delete;
        StringOut& operator=(const StringOut&) = delete;

        SGCL_INLINE_HOT void push_back(char c) {
            _b.append(c);
        }

        SGCL_INLINE_HOT void append(std::string_view s) {
            _b.append(s);
        }

        SGCL_INLINE_HOT void append(const char* p, size_t n) {
            _b.append(std::string_view(p, n));
        }

        // n copies of c
        void append(size_t n, char c) {
            for (size_t i = 0; i < n; ++i) {
                _b.append(c);
            }
        }

        SGCL_INLINE_HOT StringOut& operator+=(std::string_view s) {
            _b.append(s);
            return *this;
        }

        SGCL_INLINE_HOT StringOut& operator+=(char c) {
            _b.append(c);
            return *this;
        }

        SGCL_INLINE_HOT size_t size() const noexcept {
            return _b.size();
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return _b.empty();
        }

        // The last character (the text not empty)
        SGCL_INLINE_HOT char back() const noexcept {
            return _b.view().back();
        }

        SGCL_INLINE_HOT char operator[](size_t i) const noexcept {
            return _b.view()[i];
        }

        // The text so far: valid until the next write
        SGCL_INLINE_HOT std::string_view view() const noexcept {
            return _b.view();
        }

        SGCL_INLINE_HOT size_t capacity() const noexcept {
            return _b.capacity();
        }

        // Room for n characters in all: a bound known before the writing
        // makes it one room, no growth
        SGCL_INLINE_HOT void reserve(size_t n) {
            _b.reserve(n);
        }

        // The last character taken back (the text not empty)
        SGCL_INLINE_HOT void pop_back() noexcept {
            _b.truncate(_b.size() - 1);
        }

        // The text cut to its first n characters (never longer)
        SGCL_INLINE_HOT void truncate(size_t n) noexcept {
            _b.truncate(n);
        }

        // The string of the text, the writer empty after it
        SGCL_INLINE_HOT string finish() noexcept {
            return _b.finish();
        }

    private:
        sgcl::detail::StringBuilder _b;
    };
}
