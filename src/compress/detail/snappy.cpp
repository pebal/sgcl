//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/detail/snappy.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/compress/detail/block.h>
#include <sgcl/compress/detail/codec_stream.h>
#include <sgcl/compress/detail/lz4_block.h>
#include <sgcl/compress/detail/snappy.h>
#include <sgcl/compress/error.h>
#include <sgcl/compress/limits.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <utility>

namespace sgcl::inline v1::compress::detail {
    uint8_t* SnappyCompressor::compress(const uint8_t* p, size_t n, uint8_t* dst) noexcept {
        uint8_t* op = snappy_put_varint(dst, n);
        for (size_t at = 0; at < n; at += SnappyFragment) {
            op = _fragment(p + at, std::min(SnappyFragment, n - at), op);
        }
        return op;
    }

    uint8_t* SnappyCompressor::_fragment(const uint8_t* src, size_t n, uint8_t* op) noexcept {
        const uint8_t* ip = src;
        const uint8_t* const iend = src + n;
        const uint8_t* anchor = src;
        constexpr size_t Margin = 15;   // no match starts in the last 15 bytes
        if (n < Margin + 1) {
            return n ? snappy_put_literal(op, src, n, false) : op;
        }
        unsigned bits = 8;
        while (bits < MaxTableBits && (size_t(1) << bits) < n) {
            ++bits;
        }
        const unsigned shift = 32 - bits;
        std::fill(_table.get(), _table.get() + (size_t(1) << bits), uint16_t(0));
        const uint8_t* const limit = iend - Margin;
        uint32_t next_hash = snappy_hash(lz4_read32(++ip), shift);
        for (;;) {
            // find a match: after misses, step over more bytes
            const uint8_t* match;
            {
                uint32_t skip = 32;
                const uint8_t* next = ip;
                for (;;) {
                    ip = next;
                    const uint32_t h = next_hash;
                    next = ip + (skip++ >> 5);
                    if (next > limit) {
                        goto last;
                    }
                    next_hash = snappy_hash(lz4_read32(next), shift);
                    match = src + _table[h];
                    _table[h] = uint16_t(ip - src);
                    if (lz4_read32(ip) == lz4_read32(match) && match < ip) {
                        break;
                    }
                }
            }
            op = ip > anchor ? snappy_put_literal(op, anchor, size_t(ip - anchor), true) : op;
            // the match, and a match again right after it
            for (;;) {
                const size_t len = 4 + lz4_count(ip + 4, match + 4, iend);
                op = snappy_put_copy(op, size_t(ip - match), len);
                ip += len;
                anchor = ip;
                if (ip >= limit) {
                    goto last;
                }
                _table[snappy_hash(lz4_read32(ip - 1), shift)] = uint16_t(ip - 1 - src);
                const uint32_t h = snappy_hash(lz4_read32(ip), shift);
                match = src + _table[h];
                _table[h] = uint16_t(ip - src);
                if (lz4_read32(ip) != lz4_read32(match)) {
                    break;
                }
            }
            next_hash = snappy_hash(lz4_read32(++ip), shift);
        }
    last:
        if (anchor < iend) {
            op = snappy_put_literal(op, anchor, size_t(iend - anchor), false);
        }
        return op;
    }

    LentSnappy::LentSnappy() noexcept {
        auto& k = _kept();
        if (k.lent) {
            _own = std::make_unique<SnappyCompressor>();
            _c = _own.get();
        } else {
            if (!k.compressor) {
                k.compressor = std::make_unique<SnappyCompressor>();
            }
            k.lent = true;
            _kept_by = &k;
            _c = k.compressor.get();
        }
    }

    auto LentSnappy::_kept() noexcept -> Kept& {
        thread_local Kept kept;
        return kept;
    }

