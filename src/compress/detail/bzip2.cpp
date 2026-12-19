//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/detail/bzip2.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/compress/detail/bzip2.h>
#include <sgcl/compress/error.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/hash/crc.h>
#include <sgcl/hash/detail/crc_arm64.h>
#include <sgcl/hash/detail/crc_fold.h>
#include <sgcl/hash/detail/crc_paths.h>
#include <sgcl/hash/detail/crc_x86.h>   // IWYU pragma: keep (needed by x86-64: the macros its #if lines test there)

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <utility>

namespace sgcl::inline v1::compress::detail {
    // CRC-32/BZIP2 is CRC-32's polynomial with the bytes most significant
    // bit first: from 32 bytes up hash's folding engine (crc_fold.h: the
    // register moved to the top of the 64-bit frame and reflected, the
    // bytes' bits reversed on the way in), slicing by eight below that and
    // without carry-less multiplication. 2026-10-14, M2: 127 bytes 93 -> 22
    // ns, 4 KB about 0.5 -> 36 GB/s
    uint32_t bzip2_crc_update(uint32_t crc, const uint8_t* p, size_t n) noexcept {
#if defined(SGCL_HASH_ARM64) || defined(SGCL_HASH_X86)
        if (n >= 32 && hash::detail::crc_fold_ready()) {
            const uint64_t r = hash::detail::crc_reflect(uint64_t(crc) << 32, 64);
            return uint32_t(hash::detail::crc_reflect(hash::detail::crc_fold_any(hash::detail::crc_fold_of<0xEDB88320u>, r, p, n, true), 64) >> 32);
        }
#endif
        auto& t = Bzip2Crc.t;
        while (n >= 8) {
            uint32_t x = crc ^ (uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | uint32_t(p[3]));
            uint32_t y = uint32_t(p[4]) << 24 | uint32_t(p[5]) << 16 | uint32_t(p[6]) << 8 | uint32_t(p[7]);
            crc = t[7][x >> 24] ^ t[6][(x >> 16) & 255] ^ t[5][(x >> 8) & 255] ^ t[4][x & 255]
                ^ t[3][y >> 24] ^ t[2][(y >> 16) & 255] ^ t[1][(y >> 8) & 255] ^ t[0][y & 255];
            p += 8;
            n -= 8;
        }
        while (n--) {
            crc = (crc << 8) ^ t[0][(crc >> 24) ^ *p++];
        }
        return crc;
    }

