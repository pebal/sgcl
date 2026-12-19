//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed). A text of unknown length
// written in pieces and turned into one managed string of its exact size
// (DESIGN 561 (1), close-txt T7, T13): the bytes go into chunks that are
// never moved (the first one inside the object, then blocks of 512 bytes
// doubling up to 64 KiB), and finish() copies them once into the string.
// What a call holds at its peak is the text twice and one chunk at the most;
// a std::string grown by doubling and then copied held up to three times the
// text and copied it twice on the way. A writer that knows the size of what
// comes (expect) and has written nothing yet writes straight into the
// string's object: one piece is then held once and never copied.
#include <sgcl/core/detail/bytes.h>   // copy_bytes
#include <sgcl/core/detail/os.h>
#include <sgcl/core/string.h>

#include <algorithm>
#include <cstddef>
#include <memory>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::txt::detail {
    class TextOut {
    public:
        TextOut() noexcept = default;
        TextOut(const TextOut&) = delete;
        TextOut& operator=(const TextOut&) = delete;

        SGCL_INLINE_HOT void push_back(char c) {
            if (_at == _end) [[unlikely]] {
                _next();
            }
            *_at++ = c;
        }

        SGCL_INLINE_HOT void append(std::string_view s) {
            if (s.size() <= size_t(_end - _at)) [[likely]] {
                sgcl::detail::copy_bytes(_at, s.data(), s.size());
                _at += s.size();
                return;
            }
            _append_long(s);
        }

        void append(size_t n, char c) {
            while (n) {
                if (_at == _end) {
                    _next();
                }
                size_t k = std::min(n, size_t(_end - _at));
                for (size_t i = 0; i < k; ++i) {
                    _at[i] = c;
                }
                _at += k;
                n -= k;
            }
        }

        // `n` bytes about to be written: when nothing is written yet and they
        // are past the inline chunk, they go straight into a string object
        // of that size, which finish() keeps without a copy
        void expect(size_t n) {
            if (n > sizeof _inline && !_direct.bound && _chunks.empty() && _at == _inline) {
                _direct = sgcl::detail::StringAccess::unfilled<string>(n);
                _begin = _at = _direct.chars;
                _end = _begin + n;
            }
        }

        size_t size() const noexcept {
            return _done + size_t(_at - _begin);
        }

        bool empty() const noexcept {
            return size() == 0;
        }

        // The text as a managed string of its size (the chunks copied once,
        // the object written straight into kept); the builder is left empty
        string finish() {
            const size_t n = size();
            string s;
            if (_direct.bound) {
                s = sgcl::detail::StringAccess::finish(std::move(_direct), n);
            } else if (n) {
                s = sgcl::detail::StringAccess::filled<string>(n, [this](char* to) { _copy_to(to); });
            }
            _reset();
            return s;
        }

    private:
        static constexpr size_t FirstChunk = 512;
        static constexpr size_t LastChunk = size_t(64) << 10;

        struct Chunk {
            std::unique_ptr<char[]> bytes;
            size_t size;   // the bytes written into it
        };

        char _inline[256];
        char* _begin = _inline;
        char* _at = _inline;
        char* _end = _inline + sizeof _inline;
        size_t _done = 0;                // the bytes of the pieces before the current one
        size_t _inline_used = 0;         // the inline chunk's bytes, once it is left
        std::vector<Chunk> _chunks;      // the chunks after the inline one (the current one last)
        sgcl::detail::StringAccess::Unfilled<string> _direct;   // the object written straight into (expect)

        // the current chunk full: the next one
        SGCL_NOINLINE void _next() {
            const size_t used = size_t(_at - _begin);
            if (_direct.bound) {
                // more than expected: what was written becomes a chunk
                auto bytes = std::make_unique_for_overwrite<char[]>(used ? used : 1);
                sgcl::detail::copy_bytes(bytes.get(), _begin, used);
                _chunks.push_back(Chunk{std::move(bytes), used});
                _direct = {};
            } else if (_begin == _inline) {
                _inline_used = used;
            } else {
                _chunks.back().size = used;
            }
            _done += used;
            size_t size = _chunks.empty() ? FirstChunk : std::clamp(_chunks.back().size * 2, FirstChunk, LastChunk);
            _chunks.push_back(Chunk{std::make_unique_for_overwrite<char[]>(size), 0});
            _begin = _at = _chunks.back().bytes.get();
            _end = _begin + size;
        }

        SGCL_NOINLINE void _append_long(std::string_view s) {
            while (!s.empty()) {
                if (_at == _end) {
                    _next();
                }
                size_t k = std::min(s.size(), size_t(_end - _at));
                sgcl::detail::copy_bytes(_at, s.data(), k);
                _at += k;
                s.remove_prefix(k);
            }
        }

        void _copy_to(char* to) const noexcept {
            if (_begin == _inline) {
                sgcl::detail::copy_bytes(to, _inline, size_t(_at - _inline));
                return;
            }
            sgcl::detail::copy_bytes(to, _inline, _inline_used);
            to += _inline_used;
            for (size_t k = 0; k + 1 < _chunks.size(); ++k) {
                sgcl::detail::copy_bytes(to, _chunks[k].bytes.get(), _chunks[k].size);
                to += _chunks[k].size;
            }
            sgcl::detail::copy_bytes(to, _begin, size_t(_at - _begin));
        }

        void _reset() noexcept {
            _chunks.clear();
            _direct = {};
            _begin = _at = _inline;
            _end = _inline + sizeof _inline;
            _done = 0;
            _inline_used = 0;
        }
    };
}
