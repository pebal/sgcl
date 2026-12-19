//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API, SGCL_TYPE_VISIBLE

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/math/detail/limb.h>
#include <sgcl/txt/format.h>
#include <sgcl/math/detail/convert.h>   // digit_value: the _big literal's digits
#include <sgcl/math/detail/nat.h>
#include <sgcl/math/detail/storage.h>
#include <sgcl/math/parse_error.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <iosfwd>     // operator<< (std::ostream), defined in the library
#include <string>
#include <type_traits>
#include <utility>

// A whole number of any size: what Go's math/big.Int is, with the
// manners of an int. Operators and all, `a * 2 + 1` as written; the
// methods are const and hand back a new value (a.to_string(16),
// a.div_rem(d)); the only changes to a variable are the compound
// assignments and the increments, which put a new value in it.
//
// Sixteen bytes. A value that fits in int64_t is kept in the second word
// and allocates nothing, always — so equality and the hash need no
// normalizing, and arithmetic on two such values is the processor's own
// with a check for overflow. Anything larger lives in a managed object
// of limbs (detail/storage.h): a copy of a big_integer is two words, the
// object is shared, can be read from any number of threads, kept as a key
// of a map or in a model of the UI — the same terms as a string's. The one
// exception is a value nothing else has seen: the result of an operation,
// never copied since, whose += and -=, and *= by a value within int64_t,
// write into its own object while it has room (sum += x, f *= k: Go's
// z.Add(z, x) without its API). A copy marks the object shared and from
// then on both allocate as every value does; a move hands it on and leaves
// zero behind, a small value moved from as well. And the same place to
// live: a big_integer holds a tracked_ptr, so it goes on a stack, in a
// managed object or a container of the library, and in a std::vector or a
// global only through box/root_ptr.
//
// An error of the program — a division by zero, a negative shift, a NaN
// made into a number, a base outside 2 to 36 — throws (domain_error,
// invalid_argument, length_error), as Go panics and where int
// would be undefined; an error of data — text that is not a number — is
// an expected. Nothing here is constant-time, and nothing will be: the
// length of a value, the fast paths and the corrections of the division
// all depend on it. Secrets belong to crypto's own types.
namespace sgcl::inline v1::math {
    class big_float;
    class big_integer;
    class decimal;
    class money;
    class rational;

    namespace detail {
        // The result of an operation while it is being written: a new
        // object of limbs no one else has seen, alive by the state of its
        // slot until it becomes the word of a big_integer (finish) or is
        // dropped for a result that turned out small
        class Result;

        struct BigIntAccess;
        struct BigIntTextAccess;   // src/math/number_access.h (the library's alone)

        template<char... C>
        struct Literal;
    }

    class big_integer {
        using Limb = detail::Limb;
        using Word = tracked_ptr<const void>;

    public:
        // Zero
        SGCL_INLINE_HOT big_integer() noexcept
        : _value(0) {
        }

        // From any whole number but bool, implicitly, so that a * 2,
        // a == 0 and 4 * a work as with an int. Nothing is allocated for a
        // value int64_t holds, which is every one but an unsigned above
        // INT64_MAX and the compiler's 128-bit types
        template<std::integral T>
        requires (!std::is_same_v<std::remove_cv_t<T>, bool>)
        big_integer(T value) noexcept
        : _value(0) {
            if constexpr (sizeof(T) < 8 || (sizeof(T) == 8 && std::is_signed_v<T>)) {
                _value = int64_t(value);
            } else if constexpr (sizeof(T) == 8) {
                *this = _of_unsigned(uint64_t(value), false);
            } else {
                static_assert(sizeof(T) == 16, "a whole number of 8, 16, 32, 64 or 128 bits");
                if constexpr (std::is_signed_v<T>) {
                    bool negative = value < 0;
                    unsigned __int128 m = negative ? ~(unsigned __int128)value + 1 : (unsigned __int128)value;
                    *this = _of_wide(m, negative);
                } else {
                    *this = _of_wide(value, false);
                }
            }
        }

        // The whole part of a double, cut towards zero as a cast to int
        // does; NaN and the infinities are domain_error
        SGCL_API explicit big_integer(double value);

        // Not from a bool, which would otherwise arrive as a double, nor
        // from a long double, which would arrive as one rounded: on x86-64
        // it holds 64 bits of mantissa, and 2^64 - 1 would come out as 2^64.
        // A float is exact as a double and is taken. The bool one is a
        // template, so that it takes a bool alone: a plain big_integer(bool)
        // would take a pointer as well, and big_integer("123") would reach
        // it before the constructor from text below (a const char* to bool
        // is a standard conversion, which beats the user-defined one to string)
        template<std::same_as<bool> B>
        big_integer(B) = delete;
        SGCL_API explicit big_integer(long double) = delete;

        // The number the text writes: an optional sign and the digits of
        // the base (2 to 36; letters in either case), nothing else — no
        // prefix, no space, no separator. A base outside 2 to 36 is
        // invalid_argument.
        SGCL_API static expected<big_integer, parse_error> parse(string_view text, int base = 10);

