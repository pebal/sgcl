//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/detail/bcj.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/compress/detail/bcj.h>
#include <sgcl/core/detail/bytes.h>

#if defined(__ARM_NEON)
#include <arm_neon.h>
#elif defined(__SSE2__)
#include <emmintrin.h>
#endif

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace sgcl::inline v1::compress::detail {
    // The first i in [from, last] with p[i] an x86 call or jump opcode (E8,
    // E9), or last + 1: sixteen bytes a step, the bytes ANDed with FE and
    // compared with E8 (NEON: narrowed by vshrn to four bits a byte; SSE2:
    // pmovmskb), then bytes. 2026-10-14, M2, the x86-64 code of vim (an
    // opcode every 46 bytes): 2.2 -> 3.8 GB/s for the search
    size_t bcj_x86_next(const uint8_t* p, size_t from, size_t last) noexcept {
        size_t i = from;
#if defined(__ARM_NEON)
        const uint8x16_t fe = vdupq_n_u8(0xFE);
        const uint8x16_t e8 = vdupq_n_u8(0xE8);
        while (i + 16 <= last + 1) {
            const uint8x16_t eq = vceqq_u8(vandq_u8(vld1q_u8(p + i), fe), e8);
            const uint64_t mask = vget_lane_u64(vreinterpret_u64_u8(vshrn_n_u16(vreinterpretq_u16_u8(eq), 4)), 0);
            if (mask) {
                return i + size_t(std::countr_zero(mask) >> 2);
            }
            i += 16;
        }
#elif defined(__SSE2__)
        const __m128i fe = _mm_set1_epi8(char(0xFE));
        const __m128i e8 = _mm_set1_epi8(char(0xE8));
        while (i + 16 <= last + 1) {
            const __m128i v = _mm_and_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p + i)), fe);
            const unsigned mask = unsigned(_mm_movemask_epi8(_mm_cmpeq_epi8(v, e8)));
            if (mask) {
                return i + size_t(std::countr_zero(mask));
            }
            i += 16;
        }
