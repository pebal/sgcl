//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/bytes.h>   // copy_bytes
#include <sgcl/core/detail/os.h>      // SGCL_NOINLINE
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/io/error.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <system_error>

#if defined(__aarch64__) && defined(__ARM_NEON) && !defined(SGCL_IO_PORTABLE)
#include <arm_neon.h>
#define SGCL_IO_NAME_NEON 1
#endif

namespace sgcl::inline v1::io::detail {
    // A text given as a view (a path, a name, a variable of the
    // environment), with a NUL after it, for a call of the system that takes
    // a C string: copied into the object's own 256 bytes, or past them into
    // a std::string of the call, freed when the object dies (DESIGN 681:
    // data a call frees before returning). A NUL inside the text would end
    // it for the system: every io function taking a path refuses one at its
    // entry first (nul_inside, DESIGN 997); a name of the environment is
    // tested by env_name_valid, a user's or a group's by holds_nul_or<0>
    // (lookup_user, lookup_group, group_ids), a symbol's by nul_inside
    // (library::address), each at its function's entry (DESIGN 1512), so no
    // CText holds one
    class CText {
    public:
        explicit CText(std::string_view s) {
            if (s.size() < SmallSize) {
                sgcl::detail::copy_bytes(_small, s.data(), s.size());
                _small[s.size()] = 0;
                _text = _small;
            } else {
                _large.assign(s.data(), s.size());
                _text = _large.c_str();
            }
        }

        CText(const CText&) = delete;
        CText& operator=(const CText&) = delete;

        const char* c_str() const noexcept {
            return _text;
        }

    private:
        static constexpr size_t SmallSize = 256;

        const char* _text;
        std::string _large;
        char _small[SmallSize];
    };

    // Whether a text holds a NUL: the system would take the part before it
    // for the whole (io::remove("victim\0.tmp") removing "victim"). One
    // memchr at the entry of each io function taking a path, before any
    // call of the system or of the simulated disk (RULES 5 "Checks": once
    // a call); such a path is refused with errc::invalid_path, the error
    // io::fs answers a name with a NUL (DESIGN 997; Go answers EINVAL)
    SGCL_INLINE_HOT bool nul_inside(std::string_view s) noexcept {
        return !s.empty() && std::memchr(s.data(), 0, s.size()) != nullptr;
    }

    // The refusal of such a path, made on the failure path alone
    SGCL_NOINLINE inline unexpected<error> nul_refused(const char* op, std::string_view path) noexcept {
        return unexpected<error>(error(errc::invalid_path, op, string(path)));
    }

    // Whether a text holds a NUL byte or the byte Other, the portable form:
    // eight bytes a step, each word tested for a zero byte (of itself, and
    // of itself xor Other in every byte) by (v - 0x01..) & ~v & 0x80..,
    // which is nonzero exactly when a byte of v is zero; the last step
    // overlaps the one before, a text under eight bytes is padded with
    // 0x01, so nothing past its end is read. Branchless (RULES 6) and with
    // no call. holds_nul_or takes it under 16 bytes, and for every length
    // where no vector form is built (SGCL_IO_PORTABLE, x86 until its SSE2
    // form is measured on the x86 machine)
    template<unsigned char Other>
        requires(Other != 0x01)
    SGCL_INLINE_HOT bool holds_nul_or_words(std::string_view s) noexcept {
        constexpr uint64_t Ones = 0x0101010101010101u;
        constexpr uint64_t Highs = 0x8080808080808080u;
        constexpr uint64_t Pattern = Ones * Other;
        const char* p = s.data();
        const size_t n = s.size();
        uint64_t found = 0;
        uint64_t w = Ones;
        if (n < 8) {
            sgcl::detail::copy_bytes(&w, p, n);
            return (((w - Ones) & ~w) | (((w ^ Pattern) - Ones) & ~(w ^ Pattern))) & Highs;
        }
        size_t i = 0;
        for (; i + 8 <= n; i += 8) {
            std::memcpy(&w, p + i, 8);
            found |= ((w - Ones) & ~w) | (((w ^ Pattern) - Ones) & ~(w ^ Pattern));
        }
        if (i < n) {
            std::memcpy(&w, p + n - 8, 8);
            found |= ((w - Ones) & ~w) | (((w ^ Pattern) - Ones) & ~(w ^ Pattern));
        }
        return (found & Highs) != 0;
    }

    // Whether a text holds a NUL byte or the byte Other: the word form under
    // 16 bytes (a name of 15 bytes is two words, 2 ns); from 16 bytes NEON,
    // baseline on arm64, 16 bytes a step compared with 0 and Other, the
    // last step overlapping the one before, nothing past the end read. The
    // probe of DESIGN 1512 measured it at 64 bytes 3.1 ns against the
    // words' 6.1 and two memchr's 7.9, at 4096 bytes 129 ns against 324 and
    // 197; padding a short name into a register cost 5.8 ns at 15 bytes, so
    // the words keep the short case (the progress file's SIMD line)
    template<unsigned char Other>
        requires(Other != 0x01)
    SGCL_INLINE_HOT bool holds_nul_or(std::string_view s) noexcept {
#if defined(SGCL_IO_NAME_NEON)
        const size_t n = s.size();
        if (n >= 16) {
            const uint8_t* p = reinterpret_cast<const uint8_t*>(s.data());
            const uint8x16_t other = vdupq_n_u8(Other);
            uint8x16_t found = vdupq_n_u8(0);
            size_t i = 0;
            for (; i + 16 <= n; i += 16) {
                const uint8x16_t v = vld1q_u8(p + i);
                found = vorrq_u8(found, vorrq_u8(vceqzq_u8(v), vceqq_u8(v, other)));
            }
            if (i < n) {
                const uint8x16_t v = vld1q_u8(p + n - 16);
                found = vorrq_u8(found, vorrq_u8(vceqzq_u8(v), vceqq_u8(v, other)));
            }
            return vmaxvq_u8(found) != 0;
        }
#endif
        return holds_nul_or_words<Other>(s);
    }

    // Whether a text can name a variable of the environment: not empty, no
    // '=' (the system splits "A=B" there and acts on A: macOS's getenv of
    // "A=B" gives A's value) and no NUL (the system would end the name
    // there). One scan of the name at the entry of getenv, env, setenv and
    // unsetenv, before the system and before a simulated machine's map; a
    // name that fails names no variable (DESIGN 1512)
    SGCL_INLINE_HOT bool env_name_valid(std::string_view name) noexcept {
        return !name.empty() && !holds_nul_or<'='>(name);
    }

    // The refusal of setenv and unsetenv for a name that names no variable,
    // or a value with a NUL: invalid_argument, the code io::command::start
    // gives for its child's environment, the name in the error's path
    SGCL_NOINLINE inline unexpected<error> env_refused(const char* op, std::string_view name) noexcept {
        return unexpected<error>(error(std::make_error_code(std::errc::invalid_argument), op, string(name)));
    }
}