        // The number a literal in the program writes: parse's value, or
        // bad_expected_access<parse_error> with parse's message. Input is
        // parsed; a text the program itself wrote is constructed
        // (DESIGN 234)
        SGCL_INLINE_HOT explicit big_integer(string_view text, int base = 10)
        : big_integer(parse(text, base).value()) {
        }

        // A null pointer is no number (a string_view would take it in
        // C++20, DESIGN 962); a literal 0 is the integer's
        big_integer(std::nullptr_t, int base = 10) = delete;

        // The unsigned number of the bytes, most significant first, as Go's
        // SetBytes; no bytes is zero
        SGCL_API static big_integer from_bytes(span<const byte> big_endian) noexcept;

        // A copy shares the object and marks it shared; a move hands it on
        // and leaves zero behind, so that one value only ever holds an
        // object it may change (the class comment): zero for every value
        // moved from, one int64_t holds included, as a default-constructed
        // big_integer (RULES 4); a value moved into itself keeps its value
        SGCL_INLINE_HOT big_integer(const big_integer& other) noexcept
        : _limbs(other._limbs)
        , _value(other._value) {
            other._share();
        }

        SGCL_INLINE_HOT big_integer(big_integer&& other) noexcept
        : _limbs(std::move(other._limbs))
        , _value(other._value) {
            other._moved_from();
        }

        SGCL_INLINE_HOT big_integer& operator=(const big_integer& other) noexcept {
            if (this != &other) {
                _limbs = other._limbs;
                _value = other._value;
                other._share();
            }
            return *this;
        }

        SGCL_INLINE_HOT big_integer& operator=(big_integer&& other) noexcept {
            if (this != &other) {
                _limbs = std::move(other._limbs);
                _value = other._value;
                other._moved_from();
            }
            return *this;
        }

        // Arithmetic, as int's but for overflow, which does not happen: /
        // cuts towards zero and % takes the sign of the dividend, as in
        // C++; a division by zero is domain_error
        SGCL_INLINE_HOT friend big_integer operator+(const big_integer& a, const big_integer& b) noexcept {
            if (!a._limbs && !b._limbs) {
                int64_t r;
                if (!__builtin_add_overflow(a._value, b._value, &r)) {
                    return big_integer(r);
                }
                return _of_signed_wide(__int128(a._value) + b._value);
            }
            return _add(a, b, false);
        }

        SGCL_INLINE_HOT friend big_integer operator-(const big_integer& a, const big_integer& b) noexcept {
            if (!a._limbs && !b._limbs) {
                int64_t r;
                if (!__builtin_sub_overflow(a._value, b._value, &r)) {
                    return big_integer(r);
                }
                return _of_signed_wide(__int128(a._value) - b._value);
            }
            return _add(a, b, true);
        }

        SGCL_INLINE_HOT friend big_integer operator*(const big_integer& a, const big_integer& b) noexcept {
            if (!a._limbs && !b._limbs) {
                int64_t r;
                if (!__builtin_mul_overflow(a._value, b._value, &r)) {
                    return big_integer(r);
                }
                return _of_signed_wide(__int128(a._value) * b._value);
            }
            return _mul(a, b);
        }

        SGCL_INLINE_HOT friend big_integer operator/(const big_integer& a, const big_integer& b) {
            big_integer q;
            _divide(a, b, &q, nullptr);
            return q;
        }

        SGCL_INLINE_HOT friend big_integer operator%(const big_integer& a, const big_integer& b) {
            big_integer r;
            _divide(a, b, nullptr, &r);
            return r;
        }

        SGCL_INLINE_HOT big_integer operator-() const noexcept {
            if (!_limbs) {
                if (_value == INT64_MIN) {
                    return _of_unsigned(uint64_t(1) << 63, false);
                }
                return big_integer(-_value);
            }
            if (_value == 1 && _limb(0) == uint64_t(1) << 63) {
                return big_integer(INT64_MIN);
            }
            _share();
            return big_integer(_limbs, -_value);
        }

        SGCL_INLINE_HOT big_integer& operator+=(const big_integer& b) noexcept {
            if (!_add_in_place(b, false)) {
                *this = *this + b;
            }
            return *this;
        }

        SGCL_INLINE_HOT big_integer& operator-=(const big_integer& b) noexcept {
            if (!_add_in_place(b, true)) {
                *this = *this - b;
            }
            return *this;
        }

        SGCL_INLINE_HOT big_integer& operator*=(const big_integer& b) noexcept {
            if (!_mul_in_place(b)) {
                *this = *this * b;
            }
            return *this;
        }

        SGCL_INLINE_HOT big_integer& operator/=(const big_integer& b) {
            return *this = *this / b;
        }

        SGCL_INLINE_HOT big_integer& operator%=(const big_integer& b) {
            return *this = *this % b;
        }

        SGCL_INLINE_HOT big_integer& operator++() noexcept {
            return *this = *this + 1;
        }

        SGCL_INLINE_HOT big_integer& operator--() noexcept {
            return *this = *this - 1;
        }