#endif
        while (i <= last && (p[i] & 0xFE) != 0xE8) {
            ++i;
        }
        return i;
    }

    uint32_t SimpleFilter::alignment(SimpleKind k) noexcept {
        switch (k) {
            case SimpleKind::powerpc:
            case SimpleKind::arm:
            case SimpleKind::sparc:
            case SimpleKind::arm64:
                return 4;
            case SimpleKind::armt:
            case SimpleKind::riscv:
                return 2;
            case SimpleKind::ia64:
                return 16;
            default:
                return 1;
        }
    }

    size_t SimpleFilter::_x86(uint8_t* p, size_t n) noexcept {
        static constexpr bool allowed[8] = {true, true, true, false, true, false, false, false};
        static constexpr uint32_t byte_of[8] = {0, 1, 2, 2, 3, 3, 3, 3};
        if (n < 5) {
            return 0;
        }
        auto near = [](uint8_t b) noexcept {
            return b == 0 || b == 0xFF;
        };
        uint32_t mask = _prev_mask;
        uint32_t prev = _prev_pos;
        if (_pos - prev > 5) {
            prev = _pos - 5;
        }
        const size_t last = n - 5;
        size_t i = 0;
        while (i <= last) {
            // the search for an opcode, which most bytes are not
            i = bcj_x86_next(p, i, last);
            if (i > last) {
                goto out;
            }
            {
                uint32_t here = _pos + uint32_t(i);
                uint32_t gap = here - prev;
                prev = here;
                if (gap > 5) {
                    mask = 0;
                } else {
                    for (uint32_t k = 0; k < gap; ++k) {
                        mask = (mask & 0x77) << 1;
                    }
                }
                uint8_t top = p[i + 4];
                if (near(top) && allowed[(mask >> 1) & 7] && (mask >> 1) < 0x10) {
                    uint32_t src = _le32(p + i + 1);
                    uint32_t dest;
                    for (;;) {
                        dest = _shift(src, here + 5);
                        if (mask == 0) {
                            break;
                        }
                        uint32_t k = byte_of[mask >> 1];
                        if (!near(uint8_t(dest >> (24 - k * 8)))) {
                            break;
                        }
                        src = dest ^ ((uint32_t(1) << (32 - k * 8)) - 1);
                    }
                    p[i + 4] = uint8_t(~(((dest >> 24) & 1) - 1));
                    p[i + 3] = uint8_t(dest >> 16);
                    p[i + 2] = uint8_t(dest >> 8);
                    p[i + 1] = uint8_t(dest);
                    i += 5;
                    mask = 0;
                } else {
                    ++i;
                    mask |= 1;
                    if (near(top)) {
                        mask |= 0x10;
                    }
                }
            }
        }
    out:
        _prev_mask = mask;
        _prev_pos = prev;
        return i;
    }

    size_t SimpleFilter::_powerpc(uint8_t* p, size_t n) noexcept {
        size_t i = 0;
        for (; i + 4 <= n; i += 4) {
            if ((p[i] >> 2) == 0x12 && (p[i + 3] & 3) == 1) {
                uint32_t src = (uint32_t(p[i] & 3) << 24) | (uint32_t(p[i + 1]) << 16) | (uint32_t(p[i + 2]) << 8) | (p[i + 3] & ~3u);
                uint32_t dest = _shift(src, _pos + uint32_t(i));
                p[i] = uint8_t(0x48 | ((dest >> 24) & 3));
                p[i + 1] = uint8_t(dest >> 16);
                p[i + 2] = uint8_t(dest >> 8);
                p[i + 3] = uint8_t((p[i + 3] & 3) | dest);
            }
        }
        return i;
    }

    size_t SimpleFilter::_ia64(uint8_t* p, size_t n) noexcept {
        static constexpr uint8_t slots[32] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                              4, 4, 6, 6, 0, 0, 7, 7, 4, 4, 0, 0, 4, 4, 0, 0};
        size_t i = 0;
        for (; i + 16 <= n; i += 16) {
            uint32_t which = slots[p[i] & 0x1F];
            for (uint32_t slot = 0, bit = 5; slot < 3; ++slot, bit += 41) {
                if (!((which >> slot) & 1)) {
                    continue;
                }
                size_t at = i + (bit >> 3);
                uint32_t shift = bit & 7;
                uint64_t word = 0;
                for (int j = 0; j < 6; ++j) {
                    word |= uint64_t(p[at + j]) << (8 * j);
                }
                uint64_t ins = word >> shift;
                if (((ins >> 37) & 0xF) != 0x5 || ((ins >> 9) & 0x7) != 0) {
                    continue;
                }
                uint32_t src = uint32_t((ins >> 13) & 0xFFFFF) | (uint32_t((ins >> 36) & 1) << 20);
                src <<= 4;
                uint32_t dest = _shift(src, _pos + uint32_t(i)) >> 4;
                ins &= ~(uint64_t(0x8FFFFF) << 13);
                ins |= uint64_t(dest & 0xFFFFF) << 13;
                ins |= uint64_t(dest & 0x100000) << (36 - 20);
                word = (word & ((uint64_t(1) << shift) - 1)) | (ins << shift);
                for (int j = 0; j < 6; ++j) {
                    p[at + j] = uint8_t(word >> (8 * j));
                }
            }
        }
        return i;
    }

    size_t SimpleFilter::_arm(uint8_t* p, size_t n) noexcept {
        size_t i = 0;
        for (; i + 4 <= n; i += 4) {
            if (p[i + 3] == 0xEB) {
                uint32_t src = (uint32_t(p[i + 2]) << 16 | uint32_t(p[i + 1]) << 8 | p[i]) << 2;
                uint32_t dest = _shift(src, _pos + uint32_t(i) + 8) >> 2;
                p[i + 2] = uint8_t(dest >> 16);
                p[i + 1] = uint8_t(dest >> 8);
                p[i] = uint8_t(dest);
            }
        }
        return i;
    }

    size_t SimpleFilter::_armt(uint8_t* p, size_t n) noexcept {
        size_t i = 0;
        for (; i + 4 <= n; i += 2) {
            if ((p[i + 1] & 0xF8) == 0xF0 && (p[i + 3] & 0xF8) == 0xF8) {
                uint32_t src = ((uint32_t(p[i + 1]) & 7) << 19 | uint32_t(p[i]) << 11 | (uint32_t(p[i + 3]) & 7) << 8 | p[i + 2]) << 1;
                uint32_t dest = _shift(src, _pos + uint32_t(i) + 4) >> 1;
                p[i + 1] = uint8_t(0xF0 | ((dest >> 19) & 7));
                p[i] = uint8_t(dest >> 11);
                p[i + 3] = uint8_t(0xF8 | ((dest >> 8) & 7));
                p[i + 2] = uint8_t(dest);
                i += 2;
            }
        }
        return i;
    }

    size_t SimpleFilter::_sparc(uint8_t* p, size_t n) noexcept {
        size_t i = 0;
        for (; i + 4 <= n; i += 4) {
            if ((p[i] == 0x40 && (p[i + 1] & 0xC0) == 0x00) || (p[i] == 0x7F && (p[i + 1] & 0xC0) == 0xC0)) {
                uint32_t src = _be32(p + i) << 2;
                uint32_t dest = _shift(src, _pos + uint32_t(i)) >> 2;
                dest = (((0 - ((dest >> 22) & 1)) << 22) & 0x3FFFFFFF) | (dest & 0x3FFFFF) | 0x40000000;
                _put_be32(p + i, dest);
            }
        }
        return i;
    }

    size_t SimpleFilter::_arm64(uint8_t* p, size_t n) noexcept {
        size_t i = 0;
        for (; i + 4 <= n; i += 4) {
            uint32_t ins = _le32(p + i);
            uint32_t pc = _pos + uint32_t(i);
            if ((ins >> 26) == 0x25) {
                uint32_t words = pc >> 2;
                if (!_encoder) {
                    words = 0 - words;
                }
                _put_le32(p + i, 0x94000000 | ((ins + words) & 0x03FFFFFF));
            } else if ((ins & 0x9F000000) == 0x90000000) {
                uint32_t src = ((ins >> 29) & 3) | ((ins >> 3) & 0x001FFFFC);
                if ((src + 0x00020000) & 0x001C0000) {
                    continue;
                }
                uint32_t pages = pc >> 12;
                if (!_encoder) {
                    pages = 0 - pages;
                }
                uint32_t dest = src + pages;
                ins &= 0x9000001F;
                ins |= (dest & 3) << 29;
                ins |= (dest & 0x0003FFFC) << 3;
                ins |= (0 - (dest & 0x00020000)) & 0x00E00000;
                _put_le32(p + i, ins);
            }
        }
        return i;
    }

    size_t SimpleFilter::_riscv_encode(uint8_t* p, size_t n) noexcept {
        if (n < 8) {
            return 0;
        }
        size_t last = n - 8;
        size_t i = 0;
        for (; i <= last; i += 2) {
            uint32_t ins = p[i];
            if (ins == 0xEF) {
                uint32_t b1 = p[i + 1];
                if (b1 & 0x0D) {
                    continue;
                }
                uint32_t b2 = p[i + 2];
                uint32_t b3 = p[i + 3];
                uint32_t addr = ((b1 & 0xF0) << 8) | ((b2 & 0x0F) << 16) | ((b2 & 0x10) << 7) | ((b2 & 0xE0) >> 4) | ((b3 & 0x7F) << 4) | ((b3 & 0x80) << 13);
                addr += _pos + uint32_t(i);
                p[i + 1] = uint8_t((b1 & 0x0F) | ((addr >> 13) & 0xF0));
                p[i + 2] = uint8_t(addr >> 9);
                p[i + 3] = uint8_t(addr >> 1);
                i += 2;
            } else if ((ins & 0x7F) == 0x17) {
                ins = _le32(p + i);
                if (ins & 0xE80) {
                    uint32_t ins2 = _le32(p + i + 4);
                    if (((ins << 8) ^ (ins2 - 3)) & 0xF8003) {
                        i += 4;
                        continue;
                    }
                    uint32_t addr = (ins & 0xFFFFF000) + (ins2 >> 20) - ((ins2 >> 19) & 0x1000);
                    addr += _pos + uint32_t(i);
                    _put_le32(p + i, 0x17 | (2 << 7) | (ins2 << 12));
                    _put_be32(p + i + 4, addr);
                } else {
                    uint32_t fake_rs1 = ins >> 27;
                    if (uint32_t((ins - 0x3117) << 18) >= (fake_rs1 & 0x1D)) {
                        i += 2;
                        continue;
                    }
                    uint32_t fake_addr = _le32(p + i + 4);
                    uint32_t fake_ins2 = (ins >> 12) | (fake_addr << 20);
                    _put_le32(p + i, 0x17 | (fake_rs1 << 7) | (fake_addr & 0xFFFFF000));
                    _put_le32(p + i + 4, fake_ins2);
                }
                i += 6;
            }
        }
        return i;
    }

    size_t SimpleFilter::_riscv_decode(uint8_t* p, size_t n) noexcept {
        if (n < 8) {
            return 0;
        }
        size_t last = n - 8;
        size_t i = 0;
        for (; i <= last; i += 2) {
            uint32_t ins = p[i];
            if (ins == 0xEF) {
                uint32_t b1 = p[i + 1];
                if (b1 & 0x0D) {
                    continue;
                }
                uint32_t addr = ((b1 & 0xF0) << 13) | (uint32_t(p[i + 2]) << 9) | (uint32_t(p[i + 3]) << 1);
                addr -= _pos + uint32_t(i);
                p[i + 1] = uint8_t((b1 & 0x0F) | ((addr >> 8) & 0xF0));
                p[i + 2] = uint8_t(((addr >> 16) & 0x0F) | ((addr >> 7) & 0x10) | ((addr << 4) & 0xE0));
                p[i + 3] = uint8_t(((addr >> 4) & 0x7F) | ((addr >> 13) & 0x80));
                i += 2;
            } else if ((ins & 0x7F) == 0x17) {
                ins = _le32(p + i);
                if (ins & 0xE80) {
                    // a pair the encoder swapped (an auipc of x0 or x2): put back
                    uint32_t ins2 = _le32(p + i + 4);
                    if (((ins << 8) ^ (ins2 - 3)) & 0xF8003) {
                        i += 4;
                        continue;
                    }
                    _put_le32(p + i, (ins2 << 12) | 0x117);
                    _put_le32(p + i + 4, (ins & 0xFFFFF000) | (ins2 >> 20));
                } else {
                    uint32_t rs1 = ins >> 27;
                    if (uint32_t((ins - 0x3117) << 18) >= (rs1 & 0x1D)) {
                        i += 2;
                        continue;
                    }
                    uint32_t addr = _be32(p + i + 4) - (_pos + uint32_t(i));
                    uint32_t ins2 = (ins >> 12) | (addr << 20);
                    _put_le32(p + i, 0x17 | (rs1 << 7) | ((addr + 0x800) & 0xFFFFF000));
                    _put_le32(p + i + 4, ins2);
                }
                i += 6;
            }
        }
        return i;
    }

    size_t SimpleFilter::_delta(uint8_t* p, size_t n) noexcept {
        uint8_t at = _delta_at;
        const uint8_t d = uint8_t(_distance);
        if (_encoder) {
            for (size_t i = 0; i < n; ++i) {
                uint8_t plain = p[i];
                p[i] = uint8_t(plain - _history[uint8_t(at - d)]);
                _history[at++] = plain;
            }
        } else {
            for (size_t i = 0; i < n; ++i) {
                uint8_t plain = uint8_t(p[i] + _history[uint8_t(at - d)]);
                p[i] = plain;
                _history[at++] = plain;
            }
        }
        _delta_at = at;
        return n;
    }
}

