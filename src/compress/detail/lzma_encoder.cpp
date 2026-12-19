//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/detail/lzma_encoder.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/compress/detail/lzma_decoder.h>
#include <sgcl/compress/detail/lzma_encoder.h>
#include <sgcl/compress/detail/range_coder.h>
#include <sgcl/core/detail/bytes.h>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

namespace sgcl::inline v1::compress::detail {
    void LzmaMatchFinder::_normalize() noexcept {
        uint32_t sub = _pos - _cyclic;
        auto fix = [sub](uint32_t* p, size_t n) noexcept {
            for (size_t i = 0; i < n; ++i) {
                p[i] = p[i] <= sub ? 0 : p[i] - sub;
            }
        };
        fix(_hash.get(), _hash_entries);
        fix(_son.get(), size_t(_cyclic) * (_tree ? 2 : 1));
        _pos -= sub;
    }

    uint32_t LzmaMatchFinder::_chain_find(const uint8_t* cur, uint32_t next, uint32_t limit, uint32_t best, Match* m, uint32_t count) noexcept {
        _son[_cyc] = next;
        uint32_t depth = _depth;
        for (;;) {
            uint32_t delta = _pos - next;
            if (depth-- == 0 || delta >= _cyclic) {
                return count;
            }
            const uint8_t* p = cur - delta;
            next = _son[_slot(delta)];
            if (p[best] == cur[best] && p[0] == cur[0]) {
                uint32_t len = _extend(cur, p, 1, limit);
                if (len > best) {
                    best = len;
                    m[count++] = {len, delta - 1};
                    if (len == limit) {
                        return count;
                    }
                }
            }
        }
    }

    uint32_t LzmaMatchFinder::_tree_find(const uint8_t* cur, uint32_t next, uint32_t limit, uint32_t best, Match* m, uint32_t count) noexcept {
        uint32_t* left = _son.get() + size_t(_cyc) * 2 + 1;    // where the next node greater than cur goes
        uint32_t* right = _son.get() + size_t(_cyc) * 2;       // and the next node less
        uint32_t len_left = 0, len_right = 0;
        uint32_t depth = _depth;
        for (;;) {
            uint32_t delta = _pos - next;
            if (depth-- == 0 || delta >= _cyclic) {
                *left = 0;
                *right = 0;
                return count;
            }
            uint32_t* pair = _son.get() + size_t(_slot(delta)) * 2;
            const uint8_t* p = cur - delta;
            uint32_t len = std::min(len_left, len_right);
            if (p[len] == cur[len]) {
                len = _extend(cur, p, len + 1, limit);
                if (len > best) {
                    best = len;
                    m[count++] = {len, delta - 1};
                    if (len == limit) {
                        *right = pair[0];
                        *left = pair[1];
                        return count;
                    }
                }
            }
            if (p[len] < cur[len]) {
                *right = next;
                right = pair + 1;
                next = *right;
                len_right = len;
            } else {
                *left = next;
                left = pair;
                next = *left;
                len_left = len;
            }
        }
    }

    void LzmaMatchFinder::_tree_insert(const uint8_t* cur, uint32_t next, uint32_t limit) noexcept {
        uint32_t* left = _son.get() + size_t(_cyc) * 2 + 1;
        uint32_t* right = _son.get() + size_t(_cyc) * 2;
        uint32_t len_left = 0, len_right = 0;
        uint32_t depth = _depth;
        for (;;) {
            uint32_t delta = _pos - next;
            if (depth-- == 0 || delta >= _cyclic) {
                *left = 0;
                *right = 0;
                return;
            }
            uint32_t* pair = _son.get() + size_t(_slot(delta)) * 2;
            const uint8_t* p = cur - delta;
            uint32_t len = std::min(len_left, len_right);
            if (p[len] == cur[len]) {
                len = _extend(cur, p, len + 1, limit);
                if (len == limit) {
                    *right = pair[0];
                    *left = pair[1];
                    return;
                }
            }
            if (p[len] < cur[len]) {
                *right = next;
                right = pair + 1;
                next = *right;
                len_right = len;
            } else {
                *left = next;
                left = pair;
                next = *left;
                len_left = len;
            }
        }
    }