        SGCL_INLINE_HOT big_integer operator++(int) noexcept {
            big_integer old = *this;
            ++*this;
            return old;
        }

        SGCL_INLINE_HOT big_integer operator--(int) noexcept {
            big_integer old = *this;
            --*this;
            return old;
        }

        // The bits as two's complement stretching without end to the left,
        // as in Go and Python: -1 is all ones, ~a is -a - 1, and & | ^ of
        // negative numbers answer what they would on an int wide enough
        SGCL_INLINE_HOT friend big_integer operator&(const big_integer& a, const big_integer& b) noexcept {
            if (!a._limbs && !b._limbs) {
                return big_integer(a._value & b._value);
            }
            return _bitwise(a, b, std::bit_and<Limb>());
        }

        SGCL_INLINE_HOT friend big_integer operator|(const big_integer& a, const big_integer& b) noexcept {
            if (!a._limbs && !b._limbs) {
                return big_integer(a._value | b._value);
            }
            return _bitwise(a, b, std::bit_or<Limb>());
        }

        SGCL_INLINE_HOT friend big_integer operator^(const big_integer& a, const big_integer& b) noexcept {
            if (!a._limbs && !b._limbs) {
                return big_integer(a._value ^ b._value);
            }
            return _bitwise(a, b, std::bit_xor<Limb>());
        }

        SGCL_INLINE_HOT big_integer operator~() const noexcept {
            if (!_limbs) {
                return big_integer(~_value);
            }
            return -*this - 1;
        }

        // a · 2^bits; a result past 2^46 limbs is length_error. The
        // count is a whole number of any type up to 64 bits — a size_t
        // from bit_length() as well as an int — taken as its own value: a
        // negative count of a signed type is domain_error, and a
        // count of an unsigned type is never negative, however large
        template<std::integral T>
        requires (!std::is_same_v<std::remove_cv_t<T>, bool>) && (sizeof(T) <= 8)
        SGCL_INLINE_HOT friend big_integer operator<<(const big_integer& a, T bits) {
            return _shift_left(a, _count(bits));
        }

        // a / 2^bits rounded down (towards minus infinity, as an arithmetic
        // shift of an int does): -1 >> 100 is -1; the count as for <<
        template<std::integral T>
        requires (!std::is_same_v<std::remove_cv_t<T>, bool>) && (sizeof(T) <= 8)
        SGCL_INLINE_HOT friend big_integer operator>>(const big_integer& a, T bits) noexcept(std::is_unsigned_v<T>) {
            return _shift_right(a, _count(bits));
        }

        SGCL_INLINE_HOT big_integer& operator&=(const big_integer& b) noexcept {
            return *this = *this & b;
        }

        SGCL_INLINE_HOT big_integer& operator|=(const big_integer& b) noexcept {
            return *this = *this | b;
        }

        SGCL_INLINE_HOT big_integer& operator^=(const big_integer& b) noexcept {
            return *this = *this ^ b;
        }

        template<std::integral T>
        requires (!std::is_same_v<std::remove_cv_t<T>, bool>) && (sizeof(T) <= 8)
        SGCL_INLINE_HOT big_integer& operator<<=(T bits) {
            return *this = *this << bits;
        }

        template<std::integral T>
        requires (!std::is_same_v<std::remove_cv_t<T>, bool>) && (sizeof(T) <= 8)
        SGCL_INLINE_HOT big_integer& operator>>=(T bits) noexcept(std::is_unsigned_v<T>) {
            return *this = *this >> bits;
        }

        // The order of the numbers. With a whole number of the language on
        // either side no big_integer is made for it, so a < 10 and a == 0 cost
        // a comparison of words
        SGCL_INLINE_HOT friend bool operator==(const big_integer& a, const big_integer& b) noexcept {
            if (!a._limbs || !b._limbs) {
                return !a._limbs && !b._limbs && a._value == b._value;
            }
            if (a._value != b._value) {
                return false;
            }
            size_t n = a._size();
            return a._limbs.get() == b._limbs.get() || !std::memcmp(a._data(), b._data(), n * sizeof(Limb));
        }

        SGCL_API friend std::strong_ordering operator<=>(const big_integer& a, const big_integer& b) noexcept;

        template<std::integral T>
        requires (!std::is_same_v<std::remove_cv_t<T>, bool>)
        SGCL_INLINE_HOT friend bool operator==(const big_integer& a, T b) noexcept {
            if constexpr (sizeof(T) <= 8) {
                __int128 v;
                return a._as_wide(v) && v == __int128(b);
            } else {
                return a == big_integer(b);
            }
        }

        template<std::integral T>
        requires (!std::is_same_v<std::remove_cv_t<T>, bool>)
        SGCL_INLINE_HOT friend std::strong_ordering operator<=>(const big_integer& a, T b) noexcept {
            if constexpr (sizeof(T) <= 8) {
                __int128 v;
                if (a._as_wide(v)) {
                    return v <=> __int128(b);
                }
                return a.sign() <=> 0;   // two limbs or more: beyond any 64-bit value
            } else {
                return a <=> big_integer(b);
            }
        }

