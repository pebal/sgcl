//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/detail/brotli_decode.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/compress/detail/block.h>
#include <sgcl/compress/detail/brotli_decode.h>
#include <sgcl/compress/detail/brotli_dictionary.h>
#include <sgcl/compress/detail/codec_stream.h>
#include <sgcl/compress/detail/lz4_block.h>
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
#include <memory>
#include <utility>
#include <vector>

namespace sgcl::inline v1::compress::detail {
    uint32_t brotli_build_table(std::vector<BrotliEntry>& pool, const uint8_t* lengths, unsigned alphabet, unsigned single,
                                       bool one) noexcept {
        const uint32_t start = uint32_t(pool.size());
        pool.resize(start + (size_t(1) << BrotliRootBits));
        if (one) {
            for (unsigned i = 0; i < (1u << BrotliRootBits); ++i) {
                pool[start + i] = {uint16_t(single), 0};
            }
            return start;
        }
        unsigned counts[16] = {};
        for (unsigned s = 0; s < alphabet; ++s) {
            ++counts[lengths[s]];
        }
        counts[0] = 0;
        unsigned first[16];
        unsigned code = 0;
        for (unsigned l = 1; l < 16; ++l) {
            code = (code + counts[l - 1]) << 1;
            first[l] = code;
        }
        // the second tables: for each 8-bit prefix of a longer code, as deep
        // as its longest code
        uint8_t sub_bits[256] = {};
        unsigned next[16];
        std::copy(first, first + 16, next);
        for (unsigned s = 0; s < alphabet; ++s) {
            const unsigned l = lengths[s];
            if (l > BrotliRootBits) {
                const unsigned rev = brotli_reverse(next[l]++, l);
                const unsigned low = rev & ((1u << BrotliRootBits) - 1);
                sub_bits[low] = uint8_t(std::max<unsigned>(sub_bits[low], l - BrotliRootBits));
            }
        }
        for (unsigned i = 0; i < 256; ++i) {
            if (sub_bits[i]) {
                const size_t at = pool.size() - start;
                pool.resize(pool.size() + (size_t(1) << sub_bits[i]));
                pool[start + i] = {uint16_t(at), uint8_t(BrotliRootBits + sub_bits[i])};
            }
        }
        BrotliEntry* root = pool.data() + start;
        std::copy(first, first + 16, next);
        for (unsigned s = 0; s < alphabet; ++s) {
            const unsigned l = lengths[s];
            if (!l) {
                continue;
            }
            const unsigned rev = brotli_reverse(next[l]++, l);
            if (l <= BrotliRootBits) {
                for (unsigned i = rev; i < (1u << BrotliRootBits); i += 1u << l) {
                    root[i] = {uint16_t(s), uint8_t(l)};
                }
            } else {
                const BrotliEntry link = root[rev & ((1u << BrotliRootBits) - 1)];
                const unsigned sb = link.bits - BrotliRootBits;
                const unsigned rl = l - BrotliRootBits;
                BrotliEntry* sub = root + link.value;
                for (unsigned i = rev >> BrotliRootBits; i < (1u << sb); i += 1u << rl) {
                    sub[i] = {uint16_t(s), uint8_t(rl)};
                }
            }
        }
        return start;
    }

