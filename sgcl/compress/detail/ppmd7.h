//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/compress/detail/lzma_decoder.h>
#include <sgcl/compress/detail/range_coder.h>
#include <sgcl/compress/error.h>
#include <sgcl/core/detail/os.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

namespace sgcl::inline v1::compress::detail {
    // PPMd variant H (Dmitry Shkarin's "PPMd var.H", 2001), as 7z uses it
    // (method 03 04 01, properties: the order in one byte and the memory
    // in four). Prediction by partial matching: every context of up to
    // `order` bytes that has been seen keeps the symbols that followed it
    // with their frequencies; a symbol is coded in the longest context
    // that has it, escaping to shorter ones (each shorter context's
    // symbols already tried being masked out) until it is found, or down
    // to the empty context of all 256. A context of one symbol codes it
    // with an adaptive binary probability (BinSumm); the escape of the
    // others is estimated by secondary escape estimation (SEE). The model
    // lives in one block of plain memory: the text of recent bytes grows
    // from its bottom, contexts (12 bytes) and arrays of states (6 bytes
    // each, in units of 12) are taken from its top by a sub-allocator of
    // 38 sizes with free lists that glues neighbouring free blocks when a
    // size runs out; when the memory is spent the model starts over.
    // References inside the block are 32-bit offsets from its start. The
    // coder is 7z's range coder (the range divided by the total, two
    // renormalisation steps at most).
    //
    // A decoder must build exactly the model the encoder built — the
    // allocator's success and failure included, which decide when the
    // model restarts — so the rules below (the unit table, the rounding
    // of every frequency update, the glue) are the format itself; the
    // code is this library's.
    namespace ppmd {
        constexpr uint32_t UnitSize = 12;
        constexpr uint32_t Indexes = 38;
        constexpr uint32_t MaxFreq = 124;
        constexpr uint32_t IntBits = 7;
        constexpr uint32_t PeriodBits = 7;
        constexpr uint32_t BinScale = uint32_t(1) << (IntBits + PeriodBits);
        constexpr uint32_t MinOrder = 2;
        constexpr uint32_t MaxOrder = 64;
        constexpr uint32_t MinMemory = uint32_t(1) << 11;
        constexpr uint32_t MaxMemory = 0xFFFFFFFFu - 12 * 3;
        constexpr uint16_t InitBinEsc[8] = {0x3CDD, 0x1F3F, 0x59BF, 0x48F3, 0x64A1, 0x5ABC, 0x6632, 0x6051};
        constexpr uint8_t ExpEscape[16] = {25, 14, 9, 7, 5, 5, 4, 4, 4, 3, 3, 3, 2, 2, 2, 2};

        struct State {
            uint8_t symbol;
            uint8_t freq;
            uint16_t successor_low;
            uint16_t successor_high;
        };

        struct Context {
            uint16_t num_stats;
            uint16_t summ_freq;
            uint32_t stats;
            uint32_t suffix;
        };

        struct See {
            uint16_t summ;
            uint8_t shift;
            uint8_t count;
        };

        // A free block while the allocator glues: its units and neighbours
        struct Node {
            uint16_t stamp;
            uint16_t nu;
            uint32_t next;
            uint32_t prev;
        };

        static_assert(sizeof(State) == 6 && sizeof(Context) == 12 && sizeof(Node) == 12);

        SGCL_INLINE_HOT uint32_t mean(uint32_t prob) noexcept {
            return (prob + (uint32_t(1) << (PeriodBits - 2))) >> PeriodBits;
        }
    }

    // The range decoder of 7z's PPMd over bytes at hand; a read past their
    // end gives 0 and is counted
    struct Ppmd7RangeDecoder {
        uint32_t range = 0xFFFFFFFF;
        uint32_t code = 0;
        const uint8_t* in = nullptr;
        const uint8_t* end = nullptr;
        uint32_t overrun = 0;

        SGCL_LZMA_INLINE uint32_t next() noexcept {
            if (in < end) {
                return *in++;
            }
            ++overrun;
            return 0;
        }

        SGCL_LZMA_INLINE void normalize() noexcept {
            if (range < rc::Top) {
                code = (code << 8) | next();
                range <<= 8;
                if (range < rc::Top) {
                    code = (code << 8) | next();
                    range <<= 8;
                }
            }
        }

        SGCL_LZMA_INLINE uint32_t threshold(uint32_t total) noexcept {
            range /= total;
            return code / range;
        }