    auto Bzip2Decoder::decode(const uint8_t*& in, const uint8_t* end, bool final, uint8_t* out, size_t& pos, size_t cap) noexcept -> Bzip2Status {
        for (;;) {
            switch (_stage) {
                case Stage::stream: {
                    if (_streams && _count == 0 && in == end) {
                        if (final) {
                            _stage = Stage::done;
                            return Bzip2Status::done;
                        }
                        return Bzip2Status::need_input;
                    }
                    if (!_have(32, in, end)) {
                        return _starve(final);
                    }
                    uint32_t v = _get(32);
                    if ((v >> 8) != 0x425A68 || (v & 255) < '1' || (v & 255) > '9') {   // "BZh" and the block size
                        _count += 32;   // the header given back: the error is at its first byte, as the other formats' are
                        return _fail(errc::invalid_header, (v >> 8) != 0x425A68 ? (_streams ? "bzip2: data after the end of the stream that is not another stream" : "bzip2: not a bzip2 stream")
                                                                                : "bzip2: block size outside 1..9");
                    }
                    uint32_t level = (v & 255) - '0';
                    // the block's room grows with its symbols (_grow_tt): the
                    // header's block size is believed only as far as the
                    // data reaches (DESIGN 548 a)
                    _block_max = level * 100000;
                    _stream_crc = 0;
                    ++_streams;
                    _stage = Stage::block_magic;
                    break;
                }
                case Stage::block_magic: {
                    if (!_have(48, in, end)) {
                        return _starve(final);
                    }
                    uint64_t magic = uint64_t(_get(24)) << 24;
                    magic |= _get(24);
                    if (magic == 0x314159265359) {   // the digits of pi
                        _stage = Stage::block_crc;
                    } else if (magic == 0x177245385090) {   // the square root of pi
                        _stage = Stage::stream_crc;
                    } else {
                        return _fail(errc::corrupt, "bzip2: bad block magic");
                    }
                    break;
                }
                case Stage::block_crc: {
                    if (!_have(32 + 1 + 24, in, end)) {
                        return _starve(final);
                    }
                    _want_crc = _get(32);
                    if (_get(1)) {
                        // bzip2 0.9.5 stopped writing them; Go refuses them too
                        return _fail(errc::unsupported, "bzip2: randomised blocks (deprecated since bzip2 0.9.5) are not supported");
                    }
                    _orig_ptr = _get(24);
                    _stage = Stage::used_map;
                    break;
                }
                case Stage::used_map: {
                    if (!_have(16, in, end)) {
                        return _starve(final);
                    }
                    _used_map = _get(16);
                    _used_index = 0;
                    _in_use = 0;
                    _stage = Stage::used_bits;
                    break;
                }
                case Stage::used_bits: {
                    // the bytes the block uses: 16 ranges of 16, a map of the ranges present
                    while (_used_index < 16) {
                        if (_used_map & (0x8000u >> _used_index)) {
                            if (!_have(16, in, end)) {
                                return _starve(final);
                            }
                            uint32_t v = _get(16);
                            for (unsigned j = 0; j < 16; ++j) {
                                if (v & (0x8000u >> j)) {
                                    _mtf[_in_use++] = uint8_t(_used_index * 16 + j);
                                }
                            }
                        }
                        ++_used_index;
                    }
                    if (_in_use == 0) {
                        return _fail(errc::corrupt, "bzip2: a block that uses no byte");
                    }
                    _alphabet = _in_use + 2;
                    _stage = Stage::groups;
                    break;
                }
                case Stage::groups: {
                    if (!_have(3 + 15, in, end)) {
                        return _starve(final);
                    }
                    _groups = _get(3);
                    _selector_count = _get(15);
                    if (_groups < 2 || _groups > MaxGroups) {
                        return _fail(errc::corrupt, "bzip2: number of Huffman tables outside 2..6");
                    }
                    if (_selector_count == 0) {
                        return _fail(errc::corrupt, "bzip2: no selectors");
                    }
                    _index = 0;
                    _unary = 0;
                    _stage = Stage::selectors;
                    break;
                }
                case Stage::selectors: {
                    // each a table's position in a move-to-front list, in unary
                    while (_index < _selector_count) {
                        if (!_have(1, in, end)) {
                            return _starve(final);
                        }
                        if (_get(1)) {
                            if (++_unary >= _groups) {
                                return _fail(errc::corrupt, "bzip2: selector past the tables");
                            }
                        } else {
                            if (_index == _selectors_size) {
                                _grow_selectors();
                            }
                            _selectors[_index++] = uint8_t(_unary);
                            _unary = 0;
                        }
                    }
                    uint8_t order[MaxGroups];
                    for (unsigned g = 0; g < MaxGroups; ++g) {
                        order[g] = uint8_t(g);
                    }
                    for (unsigned i = 0; i < _selector_count; ++i) {
                        unsigned k = _selectors[i];
                        uint8_t v = order[k];
                        for (; k > 0; --k) {
                            order[k] = order[k - 1];
                        }
                        order[0] = v;
                        _selectors[i] = v;
                    }
                    _table = 0;
                    _stage = Stage::table_start;
                    break;
                }
                case Stage::table_start: {
                    if (!_have(5, in, end)) {
                        return _starve(final);
                    }
                    _length = _get(5);
                    _index = 0;
                    _step = false;
                    _stage = Stage::table_lengths;
                    break;
                }
                case Stage::table_lengths: {
                    // each symbol's length is the previous one's, changed by
                    // pairs of bits: 1 then 0 adds one, 1 then 1 takes one
                    // away, 0 ends the symbol; it stays within 1..20
                    while (_index < _alphabet) {
                        if (!_step) {
                            if (_length < 1 || _length > int32_t(MaxCodeBits)) {
                                return _fail(errc::corrupt, "bzip2: Huffman code length outside 1..20");
                            }
                            if (!_have(1, in, end)) {
                                return _starve(final);
                            }
                            if (_get(1)) {
                                _step = true;
                            } else {
                                _lengths[_index++] = uint8_t(_length);
                            }
                        } else {
                            if (!_have(1, in, end)) {
                                return _starve(final);
                            }
                            _length += _get(1) ? -1 : 1;
                            _step = false;
                        }
                    }
                    _build(_tables[_table]);
                    if (++_table < _groups) {
                        _stage = Stage::table_start;
                        break;
                    }
                    std::memset(_counts, 0, sizeof(_counts));
                    _size = 0;
                    _deferred = 0;
                    _run_count = 0;
                    _group_left = 0;
                    _group = 0;
                    _run = 0;
                    _weight = 1;
                    _stage = Stage::symbols;
                    break;
                }
                case Stage::symbols: {
                    auto st = _symbols(in, end, final);
                    if (st) {
                        return *st;
                    }
                    _inverse();
                    _stage = Stage::output;
                    break;
                }
                case Stage::output: {
                    if (!_output(out, pos, cap)) {
                        return Bzip2Status::need_room;
                    }
                    uint32_t crc = ~_crc;
                    if (crc != _want_crc) {
                        return _fail(errc::checksum, "bzip2: block CRC mismatch");
                    }
                    _stream_crc = ((_stream_crc << 1) | (_stream_crc >> 31)) ^ crc;
                    _stage = Stage::block_magic;
                    break;
                }
                case Stage::stream_crc: {
                    if (!_have(32, in, end)) {
                        return _starve(final);
                    }
                    if (_get(32) != _stream_crc) {
                        return _fail(errc::checksum, "bzip2: stream CRC mismatch");
                    }
                    // the stream ends at a byte; another may follow
                    _count -= _count % 8;
                    _stage = Stage::stream;
                    break;
                }
                case Stage::done:
                    return Bzip2Status::done;
                case Stage::failed:
                    return Bzip2Status::failed;
            }
        }
    }