    bool brotli_read_code(BrotliBits& b, unsigned alphabet, unsigned max_symbol, std::vector<BrotliEntry>& pool, uint32_t& table) noexcept {
        uint8_t lengths[704];
        std::fill(lengths, lengths + alphabet, uint8_t(0));
        const unsigned hskip = b.read(2);
        if (hskip == 1) {
            // a simple code: 1 to 4 symbols of ALPHABET_BITS each
            unsigned bits = 0;
            while ((1u << bits) < alphabet) {
                ++bits;
            }
            const unsigned nsym = b.read(2) + 1;
            unsigned sym[4];
            for (unsigned i = 0; i < nsym; ++i) {
                sym[i] = b.read(bits);
                if (sym[i] >= max_symbol) {
                    return false;
                }
                for (unsigned j = 0; j < i; ++j) {
                    if (sym[j] == sym[i]) {
                        return false;
                    }
                }
            }
            if (nsym == 1) {
                table = brotli_build_table(pool, lengths, alphabet, sym[0], true);
                return true;
            }
            if (nsym == 2) {
                lengths[sym[0]] = 1;
                lengths[sym[1]] = 1;
            } else if (nsym == 3) {
                lengths[sym[0]] = 1;
                lengths[sym[1]] = 2;
                lengths[sym[2]] = 2;
            } else if (b.read(1)) {
                lengths[sym[0]] = 1;
                lengths[sym[1]] = 2;
                lengths[sym[2]] = 3;
                lengths[sym[3]] = 3;
            } else {
                for (unsigned i = 0; i < 4; ++i) {
                    lengths[sym[i]] = 2;
                }
            }
            table = brotli_build_table(pool, lengths, alphabet);
            return true;
        }
        // a complex code: the code-length code's lengths, then the lengths
        uint8_t cl[18] = {};
        unsigned space = 32;
        unsigned nonzero = 0;
        unsigned last_nonzero = 0;
        for (unsigned i = hskip; i < 18; ++i) {
            if (b.count < 4) {
                b.refill();
            }
            // the code of the code-length code lengths, canonical of the
            // lengths 0:2 1:4 2:3 3:2 4:2 5:4 (by four bits read: their length and value)
            static constexpr uint8_t len_of[16] = {2, 2, 2, 3, 2, 2, 2, 4, 2, 2, 2, 3, 2, 2, 2, 4};
            static constexpr uint8_t value_of[16] = {0, 4, 3, 2, 0, 4, 3, 1, 0, 4, 3, 2, 0, 4, 3, 5};
            const unsigned v = b.peek(4);
            b.skip(len_of[v]);
            const unsigned l = value_of[v];
            cl[BrotliCodeLengthOrder[i]] = uint8_t(l);
            if (l) {
                space -= 32u >> l;
                ++nonzero;
                last_nonzero = BrotliCodeLengthOrder[i];
                if (space - 1u >= 32u) {   // 0, or wrapped past it
                    break;
                }
            }
        }
        if (!(nonzero == 1 || space == 0)) {
            return false;
        }
        BrotliEntry cl_table[1 << BrotliRootBits];
        {
            std::vector<BrotliEntry> tmp;
            tmp.reserve(1 << BrotliRootBits);
            const uint32_t t = nonzero == 1 ? brotli_build_table(tmp, cl, 18, last_nonzero, true) : brotli_build_table(tmp, cl, 18);
            std::copy(tmp.begin() + t, tmp.begin() + t + (1 << BrotliRootBits), cl_table);
        }
        unsigned s = 0;
        unsigned prev = 8;               // the last non-zero length
        unsigned repeat = 0;             // the count of the repeat codes before
        unsigned repeat_len = 0;         // what they repeat
        unsigned left = 32768;           // the code space left, in 1/32768
        unsigned used = 0;
        while (s < alphabet && left) {
            const unsigned c = brotli_symbol(cl_table, b);
            if (b.missing) {
                return false;
            }
            if (c < 16) {
                repeat = 0;
                lengths[s++] = uint8_t(c);
                if (c) {
                    prev = c;
                    ++used;
                    if ((32768u >> c) > left) {
                        return false;
                    }
                    left -= 32768u >> c;
                }
                continue;
            }
            const unsigned extra = c == 16 ? 2 : 3;
            const unsigned new_len = c == 16 ? prev : 0;
            if (repeat_len != new_len) {
                repeat = 0;
                repeat_len = new_len;
            }
            const unsigned old = repeat;
            if (repeat > 0) {
                repeat = (repeat - 2) << extra;
            }
            repeat += b.read(extra) + 3;
            const unsigned delta = repeat - old;
            if (s + delta > alphabet) {
                return false;
            }
            for (unsigned i = 0; i < delta; ++i) {
                lengths[s++] = uint8_t(repeat_len);
            }
            if (repeat_len) {
                used += delta;
                const unsigned take = delta * (32768u >> repeat_len);
                if (take > left) {
                    return false;
                }
                left -= take;
            }
        }
        if (left != 0 || used < 2) {
            return false;
        }
        for (unsigned i = max_symbol; i < alphabet; ++i) {
            if (lengths[i]) {
                return false;
            }
        }
        table = brotli_build_table(pool, lengths, alphabet);
        return true;
    }

    unsigned brotli_transform(uint8_t* dst, uint32_t word, unsigned len, unsigned transform) noexcept {
        const BrotliTransform& t = BrotliTransforms[transform];
        unsigned at = 0;
        for (const char* q = t.prefix; *q; ++q) {
            dst[at++] = uint8_t(*q);
        }
        const unsigned type = t.type;
        unsigned skip = 0;
        unsigned n = len;
        if (type >= 1 && type <= 9) {
            n = len > type ? len - type : 0;
        } else if (type >= 12 && type <= 20) {
            skip = std::min(type - 11, len);
            n = len - skip;
        }
        const unsigned word_at = at;
        for (unsigned i = 0; i < n; ++i) {
            dst[at++] = brotli_dictionary_byte(word + skip + i);
        }
        // the upper case of the first letter, or of every one: an ASCII
        // byte, the second byte of a 2-byte UTF-8 sequence, the third of a
        // 3-byte one
        auto upper = [](uint8_t* p) noexcept -> unsigned {
            if (p[0] < 0xC0) {
                if (p[0] >= 'a' && p[0] <= 'z') {
                    p[0] ^= 32;
                }
                return 1;
            }
            if (p[0] < 0xE0) {
                p[1] ^= 32;
                return 2;
            }
            p[2] ^= 5;
            return 3;
        };
        if (type == 10 && n) {
            upper(dst + word_at);
        } else if (type == 11) {
            int left = int(n);
            uint8_t* p = dst + word_at;
            while (left > 0) {
                const unsigned step = upper(p);
                p += step;
                left -= int(step);
            }
        }
        for (const char* q = t.suffix; *q; ++q) {
            dst[at++] = uint8_t(*q);
        }
        return at;
    }

