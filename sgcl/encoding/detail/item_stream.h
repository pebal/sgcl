//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/string.h>
#include <sgcl/encoding/error.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/tables.h>
#include <sgcl/io/error.h>
#include <sgcl/io/functions.h>
#include <sgcl/io/reader.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

// The bytes of one item of a stream of CBOR or MessagePack, and no byte past
// it: a scan that says how many bytes it wants next (a head, an argument, a
// string's data), told each time they came, and a reading that asks the
// stream for exactly those. What the bytes are is the parse's to judge: a
// malformed head ends the scan, and the parse of what was read says why.
namespace sgcl::inline v1::detail {}

namespace sgcl::inline v1::encoding::detail {
    using namespace sgcl::detail;

    class ItemScan {
    public:
        explicit ItemScan(uint32_t max_depth) noexcept
        : _max_depth(max_depth) {
        }

        // The bytes wanted next; 0 when the item is whole or a head was malformed
        SGCL_INLINE_HOT size_t want() const noexcept {
            return _finished || _stop ? 0 : _want;
        }

    protected:
        static constexpr uint64_t Indefinite = ~uint64_t(0);

        std::vector<uint64_t> _open;   // the items still to come in each container open
        uint32_t _max_depth;
        size_t _want = 1;
        bool _finished = false;
        bool _stop = false;

        // One item whole: the containers it closes closed with it
        SGCL_API void _item_done() noexcept;

        // A container of n items opened (Indefinite until its break)
        SGCL_API bool _push(uint64_t n, size_t at, error& e) noexcept;

        SGCL_API static uint64_t _big_endian(const uint8_t* p, size_t n) noexcept;
    };

    // CBOR (RFC 8949 §3): a head, its argument, a string's data
    class CborItemScan : public ItemScan {
    public:
        using ItemScan::ItemScan;

        SGCL_API bool take(const uint8_t* p, size_t n, size_t at, error& e) noexcept;

    private:
        enum class State : uint8_t { head, argument, data };
        State _state = State::head;
        uint8_t _major = 0;

        SGCL_API bool _dispatch(uint64_t arg, bool indefinite, size_t at, error& e) noexcept;
    };

    // MessagePack (msgpack/spec.md): a format byte, a length, the data
    class MsgpackItemScan : public ItemScan {
    public:
        using ItemScan::ItemScan;

        SGCL_API bool take(const uint8_t* p, size_t n, size_t at, error& e) noexcept;

    private:
        enum class State : uint8_t { head, length, data };
        enum class Kind : uint8_t { data, array, map };
        State _state = State::head;
        Kind _kind = Kind::data;
        size_t _extra = 0;   // an ext's type byte after its length

        SGCL_API bool _data(uint64_t len, size_t at, error& e) noexcept;

        SGCL_API bool _length(size_t k, Kind kind, size_t extra) noexcept;

        SGCL_API bool _head(uint8_t b, size_t at, error& e) noexcept;
    };

    // The bytes of an item's next read: a length a head declares is a
    // claim, so the buffer grows with what has come — 64 KiB, then as much
    // as is held — never by the length at once (as asn1_stream_piece; a
    // 7-byte stream claiming 16 MiB held 16 MiB, zeroed). Once what is held
    // is a sixteenth of what is left, the rest is read at once: a claim is
    // trusted 16 times what came at most (as the codec's streams), and a
    // long string that does come is copied only through its first
    // sixteenth's growths (a string of 4 MiB read in doubling pieces took
    // 2.5 times as long as at once)
    SGCL_INLINE_HOT size_t item_piece(size_t held, size_t left) noexcept {
        if (left / 16 <= held) {
            return left;
        }
        return std::min(left, std::max(size_t(64) << 10, held));
    }

    SGCL_API error item_read_error(const io::error& got, size_t at) noexcept;

    // read_item over a source whose read is io's bounce: async_read_item
    // below once, waited for here (DESIGN 869)
    SGCL_API expected<vector<byte>, error> read_item_waited(const io::reader& in, CborItemScan scan, size_t max_size);