    void Bzip2Decoder::_build(Table& t) noexcept {
        std::memset(t.count, 0, sizeof(t.count));
        t.max_length = 0;
        for (unsigned i = 0; i < _alphabet; ++i) {
            ++t.count[_lengths[i]];
            t.max_length = std::max<uint32_t>(t.max_length, _lengths[i]);
        }
        uint32_t code = 0;
        uint16_t index = 0;
        uint16_t next[MaxCodeBits + 1];
        for (unsigned l = 1; l <= MaxCodeBits; ++l) {
            t.first[l] = code;
            t.index[l] = index;
            next[l] = index;
            index = uint16_t(index + t.count[l]);
            code = (code + t.count[l]) << 1;
        }
        for (unsigned i = 0; i < _alphabet; ++i) {
            t.symbols[next[_lengths[i]]++] = uint16_t(i);
        }
        std::memset(t.root, 0, sizeof(t.root));
        for (unsigned l = 1; l <= RootBits; ++l) {
            for (unsigned k = 0; k < t.count[l] && t.first[l] + k < (1u << l); ++k) {
                uint32_t c = t.first[l] + k;
                uint16_t entry = uint16_t(t.symbols[t.index[l] + k] << 5 | l);
                uint32_t from = c << (RootBits - l);
                uint32_t to = (c + 1) << (RootBits - l);
                for (uint32_t j = from; j < to; ++j) {
                    t.root[j] = entry;
                }
            }
        }
    }