    auto BrotliDecoder::decode(const uint8_t*& in, const uint8_t* end, bool final, uint8_t* out, size_t& pos, size_t cap) noexcept -> CodecStatus {
        if (in != end) {
            const size_t used = size_t(_bit / 8);
            if (used > (size_t(1) << 16) && used * 2 > _in.size()) {
                _in.erase(_in.begin(), _in.begin() + ptrdiff_t(used));
                _bit -= uint64_t(used) * 8;
                _dropped += used;
            }
            _in.insert(_in.end(), in, end);
            in = end;
        }
        for (;;) {
            if (_handed < _pos) {
                const size_t n = std::min(_pos - _handed, cap - pos);
                sgcl::detail::copy_bytes(out + pos, _out + _handed, n);
                pos += n;
                _handed += n;
                if (_handed < _pos) {
                    return CodecStatus::need_room;
                }
            }
            if (_state == State::done) {
                return CodecStatus::done;
            }
            if (_state == State::failed) {
                return CodecStatus::failed;
            }
            // the window grows with the output from First, doubling when
            // the output fills it, up to its full size (the header's
            // window believed only as far as the data reaches, DESIGN
            // 548 a, 560); then it slides once half a portion is left:
            // its last window's worth stays. Checked once a chunk of
            // output, never per byte
            if (_out) {
                if (_cap < _full) {
                    if (_pos == _cap) {
                        const size_t cap = std::min(_full, _cap * 2);
                        std::unique_ptr<uint8_t[]> w(new uint8_t[cap + Slack]);
                        sgcl::detail::copy_bytes(w.get(), _out, _pos);
                        _own = std::move(w);
                        _own_cap = cap;
                        _out = _own.get();
                        _cap = cap;
                    }
                } else if (_cap - _pos < Portion / 2) {
                    const size_t keep = std::min(_pos, _window);
                    sgcl::detail::move_bytes(_out, _out + _pos - keep, keep);
                    _handed -= _pos - keep;
                    _pos = keep;
                }
            }
            const size_t before = _pos;
            const State state_before = _state;
            const Step st = _run(_in.data(), _in.size());
            if (st == Step::failed) {
                _state = State::failed;
                return CodecStatus::failed;
            }
            if (st == Step::need_input && _pos == before && _state == state_before) {
                if (final) {
                    error = errc::unexpected_end;
                    error_text = "brotli: unexpected end of data";
                    _state = State::failed;
                    return CodecStatus::failed;
                }
                return CodecStatus::need_input;
            }
        }
    }

    auto BrotliDecoder::decompress_all(const uint8_t* p, size_t n, const limits& l) noexcept -> expected<vector<byte>, compress::error> {
        reset();
        _memory = true;
        const uint64_t ceiling = l.max_size == UINT64_MAX ? UINT64_MAX : l.max_size + 1;
        vector<byte> result;
        size_t capacity = size_t(std::min<uint64_t>(std::max<uint64_t>(uint64_t(n) * 4, 1 << 16), ceiling));
        sgcl::detail::VectorOverwrite::resize(result, capacity + Slack);   // every byte written before it is returned: resize(total) below
        _out = reinterpret_cast<uint8_t*>(result.data());
        _cap = capacity;
        for (;;) {
            const Step st = _run(p, n);
            if (st == Step::failed) {
                return unexpected<compress::error>(compress::error(error, offset(), string(error_text)));
            }
            if (_state == State::done) {
                break;
            }
            if (st == Step::need_input) {
                return unexpected<compress::error>(compress::error(errc::unexpected_end, n, string("brotli: unexpected end of data")));
            }
            if (_cap - _pos < Portion / 2 || _cap == _pos) {
                // the room: doubled, up to one byte past the limit
                if (_cap >= ceiling) {
                    return unexpected<compress::error>(compress::error(errc::too_large, offset(), string("brotli: decompressed data past the limit")));
                }
                const size_t grown = size_t(std::min<uint64_t>(uint64_t(_cap) * 2, ceiling));
                vector<byte> bigger;
                sgcl::detail::VectorOverwrite::resize(bigger, grown + Slack);
                sgcl::detail::copy_bytes(bigger.data(), result.data(), _pos);
                result = std::move(bigger);
                _out = reinterpret_cast<uint8_t*>(result.data());
                _cap = grown;
            }
        }
        if (_total > l.max_size) {
            return unexpected<compress::error>(compress::error(errc::too_large, offset(), string("brotli: decompressed data past the limit")));
        }
        if (_bit / 8 != n) {
            return unexpected<compress::error>(compress::error(errc::corrupt, offset(), string("brotli: bytes after the end of the stream")));
        }
        result.resize(_pos);
        give_back_room(result, n);   // a room past twice the result and 8 times the input given back (DESIGN 1016)
        return result;
    }

