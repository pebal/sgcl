//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/detail/ppmd7.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/compress/detail/lzma_decoder.h>
#include <sgcl/compress/detail/ppmd7.h>
#include <sgcl/compress/error.h>
#include <sgcl/core/detail/bytes.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

namespace sgcl::inline v1::compress::detail {
    Ppmd7::Ppmd7() noexcept {
        for (uint32_t i = 0, k = 0; i < ppmd::Indexes; ++i) {
            uint32_t step = i >= 12 ? 4 : (i >> 2) + 1;
            do {
                _units_index[k++] = uint8_t(i);
            } while (--step);
            _index_units[i] = uint8_t(k);
        }
        _ns_bin[0] = 0;
        _ns_bin[1] = 2;
        std::memset(_ns_bin + 2, 4, 9);
        std::memset(_ns_bin + 11, 6, 256 - 11);
        for (uint32_t i = 0; i < 3; ++i) {
            _ns_index[i] = uint8_t(i);
        }
        for (uint32_t i = 3, m = 3, k = 1; i < 256; ++i) {
            _ns_index[i] = uint8_t(m);
            if (--k == 0) {
                k = ++m - 2;
            }
        }
        std::memset(_hb_flag, 0, 0x40);
        std::memset(_hb_flag + 0x40, 8, 0x100 - 0x40);
    }

    void Ppmd7::_split(void* p, uint32_t old_index, uint32_t new_index) noexcept {
        uint32_t nu = _i2u(old_index) - _i2u(new_index);
        uint8_t* q = static_cast<uint8_t*>(p) + _u2b(_i2u(new_index));
        uint32_t i = _u2i(nu);
        if (_i2u(i) != nu) {
            uint32_t k = _i2u(--i);
            _insert(q + _u2b(k), nu - k - 1);
        }
        _insert(q, i);
    }

    void Ppmd7::_glue() noexcept {
        ++glues;
        uint32_t head = _align + _size;
        uint32_t n = head;
        _glue_count = 255;
        for (uint32_t i = 0; i < ppmd::Indexes; ++i) {
            uint16_t nu = uint16_t(_i2u(i));
            uint32_t next = _free[i];
            _free[i] = 0;
            while (next != 0) {
                ppmd::Node* node = _node(next);
                node->next = n;
                _node(n)->prev = next;
                n = next;
                std::memcpy(&next, node, 4);
                node->stamp = 0;
                node->nu = nu;
            }
        }
        _node(head)->stamp = 1;
        _node(head)->next = n;
        _node(n)->prev = head;
        if (_lo != _hi) {
            reinterpret_cast<ppmd::Node*>(_lo)->stamp = 1;
        }
        while (n != head) {
            ppmd::Node* node = _node(n);
            uint32_t nu = node->nu;
            for (;;) {
                ppmd::Node* next = node + nu;
                nu += next->nu;
                if (next->stamp != 0 || nu >= 0x10000) {
                    break;
                }
                _node(next->prev)->next = next->next;
                _node(next->next)->prev = next->prev;
                node->nu = uint16_t(nu);
            }
            n = node->next;
        }
        for (n = _node(head)->next; n != head;) {
            ppmd::Node* node = _node(n);
            uint32_t next = node->next;
            uint32_t nu = node->nu;
            for (; nu > 128; nu -= 128, node += 128) {
                _insert(node, ppmd::Indexes - 1);
            }
            uint32_t i = _u2i(nu);
            if (_i2u(i) != nu) {
                uint32_t k = _i2u(--i);
                _insert(node + k, nu - k - 1);
            }
            _insert(node, i);
            n = next;
        }
    }

    void* Ppmd7::_alloc_rare(uint32_t index) noexcept {
        if (_glue_count == 0) {
            _glue();
            if (_free[index] != 0) {
                return _remove(index);
            }
        }
        uint32_t i = index;
        do {
            if (++i == ppmd::Indexes) {
                uint32_t bytes = _u2b(_i2u(index));
                --_glue_count;
                if (uint32_t(_units_start - _text) > bytes) {
                    _units_start -= bytes;
                    return _units_start;
                }
                return nullptr;
            }
        } while (_free[i] == 0);
        void* p = _remove(i);
        _split(p, i, index);
        return p;
    }

    void* Ppmd7::_alloc_units(uint32_t index) noexcept {
        if (_free[index] != 0) {
            return _remove(index);
        }
        uint32_t bytes = _u2b(_i2u(index));
        if (bytes <= uint32_t(_hi - _lo)) {
            void* p = _lo;
            _lo += bytes;
            return p;
        }
        return _alloc_rare(index);
    }