        SGCL_LZMA_INLINE void decode(uint32_t start, uint32_t size) noexcept {
            code -= start * range;
            range *= size;
            normalize();
        }

        SGCL_LZMA_INLINE uint32_t bit(uint32_t size0) noexcept {
            uint32_t bound = (range >> 14) * size0;
            uint32_t b;
            if (code < bound) {
                range = bound;
                b = 0;
            } else {
                code -= bound;
                range -= bound;
                b = 1;
            }
            normalize();
            return b;
        }
    };

    class Ppmd7 {
    public:
        SGCL_API Ppmd7() noexcept;

        // How often the model started over and the allocator glued its free
        // blocks (the first start counted): for the tests
        uint32_t restarts = 0;
        uint32_t glues = 0;

        Ppmd7(const Ppmd7&) = delete;
        Ppmd7& operator=(const Ppmd7&) = delete;

        // The block for a model of `size` bytes (the memory of the
        // properties), kept when a model of the same size had it
        SGCL_INLINE_HOT void allocate(uint32_t size) noexcept {
            if (!_memory || _size != size) {
                _align = 4 - (size & 3);
                // the glue's sentinel node lies just past the model's memory
                _memory.reset(new uint8_t[size_t(_align) + size + ppmd::UnitSize]);
                _size = size;
            }
        }

        // The arena's bytes (a holder counts them, counted_engine.h)
        SGCL_INLINE_HOT size_t held_bytes() const noexcept {
            return _memory ? size_t(_align) + _size + ppmd::UnitSize : 0;
        }

        SGCL_INLINE_HOT void init(uint32_t order) noexcept {
            _max_order = order;
            _restart();
            _dummy_see.shift = ppmd::PeriodBits;
            _dummy_see.summ = 0;
            _dummy_see.count = 64;
        }

        // A symbol, or -1 for the end marker, -2 for data the model cannot
        // have made
        int decode(Ppmd7RangeDecoder& rc) noexcept {
            int8_t mask[256];
            if (_min->num_stats != 1) {
                ppmd::State* s = _stats(_min);
                uint32_t count = rc.threshold(_min->summ_freq);
                uint32_t hi = s->freq;
                if (count < hi) {
                    rc.decode(0, s->freq);
                    _found = s;
                    uint8_t symbol = s->symbol;
                    _update1_0();
                    return symbol;
                }
                _prev_success = 0;
                uint32_t i = _min->num_stats - 1;
                do {
                    if ((hi += (++s)->freq) > count) {
                        rc.decode(hi - s->freq, s->freq);
                        _found = s;
                        uint8_t symbol = s->symbol;
                        _update1();
                        return symbol;
                    }
                } while (--i);
                if (count >= _min->summ_freq) {
                    return -2;
                }
                _hi_bits = _hb_flag[_found->symbol];
                rc.decode(hi, _min->summ_freq - hi);
                std::memset(mask, -1, sizeof(mask));
                mask[s->symbol] = 0;
                i = _min->num_stats - 1;
                do {
                    mask[(--s)->symbol] = 0;
                } while (--i);
            } else {
                uint16_t* prob = _bin_summ();
                if (rc.bit(*prob) == 0) {
                    *prob = uint16_t(*prob + (1 << ppmd::IntBits) - ppmd::mean(*prob));
                    _found = _one_state(_min);
                    uint8_t symbol = _found->symbol;
                    _update_bin();
                    return symbol;
                }
                *prob = uint16_t(*prob - ppmd::mean(*prob));
                _init_esc = ppmd::ExpEscape[*prob >> 10];
                std::memset(mask, -1, sizeof(mask));
                mask[_one_state(_min)->symbol] = 0;
                _prev_success = 0;
            }
            for (;;) {
                ppmd::State* ps[256];
                uint32_t masked = _min->num_stats;
                do {
                    ++_order_fall;
                    if (!_min->suffix) {
                        return -1;
                    }
                    _min = _ctx(_min->suffix);
                } while (_min->num_stats == masked);
                uint32_t hi = 0;
                ppmd::State* s = _stats(_min);
                uint32_t i = 0;
                uint32_t num = _min->num_stats - masked;
                do {
                    int k = mask[s->symbol];
                    hi += s->freq & uint32_t(k);
                    ps[i] = s++;
                    i -= uint32_t(k);
                } while (i != num);
                uint32_t esc;
                ppmd::See* see = _esc_freq(masked, esc);
                uint32_t total = esc + hi;
                uint32_t count = rc.threshold(total);
                if (count < hi) {
                    ppmd::State** pp = ps;
                    for (hi = 0; (hi += (*pp)->freq) <= count; ++pp) {
                    }
                    s = *pp;
                    rc.decode(hi - s->freq, s->freq);
                    _see_update(see);
                    _found = s;
                    uint8_t symbol = s->symbol;
                    _update2();
                    return symbol;
                }
                if (count >= total) {
                    return -2;
                }
                rc.decode(hi, total - hi);
                see->summ = uint16_t(see->summ + total);
                do {
                    mask[ps[--i]->symbol] = 0;
                } while (i != 0);
            }
        }