    auto Bzip2Decoder::_symbols(const uint8_t*& in, const uint8_t* end, bool final) noexcept -> optional<Bzip2Status> {
        // the hot loop keeps the state in locals, written back on the way out
        uint64_t bits = _bits;
        uint32_t count = _count;
        const uint8_t* p = in;
        uint32_t size = _size;           // the symbols written into tt
        uint32_t deferred = _deferred;   // and those of the runs set aside (_defer)
        uint32_t run = _run;
        uint32_t weight = _weight;
        uint32_t group_left = _group_left;
        const uint32_t block_max = _block_max;
        const uint32_t eob = _alphabet - 1;
        uint32_t* tt = _tt.get();
        // the symbols tt holds now, within what the header still allows after
        // the runs set aside: size + deferred never passes block_max
        uint32_t room = std::min(block_max - deferred, _tt_size);
        const Table* table = _group_left ? &_tables[_selectors[_group - 1]] : nullptr;
        auto save = [&] {
            _pulled += uint64_t(p - in);
            in = p;
            _bits = bits;
            _count = count;
            _size = size;
            _deferred = deferred;
            _run = run;
            _weight = weight;
            _group_left = group_left;
        };
        for (;;) {
            if (count < MaxCodeBits) {
                if (end - p >= 8) {
                    uint64_t w = 0;
                    for (int k = 0; k < 8; ++k) {
                        w = w << 8 | p[k];
                    }
                    uint32_t take = (63 - count) >> 3;
                    bits = bits << (8 * take) | w >> (64 - 8 * take);
                    count += 8 * take;
                    p += take;
                } else {
                    while (count <= 56 && p < end) {
                        bits = bits << 8 | *p++;
                        count += 8;
                    }
                    if (count < MaxCodeBits) {
                        // a valid stream has its end (80 bits) after the last symbol
                        save();
                        if (final) {
                            return _fail(errc::unexpected_end, "bzip2: unexpected end of the compressed data");
                        }
                        return Bzip2Status::need_input;
                    }
                }
            }
            if (group_left == 0) {
                if (_group >= _selector_count) {
                    save();
                    return _fail(errc::corrupt, "bzip2: more groups of symbols than selectors");
                }
                table = &_tables[_selectors[_group++]];
                group_left = GroupSize;
            }
            uint32_t peek = uint32_t(bits >> (count - MaxCodeBits)) & ((1u << MaxCodeBits) - 1);
            uint32_t entry = table->root[peek >> (MaxCodeBits - RootBits)];
            uint32_t symbol, length;
            if (entry) {
                symbol = entry >> 5;
                length = entry & 31;
            } else {
                length = RootBits + 1;
                for (;; ++length) {
                    if (length > table->max_length) {
                        save();
                        return _fail(errc::corrupt, "bzip2: invalid Huffman code");
                    }
                    uint32_t c = peek >> (MaxCodeBits - length);
                    uint32_t k = c - table->first[length];
                    if (k < table->count[length]) {
                        symbol = table->symbols[table->index[length] + k];
                        break;
                    }
                }
            }
            count -= length;
            --group_left;
            if (symbol <= 1) {
                // RUNA adds the weight, RUNB twice the weight; the weight doubles
                run += weight << symbol;
                weight <<= 1;
                if (run > block_max) {
                    save();
                    return _fail(errc::corrupt, "bzip2: a run past the block size");
                }
                continue;
            }
            if (run) {
                const uint8_t b = _mtf[0];
                _counts[b] += run;
                if (run > room - size) {
                    if (run > block_max - size - deferred) {
                        save();
                        return _fail(errc::corrupt, "bzip2: a run past the block size");
                    }
                    if (size + run <= MinRoom) {
                        _grow_tt(size, size + run);
                        tt = _tt.get();
                        room = std::min(block_max - deferred, _tt_size);
                    }
                }
                if (run <= room - size) {
                    for (uint32_t i = 0; i < run; ++i) {
                        tt[size + i] = b;
                    }
                    size += run;
                } else {
                    // the room is not grown for what a few bits name
                    _defer(size, run, b);
                    deferred += run;
                    room = std::min(room, block_max - deferred);
                }
                run = 0;
                weight = 1;
            }
            if (symbol == eob) {
                save();
                if (_orig_ptr >= size + deferred) {
                    return _fail(errc::corrupt, "bzip2: original pointer outside the block");
                }
                if (deferred) {
                    _expand(size);
                }
                return nullopt;
            }
            if (size >= room) {
                if (size + deferred >= block_max) {
                    save();
                    return _fail(errc::corrupt, "bzip2: block larger than its header allows");
                }
                _grow_tt(size, size + 1);
                tt = _tt.get();
                room = std::min(block_max - deferred, _tt_size);
            }
            // the byte at the position, moved to the front
            uint32_t k = symbol - 1;
            uint8_t b = _mtf[k];
            // the two runs overlap: move_bytes reads every block
            // before it writes one (memmove past 32 bytes)
            sgcl::detail::move_bytes(_mtf + 1, _mtf, k);
            _mtf[0] = b;
            ++_counts[b];
            tt[size++] = b;
        }
    }