    void* Ppmd7::_shrink_units(void* old, uint32_t old_nu, uint32_t new_nu) noexcept {
        uint32_t i0 = _u2i(old_nu);
        uint32_t i1 = _u2i(new_nu);
        if (i0 == i1) {
            return old;
        }
        if (_free[i1] != 0) {
            void* p = _remove(i1);
            sgcl::detail::copy_bytes(p, old, _u2b(new_nu));
            _insert(old, i0);
            return p;
        }
        _split(old, i0, i1);
        return old;
    }

    auto Ppmd7::_create_successors(bool skip) noexcept -> Context* {
        Context* c = _min;
        uint32_t up_branch = _successor(_found);
        State* ps[ppmd::MaxOrder];
        uint32_t n = 0;
        if (!skip) {
            ps[n++] = _found;
        }
        while (c->suffix) {
            c = _ctx(c->suffix);
            State* s;
            if (c->num_stats != 1) {
                for (s = _stats(c); s->symbol != _found->symbol; ++s) {
                }
            } else {
                s = _one_state(c);
            }
            uint32_t successor = _successor(s);
            if (successor != up_branch) {
                c = _ctx(successor);
                if (n == 0) {
                    return c;
                }
                break;
            }
            ps[n++] = s;
        }
        State up;
        up.symbol = _base()[up_branch];
        _set_successor(&up, up_branch + 1);
        if (c->num_stats == 1) {
            up.freq = _one_state(c)->freq;
        } else {
            State* s;
            for (s = _stats(c); s->symbol != up.symbol; ++s) {
            }
            uint32_t cf = s->freq - 1u;
            uint32_t s0 = c->summ_freq - c->num_stats - cf;
            up.freq = uint8_t(1 + ((2 * cf <= s0) ? (5 * cf > s0) : ((2 * cf + 3 * s0 - 1) / (2 * s0))));
        }
        do {
            Context* c1;
            if (_hi != _lo) {
                _hi -= ppmd::UnitSize;
                c1 = reinterpret_cast<Context*>(_hi);
            } else if (_free[0] != 0) {
                c1 = static_cast<Context*>(_remove(0));
            } else {
                c1 = static_cast<Context*>(_alloc_rare(0));
                if (!c1) {
                    return nullptr;
                }
            }
            c1->num_stats = 1;
            *_one_state(c1) = up;
            c1->suffix = _ref(c);
            _set_successor(ps[--n], _ref(c1));
            c = c1;
        } while (n != 0);
        return c;
    }

    void Ppmd7::_update_model() noexcept {
        uint32_t f_successor = _successor(_found);
        if (_found->freq < ppmd::MaxFreq / 4 && _min->suffix != 0) {
            Context* c = _ctx(_min->suffix);
            if (c->num_stats == 1) {
                State* s = _one_state(c);
                if (s->freq < 32) {
                    ++s->freq;
                }
            } else {
                State* s = _stats(c);
                if (s->symbol != _found->symbol) {
                    do {
                        ++s;
                    } while (s->symbol != _found->symbol);
                    if (s[0].freq >= s[-1].freq) {
                        std::swap(s[0], s[-1]);
                        --s;
                    }
                }
                if (s->freq < ppmd::MaxFreq - 9) {
                    s->freq = uint8_t(s->freq + 2);
                    c->summ_freq = uint16_t(c->summ_freq + 2);
                }
            }
        }
        if (_order_fall == 0) {
            _min = _max = _create_successors(true);
            if (!_min) {
                _restart();
                return;
            }
            _set_successor(_found, _ref(_min));
            return;
        }
        *_text++ = _found->symbol;
        uint32_t successor = _ref(_text);
        if (_text >= _units_start) {
            _restart();
            return;
        }
        if (f_successor) {
            if (f_successor <= successor) {
                Context* cs = _create_successors(false);
                if (!cs) {
                    _restart();
                    return;
                }
                f_successor = _ref(cs);
            }
            if (--_order_fall == 0) {
                successor = f_successor;
                _text -= (_max != _min);
            }
        } else {
            _set_successor(_found, successor);
            f_successor = _ref(_min);
        }
        uint32_t ns = _min->num_stats;
        uint32_t s0 = _min->summ_freq - ns - (_found->freq - 1u);
        for (Context* c = _max; c != _min; c = _ctx(c->suffix)) {
            uint32_t ns1 = c->num_stats;
            if (ns1 != 1) {
                if ((ns1 & 1) == 0) {
                    // one more unit for the next state
                    uint32_t old_nu = ns1 >> 1;
                    uint32_t i = _u2i(old_nu);
                    if (i != _u2i(old_nu + 1)) {
                        void* p = _alloc_units(i + 1);
                        if (!p) {
                            _restart();
                            return;
                        }
                        void* old = _stats(c);
                        sgcl::detail::copy_bytes(p, old, _u2b(old_nu));
                        _insert(old, i);
                        c->stats = _ref(p);
                    }
                }
                c->summ_freq = uint16_t(c->summ_freq + (2 * ns1 < ns) + 2 * ((4 * ns1 <= ns) & (c->summ_freq <= 8 * ns1)));
            } else {
                State* s = static_cast<State*>(_alloc_units(0));
                if (!s) {
                    _restart();
                    return;
                }
                *s = *_one_state(c);
                c->stats = _ref(s);
                if (s->freq < ppmd::MaxFreq / 4 - 1) {
                    s->freq = uint8_t(s->freq << 1);
                } else {
                    s->freq = ppmd::MaxFreq - 4;
                }
                c->summ_freq = uint16_t(s->freq + _init_esc + (ns > 3));
            }
            uint32_t cf = 2 * uint32_t(_found->freq) * (c->summ_freq + 6u);
            uint32_t sf = s0 + c->summ_freq;
            if (cf < 6 * sf) {
                cf = 1 + (cf > sf) + (cf >= 4 * sf);
                c->summ_freq = uint16_t(c->summ_freq + 3);
            } else {
                cf = 4 + (cf >= 9 * sf) + (cf >= 12 * sf) + (cf >= 15 * sf);
                c->summ_freq = uint16_t(c->summ_freq + cf);
            }
            State* s = _stats(c) + ns1;
            _set_successor(s, successor);
            s->symbol = _found->symbol;
            s->freq = uint8_t(cf);
            c->num_stats = uint16_t(ns1 + 1);
        }
        _max = _min = _ctx(f_successor);
    }