    void LzmaEncoder::_grow_window(size_t need) noexcept {
        // 4 KB at least: data of a few bytes takes no more (a zip entry of
        // 60 bytes took 64 KB)
        size_t size = std::min(_capacity, std::max({need, _allocated * 2, size_t(4) << 10}));
        std::unique_ptr<uint8_t[]> w(new uint8_t[size]);
        if (_mf.end) {
            sgcl::detail::copy_bytes(w.get(), _window.get(), _mf.end);
        }
        _window = std::move(w);
        _allocated = size;
        _mf.data = _window.get();
    }

    void LzmaEncoder::_parser_for(size_t n) noexcept {
        const size_t room = std::min<size_t>(Opts, n) + 2;
        if (room > _parser_room) {
            if (_s.optimal) {
                _opts.reset(new Opt[room]);
            }
            _path.reset(new Step[room + 2]);
            _parser_room = room;
        }
    }

    void LzmaEncoder::_encode_literal() noexcept {
        const uint8_t* cur = _mf.data + _at;
        uint32_t ps = uint32_t(_total) & _pb_mask();
        _rc.bit(_probs.is_match[_state][ps], 0);
        uint16_t* probs = _literal_probs(_total, _total ? cur[-1] : 0);
        uint32_t byte = cur[0];
        if (_state < lzma_model::LiteralStates) {
            _rc.tree(probs, 8, byte);
        } else {
            uint32_t match = cur[-ptrdiff_t(_reps[0]) - 1];
            uint32_t s = 1, offs = 0x100;
            for (int i = 7; i >= 0; --i) {
                uint32_t bit = (byte >> i) & 1;
                match <<= 1;
                uint32_t mb = match & offs;
                _rc.bit(probs[offs + mb + s], bit);
                s = (s << 1) | bit;
                offs &= bit ? mb : ~mb;
            }
        }
        _state = lzma_model::after_literal(_state);
    }

    void LzmaEncoder::_encode_len(LzmaLengthProbs& p, uint32_t len, uint32_t ps, bool rep) noexcept {
        len -= lzma_model::MatchMin;
        if (len < 8) {
            _rc.bit(p.choice, 0);
            _rc.tree(p.low[ps], 3, len);
        } else if (len < 16) {
            _rc.bit(p.choice, 1);
            _rc.bit(p.choice2, 0);
            _rc.tree(p.mid[ps], 3, len - 8);
        } else {
            _rc.bit(p.choice, 1);
            _rc.bit(p.choice2, 1);
            _rc.tree(p.high, 8, len - 16);
        }
        if (_s.optimal && --(rep ? _rep_len_count : _len_count)[ps] == 0) {
            _update_len_prices(p, rep ? _rep_len_prices[ps] : _len_prices[ps], ps);
            (rep ? _rep_len_count : _len_count)[ps] = LenPriceUpdate;
        }
    }

    void LzmaEncoder::_encode_dist(uint32_t dist, uint32_t len) noexcept {
        uint32_t ls = std::min<uint32_t>(len - lzma_model::MatchMin, lzma_model::LenStates - 1);
        uint32_t slot = lzma_model::dist_slot(dist);
        _rc.tree(_probs.dist_slot[ls], lzma_model::DistSlotBits, slot);
        if (slot >= lzma_model::StartPosModel) {
            uint32_t bits = (slot >> 1) - 1;
            uint32_t base = (2 | (slot & 1)) << bits;
            uint32_t reduced = dist - base;
            if (slot < lzma_model::EndPosModel) {
                _rc.reverse_tree(_probs.dist_special + base - slot, bits, reduced);
            } else {
                _rc.direct(reduced >> lzma_model::AlignBits, bits - lzma_model::AlignBits);
                _rc.reverse_tree(_probs.align, lzma_model::AlignBits, reduced & (lzma_model::AlignSize - 1));
                ++_align_count;
            }
        }
        ++_match_count;
    }

    void LzmaEncoder::_encode_match(uint32_t dist, uint32_t len) noexcept {
        uint32_t ps = uint32_t(_total) & _pb_mask();
        _rc.bit(_probs.is_match[_state][ps], 1);
        _rc.bit(_probs.is_rep[_state], 0);
        _encode_len(_probs.len, len, ps, false);
        _encode_dist(dist, len);
        _reps[3] = _reps[2];
        _reps[2] = _reps[1];
        _reps[1] = _reps[0];
        _reps[0] = dist;
        _state = lzma_model::after_match(_state);
    }

