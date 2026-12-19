//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/detail/zstd_encode.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/compress/detail/zstd_block_encode.h>
#include <sgcl/compress/detail/zstd_decode.h>
#include <sgcl/compress/detail/zstd_encode.h>
#include <sgcl/compress/detail/zstd_entropy.h>
#include <sgcl/compress/detail/zstd_match.h>
#include <sgcl/compress/detail/zstd_params.h>
#include <sgcl/core/detail/bytes.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <memory>
#include <utility>

namespace sgcl::inline v1::compress::detail {
    uint32_t ZstdEngine::room(size_t n, size_t keep) noexcept {
        if (uint64_t(next) + n + ZstdBlockMax >= ZstdMatcher::rebase_at) {
            // a multiple of 2^chain_log: the tree's nodes sit at their
            // position's index modulo that, and stay where they are
            const uint32_t align = uint32_t(1) << matcher.params().chain_log;
            const uint32_t delta = (next > keep ? next - uint32_t(keep) : 0) & ~(align - 1);
            matcher.shift(delta);
            next -= delta;
        }
        return next;
    }

    void zstd_state_from_dictionary(const ZstdDictionaryData& d, ZstdEncodeState& st) noexcept {
        st.reset();
        if (!d.has_entropy) {
            return;
        }
        for (int i = 0; i < 3; ++i) {
            st.rep[i] = d.entropy.rep[i];
        }
        // the Huffman lengths from the decoding table's entries
        const HufTable& h = d.entropy.huf;
        std::fill(std::begin(st.huf_lengths), std::end(st.huf_lengths), uint8_t(0));
        const unsigned size = 1u << h.max_bits;
        for (unsigned u = 0; u < size; ++u) {
            st.huf_lengths[h.entry[u].symbol] = h.entry[u].bits;
        }
        st.huf_max_bits = h.max_bits;
        huf_codes(st.huf_lengths, 256, h.max_bits, st.huf_codes);
        st.huf_valid = true;
        st.ll.encoder.build(d.entropy.literal.entry, d.entropy.literal.log);
        st.of.encoder.build(d.entropy.offset.entry, d.entropy.offset.log);
        st.ml.encoder.build(d.entropy.match.entry, d.entropy.match.log);
        st.ll.valid = st.of.valid = st.ml.valid = true;
    }

    void ZstdFrameEncoder::_slide() noexcept {
        const size_t keep_from = _pending > _window ? _pending - _window : 0;
        const size_t from = std::max(keep_from, _low);
        if (from == 0) {
            return;
        }
        sgcl::detail::move_bytes(_buffer.get(), _buffer.get() + from, _end - from);
        _origin += uint32_t(from);
        _pending -= from;
        _end -= from;
        _low = _low > from ? _low - from : 0;
        if (uint64_t(_origin) + _capacity >= (uint64_t(1) << 31) - ZstdBlockMax) {
            // a multiple of the tree's ring (as ZstdEngine::room's)
            const uint32_t align = uint32_t(1) << _params.chain_log;
            const uint32_t delta = _origin & ~(align - 1);
            _engine->matcher.shift(delta);
            _engine->next -= std::min(_engine->next, delta);
            _origin -= delta;
        }
    }
}

namespace sgcl::inline v1::compress::detail {
    void ZstdEngine::_grow(size_t n) noexcept {
        const size_t r = std::min(ZstdBlockMax, std::max(n, block_room * 2));
        seqs.reset(new ZstdSequence[r / 3 + 1]);
        literals.reset(new uint8_t[r + ZstdOutSlack]);
        block.reset(new uint8_t[5 * r + 4096]);
        block_room = r;
    }

    void ZstdFrameEncoder::reset() noexcept {
        if (_s.error) {
            return;
        }
        _hasher.reset();
        _use(_params_for(UINT64_MAX));
        _window = size_t(1) << _params.window_log;
        _header_log = _params.window_log;
        _full = std::max(_capacity, _capacity_for(_window, _block_max));
        _written = 0;
        _end = 0;
        if (_ds && _capacity < _ds + ZstdOutSlack) {
            _grow(_ds + ZstdOutSlack);
        }
        if (_ds) {
            sgcl::detail::copy_bytes(_buffer.get(), _dictionary->content_data(), _ds);
        }
        _low = 0;
        _pending = _ds;
        _end = _ds;
        _ready = false;
    }

    auto ZstdFrameEncoder::_params_for(uint64_t size) const noexcept -> ZstdParams {
        const uint64_t hint = size == UINT64_MAX ? _hint : _hint == UINT64_MAX ? size : std::min(size, _hint);
        return zstd_params(_s.level, hint == UINT64_MAX ? hint : hint + _ds, _s.window_log);
    }

    void ZstdFrameEncoder::_use(const ZstdParams& p) noexcept {
        _params = p;
        _block_max = std::min(size_t(1) << p.window_log, ZstdBlockMax);
    }

    void ZstdFrameEncoder::_grow(size_t need) noexcept {
        // 4 KB first (64 KB before: a short stream's whole cost), doubling
        const size_t cap = std::min(_full, std::max({need, _capacity * 2, size_t(4) << 10}));
        std::unique_ptr<uint8_t[]> b(new uint8_t[cap]);
        if (_end) {
            sgcl::detail::copy_bytes(b.get(), _buffer.get(), _end);
        }
        _buffer = std::move(b);
        _capacity = cap;
    }
}
