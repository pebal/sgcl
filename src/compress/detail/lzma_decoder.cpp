//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/detail/lzma_decoder.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/compress/detail/lzma_decoder.h>
#include <sgcl/compress/detail/range_coder.h>
#include <sgcl/compress/error.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::compress::detail {
    bool LzmaProperties::from_byte(uint8_t b, LzmaProperties& p) noexcept {
        if (b >= 9 * 5 * 5) {
            return false;
        }
        p.lc = b % 9;
        b = uint8_t(b / 9);
        p.lp = b % 5;
        p.pb = b / 5;
        return true;
    }

    void LzmaDecoder::lzma2_properties(const LzmaProperties& p) noexcept {
        _props.lc = p.lc;
        _props.lp = p.lp;
        _props.pb = p.pb;
        size_t n = _props.literal_probs();
        if (_literal_count < n) {
            _literal.reset(new uint16_t[n]);
            _literal_count = n;
        }
    }

    void LzmaDecoder::lzma2_chunk(uint32_t size) noexcept {
        _size = _total + size;
        _range = 0xFFFFFFFF;
        _code = 0;
        _started = false;
        _ended = false;
        _expect_marker = false;
        _pending = 0;
        _tmp_size = 0;
        _taken = 0;
    }

    auto LzmaDecoder::_one(Real& r, uint8_t* window, size_t size, size_t& pos, size_t limit) noexcept -> LzmaStatus {
        Symbol s = _symbol(r, window, size, pos);
        if (_expect_marker && s.kind != Marker) {
            return _fail(errc::corrupt, "lzma: data past the size in the header");
        }
        switch (s.kind) {
            case Literal:
                window[pos++] = uint8_t(s.value);
                ++_total;
                _state = lzma_model::after_literal(_state);
                return LzmaStatus::need_input;
            case ShortRep:
                window[pos] = _back(window, size, pos, _rep[0]);
                ++pos;
                ++_total;
                _state = lzma_model::after_short_rep(_state);
                return LzmaStatus::need_input;
            case Rep: {
                uint32_t d = _rep[s.value];
                for (uint32_t i = s.value; i > 0; --i) {
                    _rep[i] = _rep[i - 1];
                }
                _rep[0] = d;
                _state = lzma_model::after_rep(_state);
                break;
            }
            case Match:
                if (s.value >= std::min<uint64_t>(_dictionary, size) || s.value >= _total) {
                    return _fail(errc::corrupt, "lzma: a distance past the start of the data");
                }
                _rep[3] = _rep[2];
                _rep[2] = _rep[1];
                _rep[1] = _rep[0];
                _rep[0] = s.value;
                _state = lzma_model::after_match(_state);
                break;
            case Marker:
                if (r.code != 0) {
                    return _fail(errc::corrupt, "lzma: corrupt data at the end marker");
                }
                if (_size != UINT64_MAX && _total != _size) {
                    return _fail(errc::corrupt, "lzma: the end marker before the size in the header");
                }
                _ended = true;
                return LzmaStatus::done;
            case Bad:
                return _fail(errc::corrupt, "lzma: a repeated match before any data");
        }
        if (s.len > _size - _total) {
            return _fail(errc::corrupt, "lzma: data past the size in the header");
        }
        size_t n = std::min<size_t>(s.len, limit - pos);
        _copy_match<false>(window, size, pos, _rep[0], n);
        _total += n;
        _pending = s.len - uint32_t(n);
        return _pending ? LzmaStatus::need_room : LzmaStatus::need_input;
    }

    auto LzmaDecoder::_fail(errc code, const char* text) noexcept -> LzmaStatus {
        _failed = true;
        error = code;
        error_text = text;
        return LzmaStatus::failed;
    }
}

namespace sgcl::inline v1::compress::detail {
    void LzmaDecoder::reset(const LzmaProperties& p, uint64_t size) noexcept {
        _props = p;
        _dictionary = std::max(p.dictionary, lzma_model::DictionaryMin);
        size_t n = p.literal_probs();
        if (_literal_count < n) {
            _literal.reset(new uint16_t[n]);
            _literal_count = n;
        }
        std::fill(_literal.get(), _literal.get() + n, rc::ProbInit);
        _probs.reset();
        _state = 0;
        _rep[0] = _rep[1] = _rep[2] = _rep[3] = 0;
        _range = 0xFFFFFFFF;
        _code = 0;
        _started = false;
        _ended = false;
        _failed = false;
        _expect_marker = false;
        _lzma2 = false;
        _pending = 0;
        _tmp_size = 0;
        _total = 0;
        _size = size;
        _taken = 0;
        error = errc::corrupt;
        error_text = nullptr;
    }

    void LzmaDecoder::lzma2_init(uint32_t dictionary) noexcept {
        _dictionary = std::max(dictionary, lzma_model::DictionaryMin);
        _lzma2 = true;
        _failed = false;
        _ended = false;
        _total = 0;
        error = errc::corrupt;
        error_text = nullptr;
    }
}
