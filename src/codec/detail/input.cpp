//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/input.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/error.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/checked.h>
#include <sgcl/core/dynamic_array.h>
#include <sgcl/io/detail/tables.h>
#include <src/codec/detail/input.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace sgcl::inline v1::codec::detail {
    size_t& output_made() noexcept {
        thread_local size_t made = 0;
        return made;
    }

    bool ReaderInput::peek(size_t want, const uint8_t*& p, size_t& got) {
        if (pos == len && !eof) {
            base += len;
            pos = len = 0;
            if (!_read_more()) {
                return false;
            }
        }
        p = bytes + pos;
        got = std::min(want, len - pos);
        return true;
    }

    bool ReaderInput::ahead(uint64_t n, bool& there) {
        if (len - pos < n && !eof) {
            _front();
            while (len < n && !eof) {
                if (len == capacity) {
                    _grow(sgcl::detail::IngressReserve{.declared = n, .slack = 0}.next(len));
                }
                if (!_read_more()) {
                    return false;
                }
            }
        }
        there = len - pos >= n;
        if (!there) {
            pos = len;   // the stream's end: nothing past it
        }
        return true;
    }

    auto ReaderInput::head(size_t n) -> optional<span<const byte>> {
        _front();
        n = std::min(n, capacity);
        while (len < n && !eof) {
            if (!_read_more()) {
                return nullopt;
            }
        }
        return span<const byte>(reinterpret_cast<const byte*>(bytes), std::min(n, len));
    }

    void ReaderInput::_front() noexcept {
        if (pos > 0) {
            // the bytes kept overlap where they go when fewer are
            // dropped than kept
            sgcl::detail::move_bytes(bytes, bytes + pos, len - pos);
            base += pos;
            len -= pos;
            pos = 0;
        }
    }

    void ReaderInput::_grow(size_t n) {
        dynamic_array<byte> next(n);
        sgcl::detail::copy_bytes(next.data(), bytes, len);
        wide = std::move(next);
        block = nullptr;   // the block not read into again
        bytes = reinterpret_cast<uint8_t*>(wide.data());
        capacity = n;
    }

    bool ReaderInput::_read_more() {
        span<byte> into = wide.size() ? span<byte>(wide.data() + len, capacity - len)
                                      : span<byte>(block->bytes + len, InputBlock::Size - len);
        // ahead()'s room past the block, over a stream whose read is io's
        // bounce (async_read alone, io/reader.h: SourceBounce), a block of
        // the request's size for every piece it gives: asked 32 KB at most,
        // so the blocks grow with the file, not with the room times its pieces
        if (into.size() > InputBlock::Size && io::detail::reads_through_async(in, into.size())) [[unlikely]] {
            into = into.first(InputBlock::Size);
        }
        auto r = in.read(into);
        if (!r) {
            failure = error(r.error(), base + len);
            return false;
        }
        if (*r == 0) {
            eof = true;
        }
        len += *r;
        return true;
    }
}