    void Ppmd7::_rescale() noexcept {
        State* stats = _stats(_min);
        State* s = _found;
        {
            State tmp = *s;
            for (; s != stats; --s) {
                s[0] = s[-1];
            }
            *s = tmp;
        }
        uint32_t esc = _min->summ_freq - s->freq;
        s->freq = uint8_t(s->freq + 4);
        uint32_t adder = _order_fall != 0;
        s->freq = uint8_t((s->freq + adder) >> 1);
        uint32_t sum = s->freq;
        uint32_t i = _min->num_stats - 1u;
        do {
            esc -= (++s)->freq;
            s->freq = uint8_t((s->freq + adder) >> 1);
            sum += s->freq;
            if (s[0].freq > s[-1].freq) {
                State* s1 = s;
                State tmp = *s1;
                do {
                    s1[0] = s1[-1];
                } while (--s1 != stats && tmp.freq > s1[-1].freq);
                *s1 = tmp;
            }
        } while (--i);
        if (s->freq == 0) {
            uint32_t num_stats = _min->num_stats;
            do {
                ++i;
            } while ((--s)->freq == 0);
            esc += i;
            _min->num_stats = uint16_t(_min->num_stats - i);
            if (_min->num_stats == 1) {
                State tmp = *stats;
                do {
                    tmp.freq = uint8_t(tmp.freq - (tmp.freq >> 1));
                    esc >>= 1;
                } while (esc > 1);
                _insert(stats, _u2i((num_stats + 1) >> 1));
                *(_found = _one_state(_min)) = tmp;
                return;
            }
            uint32_t n0 = (num_stats + 1) >> 1;
            uint32_t n1 = (_min->num_stats + 1u) >> 1;
            if (n0 != n1) {
                _min->stats = _ref(_shrink_units(stats, n0, n1));
            }
        }
        _min->summ_freq = uint16_t(sum + esc - (esc >> 1));
        _found = _stats(_min);
    }

    auto Ppmd7::_esc_freq(uint32_t masked, uint32_t& esc) noexcept -> ppmd::See* {
        uint32_t non_masked = _min->num_stats - masked;
        if (_min->num_stats != 256) {
            ppmd::See* see = _see[_ns_index[non_masked - 1]] +
                (non_masked < uint32_t(_ctx(_min->suffix)->num_stats) - _min->num_stats) +
                2 * (_min->summ_freq < 11 * _min->num_stats) +
                4 * (masked > non_masked) +
                _hi_bits;
            uint32_t r = see->summ >> see->shift;
            see->summ = uint16_t(see->summ - r);
            esc = r + (r == 0);
            return see;
        }
        esc = 1;
        return &_dummy_see;
    }

    void Ppmd7::_update1() noexcept {
        State* s = _found;
        s->freq = uint8_t(s->freq + 4);
        _min->summ_freq = uint16_t(_min->summ_freq + 4);
        if (s[0].freq > s[-1].freq) {
            std::swap(s[0], s[-1]);
            _found = --s;
            if (s->freq > ppmd::MaxFreq) {
                _rescale();
            }
        }
        _next_context();
    }