    void LzmaEncoder::_encode_rep(uint32_t index, uint32_t len) noexcept {
        uint32_t ps = uint32_t(_total) & _pb_mask();
        _rc.bit(_probs.is_match[_state][ps], 1);
        _rc.bit(_probs.is_rep[_state], 1);
        if (index == 0) {
            _rc.bit(_probs.is_rep_g0[_state], 0);
            _rc.bit(_probs.is_rep0_long[_state][ps], len == 1 ? 0 : 1);
        } else {
            _rc.bit(_probs.is_rep_g0[_state], 1);
            if (index == 1) {
                _rc.bit(_probs.is_rep_g1[_state], 0);
            } else {
                _rc.bit(_probs.is_rep_g1[_state], 1);
                _rc.bit(_probs.is_rep_g2[_state], index - 2);
            }
        }
        if (len == 1) {
            _state = lzma_model::after_short_rep(_state);
            return;
        }
        _encode_len(_probs.rep_len, len, ps, true);
        uint32_t d = _reps[index];
        for (uint32_t i = index; i > 0; --i) {
            _reps[i] = _reps[i - 1];
        }
        _reps[0] = d;
        _state = lzma_model::after_rep(_state);
    }

    void LzmaEncoder::_emit(const Step& s) noexcept {
        uint32_t len = s.len;
        if (s.back == Literal) {
            _encode_literal();
        } else if (s.back < 4 && _reps[s.back] == s.dist) {
            _encode_rep(s.back, len);
        } else if (len == 1) {
            // a short repeat whose distance is no longer rep0
            _encode_literal();
        } else if (s.back < 4) {
            uint32_t i = 0;
            while (i < 4 && _reps[i] != s.dist) {
                ++i;
            }
            if (i < 4) {
                _encode_rep(i, len);
            } else {
                _encode_match(s.dist, len);
            }
        } else {
            _encode_match(s.dist, len);
        }
        _at += len;
        _total += len;
        if (_s.optimal) {
            if (_match_count >= MatchPriceUpdate) {
                _update_dist_prices();
            }
            if (_align_count >= lzma_model::AlignSize) {
                _update_align_prices();
            }
        }
    }

    void LzmaEncoder::_update_len_prices(const LzmaLengthProbs& p, uint32_t* out, uint32_t ps) noexcept {
        const uint32_t* t = _price;
        uint32_t a0 = rc::price0(t, p.choice);
        uint32_t a1 = rc::price1(t, p.choice);
        uint32_t b0 = a1 + rc::price0(t, p.choice2);
        uint32_t b1 = a1 + rc::price1(t, p.choice2);
        for (uint32_t i = 0; i < LenPrices; ++i) {
            if (i < 8) {
                out[i] = a0 + rc::tree_price(t, p.low[ps], 3, i);
            } else if (i < 16) {
                out[i] = b0 + rc::tree_price(t, p.mid[ps], 3, i - 8);
            } else {
                out[i] = b1 + rc::tree_price(t, p.high, 8, i - 16);
            }
        }
    }

    void LzmaEncoder::_update_dist_prices() noexcept {
        const uint32_t* t = _price;
        uint32_t slots = lzma_model::dist_slot(_dictionary - 1) + 1;
        for (uint32_t ls = 0; ls < lzma_model::LenStates; ++ls) {
            for (uint32_t slot = 0; slot < slots; ++slot) {
                uint32_t price = rc::tree_price(t, _probs.dist_slot[ls], lzma_model::DistSlotBits, slot);
                if (slot >= lzma_model::EndPosModel) {
                    price += (((slot >> 1) - 1) - lzma_model::AlignBits) << rc::PriceShift;
                }
                _slot_prices[ls][slot] = price;
            }
            for (uint32_t d = 0; d < lzma_model::StartPosModel; ++d) {
                _dist_prices[ls][d] = _slot_prices[ls][d];
            }
        }
        for (uint32_t d = lzma_model::StartPosModel; d < lzma_model::FullDistances; ++d) {
            uint32_t slot = lzma_model::dist_slot(d);
            uint32_t bits = (slot >> 1) - 1;
            uint32_t base = (2 | (slot & 1)) << bits;
            uint32_t price = rc::reverse_tree_price(t, _probs.dist_special + base - slot, bits, d - base);
            for (uint32_t ls = 0; ls < lzma_model::LenStates; ++ls) {
                _dist_prices[ls][d] = _slot_prices[ls][slot] + price;
            }
        }
        _match_count = 0;
    }