        // A symbol, or -1 for the end marker
        void encode(RangeEncoder& rc, int symbol) noexcept {
            int8_t mask[256];
            if (_min->num_stats != 1) {
                ppmd::State* s = _stats(_min);
                if (s->symbol == symbol) {
                    rc.encode(0, s->freq, _min->summ_freq);
                    _found = s;
                    _update1_0();
                    return;
                }
                _prev_success = 0;
                uint32_t sum = s->freq;
                uint32_t i = _min->num_stats - 1;
                do {
                    if ((++s)->symbol == symbol) {
                        rc.encode(sum, s->freq, _min->summ_freq);
                        _found = s;
                        _update1();
                        return;
                    }
                    sum += s->freq;
                } while (--i);
                _hi_bits = _hb_flag[_found->symbol];
                std::memset(mask, -1, sizeof(mask));
                mask[s->symbol] = 0;
                i = _min->num_stats - 1;
                do {
                    mask[(--s)->symbol] = 0;
                } while (--i);
                rc.encode(sum, _min->summ_freq - sum, _min->summ_freq);
            } else {
                uint16_t* prob = _bin_summ();
                ppmd::State* s = _one_state(_min);
                if (s->symbol == symbol) {
                    rc.encode_bit(0, *prob, 14);
                    *prob = uint16_t(*prob + (1 << ppmd::IntBits) - ppmd::mean(*prob));
                    _found = s;
                    _update_bin();
                    return;
                }
                rc.encode_bit(1, *prob, 14);
                *prob = uint16_t(*prob - ppmd::mean(*prob));
                _init_esc = ppmd::ExpEscape[*prob >> 10];
                std::memset(mask, -1, sizeof(mask));
                mask[s->symbol] = 0;
                _prev_success = 0;
            }
            for (;;) {
                uint32_t masked = _min->num_stats;
                do {
                    ++_order_fall;
                    if (!_min->suffix) {
                        return;   // the end marker: escaped from the empty context
                    }
                    _min = _ctx(_min->suffix);
                } while (_min->num_stats == masked);
                uint32_t esc;
                ppmd::See* see = _esc_freq(masked, esc);
                ppmd::State* s = _stats(_min);
                uint32_t sum = 0;
                uint32_t i = _min->num_stats;
                do {
                    int cur = s->symbol;
                    if (cur == symbol) {
                        uint32_t low = sum;
                        ppmd::State* found = s;
                        do {
                            sum += s->freq & uint32_t(int(mask[s->symbol]));
                            ++s;
                        } while (--i);
                        rc.encode(low, found->freq, sum + esc);
                        _see_update(see);
                        _found = found;
                        _update2();
                        return;
                    }
                    sum += s->freq & uint32_t(int(mask[cur]));
                    mask[cur] = 0;
                    ++s;
                } while (--i);
                rc.encode(sum, esc, sum + esc);
                see->summ = uint16_t(see->summ + sum + esc);
            }
        }

    private:
        using State = ppmd::State;
        using Context = ppmd::Context;

        // --- the block and its references

        SGCL_INLINE_HOT uint8_t* _base() const noexcept {
            return _memory.get();
        }

        SGCL_INLINE_HOT uint32_t _ref(const void* p) const noexcept {
            return uint32_t(static_cast<const uint8_t*>(p) - _base());
        }

        SGCL_INLINE_HOT Context* _ctx(uint32_t ref) const noexcept {
            return reinterpret_cast<Context*>(_base() + ref);
        }

        SGCL_INLINE_HOT State* _stats(const Context* c) const noexcept {
            return reinterpret_cast<State*>(_base() + c->stats);
        }

        // The state of a context of one symbol lives in the context itself,
        // over its summ_freq and stats
        SGCL_INLINE_HOT static State* _one_state(Context* c) noexcept {
            return reinterpret_cast<State*>(reinterpret_cast<uint8_t*>(c) + 2);
        }