    auto Ppmd7Decoder::_fail(errc code, const char* text) noexcept -> LzmaStatus {
        _failed = true;
        error = code;
        error_text = text;
        return LzmaStatus::failed;
    }
}

namespace sgcl::inline v1::compress::detail {
    void Ppmd7::_restart() noexcept {
        ++restarts;
        std::memset(_free, 0, sizeof(_free));
        _text = _base() + _align;
        _hi = _text + _size;
        _lo = _units_start = _hi - _size / 8 / ppmd::UnitSize * 7 * ppmd::UnitSize;
        _glue_count = 0;
        _order_fall = _max_order;
        _run_length = _init_rl = -int32_t(_max_order < 12 ? _max_order : 12) - 1;
        _prev_success = 0;
        _hi -= ppmd::UnitSize;
        _min = _max = reinterpret_cast<Context*>(_hi);
        _min->suffix = 0;
        _min->num_stats = 256;
        _min->summ_freq = 256 + 1;
        _found = reinterpret_cast<State*>(_lo);
        _lo += _u2b(256 / 2);
        _min->stats = _ref(_found);
        for (uint32_t i = 0; i < 256; ++i) {
            State* s = &_found[i];
            s->symbol = uint8_t(i);
            s->freq = 1;
            _set_successor(s, 0);
        }
        for (uint32_t i = 0; i < 128; ++i) {
            for (uint32_t k = 0; k < 8; ++k) {
                uint16_t v = uint16_t(ppmd::BinScale - ppmd::InitBinEsc[k] / (i + 2));
                for (uint32_t m = 0; m < 64; m += 8) {
                    _bin[i][k + m] = v;
                }
            }
        }
        for (uint32_t i = 0; i < 25; ++i) {
            for (uint32_t k = 0; k < 16; ++k) {
                ppmd::See& s = _see[i][k];
                s.shift = ppmd::PeriodBits - 4;
                s.summ = uint16_t((5 * i + 10) << s.shift);
                s.count = 4;
            }
        }
    }

    void Ppmd7Decoder::reset(uint32_t order, uint32_t memory, uint64_t size) noexcept {
        _model.allocate(memory);
        _model.init(order);
        _size = size;
        _done = 0;
        _started = false;
        _failed = false;
        _ended = false;
        _taken = 0;
        _rc = Ppmd7RangeDecoder();
    }
}

namespace sgcl::inline v1::compress::detail {
    void Ppmd7Encoder::encode(const uint8_t* p, size_t n, std::vector<uint8_t>& out) noexcept {
        _rc.sink(out);
        for (size_t i = 0; i < n; ++i) {
            _model.encode(_rc, p[i]);
        }
    }
}

namespace sgcl::inline v1::compress::detail {
    auto Ppmd7Decoder::decode(uint8_t* out, size_t& pos, size_t limit, const uint8_t*& in, const uint8_t* end, bool input_ended) noexcept -> LzmaStatus {
        if (_failed) {
            return LzmaStatus::failed;
        }
        if (_ended) {
            return LzmaStatus::done;
        }
        if (!_started) {
            if (size_t(end - in) < 5) {
                return input_ended ? _fail(errc::unexpected_end, "ppmd: unexpected end of the compressed data") : LzmaStatus::need_input;
            }
            if (in[0] != 0) {
                return _fail(errc::corrupt, "ppmd: the range coder's first byte is not 0");
            }
            _rc.code = uint32_t(in[1]) << 24 | uint32_t(in[2]) << 16 | uint32_t(in[3]) << 8 | in[4];
            _rc.range = 0xFFFFFFFF;
            if (_rc.code == 0xFFFFFFFF) {
                return _fail(errc::corrupt, "ppmd: corrupt data");
            }
            in += 5;
            _taken = 5;
            _started = true;
        }
        while (_done < _size) {
            if (pos >= limit) {
                return LzmaStatus::need_room;
            }
            if (size_t(end - in) < Margin && !input_ended) {
                return LzmaStatus::need_input;
            }
            _rc.in = in;
            _rc.end = end;
            int symbol = _model.decode(_rc);
            _taken += uint64_t(_rc.in - in);
            in = _rc.in;
            if (_rc.overrun) {
                return _fail(errc::unexpected_end, "ppmd: unexpected end of the compressed data");
            }
            if (symbol < 0) {
                if (symbol == -1 && _size == UINT64_MAX) {
                    _ended = true;
                    return LzmaStatus::done;
                }
                return _fail(errc::corrupt, symbol == -1 ? "ppmd: the end marker before the size" : "ppmd: corrupt data");
            }
            out[pos++] = uint8_t(symbol);
            ++_done;
        }
        _ended = true;
        return LzmaStatus::done;
    }
}