        // -1, 0 or 1
        SGCL_INLINE_HOT int sign() const noexcept {
            if (!_limbs) {
                return (_value > 0) - (_value < 0);
            }
            return _value > 0 ? 1 : -1;
        }

        SGCL_INLINE_HOT big_integer abs() const noexcept {
            return sign() < 0 ? -*this : *this;
        }

        // The quotient and the remainder of one division: {a / d, a % d}
        SGCL_INLINE_HOT pair<big_integer, big_integer> div_rem(const big_integer& d) const {
            big_integer q;
            big_integer r;
            _divide(*this, d, &q, &r);
            return {q, r};
        }

        // The remainder in [0, |m|), whatever the signs — the one modular
        // arithmetic wants (Go's Mod, Java's mod); m == 0 is
        // domain_error
        SGCL_INLINE_HOT big_integer mod(const big_integer& m) const {
            big_integer r = *this % m;
            if (r.sign() < 0) {
                r += m.abs();
            }
            return r;
        }

        // The number theory. Each is a const method with a new value for
        // its answer; an argument outside what the question means is
        // domain_error, as a division by zero is.

        // a^exponent by squaring, a power of two by a shift; 0^0 is 1, as
        // in Go and Python. A negative exponent is domain_error (the
        // answer would not be whole), and a result past 2^52 bits
        // length_error before anything is computed.
        SGCL_API big_integer pow(int64_t exponent) const;

        // The whole part of the square root: the largest s with s·s <= a,
        // by Newton's method from the square root of the top half, so that
        // one division at full length does the work. A negative a is
        // domain_error.
        big_integer sqrt() const;

        // The greatest common divisor, never negative: gcd(0, 0) is 0 and
        // gcd(a, 0) is |a|. Lehmer's method: the steps of Euclid's algorithm
        // that the top bits decide, done on single words and applied to the
        // whole numbers at once.
        SGCL_API big_integer gcd(const big_integer& other) const noexcept;

        // The least common multiple, never negative; 0 when either is 0
        big_integer lcm(const big_integer& other) const noexcept;

        // a^exponent modulo m, in [0, m): Montgomery's multiplication with
        // sliding windows for an odd m, a multiplication and a division
        // per step for an even one; a negative a is taken modulo m first. A
        // negative exponent or an m of zero or below is domain_error.
        SGCL_API big_integer mod_pow(const big_integer& exponent, const big_integer& m) const;

        // The x in [0, |m|) with a·x ≡ 1 modulo m, or nothing when a and m
        // have a common factor; m == 0 is domain_error, and modulo 1 the
        // answer is 0
        SGCL_API optional<big_integer> mod_inverse(const big_integer& m) const;

        // Whether a is prime, as far as Baillie–PSW and `rounds` rounds of
        // Miller–Rabin more can tell: trial division by the primes below
        // 212, the strong test to base 2, the strong Lucas test with
        // Selfridge's parameters, then rounds bases drawn from a generator
        // seeded by a itself — so the answer is the same every time. Below
        // 2^64 it is exact (no composite that small passes Baillie–PSW);
        // above, no composite is known to pass it. A negative number, 0 and
        // 1 are not prime; rounds below zero is domain_error.
        SGCL_API bool is_probable_prime(int rounds = 20) const;

        // n!, by a tree of products over the odd parts of 2 … n and one
        // shift for the twos; a negative n is domain_error
        static big_integer factorial(int64_t n);

        // The number of ways to choose k of n: 0 when k > n, as in Python;
        // a negative n or k is domain_error
        SGCL_API static big_integer binomial(int64_t n, int64_t k);

        // The bits of the magnitude, as Go's BitLen: 0 for zero, 8 for 255
        // and for -255
        SGCL_INLINE_HOT size_t bit_length() const noexcept {
            size_t n;
            Limb room;
            const Limb* p = _magnitude(room, n);
            return n ? n * 64 - size_t(std::countl_zero(p[n - 1])) : 0;
        }

        // How many zero bits are below the lowest one (of the magnitude,
        // which for this question is the two's complement too); 0 for zero
        SGCL_INLINE_HOT size_t trailing_zeros() const noexcept {
            size_t n;
            Limb room;
            const Limb* p = _magnitude(room, n);
            return n ? detail::trailing_zeros(p, n) : 0;
        }

        // Bit `index` of the two's complement: of a negative number every
        // bit past its length is one
        SGCL_API bool bit(size_t index) const noexcept;

        // The digits in the base (2 to 36, small letters), with a minus in
        // front of a negative number; a base outside that is
        // invalid_argument
        SGCL_INLINE_HOT string to_string(int base = 10) const {
            _check_base(base);
            std::string out;
            _append(out, base);
            if (out.size() > string::max_size()) {
                // A string holds 4 G characters; a number of more digits than
                // that (512 MB of limbs, in binary) would be cut short
                throw length_error("sgcl::math::big_integer::to_string: more digits than a string holds");
            }
            return string(out);
        }

