//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/detail/bcj2.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/compress/detail/bcj2.h>
#include <sgcl/compress/detail/range_coder.h>
#include <sgcl/compress/error.h>
#include <sgcl/core/detail/bytes.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>

namespace sgcl::inline v1::compress::detail {
    Bcj2Streams bcj2_encode(const uint8_t* p, size_t n) noexcept {
        Bcj2Streams s;
        s.main.reserve(n);
        RangeEncoder rc(s.rc);
        uint16_t probs[bcj2::Probs];
        std::fill(std::begin(probs), std::end(probs), rc::ProbInit);
        uint8_t prev = 0;
        size_t i = 0;
        while (i < n) {
            uint8_t b = p[i++];
            s.main.push_back(b);
            if (!bcj2::is_branch(prev, b)) {
                prev = b;
                continue;
            }
            if (i == n) {
                break;
            }
            uint16_t& prob = probs[bcj2::prob_index(prev, b)];
            if (i + 4 <= n && (p[i + 3] == 0 || p[i + 3] == 0xFF)) {
                uint32_t src;
                std::memcpy(&src, p + i, 4);
                uint32_t dest = src + uint32_t(i + 4);
                auto& out = b == 0xE8 ? s.call : s.jump;
                uint8_t be[4] = {uint8_t(dest >> 24), uint8_t(dest >> 16), uint8_t(dest >> 8), uint8_t(dest)};
                out.insert(out.end(), be, be + 4);
                rc.bit(prob, 1);
                prev = p[i + 3];
                i += 4;
            } else {
                rc.bit(prob, 0);
                prev = b;
            }
        }
        rc.finish();
        return s;
    }

    bool Bcj2Decoder::finished_ok() noexcept {
        Input& r = _in[Rc];
        while (_range < rc::Top && r.at < r.end) {
            _range <<= 8;
            _code = (_code << 8) | *r.at++;
        }
        return _started && _code == 0;
    }

    size_t Bcj2Decoder::decode(uint8_t* out, size_t n) noexcept {
        _need = -1;
        size_t made = 0;
        if (!_started) {
            Input& r = _in[Rc];
            if (left(Rc) < 5) {
                _starve(Rc);
                return 0;
            }
            if (r.at[0] != 0) {
                _fail(errc::corrupt, "bcj2: the range coder's first byte is not 0");
                return 0;
            }
            _code = uint32_t(r.at[1]) << 24 | uint32_t(r.at[2]) << 16 | uint32_t(r.at[3]) << 8 | r.at[4];
            r.at += 5;
            _started = true;
        }
        while (made < n && !_failed) {
            if (_held) {
                size_t k = std::min<size_t>(_held, n - made);
                sgcl::detail::copy_bytes(out + made, _hold + (4 - _held), k);
                made += k;
                _held -= uint32_t(k);
                continue;
            }
            if (_state == State::operand) {
                Input& s = _in[_stream];
                if (left(_stream) < 4) {
                    _starve(_stream);
                    break;
                }
                uint32_t dest = uint32_t(s.at[0]) << 24 | uint32_t(s.at[1]) << 16 | uint32_t(s.at[2]) << 8 | s.at[3];
                s.at += 4;
                uint32_t rel = dest - uint32_t(_out + 4);
                std::memcpy(_hold, &rel, 4);
                _held = 4;
                _out += 4;
                _prev = uint8_t(rel >> 24);
                _state = State::plain;
                continue;
            }
            if (_state == State::bit) {
                if (!_normalize()) {
                    break;
                }
                uint16_t& prob = _probs[_prob];
                uint32_t bound = (_range >> rc::ProbBits) * prob;
                if (_code < bound) {
                    _range = bound;
                    prob = uint16_t(prob + ((rc::ProbOne - prob) >> rc::MoveBits));
                    _prev = _branch;
                    _state = State::plain;
                } else {
                    _range -= bound;
                    _code -= bound;
                    prob = uint16_t(prob - (prob >> rc::MoveBits));
                    if (_size - _out < 4) {
                        _fail(errc::corrupt, "bcj2: a converted branch past the end of the data");
                        break;
                    }
                    _stream = _branch == 0xE8 ? Call : Jump;
                    _state = State::operand;
                }
                continue;
            }
            if (_out == _size) {
                break;
            }
            // the plain bytes up to the next branch opcode
            Input& m = _in[Main];
            size_t avail = left(Main);
            if (avail == 0) {
                _starve(Main);
                break;
            }
            size_t k = std::min<size_t>({n - made, size_t(std::min<uint64_t>(_size - _out, avail))});
            uint8_t prev = _prev;
            size_t j = 0;
            bool branch = false;
            while (j < k) {
                uint8_t b = m.at[j++];
                out[made + j - 1] = b;
                if (bcj2::is_branch(prev, b)) {
                    branch = true;
                    break;
                }
                prev = b;
            }
            m.at += j;
            made += j;
            _out += j;
            if (!branch) {
                _prev = prev;
                continue;
            }
            uint8_t b = m.at[-1];
            if (_out == _size) {
                _prev = b;   // the last byte: no bit after it
                break;
            }
            _branch = b;
            _prob = bcj2::prob_index(prev, b);
            _state = State::bit;
        }
        return made;
    }

    bool Bcj2Decoder::_normalize() noexcept {
        while (_range < rc::Top) {
            Input& r = _in[Rc];
            if (r.at == r.end) {
                _starve(Rc);
                return false;
            }
            _range <<= 8;
            _code = (_code << 8) | *r.at++;
        }
        return true;
    }

    void Bcj2Decoder::_starve(int k) noexcept {
        if (_in[k].ended) {
            static constexpr const char* texts[4] = {"bcj2: the main stream ends before the data", "bcj2: the call stream ends early",
                                                     "bcj2: the jump stream ends early", "bcj2: the range coder's stream ends early"};
            _fail(errc::unexpected_end, texts[k]);
        } else {
            _need = k;
        }
    }
}

namespace sgcl::inline v1::compress::detail {
    void Bcj2Decoder::init(uint64_t out_size) noexcept {
        for (auto& s : _in) {
            s = Input();
        }
        _size = out_size;
        _out = 0;
        _prev = 0;
        _held = 0;
        _failed = false;
        _started = false;
        _state = State::plain;
        _need = -1;
        std::fill(std::begin(_probs), std::end(_probs), rc::ProbInit);
        _range = 0xFFFFFFFF;
        _code = 0;
    }

    void Bcj2Decoder::_fail(errc code, const char* text) noexcept {
        _failed = true;
        error = code;
        error_text = text;
    }
}
