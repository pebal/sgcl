//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// to_underlying, unreachable and byteswap (DESIGN 528): the standard's
// (C++23 <utility> and <bit>) when the standard library of the build has
// them by their feature-test macros, the library's own otherwise. The
// saturating arithmetic of C++26 <numeric> (saturating_add ...
// saturating_cast) the same way, by its final names (feature-test macro
// 202603); and the library's own checked arithmetic, checked_add ...
// checked_cast: the result, or nullopt when it does not fit (DESIGN 611).
// SGCL_NUMERIC_OWN takes the library's own saturating arithmetic (its tests).
#pragma once

#include <version>   // IWYU pragma: keep (needed by C++23)

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>

#include <cassert>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <utility>   // IWYU pragma: keep (needed by C++23)

#include <limits>

#if defined(__cpp_lib_byteswap) && !defined(SGCL_RANGES_OWN)
#include <bit>
#endif
#if defined(__cpp_lib_saturation_arithmetic) && __cpp_lib_saturation_arithmetic >= 202603L && !defined(SGCL_NUMERIC_OWN)
#define SGCL_NUMERIC_STD_SATURATING 1
#include <numeric>
#endif

namespace sgcl::inline v1 {
#if defined(__cpp_lib_to_underlying) && !defined(SGCL_RANGES_OWN)
    using std::to_underlying;
#else
    // The value of an enumeration in its underlying type
    template<class E>
    requires std::is_enum_v<E>
    SGCL_INLINE_HOT constexpr std::underlying_type_t<E> to_underlying(E e) noexcept {
        return static_cast<std::underlying_type_t<E>>(e);
    }
#endif

#if defined(__cpp_lib_unreachable) && !defined(SGCL_RANGES_OWN)
    using std::unreachable;
#else
    // A place the program never reaches: undefined when it does, which the
    // compiler uses; Debug stops there with a message (DESIGN 528)
    [[noreturn]] SGCL_ALWAYS_INLINE void unreachable() noexcept {
        assert(false && "sgcl::unreachable: reached");
#if defined(_MSC_VER) && !defined(__clang__)
        __assume(false);
#else
        __builtin_unreachable();
#endif
    }
#endif

#if defined(__cpp_lib_byteswap) && !defined(SGCL_RANGES_OWN)
    using std::byteswap;
#else
    // The bytes of an integer in the reverse order: one instruction (rev,
    // bswap) where the compiler has the builtin, the written-out shifts
    // elsewhere, which compilers turn into the same; a 128-bit integer as
    // its two halves
    template<std::integral T>
    SGCL_INLINE_HOT constexpr T byteswap(T value) noexcept {
        static_assert(std::has_unique_object_representations_v<T>, "sgcl::byteswap: T has padding bits");
        if constexpr (sizeof(T) == 1) {
            return value;
        } else {
            using U = std::make_unsigned_t<T>;
            U u = static_cast<U>(value);
#if defined(__clang__) || defined(__GNUC__)
            if constexpr (sizeof(T) == 2) {
                return static_cast<T>(__builtin_bswap16(u));
            } else if constexpr (sizeof(T) == 4) {
                return static_cast<T>(__builtin_bswap32(u));
            } else if constexpr (sizeof(T) == 8) {
                return static_cast<T>(__builtin_bswap64(u));
            } else if constexpr (sizeof(T) == 16) {
                auto low = __builtin_bswap64(static_cast<uint64_t>(u));
                auto high = __builtin_bswap64(static_cast<uint64_t>(u >> 64));
                return static_cast<T>((static_cast<U>(low) << 64) | high);
            } else
#endif
            {
                U r = 0;
                for (size_t i = 0; i < sizeof(T); ++i) {
                    r = static_cast<U>((r << 8) | (u & 0xff));
                    u = static_cast<U>(u >> 8);
                }
                return static_cast<T>(r);
            }
        }
    }
#endif
    namespace detail {
        // A signed or unsigned integer type as the standard's arithmetic
        // takes it ([basic.fundamental]): not bool, not a character type
        template<class T>
        concept SaturatingInteger = std::is_integral_v<T> && !std::is_same_v<T, bool> && !std::is_same_v<T, char>
                                    && !std::is_same_v<T, wchar_t> && !std::is_same_v<T, char8_t>
                                    && !std::is_same_v<T, char16_t> && !std::is_same_v<T, char32_t>;

