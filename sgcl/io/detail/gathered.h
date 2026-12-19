//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Bytes gathered in unmanaged memory for a result whose size is known only
// at the end (read_all, read_all_text in src/io/reader.cpp, a wire's read in
// http): grown by doubling
// from io's block size and copied once into a vector or a string of exactly
// their size. The steps of the growth are scratch, which the collector need
// not see. Only a read that is over when its call returns writes into it; a
// task whose read may run on the pool reads into managed blocks instead
// (async_read_all).
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>

#include <cstddef>
#include <cstdlib>

namespace sgcl::inline v1::io::detail {
    class Gathered {
    public:
        Gathered() noexcept = default;
        Gathered(const Gathered&) = delete;
        Gathered& operator=(const Gathered&) = delete;

        SGCL_INLINE_HOT ~Gathered() {
            std::free(_data);
        }

        // The free bytes behind the ones gathered, made when there are
        // none. Growing cannot throw: a failed realloc ends the program
        // (os::memory_refused)
        SGCL_INLINE_HOT span<byte> room() noexcept {
            if (_size == _capacity) {
                _grow();
            }
            return span<byte>(_data + _size, _capacity - _size);
        }

        SGCL_INLINE_HOT void added(size_t n) noexcept {
            _size += n;
        }

        // The first room, made now, when it is to be other than io's
        // block (a stream whose bytes have not come: what came, or a
        // little); the growth doubles from it
        SGCL_INLINE_HOT void reserve(size_t n) noexcept {
            if (n > _capacity) {
                _resize(n);
            }
        }

        // (made at its size, then one copy: element by element it is a
        // byte at a time, the vector's count stored at each)
        SGCL_INLINE_HOT vector<byte> take() const noexcept {
            vector<byte> out(_size);
            sgcl::detail::copy_bytes(out.data(), _data, _size);
            return out;
        }

        // The same as text: one string of their size, one copy (a
        // vector first and the string made of it was two)
        SGCL_INLINE_HOT string take_text() const {
            return sgcl::detail::StringAccess::filled<string>(_size, [&](char* chars) {
                sgcl::detail::copy_bytes(chars, _data, _size);
            });
        }

    private:
        SGCL_INLINE_HOT void _grow() noexcept {
            _resize(_capacity ? _capacity * 2 : config::io_buffer_size);
        }

        SGCL_INLINE_HOT void _resize(size_t capacity) noexcept {
            auto data = static_cast<byte*>(std::realloc(_data, capacity));
            if (!data) [[unlikely]] {
                sgcl::detail::os::memory_refused("a buffer of gathered bytes", capacity);
            }
            _data = data;
            _capacity = capacity;
        }

        byte* _data = nullptr;
        size_t _size = 0;
        size_t _capacity = 0;
    };
}