    SGCL_API expected<vector<byte>, error> read_item_waited(const io::reader& in, MsgpackItemScan scan, size_t max_size);

    // The bytes of one item of the stream: no byte past it is read. Over a
    // source whose read is io's bounce (async_read alone, or a wrapper over
    // one: io::detail::reads_through_async, asked once a call for the
    // item's first read), the task's form once, its reads into the item's
    // own buffer, waited for: each read of a head was a block of the bounce
    // of 8 KB or more, a block a byte of a document of small items (the
    // review of 836, finding 3). An empty value is not asked and reaches
    // read_full below, which throws its logic_error
    template<class Scan>
    expected<vector<byte>, error> read_item(const io::reader& in, Scan scan, size_t max_size) {
        if (in && io::detail::reads_through_async(in, scan.want())) [[unlikely]] {
            return read_item_waited(in, std::move(scan), max_size);
        }
        vector<byte> buffer;
        error e;
        while (size_t k = scan.want()) {
            size_t at = buffer.size();
            if (k > max_size || at + k > max_size) {
                return unexpected<error>(error(errc::limit_exceeded, at, string("an item longer than max_size")));
            }
            for (size_t done = 0; done < k;) {
                const size_t piece = item_piece(buffer.size(), k - done);
                sgcl::detail::VectorOverwrite::resize(buffer, at + done + piece);   // each byte read before it is used (an error drops the buffer)
                auto got = io::read_full(in, span<byte>(buffer.data() + at + done, piece));
                if (!got) {
                    return unexpected<error>(item_read_error(got.error(), at + done));
                }
                if (*got < piece) {
                    return unexpected<error>(error(errc::unexpected_end, at, string(at == 0 ? "no item: the stream ended" : "unexpected end of the stream inside an item")));
                }
                done += piece;
            }
            if (!scan.take(reinterpret_cast<const uint8_t*>(buffer.data()) + at, k, at, e)) {
                return unexpected<error>(std::move(e));
            }
        }
        return buffer;
    }

    // The same for a task, and read_item's form over a source whose read is
    // io's bounce: a piece filled by the source's async_read on the item's
    // own buffer, with no frame of read_full's loop between (a frame a head
    // more: 13.0 ms for 80 000 one-byte items where 6.8 without it); the
    // errors and their offsets those of read_item
    template<class Scan>
    async::task<expected<vector<byte>, error>> async_read_item(io::reader in, Scan scan, size_t max_size) noexcept {
        vector<byte> buffer;
        error e;
        while (size_t k = scan.want()) {
            size_t at = buffer.size();
            if (k > max_size || at + k > max_size) {
                co_return unexpected<error>(error(errc::limit_exceeded, at, string("an item longer than max_size")));
            }
            for (size_t done = 0; done < k;) {
                const size_t piece = item_piece(buffer.size(), k - done);
                sgcl::detail::VectorOverwrite::resize(buffer, at + done + piece);   // each byte read before it is used (an error drops the buffer)
                size_t filled = 0;
                while (filled < piece) {
                    auto got = co_await in.async_read(buffer.as_slice(at + done + filled, piece - filled));
                    if (!got) {
                        co_return unexpected<error>(item_read_error(got.error(), at + done));
                    }
                    if (*got == 0) {
                        if (filled == 0) {
                            co_return unexpected<error>(error(errc::unexpected_end, at, string(at == 0 ? "no item: the stream ended" : "unexpected end of the stream inside an item")));
                        }
                        co_return unexpected<error>(error(errc::unexpected_end, at + done + filled, string("unexpected end of the stream inside an item")));
                    }
                    filled += *got;
                }
                done += piece;
            }
            if (!scan.take(reinterpret_cast<const uint8_t*>(buffer.data()) + at, k, at, e)) {
                co_return unexpected<error>(std::move(e));
            }
        }
        co_return buffer;
    }
}