    bool BrotliDecoder::_make_window(unsigned wbits) noexcept {
        _window = (size_t(1) << wbits) - 16;
        if (_window > _max_memory) {
            return false;
        }
        if (_memory) {
            return true;
        }
        _full = _window + Portion;
        const size_t cap = std::max(std::min(_full, First), std::min(_own_cap, _full));
        if (_own_cap < cap) {
            _own.reset(new uint8_t[cap + Slack]);
            _own_cap = cap;
        }
        _out = _own.get();
        _cap = cap;
        _pos = 0;
        _handed = 0;
        return true;
    }

    uint32_t BrotliDecoder::_var8(BrotliBits& b) noexcept {
        if (!b.read(1)) {
            return 0;
        }
        const unsigned n = b.read(3);
        return n == 0 ? 1 : b.read(n) + (1u << n);
    }

    bool BrotliDecoder::_read_blocks(BrotliBits& b, unsigned c) noexcept {
        BrotliBlocks& k = _m.blocks[c];
        k = BrotliBlocks {};
        k.types = _var8(b) + 1;
        if (k.types < 2) {
            k.left = 0xFFFFFFFFu;
            return true;
        }
        if (!brotli_read_code(b, k.types + 2, k.types + 2, _m.pool, k.type_code) || !brotli_read_code(b, 26, 26, _m.pool, k.count_code)) {
            return false;
        }
        const unsigned sym = brotli_symbol(_m.pool.data() + k.count_code, b);
        k.left = BrotliCountBase[sym] + b.read(BrotliCountExtra[sym]);
        return true;
    }

    void BrotliDecoder::_switch(BrotliBits& b, unsigned c) noexcept {
        BrotliBlocks& k = _m.blocks[c];
        const unsigned t = brotli_symbol(_m.pool.data() + k.type_code, b);
        unsigned next = t == 0 ? k.last : t == 1 ? k.type + 1 : t - 2;
        if (next >= k.types) {
            next -= k.types;
        }
        k.last = k.type;
        k.type = next;
        const unsigned sym = brotli_symbol(_m.pool.data() + k.count_code, b);
        k.left = BrotliCountBase[sym] + b.read(BrotliCountExtra[sym]);
    }