        // The magnitude as bytes, most significant first, as short as it
        // goes (no bytes for zero); the sign is not written — two's
        // complement for ASN.1 is the business of encoding
        SGCL_INLINE_HOT vector<byte> to_bytes() const noexcept {
            return to_bytes((bit_length() + 7) / 8);
        }

        // The same padded with zeros on the left to `length` bytes; a
        // magnitude that takes more is length_error (Go's FillBytes
        // panics there)
        SGCL_API vector<byte> to_bytes(size_t length) const;

        // The value, when it fits
        SGCL_INLINE_HOT optional<int64_t> to_int64() const noexcept {
            if (!_limbs) {
                return _value;
            }
            return nullopt;
        }

        SGCL_INLINE_HOT optional<uint64_t> to_uint64() const noexcept {
            if (!_limbs) {
                if (_value < 0) {
                    return nullopt;
                }
                return uint64_t(_value);
            }
            if (_value == 1) {
                return _limb(0);
            }
            return nullopt;
        }

        // The nearest double, a tie to the even one, as a conversion of an
        // int64_t is; a magnitude past the largest finite double is an
        // infinity of the sign
        SGCL_API double to_double() const noexcept;

    private:
        // parse's body over the characters where they lie (DESIGN 952)
        SGCL_API static expected<big_integer, parse_error> _parse(string_view text, int base);

        // What a move leaves in the value moved from, the object's word
        // already copied out: no object (one value only ever holds an object
        // it may change) and zero, a small value's word included (the one
        // place of it)
        SGCL_INLINE_HOT void _moved_from() noexcept {
            if (_limbs) {
                _limbs = nullptr;
            }
            _value = 0;
        }

        // A small value, in the second word; the object stays null
        SGCL_INLINE_HOT explicit big_integer(int64_t v, std::true_type) noexcept
        : _value(v) {
        }

        SGCL_INLINE_HOT big_integer(Word limbs, int64_t signed_size) noexcept
        : _limbs(std::move(limbs))
        , _value(signed_size) {
        }

        // The limbs of a large value, past the object's word of flags, and
        // how many there are
        SGCL_INLINE_HOT const Limb* _data() const noexcept {
            return static_cast<const Limb*>(_limbs.get()) + 1;
        }

        // The object's word of flags (detail::LimbShared), written by
        // copies of a value that is itself only read, hence atomic
        SGCL_INLINE_HOT std::atomic_ref<Limb> _flags() const noexcept {
            return std::atomic_ref<Limb>(*const_cast<Limb*>(static_cast<const Limb*>(_limbs.get())));
        }

        SGCL_INLINE_HOT void _share() const noexcept {
            if (_limbs && !(_flags().load(std::memory_order_relaxed) & detail::LimbShared)) {
                _flags().fetch_or(detail::LimbShared, std::memory_order_relaxed);
            }
        }

        // The limbs to write in place: a large value no other has seen
        SGCL_INLINE_HOT Limb* _own_data() noexcept {
            if (!_limbs || (_flags().load(std::memory_order_relaxed) & detail::LimbShared)) {
                return nullptr;
            }
            return const_cast<Limb*>(_data());
        }

        // How many limbs the object has room for: its class's for the
        // present length, never more than it was made with (a class holds
        // every length up to itself, and a value only grows in place
        // within its room)
        SGCL_INLINE_HOT size_t _capacity() const noexcept {
            return detail::LimbMaker::capacity(_size() + 1) - 1;
        }

        // The magnitude in place of n limbs with the sign: small when it
        // fits, as Result::finish makes it
        SGCL_API void _settle(size_t n, bool negative) noexcept;

        SGCL_API bool _add_in_place(const big_integer& b, bool negate_b) noexcept;
        SGCL_API bool _mul_in_place(const big_integer& b) noexcept;

        SGCL_INLINE_HOT size_t _size() const noexcept {
            return size_t(_value < 0 ? -_value : _value);
        }

        SGCL_INLINE_HOT Limb _limb(size_t i) const noexcept {
            return _data()[i];
        }

        // The magnitude as limbs: its own for a large value, `room` holding
        // the one limb of a small one (none for zero)
        SGCL_INLINE_HOT const Limb* _magnitude(Limb& room, size_t& n) const noexcept {
            if (_limbs) {
                n = _size();
                return _data();
            }
            room = _value < 0 ? ~uint64_t(_value) + 1 : uint64_t(_value);
            n = room != 0;
            return &room;
        }

        // The value as a 128-bit one when it is within 64 bits of
        // magnitude: every small value and a large one of a single limb
        bool _as_wide(__int128& v) const noexcept {
            if (!_limbs) {
                v = _value;
                return true;
            }
            if (_value == 1) {
                v = __int128(_limb(0));
                return true;
            }
            if (_value == -1) {
                v = -__int128(_limb(0));
                return true;
            }
            return false;
        }

        SGCL_INLINE_HOT static void _check_base(int base) {
            if (base < 2 || base > 36) {
                throw invalid_argument("sgcl::math::big_integer: a base outside 2 to 36");
            }
        }

        static big_integer _of_unsigned(uint64_t m, bool negative) noexcept;
        static big_integer _of_wide(unsigned __int128 m, bool negative) noexcept;