    SnappyDecodeResult snappy_decode(const uint8_t* src, size_t n, uint8_t* dst, size_t length) noexcept {
        const uint8_t* ip = src;
        const uint8_t* const iend = src + n;
        uint8_t* op = dst;
        uint8_t* const oend = dst + length;
        auto fail = [&](SnappyDecoded why) noexcept {
            return SnappyDecodeResult {why, size_t(ip - src)};
        };
        while (ip < iend) {
            const unsigned tag = *ip++;
            const unsigned kind = tag & 3;
            if (kind == 0) {
                size_t len = (tag >> 2) + 1;
                if (len <= 16 && iend - ip >= 16 && oend - op >= 16) {
                    lz4_copy16(op, ip);   // the short literal: one wide copy
                    op += len;
                    ip += len;
                    continue;
                }
                if (len > 60) {
                    const size_t bytes = len - 60;
                    if (size_t(iend - ip) < bytes) {
                        return fail(SnappyDecoded::truncated);
                    }
                    size_t m = 0;
                    for (size_t i = 0; i < bytes; ++i) {
                        m |= size_t(ip[i]) << (8 * i);
                    }
                    ip += bytes;
                    len = m + 1;
                }
                if (len > size_t(iend - ip)) {
                    return fail(SnappyDecoded::truncated);
                }
                if (len > size_t(oend - op)) {
                    return fail(SnappyDecoded::overflow);
                }
                sgcl::detail::copy_bytes(op, ip, len);
                op += len;
                ip += len;
                continue;
            }
            size_t len, offset;
            if (kind == 1) {
                if (ip >= iend) {
                    return fail(SnappyDecoded::truncated);
                }
                len = ((tag >> 2) & 7) + 4;
                offset = (size_t(tag >> 5) << 8) | *ip++;
            } else if (kind == 2) {
                if (iend - ip < 2) {
                    return fail(SnappyDecoded::truncated);
                }
                len = (tag >> 2) + 1;
                offset = size_t(ip[0]) | size_t(ip[1]) << 8;
                ip += 2;
            } else {
                if (iend - ip < 4) {
                    return fail(SnappyDecoded::truncated);
                }
                len = (tag >> 2) + 1;
                offset = size_t(ip[0]) | size_t(ip[1]) << 8 | size_t(ip[2]) << 16 | size_t(ip[3]) << 24;
                ip += 4;
            }
            if (offset == 0 || offset > size_t(op - dst)) {
                return fail(SnappyDecoded::offset);
            }
            if (len > size_t(oend - op)) {
                return fail(SnappyDecoded::overflow);
            }
            const uint8_t* m = op - offset;
            uint8_t* const e = op + len;
            if (offset >= 16) {
                do {
                    lz4_copy16(op, m);
                    op += 16;
                    m += 16;
                } while (op < e);
            } else if (offset >= 8) {
                do {
                    lz4_copy8(op, m);
                    op += 8;
                    m += 8;
                } while (op < e);
            } else {
                // the pattern of `offset` bytes, the first eight one by one,
                // then from the nearest multiple of it eight or more back
                for (int i = 0; i < 8; ++i) {
                    op[i] = m[i];
                }
                static constexpr uint8_t step[8] = {0, 8, 8, 9, 8, 10, 12, 14};
                uint8_t* q = op + 8;
                const uint8_t* s = q - step[offset];
                while (q < e) {
                    lz4_copy8(q, s);
                    q += 8;
                    s += 8;
                }
            }
            op = e;
        }
        if (op != oend) {
            return fail(SnappyDecoded::short_data);
        }
        return {SnappyDecoded::ok, 0};
    }

    expected<vector<byte>, error> snappy_decompress_block(const uint8_t* p, size_t n, const limits& l) noexcept {
        uint64_t length;
        const size_t head = snappy_varint(p, n, length);
        if (!head) {
            return unexpected<error>(error(n < 5 ? errc::unexpected_end : errc::corrupt, 0, string("snappy: a block's length that cannot be read")));
        }
        if (length > l.max_size) {
            return unexpected<error>(error(errc::too_large, 0, string("snappy: decompressed data past the limit")));
        }
        // no element makes more than 22 times its bytes (a copy of 3 bytes
        // makes 64): a length the block cannot reach is corrupt before
        // anything is set aside for it (audit compress-a 5)
        if (length > uint64_t(n - head) * SnappyMaxRatio + 64) {
            return unexpected<error>(error(errc::corrupt, 0, string("snappy: a block's length past what its data can make")));
        }
        vector<byte> result;
        sgcl::detail::VectorOverwrite::resize(result, size_t(length) + SnappyOutSlack);   // every byte of length written, or the call fails
        auto r = snappy_decode(p + head, n - head, reinterpret_cast<uint8_t*>(result.data()), size_t(length));
        if (r.status != SnappyDecoded::ok) {
            const errc code = r.status == SnappyDecoded::truncated ? errc::unexpected_end : errc::corrupt;
            return unexpected<error>(error(code, head + r.at, string(snappy_why(r.status))));
        }
        result.resize(size_t(length));
        give_back_room(result, n);   // the decoder's slack alone past the stated length: kept (DESIGN 1016)
        return result;
    }