        // Whether the integer x has a value R holds (std::in_range of
        // C++20, for every integer type including 128-bit ones)
        template<class R, class T>
        SGCL_INLINE_HOT constexpr bool integer_fits(T x) noexcept {
            if constexpr (std::is_signed_v<T> == std::is_signed_v<R>) {
                return x >= std::numeric_limits<R>::min() && x <= std::numeric_limits<R>::max();
            } else if constexpr (std::is_signed_v<T>) {   // signed into unsigned
                return x >= 0 && static_cast<std::make_unsigned_t<T>>(x) <= std::numeric_limits<R>::max();
            } else {                                      // unsigned into signed
                return x <= static_cast<std::make_unsigned_t<R>>(std::numeric_limits<R>::max());
            }
        }
    }

#if defined(SGCL_NUMERIC_STD_SATURATING)
    using std::saturating_add;
    using std::saturating_sub;
    using std::saturating_mul;
    using std::saturating_div;
    using std::saturating_cast;
#else
    // x + y, or the limit of T nearest to it when it does not fit
    // (C++26 [numeric.sat.func])
    template<detail::SaturatingInteger T>
    SGCL_INLINE_HOT constexpr T saturating_add(T x, T y) noexcept {
        T r;
        if (!__builtin_add_overflow(x, y, &r)) {
            return r;
        }
        if constexpr (std::is_signed_v<T>) {
            return x < 0 ? std::numeric_limits<T>::min() : std::numeric_limits<T>::max();
        } else {
            return std::numeric_limits<T>::max();
        }
    }

    // x - y, or the limit of T nearest to it
    template<detail::SaturatingInteger T>
    SGCL_INLINE_HOT constexpr T saturating_sub(T x, T y) noexcept {
        T r;
        if (!__builtin_sub_overflow(x, y, &r)) {
            return r;
        }
        if constexpr (std::is_signed_v<T>) {
            return x < 0 ? std::numeric_limits<T>::min() : std::numeric_limits<T>::max();
        } else {
            return std::numeric_limits<T>::min();
        }
    }

    // x * y, or the limit of T nearest to it
    template<detail::SaturatingInteger T>
    SGCL_INLINE_HOT constexpr T saturating_mul(T x, T y) noexcept {
        T r;
        if (!__builtin_mul_overflow(x, y, &r)) {
            return r;
        }
        if constexpr (std::is_signed_v<T>) {
            return (x < 0) != (y < 0) ? std::numeric_limits<T>::min() : std::numeric_limits<T>::max();
        } else {
            return std::numeric_limits<T>::max();
        }
    }

    // x / y; the minimum of a signed T divided by -1 gives its maximum.
    // y == 0 is a precondition (asserted in Debug), as the standard's
    template<detail::SaturatingInteger T>
    SGCL_INLINE_HOT constexpr T saturating_div(T x, T y) noexcept {
        assert(y != 0 && "sgcl::saturating_div: division by zero");
        if constexpr (std::is_signed_v<T>) {
            if (x == std::numeric_limits<T>::min() && y == T(-1)) {
                return std::numeric_limits<T>::max();
            }
        }
        return T(x / y);
    }

    // x in R, or the limit of R nearest to it
    template<detail::SaturatingInteger R, detail::SaturatingInteger T>
    SGCL_INLINE_HOT constexpr R saturating_cast(T x) noexcept {
        if (detail::integer_fits<R>(x)) {
            return static_cast<R>(x);
        }
        if constexpr (std::is_signed_v<T>) {
            return x < 0 ? std::numeric_limits<R>::min() : std::numeric_limits<R>::max();
        } else {
            return std::numeric_limits<R>::max();
        }
    }
#endif