    void LzmaEncoder::_update_align_prices() noexcept {
        for (uint32_t i = 0; i < lzma_model::AlignSize; ++i) {
            _align_prices[i] = rc::reverse_tree_price(_price, _probs.align, lzma_model::AlignBits, i);
        }
        _align_count = 0;
    }

    void LzmaEncoder::_settle(Opt& o) const noexcept {
        const Opt& q = _opts[o.prev];
        uint32_t state = q.state;
        uint32_t r[4] = {q.reps[0], q.reps[1], q.reps[2], q.reps[3]};
        auto step = [&](uint32_t len, uint32_t back) noexcept {
            if (back == Literal) {
                state = lzma_model::after_literal(state);
            } else if (back < 4) {
                if (len == 1) {
                    state = lzma_model::after_short_rep(state);
                } else {
                    uint32_t d = r[back];
                    for (uint32_t i = back; i > 0; --i) {
                        r[i] = r[i - 1];
                    }
                    r[0] = d;
                    state = lzma_model::after_rep(state);
                }
            } else {
                r[3] = r[2];
                r[2] = r[1];
                r[1] = r[0];
                r[0] = back - 4;
                state = lzma_model::after_match(state);
            }
        };
        uint32_t len = uint32_t(&o - _opts.get()) - o.prev;
        if (o.chain == 0) {
            step(len, o.back);
        } else {
            if (o.chain == 2) {
                step(o.first, o.back);
            }
            state = lzma_model::after_literal(state);
            state = lzma_model::after_rep(state);
        }
        o.state = uint8_t(state);
        std::memcpy(o.reps, r, sizeof(r));
    }

    void LzmaEncoder::_backtrack(uint32_t end) noexcept {
        uint32_t n = 0;
        uint32_t node = end;
        while (node > 0) {
            const Opt& o = _opts[node];
            const Opt& from = _opts[o.prev];
            uint32_t span = node - o.prev;
            uint32_t dist = o.back == Literal ? 0 : o.back < 4 ? from.reps[o.back] : o.back - 4;
            if (o.chain == 0) {
                _path[n++] = {span, o.back, dist};
            } else if (o.chain == 1) {
                _path[n++] = {span - 1, 0, from.reps[0]};
                _path[n++] = {1, Literal, 0};
            } else {
                _path[n++] = {span - o.first - 1, 0, dist};
                _path[n++] = {1, Literal, 0};
                _path[n++] = {o.first, o.back, dist};
            }
            node = o.prev;
        }
        std::reverse(_path.get(), _path.get() + n);
        _path_len = n;
        _path_at = 0;
    }
}

namespace sgcl::inline v1::compress::detail {
    auto LzmaEncoderSettings::of(int level, bool extreme) -> LzmaEncoderSettings {
        static constexpr uint8_t dict_bits[] = {18, 20, 21, 22, 22, 23, 23, 24, 25, 26};
        static constexpr uint8_t fast_depth[] = {4, 8, 24, 48};
        if (level < 0 || level > 9) {
            throw std::invalid_argument("compress::lzma: level 0..9");
        }
        LzmaEncoderSettings s;
        s.props.dictionary = uint32_t(1) << dict_bits[level];
        if (level <= 3) {
            s.optimal = false;
            s.tree = false;
            s.nice = level <= 1 ? 128 : 273;
            s.depth = fast_depth[level];
        } else {
            s.optimal = true;
            s.tree = true;
            s.nice = level == 4 ? 16 : level == 5 ? 32 : 64;
            s.depth = 16 + s.nice / 2;
        }
        if (extreme) {
            s.optimal = true;
            s.tree = true;
            if (level == 3 || level == 5) {
                s.nice = 192;
                s.depth = 16 + s.nice / 2;
            } else {
                s.nice = 273;
                s.depth = 512;
            }
        }
        return s;
    }