    auto BrotliDecoder::_table_part(BrotliBits& b) noexcept -> Got {
        switch (_part) {
            case Part::blocks: {
                if (!_read_blocks(b, unsigned(_index))) {
                    return Got::invalid;
                }
                if (b.missing) {
                    return Got::part;
                }
                if (++_index == 3) {
                    _part = Part::params;
                }
                return Got::part;
            }
            case Part::params: {
                _m.npostfix = b.read(2);
                _m.ndirect = b.read(4) << _m.npostfix;
                for (unsigned i = 0; i < _m.blocks[0].types; ++i) {
                    _m.modes[i] = uint8_t(b.read(2));
                }
                if (b.missing) {
                    return Got::part;
                }
                _part = Part::map_head;
                _index = 0;
                return Got::part;
            }
            case Part::map_head: {
                const unsigned trees = _var8(b) + 1;
                unsigned rle = 0;
                uint32_t table = 0;
                if (trees >= 2) {
                    if (b.read(1)) {
                        rle = b.read(4) + 1;
                    }
                    if (!brotli_read_code(b, trees + rle, trees + rle, _m.pool, table)) {
                        return Got::invalid;
                    }
                }
                if (b.missing) {
                    return Got::part;
                }
                std::vector<uint8_t>& map = _index == 0 ? _m.lit_map : _m.dist_map;
                map.assign(_index == 0 ? size_t(64) * _m.blocks[0].types : size_t(4) * _m.blocks[2].types, 0);
                _map_trees[_index] = trees;
                _map_rle = rle;
                _map_table = table;
                _map_at = 0;
                if (trees < 2) {
                    _next_map();   // all zeros, no entries and no transform bit
                } else {
                    _part = Part::map_entries;
                }
                return Got::part;
            }
            case Part::map_entries: {
                std::vector<uint8_t>& map = _index == 0 ? _m.lit_map : _m.dist_map;
                const unsigned sym = brotli_symbol(_m.pool.data() + _map_table, b);
                size_t i = _map_at;
                if (sym == 0) {
                    ++i;   // a zero: already there
                } else if (sym <= _map_rle) {
                    const size_t run = (size_t(1) << sym) + b.read(sym);
                    if (b.missing) {
                        return Got::part;
                    }
                    if (i + run > map.size()) {
                        return Got::invalid;
                    }
                    i += run;   // zeros already
                } else {
                    if (b.missing) {
                        return Got::part;
                    }
                    map[i++] = uint8_t(sym - _map_rle);
                }
                if (b.missing) {
                    return Got::part;
                }
                _map_at = i;
                if (i == map.size()) {
                    _part = Part::map_tail;
                }
                return Got::part;
            }
            case Part::map_tail: {
                const bool imtf = b.read(1);
                if (b.missing) {
                    return Got::part;
                }
                std::vector<uint8_t>& map = _index == 0 ? _m.lit_map : _m.dist_map;
                if (imtf) {
                    // the inverse move-to-front transform
                    uint8_t mtf[256];
                    for (unsigned k = 0; k < 256; ++k) {
                        mtf[k] = uint8_t(k);
                    }
                    for (auto& v : map) {
                        const unsigned idx = v;
                        const uint8_t value = mtf[idx];
                        v = value;
                        for (unsigned k = idx; k > 0; --k) {
                            mtf[k] = mtf[k - 1];
                        }
                        mtf[0] = value;
                    }
                }
                for (auto v : map) {
                    if (v >= _map_trees[_index]) {
                        return Got::invalid;
                    }
                }
                _next_map();
                return Got::part;
            }
            case Part::trees: {
                const size_t lit = _m.lit_trees.size();
                const size_t cmd = _m.cmd_trees.size();
                const size_t dist = _m.dist_trees.size();
                const unsigned dist_alphabet = 16 + _m.ndirect + (48u << _m.npostfix);
                const unsigned alphabet = _index < lit ? 256 : _index < lit + cmd ? 704 : dist_alphabet;
                uint32_t t = 0;
                if (!brotli_read_code(b, alphabet, alphabet, _m.pool, t)) {
                    return Got::invalid;
                }
                if (b.missing) {
                    return Got::part;
                }
                if (_index < lit) {
                    _m.lit_trees[_index] = t;
                } else if (_index < lit + cmd) {
                    _m.cmd_trees[_index - lit] = t;
                } else {
                    _m.dist_trees[_index - lit - cmd] = t;
                }
                return ++_index == lit + cmd + dist ? Got::all : Got::part;
            }
        }
        return Got::invalid;
    }

    void BrotliDecoder::_next_map() noexcept {
        if (_index == 0) {
            _index = 1;
            _part = Part::map_head;
            return;
        }
        _m.single.resize(_m.blocks[0].types);
        for (unsigned t = 0; t < _m.blocks[0].types; ++t) {
            const uint8_t* row = _m.lit_map.data() + size_t(t) * 64;
            _m.single[t] = std::all_of(row, row + 64, [&](uint8_t v) noexcept { return v == row[0]; });
        }
        _m.lit_trees.resize(_map_trees[0]);
        _m.cmd_trees.resize(_m.blocks[1].types);
        _m.dist_trees.resize(_map_trees[1]);
        _part = Part::trees;
        _index = 0;
    }

    auto BrotliDecoder::_tables(BrotliBits& b, const uint8_t* data, size_t n) noexcept -> Step {
        for (;;) {
            const uint64_t at = b.position(data);
            const size_t pool_at = _m.pool.size();
            const Got g = _table_part(b);
            if (b.missing) {
                _m.pool.resize(pool_at);   // a tree read part way, taken off
                b.start(data, n, at);
                return Step::need_input;
            }
            if (g == Got::invalid) {
                return _fail("brotli: a meta-block header that is not valid");
            }
            if (g == Got::all) {
                _state = State::commands;
                _phase = Phase::command;
                return Step::progress;
            }
        }
    }