        SGCL_INLINE_HOT static uint32_t _successor(const State* s) noexcept {
            return uint32_t(s->successor_low) | uint32_t(s->successor_high) << 16;
        }

        SGCL_INLINE_HOT static void _set_successor(State* s, uint32_t v) noexcept {
            s->successor_low = uint16_t(v);
            s->successor_high = uint16_t(v >> 16);
        }

        SGCL_INLINE_HOT ppmd::Node* _node(uint32_t ref) const noexcept {
            return reinterpret_cast<ppmd::Node*>(_base() + ref);
        }

        // --- the sub-allocator

        SGCL_INLINE_HOT uint32_t _i2u(uint32_t index) const noexcept {
            return _index_units[index];
        }

        SGCL_INLINE_HOT uint32_t _u2i(uint32_t units) const noexcept {
            return _units_index[units - 1];
        }

        SGCL_INLINE_HOT static uint32_t _u2b(uint32_t units) noexcept {
            return units * ppmd::UnitSize;
        }

        SGCL_INLINE_HOT void _insert(void* p, uint32_t index) noexcept {
            std::memcpy(p, &_free[index], 4);
            _free[index] = _ref(p);
        }

        SGCL_INLINE_HOT void* _remove(uint32_t index) noexcept {
            uint8_t* p = _base() + _free[index];
            std::memcpy(&_free[index], p, 4);
            return p;
        }

        SGCL_API void _split(void* p, uint32_t old_index, uint32_t new_index) noexcept;

        // The free blocks joined with the free blocks after them, and put
        // back on the lists by size
        SGCL_API void _glue() noexcept;

        SGCL_API void* _alloc_rare(uint32_t index) noexcept;

        SGCL_API void* _alloc_units(uint32_t index) noexcept;

        SGCL_API void* _shrink_units(void* old, uint32_t old_nu, uint32_t new_nu) noexcept;

        // --- the model

        SGCL_API void _restart() noexcept;

        // The contexts of the found symbol's successors from the current one
        // up, made where they are still text; nullptr when the memory is spent
        SGCL_API Context* _create_successors(bool skip) noexcept;

        SGCL_API void _update_model() noexcept;

        // The frequencies of the current context halved (after the found
        // state moved to the front); states that fall to 0 dropped
        SGCL_API void _rescale() noexcept;

        SGCL_API ppmd::See* _esc_freq(uint32_t masked, uint32_t& esc) noexcept;

        SGCL_INLINE_HOT static void _see_update(ppmd::See* see) noexcept {
            if (see->shift < ppmd::PeriodBits && --see->count == 0) {
                see->summ = uint16_t(see->summ << 1);
                see->count = uint8_t(3 << see->shift++);
            }
        }

        SGCL_INLINE_HOT uint16_t* _bin_summ() noexcept {
            State* one = _one_state(_min);
            _hi_bits = _hb_flag[_found->symbol];
            return &_bin[one->freq - 1][_prev_success + _ns_bin[_ctx(_min->suffix)->num_stats - 1] + _hi_bits + 2 * _hb_flag[one->symbol] + ((_run_length >> 26) & 0x20)];
        }

        SGCL_INLINE_HOT void _next_context() noexcept {
            uint32_t successor = _successor(_found);
            if (_order_fall == 0 && _base() + successor > _text) {
                _min = _max = _ctx(successor);
            } else {
                _update_model();
            }
        }

        SGCL_API void _update1() noexcept;

        SGCL_INLINE_HOT void _update1_0() noexcept {
            _prev_success = 2u * _found->freq > _min->summ_freq;
            _run_length += int32_t(_prev_success);
            _min->summ_freq = uint16_t(_min->summ_freq + 4);
            if ((_found->freq = uint8_t(_found->freq + 4)) > ppmd::MaxFreq) {
                _rescale();
            }
            _next_context();
        }

        SGCL_INLINE_HOT void _update_bin() noexcept {
            _found->freq = uint8_t(_found->freq + (_found->freq < 128 ? 1 : 0));
            _prev_success = 1;
            ++_run_length;
            _next_context();
        }

        SGCL_INLINE_HOT void _update2() noexcept {
            _found->freq = uint8_t(_found->freq + 4);
            _min->summ_freq = uint16_t(_min->summ_freq + 4);
            if (_found->freq > ppmd::MaxFreq) {
                _rescale();
            }
            _run_length = _init_rl;
            _update_model();
        }