    void Bzip2Decoder::_grow_tt(uint32_t have, uint32_t need) noexcept {
        const uint32_t n = std::min(_block_max, std::max({need, _tt_size * 2, MinRoom}));
        std::unique_ptr<uint32_t[]> t(new uint32_t[n]);
        if (have) {
            sgcl::detail::copy_bytes(t.get(), _tt.get(), size_t(have) * sizeof(uint32_t));
        }
        if (secret && _tt) {
            crypto::detail::secure_zero(_tt.get(), size_t(_tt_size) * sizeof(uint32_t));
        }
        _tt = std::move(t);
        _tt_size = n;
    }

    void Bzip2Decoder::_defer(uint32_t at, uint32_t length, uint8_t b) noexcept {
        if (_run_count == _runs_size) {
            const uint32_t n = std::max(_runs_size * 2, uint32_t(16));
            std::unique_ptr<uint64_t[]> r(new uint64_t[n]);
            if (_run_count) {
                sgcl::detail::copy_bytes(r.get(), _runs.get(), size_t(_run_count) * sizeof(uint64_t));
            }
            if (secret && _runs) {
                crypto::detail::secure_zero(_runs.get(), size_t(_runs_size) * sizeof(uint64_t));
            }
            _runs = std::move(r);
            _runs_size = n;
        }
        _runs[_run_count++] = uint64_t(at) << 32 | uint64_t(length) << 8 | b;
    }

    void Bzip2Decoder::_grow_selectors() noexcept {
        const uint32_t n = std::min(uint32_t(MaxSelectors), std::max(_selectors_size * 2, uint32_t(256)));
        std::unique_ptr<uint8_t[]> s(new uint8_t[n]);
        if (_selectors_size) {
            sgcl::detail::copy_bytes(s.get(), _selectors.get(), _selectors_size);
            if (secret) {
                crypto::detail::secure_zero(_selectors.get(), _selectors_size);
            }
        }
        _selectors = std::move(s);
        _selectors_size = n;
    }

    void Bzip2Decoder::_expand(uint32_t size) noexcept {
        const uint32_t total = size + _deferred;
        const uint64_t* runs = _runs.get();
        if (total > _tt_size) {
            // a block of the whole size, the symbols and the runs copied in order
            std::unique_ptr<uint32_t[]> t(new uint32_t[total]);
            const uint32_t* from = _tt.get();
            uint32_t* to = t.get();
            uint32_t at = 0;
            for (uint32_t i = 0; i < _run_count; ++i) {
                const uint32_t where = uint32_t(runs[i] >> 32), length = uint32_t(runs[i]) >> 8;
                sgcl::detail::copy_bytes(to, from + at, size_t(where - at) * sizeof(uint32_t));
                to += where - at;
                std::fill_n(to, length, uint32_t(uint8_t(runs[i])));
                to += length;
                at = where;
            }
            sgcl::detail::copy_bytes(to, from + at, size_t(size - at) * sizeof(uint32_t));
            if (secret) {
                crypto::detail::secure_zero(_tt.get(), size_t(_tt_size) * sizeof(uint32_t));
            }
            _tt = std::move(t);
            _tt_size = total;
        } else {
            // in place, from the back: each stretch of symbols moved past
            // the runs before it, the run filled in below it
            uint32_t* tt = _tt.get();
            uint32_t end = size;
            uint32_t shift = _deferred;
            for (uint32_t i = _run_count; i-- > 0;) {
                const uint32_t where = uint32_t(runs[i] >> 32), length = uint32_t(runs[i]) >> 8;
                sgcl::detail::move_bytes(tt + where + shift, tt + where, size_t(end - where) * sizeof(uint32_t));
                shift -= length;
                std::fill_n(tt + where + shift, length, uint32_t(uint8_t(runs[i])));
                end = where;
            }
        }
        _size = total;
        _deferred = 0;
        _run_count = 0;
    }