    auto BrotliDecoder::_meta_header(BrotliBits& b, const uint8_t* data, size_t n) noexcept -> Step {
        const uint64_t at = b.position(data);
        auto again = [&]() noexcept {
            b.start(data, n, at);
            return Step::need_input;
        };
        _last = b.read(1);
        if (_last && b.read(1)) {
            // ISLASTEMPTY: the end, padded to a byte with zeros
            if (b.read(unsigned((8 - b.position(data) % 8) % 8)) != 0) {
                return b.missing ? again() : _fail("brotli: padding bits that are not zero");
            }
            if (b.missing) {
                return again();
            }
            _state = State::done;
            return Step::progress;
        }
        const unsigned nibbles = b.read(2);
        if (nibbles == 3) {
            // metadata: skipped
            if (b.read(1) != 0) {
                return b.missing ? again() : _fail("brotli: a reserved bit set");
            }
            const unsigned skip_bytes = b.read(2);
            uint32_t skip = 0;
            for (unsigned i = 0; i < skip_bytes; ++i) {
                const uint32_t v = b.read(8);
                if (i + 1 == skip_bytes && skip_bytes > 1 && v == 0) {
                    return b.missing ? again() : _fail("brotli: a metadata length with a last byte of zero");
                }
                skip |= v << (8 * i);
            }
            if (skip_bytes) {
                ++skip;
            }
            if (b.read(unsigned((8 - b.position(data) % 8) % 8)) != 0) {
                return b.missing ? again() : _fail("brotli: padding bits that are not zero");
            }
            if (b.missing) {
                return again();
            }
            _m.left = skip;
            _state = State::metadata;
            return Step::progress;
        }
        const unsigned count = nibbles + 4;
        uint32_t mlen = 0;
        for (unsigned i = 0; i < count; ++i) {
            const uint32_t v = b.read(4);
            if (i + 1 == count && count > 4 && v == 0) {
                return b.missing ? again() : _fail("brotli: a meta-block length with a last nibble of zero");
            }
            mlen |= v << (4 * i);
        }
        _m.left = mlen + 1;
        if (!_last && b.read(1)) {
            // stored: padded to a byte with zeros, then the bytes
            if (b.read(unsigned((8 - b.position(data) % 8) % 8)) != 0) {
                return b.missing ? again() : _fail("brotli: padding bits that are not zero");
            }
            if (b.missing) {
                return again();
            }
            _state = State::stored;
            return Step::progress;
        }
        if (b.missing) {
            return again();
        }
        // the rest, its tables, a part at a time (_tables)
        _m.pool.clear();
        _part = Part::blocks;
        _index = 0;
        _state = State::tables;
        return Step::progress;
    }

    auto BrotliDecoder::_run(const uint8_t* data, size_t n) noexcept -> Step {
        BrotliBits b;
        b.start(data, n, _bit);
        Step result = Step::progress;
        bool any = false;
        for (;;) {
            Step st = Step::progress;
            switch (_state) {
                case State::header: {
                    // the window bits (RFC 7932, 9.1)
                    const uint64_t at = b.position(data);
                    unsigned wbits;
                    if (!b.read(1)) {
                        wbits = 16;
                    } else if (const unsigned v = b.read(3); v) {
                        wbits = 17 + v;
                    } else if (const unsigned w = b.read(3); w == 1) {
                        if (!b.missing) {
                            return _fail("brotli: a window of the large-window extension (not RFC 7932)", errc::invalid_header);
                        }
                        wbits = 0;
                    } else {
                        wbits = w ? 8 + w : 17;
                    }
                    if (b.missing) {
                        b.start(data, n, at);
                        st = Step::need_input;
                        break;
                    }
                    if (!_make_window(wbits)) {
                        return _fail("brotli: the window needs more memory than the limit allows", errc::too_large);
                    }
                    _state = State::meta_header;
                    break;
                }
                case State::meta_header:
                    st = _meta_header(b, data, n);
                    break;
                case State::tables:
                    st = _tables(b, data, n);
                    break;
                case State::metadata: {
                    // skipped bytes, at a byte boundary
                    const uint64_t at = b.position(data) / 8;
                    const size_t take = size_t(std::min<uint64_t>(_m.left, n - at));
                    b.start(data, n, (at + take) * 8);
                    _m.left -= uint32_t(take);
                    if (_m.left) {
                        st = Step::need_input;
                    } else {
                        _state = _last ? State::done : State::meta_header;
                    }
                    break;
                }
                case State::stored: {
                    const uint64_t at = b.position(data) / 8;
                    const size_t take = size_t(std::min<uint64_t>({uint64_t(_m.left), n - at, uint64_t(_room())}));
                    sgcl::detail::copy_bytes(_out + _pos, data + at, take);
                    _pos += take;
                    _total += take;
                    b.start(data, n, (at + take) * 8);
                    _m.left -= uint32_t(take);
                    if (_m.left == 0) {
                        _state = State::meta_header;
                    } else if (_room() == 0) {
                        st = Step::progress;
                        _bit = b.position(data);
                        return Step::progress;   // the room is full
                    } else {
                        st = Step::need_input;
                    }
                    break;
                }
                case State::commands:
                    st = _commands(b, data, n);
                    if (st == Step::progress && _m.left == 0 && _phase == Phase::command) {
                        if (_last) {
                            // the end, padded to a byte with zeros
                            const uint64_t at = b.position(data);
                            if (b.read(unsigned((8 - at % 8) % 8)) != 0) {
                                return _fail("brotli: padding bits that are not zero");
                            }
                            if (b.missing) {
                                b.start(data, n, at);
                                st = Step::need_input;
                                break;
                            }
                            _state = State::done;
                        } else {
                            _state = State::meta_header;
                        }
                    } else if (st == Step::progress) {
                        _bit = b.position(data);
                        return Step::progress;   // the room is full
                    }
                    break;
                case State::done:
                case State::failed:
                    _bit = b.position(data);
                    return any ? Step::progress : result;
            }
            if (st == Step::failed) {
                return Step::failed;
            }
            if (st == Step::need_input) {
                _bit = b.position(data);
                return Step::need_input;
            }
            any = true;
        }
    }