        std::unique_ptr<uint8_t[]> _memory;   // plain: the model's arena, its contexts and states placed in raw bytes, which a managed buffer never is (RULES 3.6); the properties' size, let go of with the coder
        uint32_t _size = 0;
        uint32_t _align = 4;
        uint8_t* _text = nullptr;
        uint8_t* _units_start = nullptr;
        uint8_t* _lo = nullptr;
        uint8_t* _hi = nullptr;
        uint32_t _glue_count = 0;
        uint32_t _free[ppmd::Indexes] = {};
        Context* _min = nullptr;
        Context* _max = nullptr;
        State* _found = nullptr;
        uint32_t _order_fall = 0;
        uint32_t _init_esc = 0;
        uint32_t _prev_success = 0;
        uint32_t _max_order = 6;
        uint32_t _hi_bits = 0;
        int32_t _run_length = 0;
        int32_t _init_rl = 0;
        uint8_t _index_units[ppmd::Indexes];
        uint8_t _units_index[128];
        uint8_t _ns_index[256];
        uint8_t _ns_bin[256];
        uint8_t _hb_flag[256];
        ppmd::See _dummy_see{};
        ppmd::See _see[25][16];
        uint16_t _bin[128][64];
    };

    // The decoder: `size` bytes (UINT64_MAX: to the end marker) out of the
    // coder's data, a symbol at a time; a symbol needs at most two bytes a
    // context it escapes through, so the decoder waits for Margin bytes of
    // input before each one (or for the end of the input)
    class Ppmd7Decoder {
    public:
        static constexpr size_t Margin = 2 * (ppmd::MaxOrder + 4) + 8;

        errc error = errc::corrupt;
        const char* error_text = nullptr;

        // The model's memory checked by the caller against its limits
        SGCL_API void reset(uint32_t order, uint32_t memory, uint64_t size) noexcept;

        SGCL_INLINE_HOT uint64_t taken() const noexcept {
            return _taken;
        }

        SGCL_INLINE_HOT const Ppmd7& model() const noexcept {
            return _model;
        }

        SGCL_INLINE_HOT size_t held_bytes() const noexcept {
            return _model.held_bytes();
        }

        // After the last symbol: the range coder at zero, as the encoder's
        // flush leaves it (7-Zip's check of a stream that ends where it should)
        SGCL_INLINE_HOT bool finished_ok() const noexcept {
            return _rc.code == 0;
        }

        // Into out[pos, limit), from [in, end): need_input leaves in where
        // it was when fewer than Margin bytes are there and more may come
        SGCL_API LzmaStatus decode(uint8_t* out, size_t& pos, size_t limit, const uint8_t*& in, const uint8_t* end, bool input_ended) noexcept;

    private:
        SGCL_API LzmaStatus _fail(errc code, const char* text) noexcept;

        Ppmd7 _model;
        Ppmd7RangeDecoder _rc;
        uint64_t _size = 0;
        uint64_t _done = 0;
        uint64_t _taken = 0;
        bool _started = false;
        bool _failed = false;
        bool _ended = false;
    };

    class Ppmd7Encoder {
    public:
        SGCL_INLINE_HOT explicit Ppmd7Encoder(uint32_t order, uint32_t memory) noexcept
        : _rc(_sink), _order(order) {
            _model.allocate(memory);
            _model.init(order);
        }

        SGCL_INLINE_HOT const Ppmd7& model() const noexcept {
            return _model;
        }

        SGCL_INLINE_HOT size_t held_bytes() const noexcept {
            return _model.held_bytes() + _sink.capacity();
        }

        // A new stream with the same model's memory
        SGCL_INLINE_HOT void restart() noexcept {
            _model.init(_order);
            _rc.reset();
        }

        // A new stream with a model of `memory` bytes (the block kept when
        // it is of that size)
        SGCL_INLINE_HOT void restart(uint32_t memory) noexcept {
            _model.allocate(memory);
            restart();
        }

        SGCL_API void encode(const uint8_t* p, size_t n, std::vector<uint8_t>& out) noexcept;

        // The coder's last bytes, the end marker first when asked (7z
        // knows the size and writes none)
        SGCL_INLINE_HOT void finish(std::vector<uint8_t>& out, bool marker = false) noexcept {
            _rc.sink(out);
            if (marker) {
                _model.encode(_rc, -1);
            }
            _rc.finish();
        }

    private:
        std::vector<uint8_t> _sink;   // plain: the range coder's sink before one is given, never filled (encode and finish give it its sink first)
        RangeEncoder _rc;
        uint32_t _order;
        Ppmd7 _model;
    };
}