    void LzmaMatchFinder::init(uint32_t dictionary, uint32_t nice, uint32_t depth, bool tree) noexcept {
        _cyclic = dictionary + 1;
        _nice = nice;
        _depth = depth;
        _tree = tree;
        // a reach of 1 (a stream of one byte): no bits to take one from
        const uint32_t width = uint32_t(std::bit_width(dictionary - 1));
        uint32_t bits = std::clamp<uint32_t>(width ? width - 1 : 0, 8, 24);
        uint32_t small_bits = std::min<uint32_t>(bits, 16);
        _hash4_shift = 32 - bits;
        _hash3_shift = 32 - small_bits;
        _hash2_mask = (uint32_t(1) << small_bits) - 1;
        size_t small = size_t(1) << small_bits;
        size_t hash_entries = 2 * small + (size_t(1) << bits);
        _hash.reset(new uint32_t[hash_entries]());
        _hash3 = _hash.get() + small;
        _hash4 = _hash3 + small;
        _son.reset(new uint32_t[size_t(_cyclic) * (tree ? 2 : 1)]);
        _hash_entries = hash_entries;
        _pos = _cyclic;
        _cyc = 0;
    }

    void LzmaEncoder::restart() noexcept {
        _reset_model();
        _rc.reset();
        _total = 0;
        _at = 0;
        _have_look = false;
        _path_at = _path_len = 0;
        _prices_ready = false;
        _match_count = _align_count = 0;
        _dictionary = std::max(_s.props.dictionary, lzma_model::DictionaryMin);
        _mf.read = 0;
        _mf.end = 0;
        _ready = false;
        _finder_ready = false;
    }

    void LzmaEncoder::attach(const uint8_t* p, size_t n) noexcept {
        if (n < _dictionary) {
            _dictionary = std::max(_round_dictionary(uint32_t(n)), lzma_model::DictionaryMin);
        }
        _mf.init(_finder_reach(n), _s.nice, _s.depth, _s.tree);
        _mf.data = p;
        _mf.read = 0;
        _mf.end = n;
        _ready = true;
        _finder_ready = true;
        _parser_for(n);
    }

    size_t LzmaEncoder::append(const uint8_t* p, size_t n) noexcept {
        if (!_capacity) {
            // LZMA2 may store a chunk as it is: its bytes stay in the window
            _keep = std::max<size_t>(_dictionary, _chunked ? ChunkUnpacked : 0) + 64;
            _capacity = _keep + std::max<size_t>(_dictionary / 4, size_t(1) << 20) + Lookahead;
        }
        _ready = true;
        if (_mf.end == _capacity && _at > _keep) {
            size_t shift = _at - _keep;
            sgcl::detail::move_bytes(_window.get(), _window.get() + shift, _mf.end - shift);
            _mf.shifted(shift);
            _at -= shift;
        }
        if (_mf.end + n > _allocated && _allocated < _capacity) {
            _grow_window(_mf.end + n);
        }
        size_t k = std::min(n, _allocated - _mf.end);
        sgcl::detail::copy_bytes(_window.get() + _mf.end, p, k);
        _mf.end += k;
        return k;
    }

    void LzmaEncoder::finish(bool marker, std::vector<uint8_t>& out) noexcept {
        _rc_out(out);
        if (marker) {
            uint32_t ps = uint32_t(_total) & _pb_mask();
            _rc.bit(_probs.is_match[_state][ps], 1);
            _rc.bit(_probs.is_rep[_state], 0);
            _encode_len(_probs.len, lzma_model::MatchMin, ps, false);
            _encode_dist(lzma_model::EndMarker, lzma_model::MatchMin);
        }
        _rc.finish();
    }

    void LzmaEncoder::_start_finder(bool finish) noexcept {
        if (finish && _mf.end < _dictionary) {
            _dictionary = std::max(_round_dictionary(uint32_t(_mf.end)), lzma_model::DictionaryMin);
        }
        const uint32_t reach = finish ? _finder_reach(_mf.end) : _dictionary;
        if (_mf.dictionary() == reach) {
            _mf.restart();
        } else {
            _mf.init(reach, _s.nice, _s.depth, _s.tree);
        }
        _mf.data = _window.get();
        _finder_ready = true;
        _parser_for(finish ? _mf.end : SIZE_MAX);
    }

    void LzmaEncoder::_update_prices() noexcept {
        _price = rc::prices().v;
        _update_dist_prices();
        _update_align_prices();
        for (uint32_t ps = 0; ps <= _pb_mask(); ++ps) {
            _update_len_prices(_probs.len, _len_prices[ps], ps);
            _update_len_prices(_probs.rep_len, _rep_len_prices[ps], ps);
            _len_count[ps] = _rep_len_count[ps] = LenPriceUpdate;
        }
    }
}