        SGCL_INLINE_HOT static big_integer _of_signed_wide(__int128 v) noexcept {
            bool negative = v < 0;
            return _of_wide(negative ? ~(unsigned __int128)v + 1 : (unsigned __int128)v, negative);
        }

        SGCL_API static big_integer _add(const big_integer& a, const big_integer& b, bool negate_b) noexcept;
        SGCL_API static big_integer _mul(const big_integer& a, const big_integer& b) noexcept;
        SGCL_API static void _divide(const big_integer& a, const big_integer& b, big_integer* q, big_integer* r);
        template<class Op>
        static big_integer _bitwise(const big_integer& a, const big_integer& b, Op op) noexcept;
        SGCL_API static big_integer _shift_left(const big_integer& a, uint64_t bits);
        SGCL_API static big_integer _shift_right(const big_integer& a, uint64_t bits) noexcept;
        SGCL_API static big_integer _isqrt(const big_integer& n) noexcept;
        SGCL_API static big_integer _range_product(int64_t first, int64_t last, bool odd_parts) noexcept;

        // A count of bits as an unsigned value; a negative one is an error
        // of the program
        template<class T>
        SGCL_INLINE_HOT static uint64_t _count(T bits) noexcept(std::is_unsigned_v<T>) {
            if constexpr (std::is_signed_v<T>) {
                if (bits < 0) {
                    throw domain_error("sgcl::math::big_integer: a shift by a negative count");
                }
            }
            return uint64_t(bits);
        }
        SGCL_API void _append(std::string& out, int base) const noexcept;

        size_t _hash() const noexcept {
            auto mix = [](uint64_t x) noexcept {
                x ^= x >> 32;
                x *= 0xd6e8feb86659fd93ull;
                x ^= x >> 32;
                return x;
            };
            if (!_limbs) {
                return size_t(mix(uint64_t(_value)));
            }
            uint64_t h = uint64_t(_value) * 0x9e3779b97f4a7c15ull;
            const Limb* p = _data();
            for (size_t i = 0, n = _size(); i < n; ++i) {
                h = mix(h ^ p[i]) + 0x9e3779b97f4a7c15ull;
            }
            return size_t(h);
        }

        Word _limbs;       // null: the value is small, and in _value
        int64_t _value;    // the value, or the number of limbs, negative for a negative value

        friend class detail::Result;
        friend struct detail::BigIntAccess;
        friend struct detail::BigIntTextAccess;
        friend struct std::hash<big_integer>;
        template<char...> friend struct detail::Literal;
    };

    static_assert(sizeof(big_integer) == 16);

    namespace detail {
        class Result {
        public:
            // An object for n limbs and its word of flags, not shared
            SGCL_INLINE_HOT explicit Result(size_t n) noexcept
            : _slot(LimbMaker::make(n + 1))
            , _p(static_cast<Limb*>(_slot.get()) + 1) {
                _p[-1] = 0;
            }

            SGCL_INLINE_HOT Limb* data() noexcept {
                return _p;
            }

            // The value of the first n limbs with the sign: small when it
            // fits (the object dropped for the collector), the object's
            // word otherwise
            SGCL_INLINE_HOT big_integer finish(size_t n, bool negative) noexcept {
                n = normalized(_p, n);
                if (n <= 1) {
                    Limb m = n ? _p[0] : 0;
                    if (m <= Limb(INT64_MAX)) {
                        return big_integer(negative ? -int64_t(m) : int64_t(m), std::true_type{});
                    }
                    if (negative && m == Limb(1) << 63) {
                        return big_integer(INT64_MIN, std::true_type{});
                    }
                }
                return big_integer(std::move(_slot), negative ? -int64_t(n) : int64_t(n));
            }

        private:
            LimbMaker::Slot _slot;
            Limb* _p;
        };

        // The magnitude of a big_integer as raw limbs, for the library's own
        // code outside the class (random's bounded draw of a big_integer, the
        // number theory of the stages to come)
        struct BigIntAccess {
            SGCL_INLINE_HOT static const Limb* magnitude(const big_integer& a, Limb& room, size_t& n) noexcept {
                return a._magnitude(room, n);
            }

            // The digits of the magnitude in the base (2 to 36), without
            // a sign, appended to out: what the formatting of the value
            // writes, taken straight from the limbs. Through abs() and
            // to_string() it was a managed string made and dropped for
            // every value formatted, and a negated copy of a negative one.
            SGCL_API static void append_magnitude(std::string& out, const big_integer& a, int base) noexcept;
        };

        // The number of limbs past which a value is refused as too long
        // rather than attempted: 2^46 limbs is half a petabyte, so no
        // allocation of that size would succeed anyway, and every count
        // of bits below it fits in 64 bits with room to spare
        constexpr size_t MaxLimbs = size_t(1) << 46;
    }