namespace sgcl::inline v1::compress::detail {
    size_t SimpleFilter::run(uint8_t* p, size_t n) noexcept {
        size_t done = 0;
        switch (_kind) {
            case SimpleKind::x86: done = _x86(p, n); break;
            case SimpleKind::powerpc: done = _powerpc(p, n); break;
            case SimpleKind::ia64: done = _ia64(p, n); break;
            case SimpleKind::arm: done = _arm(p, n); break;
            case SimpleKind::armt: done = _armt(p, n); break;
            case SimpleKind::sparc: done = _sparc(p, n); break;
            case SimpleKind::arm64: done = _arm64(p, n); break;
            case SimpleKind::riscv: done = _encoder ? _riscv_encode(p, n) : _riscv_decode(p, n); break;
            case SimpleKind::delta: done = _delta(p, n); break;
        }
        _pos += uint32_t(done);
        return done;
    }

    size_t FilterChain::room() noexcept {
        if (_buffer.size() < Capacity) {
            _buffer.resize(Capacity);
        }
        if (_begin == _last() && _begin > 0) {
            sgcl::detail::move_bytes(_buffer.data(), _buffer.data() + _begin, _end - _begin);
            for (size_t k = 0; k < _stages.size(); ++k) {
                _mark[k] -= _begin;
            }
            _end -= _begin;
            _begin = 0;
        }
        return Capacity - _end;
    }

    void FilterChain::run(bool flush) noexcept {
        size_t upto = _end;
        for (size_t k = 0; k < _stages.size(); ++k) {
            size_t from = _mark[k];
            _mark[k] = from + _stages[k].run(_buffer.data() + from, upto - from);
            if (flush) {
                _mark[k] = upto;
            }
            upto = _mark[k];
        }
    }

    void FilterChain::apply(uint8_t* p, size_t n) noexcept {
        for (auto& s : _stages) {
            s.run(p, n);
        }
    }
}

namespace sgcl::inline v1::compress::detail {
    void SimpleFilter::init(SimpleKind kind, bool encoder, uint32_t start, uint32_t distance) noexcept {
        _kind = kind;
        _encoder = encoder;
        _pos = start;
        _prev_mask = 0;
        _prev_pos = start - 5;
        _distance = distance;
        _delta_at = 0;
        std::memset(_history, 0, sizeof(_history));
    }
}
