//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <type_traits>

// Sizes and counts that come from input, checked once at the entry of a
// call (DESIGN 540, the audit's groups (a) and (n)):
//
// - fits<T>(v): whether v converts to the integer T unchanged — a length
//   written into a field of fixed width (fits<uint16_t>(n) for an MQTT
//   string, fits<uint32_t>(n) for a 4-byte prefix), a double turned into
//   an int64_t (no undefined conversion of a value out of range or NaN);
// - checked_add, checked_sub, checked_mul: the sum, difference or product
//   when it fits the result's type, false when it does not (a product of
//   the sizes of an image, a count times the size of an entry);
// - IngressReserve: what may be set aside for a size the other side
//   declared before its bytes have arrived. A Content-Length, a frame's
//   length, an entry's size in an archive's directory is a number anyone
//   can write; reserving it whole lets a few bytes of input take gigabytes
//   (and a refused managed allocation ends the process). The rule: reserve
//   at most what has arrived times the most the format can expand it, plus
//   a slack, and let the buffer grow (doubling) as the bytes come.
namespace sgcl::inline v1::detail {
    // Whether v converts to T unchanged: an integer in T's range; a
    // floating value whose integer part is in T's range (not NaN, not an
    // infinity). A floating value with a fraction is truncated by the
    // conversion, as C++ converts it: fits<int>(2.5) is true, the
    // conversion gives 2. Below the minimum of a signed T, a value with a
    // fraction that would truncate to the minimum is refused all the same.
    template<class T, class V>
    SGCL_INLINE_HOT constexpr bool fits(V v) noexcept {
        static_assert(std::is_integral_v<T> && !std::is_same_v<T, bool>, "fits<T>: T is an integer type");
        static_assert(std::numeric_limits<T>::digits <= 64, "fits<T>: T of at most 64 bits");
        if constexpr (std::is_integral_v<V>) {
            if constexpr (std::is_signed_v<V> && std::is_signed_v<T>) {
                return v >= std::numeric_limits<T>::min() && v <= std::numeric_limits<T>::max();
            } else if constexpr (!std::is_signed_v<V> && !std::is_signed_v<T>) {
                return v <= std::numeric_limits<T>::max();   // no test against 0: -Wtype-limits
            } else if constexpr (std::is_signed_v<V>) {   // signed into unsigned
                return v >= 0 && static_cast<std::make_unsigned_t<V>>(v) <= std::numeric_limits<T>::max();
            } else {                                      // unsigned into signed
                return v <= static_cast<std::make_unsigned_t<T>>(std::numeric_limits<T>::max());
            }
        } else {
            static_assert(std::is_floating_point_v<V>, "fits<T>(v): v is an integer or a floating value");
            // 2^digits, exact in every floating type (a power of two)
            constexpr V limit = V(uint64_t(1) << (std::numeric_limits<T>::digits - 1)) * V(2);
            if constexpr (std::is_signed_v<T>) {
                return v >= -limit && v < limit;          // false for NaN
            } else {
                return v > V(-1) && v < limit;
            }
        }
    }

    template<class A, class B, class R>
    inline constexpr bool CheckedOperands = std::is_integral_v<A> && std::is_integral_v<B> && std::is_integral_v<R>
                                              && !std::is_same_v<A, bool> && !std::is_same_v<B, bool> && !std::is_same_v<R, bool>;

    // a + b, a - b and a * b into `out` when the result fits R; false (and
    // `out` unspecified) when it does not. The operands may be of other
    // types than the result: checked_mul(width, height, bytes) with two
    // uint32_t and a size_t is the product of the two in size_t.
    template<class A, class B, class R>
    SGCL_INLINE_HOT constexpr bool checked_add(A a, B b, R& out) noexcept {
        static_assert(CheckedOperands<A, B, R>, "checked_add: integers, not bool");
        return !__builtin_add_overflow(a, b, &out);
    }

    template<class A, class B, class R>
    SGCL_INLINE_HOT constexpr bool checked_sub(A a, B b, R& out) noexcept {
        static_assert(CheckedOperands<A, B, R>, "checked_sub: integers, not bool");
        return !__builtin_sub_overflow(a, b, &out);
    }

    template<class A, class B, class R>
    SGCL_INLINE_HOT constexpr bool checked_mul(A a, B b, R& out) noexcept {
        static_assert(CheckedOperands<A, B, R>, "checked_mul: integers, not bool");
        return !__builtin_mul_overflow(a, b, &out);
    }

    // The slack an IngressReserve allows past what has arrived: 64 KiB,
    // what a small body or frame takes, read in one piece as before
    inline constexpr uint64_t IngressSlack = 64 * 1024;

    // What to reserve for a size the input declared. The fields, in the
    // order they are given (designated initializers):
    //   declared  the size the other side announced (bytes or elements)
    //   arrived   how much of it is here already (in the buffer)
    //   ratio     the most the format expands what arrived: 1 for a copy,
    //             22 for Snappy, 255 for LZ4, 1032 for deflate
    //   slack     what may be set aside past that, in the same unit as
    //             `declared` (64 KiB for bytes; for elements, a count)
    //
    //   IngressReserve r{.declared = length, .arrived = buffered};
    //   out.resize(r.initial());                   // never more than length
    //   size_t have = take_buffered(out);          // the bytes already here
    //   while (have < length) {
    //       if (have == out.size()) {
    //           out.resize(r.next(have));          // doubles, up to length
    //       }
    //       have += read_some(out.data() + have, out.size() - have);   // what the peer sent
    //   }
    //
    // The buffer is at most arrived·ratio + slack at first, then at most
    // twice what has really arrived: a peer that announces a gigabyte and
    // sends ten bytes costs 64 KiB.
    //
    // A small body that is here whole still gets its exact size at once
    // (initial() is `declared` when declared <= arrived·ratio + slack).
    struct IngressReserve {
        uint64_t declared = 0;
        uint64_t arrived = 0;
        uint64_t ratio = 1;
        uint64_t slack = IngressSlack;

        // The size to set aside before reading: min(declared,
        // arrived·ratio + slack), never past SIZE_MAX
        SGCL_INLINE_HOT constexpr size_t initial() const noexcept {
            return _clamp(_add(_mul(arrived, ratio), slack));
        }

        // The size to grow a buffer holding `have` to before the next
        // read: twice `have`, at least `have + slack` (`have + 1` with no
        // slack), never past `declared`; `declared` itself (no growth)
        // once `have` reaches it
        SGCL_INLINE_HOT constexpr size_t next(uint64_t have) const noexcept {
            const uint64_t step = have > slack ? have : slack ? slack : 1;   // growth even with no slack
            return _clamp(_add(have, step));
        }

    private:
        static constexpr uint64_t _add(uint64_t a, uint64_t b) noexcept {
            uint64_t r;
            return __builtin_add_overflow(a, b, &r) ? UINT64_MAX : r;
        }

        static constexpr uint64_t _mul(uint64_t a, uint64_t b) noexcept {
            uint64_t r;
            return __builtin_mul_overflow(a, b, &r) ? UINT64_MAX : r;
        }

        constexpr size_t _clamp(uint64_t n) const noexcept {
            const uint64_t r = n < declared ? n : declared;
            return r < uint64_t(SIZE_MAX) ? size_t(r) : SIZE_MAX;
        }
    };
}