    // x + y when it fits T, nullopt when it does not: the library's own
    // (Rust's checked_add, C23's ckd_add), one instruction and a branch
    template<class T>
    SGCL_INLINE_HOT constexpr optional<T> checked_add(T x, T y) noexcept {
        static_assert(detail::SaturatingInteger<T>, "sgcl::checked_add: T is a signed or unsigned integer type (not bool or a character)");
        T r;
        return __builtin_add_overflow(x, y, &r) ? optional<T>() : optional<T>(r);
    }

    // x - y when it fits T, nullopt when it does not
    template<class T>
    SGCL_INLINE_HOT constexpr optional<T> checked_sub(T x, T y) noexcept {
        static_assert(detail::SaturatingInteger<T>, "sgcl::checked_sub: T is a signed or unsigned integer type (not bool or a character)");
        T r;
        return __builtin_sub_overflow(x, y, &r) ? optional<T>() : optional<T>(r);
    }

    // x * y when it fits T, nullopt when it does not
    template<class T>
    SGCL_INLINE_HOT constexpr optional<T> checked_mul(T x, T y) noexcept {
        static_assert(detail::SaturatingInteger<T>, "sgcl::checked_mul: T is a signed or unsigned integer type (not bool or a character)");
        T r;
        return __builtin_mul_overflow(x, y, &r) ? optional<T>() : optional<T>(r);
    }

    // x / y (rounded toward zero, as C++ divides), nullopt for y == 0 and
    // for the minimum of a signed T divided by -1
    template<class T>
    SGCL_INLINE_HOT constexpr optional<T> checked_div(T x, T y) noexcept {
        static_assert(detail::SaturatingInteger<T>, "sgcl::checked_div: T is a signed or unsigned integer type (not bool or a character)");
        if (y == 0) {
            return nullopt;
        }
        if constexpr (std::is_signed_v<T>) {
            if (x == std::numeric_limits<T>::min() && y == T(-1)) {
                return nullopt;
            }
        }
        return T(x / y);
    }

    // x in the integer type R when R holds it, nullopt when not. An integer
    // x converts unchanged or not at all; a floating x is truncated toward
    // zero as C++ converts it (checked_cast<int>(2.5) is 2), and is nullopt
    // when its integer part is out of R's range, an infinity or NaN
    template<class R, class T>
    SGCL_INLINE_HOT constexpr optional<R> checked_cast(T x) noexcept {
        static_assert(detail::SaturatingInteger<R>, "sgcl::checked_cast<R>: R is a signed or unsigned integer type (not bool or a character)");
        static_assert(detail::SaturatingInteger<T> || std::is_floating_point_v<T>,
                      "sgcl::checked_cast<R>(x): x is a signed or unsigned integer or a floating-point value");
        if constexpr (std::is_floating_point_v<T>) {
            // 2^digits, exact in every floating type (a power of two; an
            // infinity past the type's range, which still compares right)
            constexpr T limit = [] {
                T l = 1;
                for (int i = 0; i < std::numeric_limits<R>::digits; ++i) {
                    l *= 2;
                }
                return l;
            }();
            // truncated toward zero: in R when -limit - 1 < x < limit (a
            // signed R; -limit itself where -limit - 1 rounds to it in T),
            // -1 < x < limit (an unsigned one); false for NaN
            const bool fits = std::is_signed_v<R> ? ((x >= -limit || x > -limit - T(1)) && x < limit) : (x > T(-1) && x < limit);
            return fits ? optional<R>(static_cast<R>(x)) : nullopt;
        } else {
            return detail::integer_fits<R>(x) ? optional<R>(static_cast<R>(x)) : nullopt;
        }
    }
}
