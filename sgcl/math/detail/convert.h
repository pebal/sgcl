//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/math/detail/limb.h>

#include <bit>
#include <cstddef>
#include <string>
#include <vector>

// Magnitudes to text and back, in the bases 2 to 36. A base that is a
// power of two is a matter of cutting bits, linear either way. Any other
// is done a limb's worth of digits at a time — the largest power of the
// base a limb holds, 10^19 for decimal — which is quadratic: n divisions
// of a shrinking number by one limb to write it, n multiplications of a
// growing one to read it. Past a threshold (thresholds.to_string and
// .parse, mul.h) both divide and conquer instead, over the powers
// P_i = (10^19)^(2^i): a number below P_(i+1) is written as its quotient
// and remainder by P_i, each in exactly half the digits, and digits are
// read as the value of the first part times P_i plus that of the last
// 19·2^i digits. That is the cost of a division or a multiplication at
// each of log n levels, O(M(n) log n), where the quadratic loop takes a
// million digits in seconds.
namespace sgcl::inline v1::math::detail {
    inline constexpr char Digits[] = "0123456789abcdefghijklmnopqrstuvwxyz";

    // The value of a digit of any base up to 36, either case; 36 for
    // anything that is not one
    SGCL_INLINE_HOT constexpr unsigned digit_value(char c) noexcept {
        if (c >= '0' && c <= '9') {
            return unsigned(c - '0');
        }
        if (c >= 'a' && c <= 'z') {
            return unsigned(c - 'a' + 10);
        }
        if (c >= 'A' && c <= 'Z') {
            return unsigned(c - 'A' + 10);
        }
        return 36;
    }

    // log2 of the base when it is a power of two, 0 otherwise
    SGCL_INLINE_HOT constexpr unsigned power_of_two_bits(unsigned base) noexcept {
        return std::has_single_bit(base) ? unsigned(std::countr_zero(base)) : 0;
    }

    // The largest power of the base that a limb holds, and how many
    // digits it is: 10^19 and 19 for decimal
    struct Chunk {
        Limb power;
        unsigned digits;
    };

    constexpr Chunk chunk_of(unsigned base) noexcept {
        Limb p = base;
        unsigned k = 1;
        while (p <= ~Limb(0) / base) {
            p *= base;
            ++k;
        }
        return {p, k};
    }

    // At most how many digits a magnitude of `bits` bits takes in the
    // base: every digit carries at least floor(log2(base)) bits
    SGCL_INLINE_HOT constexpr size_t max_digits(size_t bits, unsigned base) noexcept {
        unsigned per = unsigned(std::bit_width(base) - 1);
        return bits / per + 1;
    }

    // The powers P_0 = c.power, P_i = P_(i-1)^2 of a chunk, as many as
    // asked for; working numbers of the conversions, on the ordinary heap
    // like any other working memory
    using Powers = std::vector<std::vector<Limb>>;

    SGCL_API void grow_powers(Powers& powers, Chunk c, size_t count) noexcept;

    // The digits of x (a magnitude below base^width, x[0..xn) not
    // needed after) as exactly `width` characters ending at `end`, zeros
    // in front: a chunk of digits at a time from the bottom, each the
    // remainder of a division by c.power
    SGCL_API void write_small(char* end, size_t width, const Limb* x, size_t xn, Chunk c, const Divisor& dv, unsigned base) noexcept;

    // write_small of two numbers at once, for a divisor whose top bit is
    // set (10^19 is): the division of each number by it is a chain of
    // dependent steps, the remainder of one limb going into the next, so
    // the two chains taken in one loop run side by side where one alone
    // waits on itself — the leaves of write_digits, both halves of one
    // split, written in about the time of one
    SGCL_API void write_small_pair(char* end1, size_t width1, const Limb* x1, size_t xn1, char* end2, size_t width2, const Limb* x2,
                                 size_t xn2, Chunk c, const Divisor& dv, unsigned base) noexcept;

    // The digits of x < P_level as exactly c.digits·2^level characters
    // ending at `end`: its quotient and remainder by P_(level-1), each in
    // half of them
    SGCL_API void write_digits(char* end, const Limb* x, size_t xn, size_t level, const Powers& powers, Chunk c, const Divisor& dv, unsigned base) noexcept;

    // The digits of a normalized magnitude, most significant first, no
    // sign, appended to `out`; "0" for zero
    SGCL_API void append_digits(std::string& out, const Limb* a, size_t n, unsigned base) noexcept;

    // At most how many limbs `digits` digits of the base take: every
    // digit carries at most ceil(log2(base)) bits
    SGCL_INLINE_HOT constexpr size_t max_limbs(size_t digits, unsigned base) noexcept {
        unsigned per = unsigned(std::bit_width(base - 1));
        return digits / 64 * per + (digits % 64 * per + 63) / 64 + 1;
    }

    // The magnitude of `n` digits already checked to be digits of the
    // base, a chunk at a time: r = r·base^chunk + chunk. r has room for
    // max_limbs(n, base); the length, normalized, returned.
    SGCL_API size_t read_small(Limb* r, const char* p, size_t n, Chunk c, unsigned base) noexcept;

    // n <= 2·c.digits·2^level digits: the value of all but the last
    // c.digits·2^level of them times P_level, plus the value of those
    SGCL_API size_t read_part(Limb* r, const char* p, size_t n, size_t level, const Powers& powers, Chunk c, unsigned base) noexcept;

    // The magnitude of `n` digits already checked to be digits of the
    // base, written into r (room for max_limbs(n, base)); the length,
    // normalized, returned
    SGCL_API size_t read_digits(Limb* r, const char* p, size_t n, unsigned base) noexcept;
}