    SGCL_INLINE_HOT big_integer big_integer::_of_unsigned(uint64_t m, bool negative) noexcept {
        if (m <= uint64_t(INT64_MAX)) {
            return big_integer(negative ? -int64_t(m) : int64_t(m), std::true_type{});
        }
        if (negative && m == uint64_t(1) << 63) {
            return big_integer(INT64_MIN, std::true_type{});
        }
        detail::Result r(1);
        r.data()[0] = m;
        return r.finish(1, negative);
    }

    SGCL_INLINE_HOT big_integer big_integer::_of_wide(unsigned __int128 m, bool negative) noexcept {
        if (!(m >> 64)) {
            return _of_unsigned(uint64_t(m), negative);
        }
        detail::Result r(2);
        r.data()[0] = uint64_t(m);
        r.data()[1] = uint64_t(m >> 64);
        return r.finish(2, negative);
    }

    // b added to (negate_b: taken from) this value in its own object, when
    // no other value has the object and it has room for the result; false
    // leaves the value as it was, for the operator to make a new one. b may
    // be this value: the loops read each limb before they write it

    // This value times b, a value within int64_t, in its own object on the
    // terms of _add_in_place

    // The two operands as two's complement over one limb more than the
    // longer has (so that the top limb is the sign's alone), combined limb
    // by limb, and the result read back: its top bit is its sign, and a
    // negative one is negated to its magnitude
    template<class Op>
    big_integer big_integer::_bitwise(const big_integer& a, const big_integer& b, Op op) noexcept {
        size_t an;
        size_t bn;
        Limb ar;
        Limb br;
        const Limb* ap = a._magnitude(ar, an);
        const Limb* bp = b._magnitude(br, bn);
        size_t n = std::max(an, bn) + 1;
        detail::Scratch xs(n);
        detail::Scratch ys(n);
        auto twos = [n](Limb* to, const Limb* p, size_t m, bool negative) {
            sgcl::detail::copy_bytes(to, p, m * sizeof(Limb));
            sgcl::detail::fill_bytes(to + m, 0, (n - m) * sizeof(Limb));
            if (negative) {
                detail::sub_one(to, to, m);
                for (size_t i = 0; i < n; ++i) {
                    to[i] = ~to[i];
                }
            }
        };
        Limb* x = xs.get();
        Limb* y = ys.get();
        twos(x, ap, an, a.sign() < 0);
        twos(y, bp, bn, b.sign() < 0);
        detail::Result r(n);
        Limb* z = r.data();
        for (size_t i = 0; i < n; ++i) {
            z[i] = op(x[i], y[i]);
        }
        bool negative = (z[n - 1] >> 63) != 0;
        if (negative) {
            for (size_t i = 0; i < n; ++i) {
                z[i] = ~z[i];
            }
            Limb carry = 1;
            for (size_t i = 0; i < n && carry; ++i) {
                z[i] += carry;
                carry = z[i] < carry;
            }
        }
        return r.finish(n, negative);
    }

    // The top 64 bits of the magnitude, with every bit below them folded
    // into the lowest as a sticky bit, go through the processor's own
    // conversion, which rounds a 64-bit value to nearest-even; with its
    // top bit set, the lowest bit is 10 places below the last one a
    // double keeps, so the sticky bit breaks exactly the ties that are
    // not ties. The scaling after is exact, or overflows to infinity
    // where the rounded value is past the largest double.

    // Below 2^126 on the processor's own numbers; above, the root of the
    // top half of the bits, shifted up (within about 2^k of the root), one
    // step of Newton's method (x + n/x)/2 — which never lands below the
    // root, and within a few of it from so near — and the few steps down
    // counted on the remainder n - x², not on new squares

    SGCL_INLINE_HOT big_integer big_integer::sqrt() const {
        if (sign() < 0) {
            throw domain_error("sgcl::math::big_integer::sqrt: the square root of a negative number");
        }
        return _isqrt(*this);
    }

    SGCL_INLINE_HOT big_integer big_integer::lcm(const big_integer& other) const noexcept {
        if (sign() == 0 || other.sign() == 0) {
            return 0;
        }
        return (abs() / gcd(other)) * other.abs();
    }

    // The product of first … last (the odd part of each, when asked), as a
    // balanced tree: the leaves gather numbers into a word while it holds
    // them, so the products at the top are of numbers of like length

    namespace detail {
        // Whether a result of at least 2^bits is past the longest number
        // (2^52 bits, MaxLimbs), bits a lower bound of its length: what
        // factorial and binomial refuse before anything is computed, as pow
        // refuses its own
        SGCL_INLINE_HOT bool past_longest(double bits) noexcept {
            return bits > double(64 * MaxLimbs);
        }
    }

    SGCL_INLINE_HOT big_integer big_integer::factorial(int64_t n) {
        if (n < 0) {
            throw domain_error("sgcl::math::big_integer::factorial: a negative number");
        }
        if (n < 2) {
            return 1;
        }
        // log2(n!) > n·log2(n/e) (Stirling): n! is at least 2 to that
        if (detail::past_longest(double(n) * std::log2(double(n) / 2.718281828459045))) {
            throw length_error("sgcl::math::big_integer::factorial: a result past the longest number");
        }
        // The twos of n! are n minus the ones of n in binary (Legendre)
        auto twos = uint64_t(n) - uint64_t(std::popcount(uint64_t(n)));
        return _range_product(3, n, true) << twos;
    }