    void SnappyFramedEncoder::reset() noexcept {
        _fill = 0;
    }

    SnappyChunkResult snappy_chunk(SnappyChunk kind, const uint8_t* body, size_t len, uint8_t* dst) noexcept {
        SnappyChunkResult r;
        if (len < 4) {
            r.text = "snappy: a chunk too short for its checksum";
            return r;
        }
        const uint32_t crc = uint32_t(body[0]) | uint32_t(body[1]) << 8 | uint32_t(body[2]) << 16 | uint32_t(body[3]) << 24;
        const uint8_t* data = body + 4;
        const size_t n = len - 4;
        if (kind == SnappyChunk::uncompressed) {
            if (n > SnappyFragment) {
                r.text = "snappy: an uncompressed chunk of more than 64 KB";
                return r;
            }
            sgcl::detail::copy_bytes(dst, data, n);
            r.made = n;
        } else {
            uint64_t length;
            const size_t head = snappy_varint(data, n, length);
            if (!head) {
                r.text = "snappy: a chunk's length that cannot be read";
                r.at = 4;
                return r;
            }
            if (length > SnappyFragment) {
                r.text = "snappy: a compressed chunk of more than 64 KB of data";
                r.at = 4;
                return r;
            }
            auto d = snappy_decode(data + head, n - head, dst, size_t(length));
            if (d.status != SnappyDecoded::ok) {
                r.text = snappy_why(d.status);
                r.at = 4 + head + d.at;
                return r;
            }
            r.made = size_t(length);
        }
        if (snappy_crc(dst, r.made) != crc) {
            r.made = 0;
            r.code = errc::checksum;
            r.text = "snappy: a chunk's checksum does not match";
            return r;
        }
        r.text = nullptr;
        return r;
    }

    expected<vector<byte>, error> snappy_decompress_framed(const uint8_t* p, size_t n, const limits& l) noexcept {
        auto fail = [](errc code, uint64_t at, const char* text) noexcept {
            return unexpected<error>(error(code, at, string(text)));
        };
        if (n == 0) {
            return fail(errc::unexpected_end, 0, "snappy: no stream identifier");
        }
        vector<byte> result;
        size_t capacity = 0;
        size_t total = 0;
        size_t at = 0;
        bool started = false;
        while (at < n) {
            if (n - at < 4) {
                return fail(errc::unexpected_end, n, "snappy: unexpected end in a chunk's header");
            }
            const uint8_t type = p[at];
            const size_t len = size_t(p[at + 1]) | size_t(p[at + 2]) << 8 | size_t(p[at + 3]) << 16;
            const SnappyChunk kind = snappy_chunk_kind(type);
            if (len > n - at - 4) {
                return fail(errc::unexpected_end, n, "snappy: unexpected end in a chunk");
            }
            const uint8_t* body = p + at + 4;
            if (!started && kind != SnappyChunk::identifier) {
                return fail(errc::invalid_header, at, "snappy: the stream does not begin with its identifier");
            }
            switch (kind) {
                case SnappyChunk::identifier:
                    if (len != 6 || std::memcmp(body, SnappyIdentifier + 4, 6) != 0) {
                        return fail(errc::invalid_header, at, "snappy: a wrong stream identifier");
                    }
                    started = true;
                    break;
                case SnappyChunk::skip:
                    break;
                case SnappyChunk::bad:
                    return fail(errc::corrupt, at, "snappy: a reserved chunk that may not be skipped");
                case SnappyChunk::compressed:
                case SnappyChunk::uncompressed: {
                    if (total + SnappyFragment + SnappyOutSlack > capacity) {
                        // a chunk makes 64 KB at most, and total stays within the limit
                        const size_t c = std::max<size_t>({capacity * 2, total + SnappyFragment + SnappyOutSlack, size_t(1) << 17});
                        vector<byte> grown;
                        sgcl::detail::VectorOverwrite::resize(grown, c);
                        sgcl::detail::copy_bytes(grown.data(), result.data(), total);
                        result = std::move(grown);
                        capacity = result.size();
                    }
                    auto r = snappy_chunk(kind, body, len, reinterpret_cast<uint8_t*>(result.data()) + total);
                    if (r.text) {
                        return fail(r.code, at + 4 + r.at, r.text);
                    }
                    total += r.made;
                    if (total > l.max_size) {
                        return fail(errc::too_large, at, "snappy: decompressed data past the limit");
                    }
                    break;
                }
            }
            at += 4 + len;
        }
        result.resize(total);
        give_back_room(result, n);   // a room past twice the result and 8 times the input given back (DESIGN 1016)
        return result;
    }

