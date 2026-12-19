//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/family.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>

#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <type_traits>

namespace sgcl::inline v1::io {
    namespace detail {
        // The bytes of a string, as a slice that holds it; of a text
        // slice, the same owner; of a C string or a view, which have no
        // owner, a span (DESIGN 825)
        SGCL_INLINE_HOT slice<const byte> bytes_of(const string& s) noexcept {
            return as_bytes(s.as_slice());
        }

        SGCL_INLINE_HOT slice<const byte> bytes_of(const string_slice& s) noexcept {
            return as_bytes(s);
        }

        SGCL_INLINE_HOT span<const byte> bytes_of(const char* s) noexcept {
            return span<const byte>(reinterpret_cast<const byte*>(s), std::char_traits<char>::length(s));
        }

        SGCL_INLINE_HOT span<const byte> bytes_of(std::string_view s) noexcept {
            return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
        }

        // The bytes of a text argument (sgcl::detail::TextArgument: a
        // literal or another array of char up to its first NUL or its end,
        // a std::string_view, a text slice, a std::string) where they lie,
        // for a call that reads them and keeps nothing
        template<class T>
        requires sgcl::detail::TextArgument<T>
        SGCL_INLINE_HOT span<const byte> text_span(const T& t) noexcept {
            if constexpr (std::is_array_v<T>) {
                const char* nul = std::char_traits<char>::find(t, std::extent_v<T>, '\0');
                return span<const byte>(reinterpret_cast<const byte*>(t), nul ? size_t(nul - t) : std::extent_v<T>);
            } else {
                return span<const byte>(reinterpret_cast<const byte*>(t.data()), t.size());
            }
        }

        // Bytes copied into a managed block of their own, which the slice
        // returned holds: what a task keeps past the call when it was given
        // memory without an owner; any length (a text past a string's
        // UINT32_MAX characters too)
        SGCL_INLINE_HOT slice<const byte> copied_bytes(span<const byte> b) {
            const vector<byte> copy(b.begin(), b.end());
            return copy.as_slice();
        }

        // The bytes as characters: a std view (for the algorithms), a
        // slice of the same owner, a new string
        SGCL_INLINE_HOT std::string_view chars_of(const slice<const byte>& b) noexcept {
            return std::string_view(reinterpret_cast<const char*>(b.data()), b.size());
        }

        SGCL_INLINE_HOT string_slice text_slice_of(const slice<const byte>& b) noexcept {
            return string_slice(b.owner(), reinterpret_cast<const char*>(b.data()), b.size());
        }

        SGCL_INLINE_HOT string text_of(const slice<const byte>& b) {
            return string(chars_of(b));
        }

        // The block copy() moves data through. A call that does not wait
        // keeps it on its stack (StackCopyBlock, 32 KB; a thread of the
        // library has 512 KB at least): every read into it is over when the
        // call returns. A task's is managed (CopyBlock): the read it hands
        // the block to may run on the blocking pool and outlive the frame of
        // a task let go of meanwhile, so the slice the read is given holds
        // the block, and the pool never writes into freed memory.
        using CopyBlock = array<byte, config::io_copy_buffer_size>;

        // io's block (8 KB): a buffered reader's, and the first of an
        // async_read_all
        using IoBlock = array<byte, config::io_buffer_size>;
        using StackCopyBlock = std::array<byte, config::io_copy_buffer_size>;

        // Plain memory handed to a task's write: a copy in a managed block
        // that the slice the write is given holds. An async operation is
        // never given a slice without an owner into plain memory: a write
        // of a stream with no async_write of its own runs on the blocking
        // pool, which may outlive the frame of a task let go of, and would
        // read the memory freed with it (a writer's gathered text, in the
        // frame). The block is 8 or 32 KB, past that a buffer of the
        // write's size; kept for the next write once the one before is over
        // (done()), a new one made while it may still be read.
        class AsyncStage {
        public:
            SGCL_INLINE_HOT slice<const byte> stage(span<const byte> data) noexcept {
                const size_t n = data.size();
                if (_in_flight || _block.size() < n) {
                    _block = _room(n);
                }
                if (n) {
                    sgcl::detail::copy_bytes(_block.data(), data.data(), n);
                }
                _in_flight = true;
                return slice<const byte>(_block.owner(), _block.data(), n);
            }

            // The write of the last stage is over: its block may be used again
            SGCL_INLINE_HOT void done() noexcept {
                _in_flight = false;
            }

            // A managed block of n bytes at least: 8 KB, 32 KB, or a buffer of n
            SGCL_INLINE_HOT static slice<byte> room(size_t n) noexcept {
                return _room(n);
            }

        private:
            SGCL_API static slice<byte> _room(size_t n) noexcept;

            slice<byte> _block;
            bool _in_flight = false;
        };
    }
}