    // random's draw of a big_integer, declared with the class in random.h

    namespace literals {
        // A constant of any length, as the language writes an integer:
        // decimal, 0x or 0X hexadecimal, 0b or 0B binary, a leading 0 for
        // octal, and the ' that separates digits anywhere — the digits
        // checked by the compiler, not when the program runs. The value is
        // computed by the compiler too; what is left for the run is the
        // allocation of a value past int64_t.
        //     auto n = 0xffff'ffff'ffff'ffff'ffff'ffff'ffff'ffff_big;
        template<char... C>
        big_integer operator""_big() noexcept;
    }

    namespace detail {
        template<char... C>
        struct Literal {
            static constexpr char text[] = {C..., '\0'};
            static constexpr size_t length = sizeof...(C);
            static constexpr size_t limbs = length / 16 + 2;   // at most four bits a character

            struct Value {
                Limb limbs[Literal::limbs] = {};
                size_t size = 0;
                bool valid = true;
            };

            static consteval Value compute() {
                Value v;
                size_t at = 0;
                unsigned base = 10;
                if (length > 1 && text[0] == '0') {
                    if (text[1] == 'x' || text[1] == 'X') {
                        base = 16;
                        at = 2;
                    } else if (text[1] == 'b' || text[1] == 'B') {
                        base = 2;
                        at = 2;
                    } else {
                        base = 8;
                        at = 1;
                    }
                }
                bool any = false;
                for (size_t i = at; i < length; ++i) {
                    char c = text[i];
                    if (c == '\'') {
                        continue;
                    }
                    unsigned d = digit_value(c);
                    if (d >= base) {
                        v.valid = false;
                        return v;
                    }
                    any = true;
                    // v = v * base + d
                    Limb carry = d;
                    for (size_t k = 0; k < v.size; ++k) {
                        Wide w = Wide(v.limbs[k]) * base + carry;
                        v.limbs[k] = Limb(w);
                        carry = Limb(w >> 64);
                    }
                    if (carry) {
                        v.limbs[v.size++] = carry;
                    }
                }
                v.valid = any || (length == 1 && text[0] == '0');
                return v;
            }

            static constexpr Value value = compute();

            static big_integer make() noexcept {
                static_assert(value.valid, "not a whole number: _big takes the digits of an integer literal");
                if (value.size <= 1) {
                    return big_integer::_of_unsigned(value.size ? value.limbs[0] : 0, false);
                }
                Result r(value.size);
                for (size_t i = 0; i < value.size; ++i) {
                    r.data()[i] = value.limbs[i];
                }
                return r.finish(value.size, false);
            }
        };
    }

    template<char... C>
    SGCL_INLINE_HOT big_integer literals::operator""_big() noexcept {
        return detail::Literal<C...>::make();
    }

    // txt::format: {} and {:d} decimal, {:x} {:X} {:o} {:b} {:B} in their
    // bases, # for the 0x (0b, a leading 0 in octal), + and a space for
    // the sign of a positive number, and the width, fill and alignment of
    // any number — {:>#60x}, {:040} — the zeros going after the sign and
    // the prefix. The specification is checked where the pattern is
    // compiled (the formatter below says which types it takes): {:.3} and
    // {:f} of a big_integer are errors of the compiler.
    SGCL_API void format_value(txt::format_sink& out, const big_integer& v, const txt::format_spec& spec) noexcept;

    // As the stream writes an int: decimal, or the base its basefield asks
    // for (std::hex, std::oct); showbase puts 0x (0X with uppercase) or a
    // leading 0 in front of a nonzero value, uppercase writes the digits of
    // hexadecimal in capitals, showpos a plus before a positive decimal;
    // the width is padded with the fill on the side adjustfield says, and
    // std::internal pads between the sign and 0x and the digits (the 0 of
    // octal counts as a digit, as the stream counts it). The
    // width is used up by the one value, as for any number. One thing is
    // not as for an int: a negative number in hexadecimal or octal is its
    // magnitude with a minus, since there is no width of two's complement
    // to write it in.
    SGCL_API std::ostream& operator<<(std::ostream& os, const big_integer& v);
}

// Which specifications a big_integer takes, for the pattern checked where it
// is compiled; the writing is format_value's, above
template<>
struct sgcl::txt::formatter<sgcl::math::big_integer> {
    SGCL_INLINE_HOT static constexpr bool takes(char type) noexcept {
        return !type || type == 'd' || type == 'b' || type == 'B' || type == 'o'
            || type == 'x' || type == 'X';
    }

    SGCL_INLINE_HOT static constexpr bool takes_precision() noexcept {
        return false;
    }
};

template<>
struct std::hash<sgcl::math::big_integer> {
    SGCL_INLINE_HOT size_t operator()(const sgcl::math::big_integer& v) const noexcept {
        return v._hash();
    }
};

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::math::big_integer) == 16);
    static_assert(alignof(sgcl::math::big_integer) == 8);
}
#endif
// ABI layout end