    void SnappyFramedDecoder::reset() noexcept {
        _have = 0;
        _started = false;
        _in_chunk = false;
        _skip = 0;
        _out_begin = _out_end = 0;
        _taken = 0;
        error = errc::corrupt;
        error_text = nullptr;
    }

    auto SnappyFramedDecoder::decode(const uint8_t*& in, const uint8_t* end, bool final, uint8_t* out, size_t& pos, size_t cap) noexcept -> CodecStatus {
        for (;;) {
            if (_out_begin < _out_end) {
                const size_t k = std::min(_out_end - _out_begin, cap - pos);
                sgcl::detail::copy_bytes(out + pos, _window.get() + _out_begin, k);
                pos += k;
                _out_begin += k;
                if (_out_begin < _out_end) {
                    return CodecStatus::need_room;
                }
            }
            if (_skip) {
                const size_t k = size_t(std::min<uint64_t>(_skip, uint64_t(end - in)));
                in += k;
                _taken += k;
                _skip -= k;
                if (_skip) {
                    return _more(final, "snappy: unexpected end in a chunk");
                }
                continue;
            }
            if (!_in_chunk) {
                // the chunk's header
                if (in == end && _have == 0) {
                    if (final) {
                        if (_started) {
                            return CodecStatus::done;
                        }
                        return _fail(errc::unexpected_end, "snappy: no stream identifier");
                    }
                    return CodecStatus::need_input;
                }
                const size_t k = std::min(size_t(4) - _have, size_t(end - in));
                sgcl::detail::copy_bytes(_head + _have, in, k);
                _have += k;
                in += k;
                _taken += k;
                if (_have < 4) {
                    return _more(final, "snappy: unexpected end in a chunk's header");
                }
                _have = 0;
                _kind = snappy_chunk_kind(_head[0]);
                _len = size_t(_head[1]) | size_t(_head[2]) << 8 | size_t(_head[3]) << 16;
                _chunk_at = _taken - 4;
                if (!_started && _kind != SnappyChunk::identifier) {
                    return _fail(errc::invalid_header, "snappy: the stream does not begin with its identifier");
                }
                if (_kind == SnappyChunk::bad) {
                    return _fail(errc::corrupt, "snappy: a reserved chunk that may not be skipped");
                }
                if (_kind == SnappyChunk::skip) {
                    _skip = _len;
                    continue;
                }
                if ((_kind == SnappyChunk::identifier && _len != 6) || _len > snappy_bound(SnappyFragment) + 4) {
                    return _fail(_kind == SnappyChunk::identifier ? errc::invalid_header : errc::corrupt,
                                 _kind == SnappyChunk::identifier ? "snappy: a wrong stream identifier" : "snappy: a chunk longer than 64 KB compresses to");
                }
                _in_chunk = true;
                _body_have = 0;
            }
            // the chunk's body: from the input when it is all there, else gathered
            const uint8_t* body;
            if (_body_have == 0 && size_t(end - in) >= _len) {
                body = in;
                in += _len;
                _taken += _len;
            } else {
                const size_t k = std::min(_len - _body_have, size_t(end - in));
                sgcl::detail::copy_bytes(_body.get() + _body_have, in, k);
                _body_have += k;
                in += k;
                _taken += k;
                if (_body_have < _len) {
                    return _more(final, "snappy: unexpected end in a chunk");
                }
                body = _body.get();
            }
            _in_chunk = false;
            if (_kind == SnappyChunk::identifier) {
                if (std::memcmp(body, SnappyIdentifier + 4, 6) != 0) {
                    return _fail(errc::invalid_header, "snappy: a wrong stream identifier");
                }
                _started = true;
                continue;
            }
            auto r = snappy_chunk(_kind, body, _len, _window.get());
            if (r.text) {
                _taken = _chunk_at + 4 + r.at;
                return _fail(r.code, r.text);
            }
            _out_begin = 0;
            _out_end = r.made;
        }
    }
}

namespace sgcl::inline v1::compress::detail {
    auto SnappyFramedDecoder::_fail(errc code, const char* text) noexcept -> CodecStatus {
        error = code;
        error_text = text;
        return CodecStatus::failed;
    }
}