    void Bzip2Decoder::_inverse() noexcept {
        uint32_t* tt = _tt.get();
        uint32_t start[256];
        uint32_t sum = 0;
        for (unsigned b = 0; b < 256; ++b) {
            start[b] = sum;
            sum += _counts[b];
        }
        for (uint32_t i = 0; i < _size; ++i) {
            uint8_t b = uint8_t(tt[i]);
            tt[start[b]++] |= i << 8;
        }
        _position = tt[_orig_ptr] >> 8;
        _left = _size;
        _last = -1;
        _same = 0;
        _repeat = 0;
        _crc = 0xFFFFFFFFu;
    }

    bool Bzip2Decoder::_output(uint8_t* out, size_t& pos, size_t cap) noexcept {
        const uint32_t* tt = _tt.get();
        size_t at = pos;
        uint32_t position = _position;
        uint32_t left = _left;
        int last = _last;
        uint32_t same = _same;
        uint32_t repeat = _repeat;
        for (;;) {
            if (repeat) {
                if (at == cap) {
                    break;
                }
                size_t n = std::min<size_t>(repeat, cap - at);
                sgcl::detail::fill_bytes(out + at, (unsigned char)last, n);
                at += n;
                repeat -= uint32_t(n);
                continue;
            }
            if (!left) {
                break;
            }
            if (same == 4) {
                // the symbol after four equal bytes is their count, no byte
                // of its own: taken with no room left too, so that a block
                // whose last symbol is a count of 0 ends at its exact size
                // (a 7z entry is read into a buffer of exactly its size)
                uint32_t t = tt[position];
                position = t >> 8;
                --left;
                repeat = t & 255;
                same = 0;
                continue;
            }
            if (at == cap) {
                break;
            }
            uint32_t t = tt[position];
            position = t >> 8;
            --left;
            int b = int(t & 255);
            same = b == last ? same + 1 : 1;
            last = b;
            out[at++] = uint8_t(b);
        }
        _crc = bzip2_crc_update(_crc, out + pos, at - pos);
        pos = at;
        _position = position;
        _left = left;
        _last = last;
        _same = same;
        _repeat = repeat;
        return !left && !repeat;
    }

    bool Bzip2Decoder::_have(uint32_t k, const uint8_t*& in, const uint8_t* end) noexcept {
        while (_count <= 56 && in < end) {
            _bits = _bits << 8 | *in++;
            _count += 8;
            ++_pulled;
        }
        return _count >= k;
    }

    auto Bzip2Decoder::_fail(errc code, const char* text) noexcept -> Bzip2Status {
        error = code;
        error_text = text;
        _stage = Stage::failed;
        return Bzip2Status::failed;
    }
}

namespace sgcl::inline v1::compress::detail {
    void Bzip2Decoder::wipe() noexcept {
        if (_tt) {
            crypto::detail::secure_zero(_tt.get(), size_t(_tt_size) * sizeof(uint32_t));
        }
        if (_runs) {
            crypto::detail::secure_zero(_runs.get(), size_t(_runs_size) * sizeof(uint64_t));
        }
        if (_selectors) {
            crypto::detail::secure_zero(_selectors.get(), _selectors_size);
        }
        crypto::detail::secure_zero(_mtf, sizeof _mtf);
        crypto::detail::secure_zero(_counts, sizeof _counts);
        _bits = 0;
        _count = 0;
        _last = -1;
        _same = 0;
        _repeat = 0;
        _crc = 0;
        _stream_crc = 0;
        _want_crc = 0;
        _orig_ptr = 0;
    }

    void Bzip2Decoder::reset() noexcept {
        _stage = Stage::stream;
        _bits = 0;
        _count = 0;
        _pulled = 0;
        _streams = 0;
        error = errc::corrupt;
        error_text = nullptr;
    }
}