    BrotliDecoder::Step BrotliDecoder::_commands(BrotliBits& b, const uint8_t* data, size_t n) noexcept {
        Mark mark;
        uint8_t* const out = _out;
        for (;;) {
            switch (_phase) {
                case Phase::command: {
                    if (_m.left == 0) {
                        return Step::progress;
                    }
                    const bool careful = b.end - b.p < 32;   // else a command's bits (117 at most) are there
                    if (careful) {
                        _save(mark, b, data);
                    }
                    BrotliBlocks& k = _m.blocks[1];
                    if (k.left == 0) {
                        _switch(b, 1);
                    }
                    --k.left;
                    const unsigned cmd = brotli_symbol(_m.pool.data() + _m.cmd_trees[k.type], b);
                    const unsigned cell = cmd >> 6;
                    const unsigned ic = BrotliCellInsert[cell] + ((cmd >> 3) & 7);
                    const unsigned cc = BrotliCellCopy[cell] + (cmd & 7);
                    if (b.count < 48) {
                        b.refill();
                    }
                    const uint32_t insert = BrotliInsertBase[ic] + b.read(BrotliInsertExtra[ic]);
                    const uint32_t copy = BrotliCopyBase[cc] + b.read(BrotliCopyExtra[cc]);
                    if (careful && b.missing) {
                        _restore(mark, b, data, n);
                        return Step::need_input;
                    }
                    if (insert > _m.left) {
                        return _fail("brotli: a command inserts more than its meta-block holds");
                    }
                    _insert_left = insert;
                    _copy_len = copy;
                    _implicit = cell < 2;
                    _phase = Phase::literals;
                    [[fallthrough]];
                }
                case Phase::literals: {
                    BrotliBlocks& k = _m.blocks[0];
                    const BrotliEntry* const pool = _m.pool.data();
                    while (_insert_left) {
                        if (_pos == _cap) {
                            return Step::progress;
                        }
                        if (k.left == 0 || b.end - b.p < 32) {
                            // one literal with a saved point: a switch, or the
                            // input's end near
                            _save(mark, b, data);
                            if (k.left == 0) {
                                _switch(b, 0);
                            }
                            --k.left;
                            const uint8_t p1 = _total >= 1 ? out[_pos - 1] : 0;
                            const uint8_t p2 = _total >= 2 ? out[_pos - 2] : 0;
                            const uint8_t* lut = BrotliContextLut + 512 * _m.modes[k.type];
                            const unsigned tree = _m.lit_map[size_t(k.type) * 64 + (lut[p1] | lut[256 + p2])];
                            const unsigned lit = brotli_symbol(pool + _m.lit_trees[tree], b);
                            if (b.missing) {
                                _restore(mark, b, data, n);
                                return Step::need_input;
                            }
                            out[_pos++] = uint8_t(lit);
                            ++_total;
                            --_m.left;
                            --_insert_left;
                            continue;
                        }
                        // a run within the block, the room and the input
                        // (each literal 15 bits at most: 32 bytes left suffice)
                        const uint32_t run = uint32_t(std::min<uint64_t>({_insert_left, k.left, _cap - _pos}));
                        const uint8_t* const row = _m.lit_map.data() + size_t(k.type) * 64;
                        size_t pos = _pos;
                        uint32_t done = 0;
                        if (_m.single[k.type]) {
                            const BrotliEntry* t = pool + _m.lit_trees[row[0]];
                            for (; done < run && b.end - b.p >= 32; ++done) {
                                out[pos++] = uint8_t(brotli_symbol(t, b));
                            }
                        } else {
                            const uint8_t* lut = BrotliContextLut + 512 * _m.modes[k.type];
                            uint8_t p1 = _total >= 1 ? out[pos - 1] : 0;
                            uint8_t p2 = _total >= 2 ? out[pos - 2] : 0;
                            for (; done < run && b.end - b.p >= 32; ++done) {
                                const unsigned tree = row[lut[p1] | lut[256 + p2]];
                                const uint8_t lit = uint8_t(brotli_symbol(pool + _m.lit_trees[tree], b));
                                out[pos++] = lit;
                                p2 = p1;
                                p1 = lit;
                            }
                        }
                        _pos = pos;
                        _total += done;
                        _m.left -= done;
                        _insert_left -= done;
                        k.left -= done;
                    }
                    if (_m.left == 0) {
                        _phase = Phase::command;   // the copy left out: the meta-block ends with the literals
                        return Step::progress;
                    }
                    _phase = Phase::distance;
                    [[fallthrough]];
                }
                case Phase::distance: {
                    const bool careful = b.end - b.p < 32;
                    if (careful) {
                        _save(mark, b, data);
                    }
                    uint32_t dcode = 0;
                    uint32_t d;
                    if (!_implicit) {
                        BrotliBlocks& k = _m.blocks[2];
                        if (k.left == 0) {
                            _switch(b, 2);
                        }
                        --k.left;
                        const unsigned ctx = _copy_len > 4 ? 3 : _copy_len - 2;
                        dcode = brotli_symbol(_m.pool.data() + _m.dist_trees[_m.dist_map[size_t(k.type) * 4 + ctx]], b);
                    }
                    if (dcode < 16) {
                        const int64_t v = int64_t(_dist[(_dist_at - BrotliDistanceIndex[dcode]) & 3]) + BrotliDistanceDelta[dcode];
                        if (v <= 0) {
                            if (b.missing) {
                                _restore(mark, b, data, n);
                                return Step::need_input;
                            }
                            return _fail("brotli: a distance of 0 or less");
                        }
                        d = uint32_t(v);
                    } else if (dcode < 16 + _m.ndirect) {
                        d = dcode - 15;
                    } else {
                        const unsigned x = dcode - _m.ndirect - 16;
                        const unsigned nbits = 1 + (x >> (_m.npostfix + 1));
                        const unsigned hcode = x >> _m.npostfix;
                        const unsigned lcode = x & ((1u << _m.npostfix) - 1);
                        const uint32_t base = ((2u + (hcode & 1)) << nbits) - 4;
                        d = ((base + b.read(nbits)) << _m.npostfix) + lcode + _m.ndirect + 1;
                    }
                    if (b.missing) {
                        _restore(mark, b, data, n);
                        return Step::need_input;
                    }
                    const uint64_t max_distance = std::min<uint64_t>(_window, _total);
                    if (d > max_distance) {
                        // a word of the static dictionary, transformed
                        const unsigned len = _copy_len;
                        if (len < 4 || len > 24) {
                            return _fail("brotli: a distance before the data");
                        }
                        const uint64_t id = d - max_distance - 1;
                        const unsigned bits = BrotliDictionaryBits[len];
                        const uint64_t index = id & ((uint64_t(1) << bits) - 1);
                        const uint64_t transform = id >> bits;
                        if (transform >= 121) {
                            return _fail("brotli: a dictionary reference past the transforms");
                        }
                        const unsigned made = brotli_transform(_word, BrotliDictionaryOffsets[len] + uint32_t(index) * len, len, unsigned(transform));
                        if (made > _m.left) {
                            return _fail("brotli: a copy past the end of its meta-block");
                        }
                        _from_word = true;
                        _word_at = 0;
                        _copy_left = made;
                    } else {
                        if (dcode != 0) {
                            _dist_at = (_dist_at + 1) & 3;
                            _dist[_dist_at] = d;
                        }
                        if (_copy_len > _m.left) {
                            return _fail("brotli: a copy past the end of its meta-block");
                        }
                        _from_word = false;
                        _distance = d;
                        _copy_left = _copy_len;
                    }
                    _phase = Phase::copy;
                    [[fallthrough]];
                }
                case Phase::copy: {
                    const size_t take = std::min<size_t>(_copy_left, _cap - _pos);
                    if (_from_word) {
                        sgcl::detail::copy_bytes(out + _pos, _word + _word_at, take);
                        _word_at += unsigned(take);
                        _pos += take;
                    } else if (take) {
                        _pos = size_t(lz4_copy_match(out + _pos, _distance, take) - out);
                    }
                    _total += take;
                    _m.left -= uint32_t(take);
                    _copy_left -= uint32_t(take);
                    if (_copy_left) {
                        return Step::progress;   // the room is full
                    }
                    _phase = Phase::command;
                    break;
                }
            }
        }
    }
}

namespace sgcl::inline v1::compress::detail {
    void BrotliBits::start(const uint8_t* data, size_t n, uint64_t bit) noexcept {
        p = data + bit / 8;
        end = data + n;
        word = 0;
        count = 0;
        missing = 0;
        refill();
        skip(unsigned(bit % 8));
    }

    void BrotliDecoder::reset() noexcept {
        _state = State::header;
        _in.clear();
        _bit = 0;
        _dropped = 0;
        _total = 0;
        _pos = 0;
        _handed = 0;
        _window = 0;
        _phase = Phase::command;
        _last = false;
        _dist[0] = 4;    // the last distances 4, 11, 15, 16 (the last first)
        _dist[1] = 16;
        _dist[2] = 15;
        _dist[3] = 11;
        _dist_at = 0;
        _part = Part::blocks;
        _index = 0;
        error = errc::corrupt;
        error_text = nullptr;
    }

    auto BrotliDecoder::_fail(const char* text, errc code) noexcept -> Step {
        error = code;
        error_text = text;
        return Step::failed;
    }
}
