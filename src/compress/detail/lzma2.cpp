//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/detail/lzma2.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/compress/detail/lzma2.h>
#include <sgcl/compress/detail/lzma_decoder.h>
#include <sgcl/compress/detail/lzma_encoder.h>
#include <sgcl/compress/error.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace sgcl::inline v1::compress::detail {
    uint8_t lzma2_dictionary_byte(uint32_t n) noexcept {
        for (uint8_t b = 0; b < 40; ++b) {
            uint32_t size;
            lzma2_dictionary(b, size);
            if (size >= n) {
                return b;
            }
        }
        return 40;
    }

    auto Lzma2Decoder::_fail(errc code, const char* text) noexcept -> LzmaStatus {
        _failed = true;
        error = code;
        error_text = text;
        return LzmaStatus::failed;
    }

    bool Lzma2Decoder::_start_chunk() noexcept {
        // a dictionary reset asks for new properties (and with them a
        // state reset) before the next LZMA chunk: no repeated distance
        // reaches back past it
        uint8_t c = _header[0];
        if (c < 0x80) {
            if (c == 1) {
                _lzma.lzma2_dictionary_reset();
                _need_dictionary_reset = false;
                _need_properties = true;
            } else if (_need_dictionary_reset) {
                _fail(errc::corrupt, "lzma2: the first chunk does not reset the dictionary");
                return false;
            }
            _left = ((uint32_t(_header[1]) << 8) | _header[2]) + 1;
            _phase = Phase::stored;
            return true;
        }
        uint32_t reset = (c >> 5) & 3;
        if (reset == 3) {
            _lzma.lzma2_dictionary_reset();
            _need_dictionary_reset = false;
            _need_properties = true;
        } else if (_need_dictionary_reset) {
            _fail(errc::corrupt, "lzma2: the first chunk does not reset the dictionary");
            return false;
        }
        if (reset >= 2) {
            LzmaProperties p;
            if (!LzmaProperties::from_byte(_header[5], p) || p.lc + p.lp > 4) {
                _fail(errc::corrupt, "lzma2: invalid properties (lc + lp past 4)");
                return false;
            }
            _lzma.lzma2_properties(p);
            _need_properties = false;
        } else if (_need_properties) {
            _fail(errc::corrupt, "lzma2: an LZMA chunk before any properties");
            return false;
        }
        if (reset >= 1) {
            _lzma.lzma2_state_reset();
        }
        uint32_t unpacked = ((uint32_t(c) & 0x1F) << 16 | uint32_t(_header[1]) << 8 | _header[2]) + 1;
        _packed = ((uint32_t(_header[3]) << 8) | _header[4]) + 1;
        _left = _packed;
        _lzma.lzma2_chunk(unpacked);
        _phase = Phase::lzma;
        return true;
    }

    void Lzma2Encoder::_end_chunk(std::vector<uint8_t>& out) noexcept {
        uint32_t unpacked = _lzma.chunk_end(_chunk);
        _in_chunk = false;
        if (unpacked == 0) {
            return;
        }
        size_t packed = _chunk.size();
        if (packed >= unpacked || packed > LzmaEncoder::ChunkPacked) {
            const uint8_t* data = _lzma.chunk_data();
            for (uint32_t at = 0; at < unpacked; at += StoredMax) {
                uint32_t k = std::min(unpacked - at, StoredMax);
                out.push_back(_need_dictionary_reset ? 1 : 2);
                out.push_back(uint8_t((k - 1) >> 8));
                out.push_back(uint8_t(k - 1));
                out.insert(out.end(), data + at, data + at + k);
                _need_dictionary_reset = false;
            }
            _lzma.reset_state();
            _need_state_reset = true;
            return;
        }
        uint8_t control = uint8_t(0x80 | ((unpacked - 1) >> 16));
        if (_need_dictionary_reset) {
            control |= 0x60;
        } else if (_need_properties) {
            control |= 0x40;
        } else if (_need_state_reset) {
            control |= 0x20;
        }
        out.push_back(control);
        out.push_back(uint8_t((unpacked - 1) >> 8));
        out.push_back(uint8_t(unpacked - 1));
        out.push_back(uint8_t((packed - 1) >> 8));
        out.push_back(uint8_t(packed - 1));
        if (control >= 0xC0) {
            out.push_back(_props.to_byte());
        }
        out.insert(out.end(), _chunk.begin(), _chunk.end());
        _need_dictionary_reset = false;
        _need_properties = false;
        _need_state_reset = false;
    }
}

namespace sgcl::inline v1::compress::detail {
    void Lzma2Decoder::reset(uint32_t dictionary) noexcept {
        _lzma.lzma2_init(dictionary);
        _phase = Phase::header;
        _header_size = 0;
        _need_dictionary_reset = true;
        _need_properties = true;
        _taken = 0;
        _failed = false;
        _left = 0;
    }

    auto Lzma2Encoder::run(bool finish, std::vector<uint8_t>& out, uint64_t budget) noexcept -> LzmaRun {
        for (;;) {
            if (!_in_chunk) {
                _chunk.clear();
                _lzma.chunk_begin();
                _in_chunk = true;
            }
            auto st = _lzma.run(finish, _chunk, budget);
            if (st == LzmaRun::chunk) {
                _end_chunk(out);
                continue;
            }
            if (st == LzmaRun::done && finish) {
                _end_chunk(out);
            }
            return st;
        }
    }

    void Lzma2Encoder::restart() noexcept {
        _lzma.restart();
        _chunk.clear();
        _in_chunk = false;
        _need_dictionary_reset = true;
        _need_properties = true;
        _need_state_reset = false;
    }
}
