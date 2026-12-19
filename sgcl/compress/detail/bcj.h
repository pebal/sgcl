//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace sgcl::inline v1::compress::detail {
    // The filters that go before LZMA2 in .xz and 7z: the branch
    // converters (BCJ) of eight processors and Delta. A branch converter
    // finds the calls and jumps of machine code and turns their relative
    // targets into absolute ones when encoding (and back when decoding):
    // calls to one function from many places then look alike and compress
    // better. Delta codes each byte as its difference from the byte
    // `distance` before it (sound, images of fixed-size samples). Each
    // works in place and keeps the length; a converter works on whole
    // instructions, so it converts a prefix of the bytes it is given and
    // leaves the last few (fewer than an instruction) for the next call —
    // at the end of the data they stay as they are. The instruction
    // layouts and conditions are the formats' own (xz's and 7-Zip's
    // filters, which the data must match bit for bit); the code is this
    // library's.
    enum class SimpleKind : uint8_t {
        x86,
        powerpc,
        ia64,
        arm,
        armt,
        sparc,
        arm64,
        riscv,
        delta
    };

    // The first i in [from, last] whose byte is E8 or E9 (x86 CALL, JMP), or last + 1
    SGCL_API size_t bcj_x86_next(const uint8_t* p, size_t from, size_t last) noexcept;

    class SimpleFilter {
    public:
        // start: the position of the first byte (the filter's start offset);
        // distance: Delta's, 1..256
        SGCL_API void init(SimpleKind kind, bool encoder, uint32_t start = 0, uint32_t distance = 1) noexcept;

        SGCL_INLINE_HOT SimpleKind kind() const noexcept {
            return _kind;
        }

        // The alignment a start offset must have, as the formats require
        SGCL_API static uint32_t alignment(SimpleKind k) noexcept;

        // Converts the prefix of p[0, n) it can; its length
        SGCL_API size_t run(uint8_t* p, size_t n) noexcept;

    private:
        SGCL_INLINE_HOT static uint32_t _le32(const uint8_t* p) noexcept {
            uint32_t v;
            std::memcpy(&v, p, 4);
            return v;
        }

        SGCL_INLINE_HOT static void _put_le32(uint8_t* p, uint32_t v) noexcept {
            std::memcpy(p, &v, 4);
        }

        SGCL_INLINE_HOT static uint32_t _be32(const uint8_t* p) noexcept {
            return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
        }

        SGCL_INLINE_HOT static void _put_be32(uint8_t* p, uint32_t v) noexcept {
            p[0] = uint8_t(v >> 24);
            p[1] = uint8_t(v >> 16);
            p[2] = uint8_t(v >> 8);
            p[3] = uint8_t(v);
        }

        // An address `rel` bytes on from pc, or back: encoding adds the
        // position, decoding takes it away
        SGCL_INLINE_HOT uint32_t _shift(uint32_t v, uint32_t pc) const noexcept {
            return _encoder ? v + pc : v - pc;
        }

        // x86: E8 (call) and E9 (jmp) with a 32-bit operand whose top byte
        // is 00 or FF (a near target). A mask of the E8/E9 bytes seen in
        // the last few positions keeps an opcode byte inside another
        // instruction's operand from being taken; the mask and the last
        // opcode's position go on from one call to the next.
        SGCL_API size_t _x86(uint8_t* p, size_t n) noexcept;

        // PowerPC: the big-endian "bl" (opcode 18 with AA = 0, LK = 1)
        SGCL_API size_t _powerpc(uint8_t* p, size_t n) noexcept;

        // IA-64: bundles of 16 bytes, a template of five bits naming which of
        // the three 41-bit slots hold branches (the table), each such slot's
        // IP-relative target of 21 bits in units of 16
        SGCL_API size_t _ia64(uint8_t* p, size_t n) noexcept;

        // ARM: "bl" (condition always, EB in the top byte), a target of 24
        // bits in words from the instruction + 8
        SGCL_API size_t _arm(uint8_t* p, size_t n) noexcept;

        // ARM Thumb: the two halves of "bl" (F000 and F800 prefixes), a
        // target of 22 bits in half-words from the instruction + 4
        SGCL_API size_t _armt(uint8_t* p, size_t n) noexcept;

        // SPARC: "call" whose 30-bit displacement is within ±8 MiB words
        // (the top bits all 0 or all 1), big-endian
        SGCL_API size_t _sparc(uint8_t* p, size_t n) noexcept;

        // ARM64: "bl" (26 bits of words) and "adrp" (21 bits of pages, only
        // targets within ±512 MiB)
        SGCL_API size_t _arm64(uint8_t* p, size_t n) noexcept;

        // RISC-V: "jal" with rd = ra or t0, and "auipc" followed by an
        // instruction taking its register as rs1 (the pair of a call or a
        // load of an address). The encoder turns the pair into an auipc of
        // rd = x2 carrying the second instruction's low bits, and the
        // absolute address big-endian; an auipc of x0 or x2 that would be
        // taken for such a pair is swapped into a form the decoder puts back.
        SGCL_API size_t _riscv_encode(uint8_t* p, size_t n) noexcept;

        SGCL_API size_t _riscv_decode(uint8_t* p, size_t n) noexcept;

        // Delta: each byte against the one `distance` before it, the last
        // 256 bytes of the plain data kept round a ring
        SGCL_API size_t _delta(uint8_t* p, size_t n) noexcept;

        SimpleKind _kind = SimpleKind::x86;
        bool _encoder = false;
        uint32_t _pos = 0;
        uint32_t _prev_mask = 0;
        uint32_t _prev_pos = 0;
        uint32_t _distance = 1;
        uint8_t _delta_at = 0;
        uint8_t _history[256];
    };

    // Filters one after another over one buffer: stage k has made final
    // the bytes up to mark[k], and works on the bytes the stage before it
    // made final; what the last stage made final is ready. flush() takes
    // the unconverted last bytes as they are (the end of the data).
    class FilterChain {
    public:
        static constexpr size_t Capacity = size_t(64) << 10;

        SGCL_INLINE_HOT void clear() noexcept {
            _stages.clear();
            _begin = _end = 0;
            std::fill(std::begin(_mark), std::end(_mark), 0);
        }

        SGCL_INLINE_HOT void add(const SimpleFilter& f) noexcept {
            _stages.push_back(f);
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return _stages.empty();
        }

        // The plain memory the chain holds besides its object: its stages
        // and the bytes held
        SGCL_INLINE_HOT size_t held_bytes() const noexcept {
            return _stages.capacity() * sizeof(SimpleFilter) + _buffer.capacity();
        }

        // Room for more bytes (the ready ones handed out first)
        SGCL_API size_t room() noexcept;

        SGCL_INLINE_HOT void push(const uint8_t* p, size_t n) noexcept {
            sgcl::detail::copy_bytes(_buffer.data() + _end, p, n);
            _end += n;
        }

        // Where the next bytes go, n of them written there: push without a copy
        SGCL_INLINE_HOT uint8_t* tail() noexcept {
            return _buffer.data() + _end;
        }

        SGCL_INLINE_HOT void pushed(size_t n) noexcept {
            _end += n;
        }

        SGCL_API void run(bool flush) noexcept;

        SGCL_INLINE_HOT const uint8_t* ready() const noexcept {
            return _buffer.data() + _begin;
        }

        SGCL_INLINE_HOT size_t ready_size() const noexcept {
            return _last() - _begin;
        }

        SGCL_INLINE_HOT void take(size_t n) noexcept {
            _begin += n;
        }

        // Nothing held
        SGCL_INLINE_HOT bool drained() const noexcept {
            return _begin == _end;
        }

        // The stages over the whole of the data at once, in place
        SGCL_API void apply(uint8_t* p, size_t n) noexcept;

    private:
        SGCL_INLINE_HOT size_t _last() const noexcept {
            return _stages.empty() ? _end : _mark[_stages.size() - 1];
        }

        std::vector<SimpleFilter> _stages;
        std::vector<uint8_t> _buffer;
        size_t _begin = 0;   // the ready bytes not yet taken start here
        size_t _end = 0;
        size_t _mark[4] = {0, 0, 0, 0};
    };
}
