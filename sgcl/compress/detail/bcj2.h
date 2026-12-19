//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/compress/detail/range_coder.h>
#include <sgcl/compress/error.h>
#include <sgcl/core/detail/os.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace sgcl::inline v1::compress::detail {
    // BCJ2, 7-Zip's x86 branch converter over four streams: the main one
    // (the code, every E8 call, E9 jump and 0F 8x conditional jump opcode
    // in it, the operands of the converted ones taken out), the absolute
    // targets of the converted calls and of the converted jumps (32 bits
    // big-endian each), and a range-coded stream of one bit per opcode —
    // converted or not — coded with a probability per byte before an E8,
    // one for E9 and one for the conditional jumps (the probabilities and
    // the coder of LZMA). An opcode that is the last byte of the data has
    // no bit; one with fewer than four bytes after it is never converted.
    struct Bcj2Streams {
        std::vector<uint8_t> main;
        std::vector<uint8_t> call;
        std::vector<uint8_t> jump;
        std::vector<uint8_t> rc;
    };

    namespace bcj2 {
        SGCL_LZMA_INLINE bool is_branch(uint8_t prev, uint8_t b) noexcept {
            return (b & 0xFE) == 0xE8 || (prev == 0x0F && (b & 0xF0) == 0x80);
        }

        SGCL_LZMA_INLINE size_t prob_index(uint8_t prev, uint8_t b) noexcept {
            return b == 0xE8 ? 2 + size_t(prev) : b == 0xE9 ? 1 : 0;
        }

        constexpr size_t Probs = 2 + 256;
    }

    // The data split into the four streams. A branch is converted when its
    // operand is a near relative target (its top byte 00 or FF), as
    // compilers make calls within a program.
    SGCL_API Bcj2Streams bcj2_encode(const uint8_t* p, size_t n) noexcept;

    // The data put back together, out_size bytes of it, a piece at a time.
    // The four streams are fed as they come: decode() stops where a stream
    // it needs has nothing left and need() names it; feed() gives that
    // stream's next bytes (the bytes not yet taken first: an operand's four
    // bytes are taken together). A stream fed as ended that runs dry is
    // errc::unexpected_end. The range coder normalises before a bit rather
    // than after it (the same bits either way), so that a wait for its
    // stream never falls inside one.
    class Bcj2Decoder {
    public:
        enum : int { Main = 0, Call = 1, Jump = 2, Rc = 3 };

        errc error = errc::corrupt;
        const char* error_text = nullptr;

        SGCL_API void init(uint64_t out_size) noexcept;

        // The four streams whole, in memory
        SGCL_INLINE_HOT void init(const uint8_t* main, size_t main_size, const uint8_t* call, size_t call_size, const uint8_t* jump, size_t jump_size,
                  const uint8_t* rc, size_t rc_size, uint64_t out_size) noexcept {
            init(out_size);
            feed(Main, main, main_size, true);
            feed(Call, call, call_size, true);
            feed(Jump, jump, jump_size, true);
            feed(Rc, rc, rc_size, true);
        }

        // The bytes of stream k at hand from now on
        SGCL_INLINE_HOT void feed(int k, const uint8_t* p, size_t n, bool ended) noexcept {
            _in[k] = {p, p + n, ended};
        }

        // Of the bytes fed to stream k, those not yet taken
        SGCL_INLINE_HOT size_t left(int k) const noexcept {
            return size_t(_in[k].end - _in[k].at);
        }

        // The stream the last decode() stopped for, or -1
        SGCL_INLINE_HOT int need() const noexcept {
            return _need;
        }

        SGCL_INLINE_HOT bool failed() const noexcept {
            return _failed;
        }

        SGCL_INLINE_HOT bool done() const noexcept {
            return !_failed && _out == _size && _held == 0 && _state == State::plain;
        }

        // After the end: the range coder at zero (its last normalisation
        // taken from what is left), as the encoder's flush leaves it
        SGCL_API bool finished_ok() noexcept;

        // Up to n bytes into out; the count made
        SGCL_API size_t decode(uint8_t* out, size_t n) noexcept;

    private:
        struct Input {
            const uint8_t* at = nullptr;
            const uint8_t* end = nullptr;
            bool ended = false;
        };

        enum class State : uint8_t {
            plain,     // copying the main stream
            bit,       // an opcode's bit to decode
            operand    // a converted operand to read
        };

        SGCL_API bool _normalize() noexcept;

        SGCL_API void _starve(int k) noexcept;

        SGCL_API void _fail(errc code, const char* text) noexcept;

        Input _in[4];
        uint16_t _probs[bcj2::Probs];
        uint32_t _range = 0xFFFFFFFF;
        uint32_t _code = 0;
        uint64_t _size = 0;
        uint64_t _out = 0;       // the bytes of the data made, those held included
        uint8_t _prev = 0;
        uint8_t _branch = 0;     // the opcode whose bit is next
        size_t _prob = 0;
        int _stream = Call;      // the stream of the operand to read
        uint8_t _hold[4];        // a converted operand not yet handed out
        uint32_t _held = 0;
        State _state = State::plain;
        int _need = -1;
        bool _started = false;
        bool _failed = false;
    };
}
