//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/core/float16.h that are not hot (DESIGN 572): the text
// of a value and its reading, and the conversions of many values at once.
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/float16_fwd.h>
#include <sgcl/core/detail/half.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/float16.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/cpu.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>

#include <bit>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <system_error>

#if defined(SGCL_CPU_ARM64)
#include <arm_neon.h>
#elif defined(SGCL_CPU_X86)
#include <immintrin.h>
#endif

namespace sgcl::inline v1::detail {
    namespace {
        // A positive decimal as 0.d1 d2 d3 ... x 10^exponent, its digits
        // without the leading and trailing zeros (none for zero)
        struct DecimalView {
            std::string_view integer;    // the digits before the point
            std::string_view fraction;   // after it
            int64_t exponent = 0;        // of the text's e
        };

        // The digits and point of a text std::from_chars read as a finite
        // number in its general form ([-]digits[.digits][e[+-]digits]); the
        // sign is not part of it
        DecimalView decimal_of(std::string_view text) noexcept {
            DecimalView d;
            size_t i = 0;
            if (i < text.size() && text[i] == '-') {
                ++i;
            }
            size_t start = i;
            while (i < text.size() && text[i] >= '0' && text[i] <= '9') {
                ++i;
            }
            d.integer = text.substr(start, i - start);
            if (i < text.size() && text[i] == '.') {
                start = ++i;
                while (i < text.size() && text[i] >= '0' && text[i] <= '9') {
                    ++i;
                }
                d.fraction = text.substr(start, i - start);
            }
            if (i < text.size() && (text[i] == 'e' || text[i] == 'E')) {
                ++i;
                bool negative = false;
                if (i < text.size() && (text[i] == '-' || text[i] == '+')) {
                    negative = text[i] == '-';
                    ++i;
                }
                int64_t e = 0;
                for (; i < text.size() && text[i] >= '0' && text[i] <= '9'; ++i) {
                    if (e < (int64_t(1) << 40)) {   // past any length a text can have: the order is decided
                        e = e * 10 + (text[i] - '0');
                    }
                }
                d.exponent = negative ? -e : e;
            }
            return d;
        }

        // A digit sequence read through the two parts of a DecimalView: its
        // significant digits from the first non-zero one, with the decimal
        // exponent of 0.d1 d2 ...
        struct Significand {
            std::string_view a, b;   // a then b, the leading zeros skipped
            int64_t exponent = 0;
            bool zero = true;

            char at(size_t k) const noexcept {
                return k < a.size() ? a[k] : k - a.size() < b.size() ? b[k - a.size()] : '0';
            }

            size_t size() const noexcept {
                return a.size() + b.size();
            }
        };

        Significand significand(const DecimalView& d) noexcept {
            Significand s;
            size_t lead = 0;
            while (lead < d.integer.size() && d.integer[lead] == '0') {
                ++lead;
            }
            if (lead < d.integer.size()) {
                s.a = d.integer.substr(lead);
                s.b = d.fraction;
                s.exponent = int64_t(s.a.size()) + d.exponent;
                s.zero = false;
            } else {
                size_t f = 0;
                while (f < d.fraction.size() && d.fraction[f] == '0') {
                    ++f;
                }
                if (f < d.fraction.size()) {
                    s.a = d.fraction.substr(f);
                    s.exponent = d.exponent - int64_t(f);
                    s.zero = false;
                }
            }
            // trailing zeros carry nothing
            while (!s.b.empty() && s.b.back() == '0') {
                s.b.remove_suffix(1);
            }
            if (s.b.empty()) {
                while (!s.a.empty() && s.a.back() == '0') {
                    s.a.remove_suffix(1);
                }
            }
            return s;
        }

        // The exact decimal digits of a positive finite double, into out
        // (big enough for any value this file asks about: the halfway
        // points of the 16-bit formats, at most 2^127 and at least 2^-134
        // with 53 significant bits): the digit count, and the exponent of
        // 0.d1 d2 ... in `exponent`
        size_t exact_digits(double x, char* out, size_t room, int64_t& exponent) noexcept {
            int e2;
            const double m = std::frexp(x, &e2);   // x = m 2^e2, 0.5 <= m < 1
            auto mant = uint64_t(std::ldexp(m, 53));
            e2 -= 53;
            while (!(mant & 1)) {
                mant >>= 1;
                ++e2;
            }
            // x = mant 2^e2 = mant 5^-e2 10^e2 when e2 < 0
            uint32_t limbs[64];   // base 10^9, least significant first
            size_t n = 0;
            for (uint64_t v = mant; v; v /= 1000000000) {
                limbs[n++] = uint32_t(v % 1000000000);
            }
            const auto times = [&](uint32_t k, int count) {
                for (int c = 0; c < count; ++c) {
                    uint64_t carry = 0;
                    for (size_t i = 0; i < n; ++i) {
                        const uint64_t v = uint64_t(limbs[i]) * k + carry;
                        limbs[i] = uint32_t(v % 1000000000);
                        carry = v / 1000000000;
                    }
                    if (carry && n < 64) {
                        limbs[n++] = uint32_t(carry);
                    }
                }
            };
            int64_t point = 0;   // the decimal point's place from the integer's right end
            if (e2 >= 0) {
                times(2, e2);
            } else {
                times(5, -e2);
                point = -e2;
            }
            char tmp[600];
            size_t len = size_t(std::to_chars(tmp, tmp + 10, limbs[n - 1]).ptr - tmp);
            for (size_t i = n - 1; i-- > 0;) {
                for (int k = 8; k >= 0; --k) {   // nine digits, the leading zeros written
                    tmp[len + size_t(k)] = char('0' + limbs[i] % 10);
                    limbs[i] /= 10;
                }
                len += 9;
            }
            exponent = int64_t(len) - point;
            while (len > 1 && tmp[len - 1] == '0') {
                --len;
            }
            len = len < room ? len : room;
            copy_bytes(out, tmp, len);
            return len;
        }

        // The sign of |text| - x, x a positive double: the text's decimal
        // against x's exact digits
        int compare_text(std::string_view text, double x) noexcept {
            const Significand s = significand(decimal_of(text));
            if (s.zero) {
                return -1;
            }
            char digits[600];
            int64_t xe;
            const size_t xn = exact_digits(x, digits, sizeof digits, xe);
            if (s.exponent != xe) {
                return s.exponent > xe ? 1 : -1;
            }
            const size_t n = s.size() > xn ? s.size() : xn;
            for (size_t k = 0; k < n; ++k) {
                const char a = s.at(k);
                const char b = k < xn ? digits[k] : '0';
                if (a != b) {
                    return a > b ? 1 : -1;
                }
            }
            return 0;
        }

        template<class Format>
        expected<uint16_t, number_error> parse_half(std::string_view text) noexcept {
            double d;
            const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), d);
            if (ec != std::errc() || end != text.data() + text.size() || text.empty()) {
                return unexpected(number_failure(text, end, ec));
            }
            if (!std::isfinite(d)) {
                return half_from_double<Format>(d);   // inf, nan
            }
            const double a = std::fabs(d);
            int beyond = 0;
            // halfway between two values of the format: d may be the text
            // rounded onto that point, and the text's side decides
            if (half_from_double<Format>(a, 1) != half_from_double<Format>(a, -1)) {
                beyond = compare_text(text, a);
            }
            const uint16_t bits = half_from_double<Format>(d, beyond);
            const bool infinite = (bits & 0x7fff) == HalfInfinity<Format>;
            const bool vanished = (bits & 0x7fff) == 0 && d != 0;
            if (infinite || vanished) {
                return unexpected(number_error(number_error::reason::out_of_range, text.size()));
            }
            return bits;
        }

        template<class Format>
        double half_value(uint16_t bits) noexcept {
            if constexpr (std::is_same_v<Format, Binary16Format>) {
                return binary16_to_float_portable(bits);
            } else {
                return bfloat16_to_float(bits);
            }
        }

        // The shortest decimal that reads back as the value: for each
        // count of digits from 1, the value rounded to that many (exact:
        // to_chars rounds the double's exact digits), and when that does
        // not read back, the next decimal of that count on the value's
        // other side (the halves of a value's interval differ at a power
        // of two); the first that reads back. Then the shorter of the fixed
        // and the scientific form, the fixed one on a tie, as std::to_chars
        // writes the shortest form of a float ([charconv.to.chars]: the
        // fewest characters, the closest value among them).
        template<class Format>
        size_t half_text(uint16_t bits, char* out) noexcept {
            char* p = out;
            if (bits & 0x8000) {
                *p++ = '-';
            }
            const uint16_t magnitude = bits & 0x7fff;
            constexpr uint16_t Infinity = HalfInfinity<Format>;
            if (magnitude >= Infinity) {
                std::memcpy(p, magnitude == Infinity ? "inf" : "nan", 3);
                return size_t(p + 3 - out);
            }
            if (magnitude == 0) {
                *p++ = '0';
                return size_t(p - out);
            }
            const double x = half_value<Format>(magnitude);
            char digits[24];
            size_t count = 0;
            int exponent = 0;   // of the first digit
            for (int precision = 1; precision <= 17; ++precision) {
                char sci[64];
                const auto r = std::to_chars(sci, sci + sizeof sci, x, std::chars_format::scientific, precision - 1);
                // d[.ddd]e±xx
                uint64_t mantissa = 0;
                const char* c = sci;
                for (; c < r.ptr && *c != 'e'; ++c) {
                    if (*c != '.') {
                        mantissa = mantissa * 10 + uint64_t(*c - '0');
                    }
                }
                int e10 = 0;   // after the 'e': a sign, two or three digits (the text is not terminated)
                std::from_chars(c + 1 + (c[1] == '+'), r.ptr, e10);
                const auto reads_back = [&](uint64_t m, int e) {
                    char text[48];
                    char* t = std::to_chars(text, text + 24, m).ptr;
                    *t++ = 'e';
                    t = std::to_chars(t, text + sizeof text, e - precision + 1).ptr;
                    auto back = parse_half<Format>(std::string_view(text, size_t(t - text)));
                    return back && *back == magnitude;
                };
                uint64_t chosen = mantissa;
                bool found = reads_back(mantissa, e10);
                if (!found) {
                    double near;
                    std::from_chars(sci, r.ptr, near);
                    chosen = near > x ? mantissa - 1 : mantissa + 1;
                    found = reads_back(chosen, e10);
                }
                if (found) {
                    // the digits of `chosen` as a decimal of `precision`
                    // places at e10 (one more or one fewer when a step
                    // carried or borrowed)
                    char m[24];
                    const size_t mn = size_t(std::to_chars(m, m + sizeof m, chosen).ptr - m);
                    exponent = e10 + int(mn) - precision;
                    count = mn;
                    while (count > 1 && m[count - 1] == '0') {
                        --count;
                    }
                    copy_bytes(digits, m, count);
                    break;
                }
            }
            // scientific: d[.ddd]e±xx
            char sci[32];
            size_t sn = 0;
            sci[sn++] = digits[0];
            if (count > 1) {
                sci[sn++] = '.';
                copy_bytes(sci + sn, digits + 1, count - 1);
                sn += count - 1;
            }
            sci[sn++] = 'e';
            sci[sn++] = exponent < 0 ? '-' : '+';
            const int ae = exponent < 0 ? -exponent : exponent;
            if (ae < 10) {
                sci[sn++] = '0';
            }
            sn = size_t(std::to_chars(sci + sn, sci + sizeof sci, ae).ptr - sci);
            // fixed: with no point left (the exponent at or past the last
            // digit) the integer nearest the value, which takes as many
            // characters as the digits padded with zeros and is closer
            // (65504, not 65500); otherwise the digits with the point
            char fixed[64];
            size_t fn = 0;
            if (exponent >= int(count) - 1) {
                // the integer has exponent + 1 digits, or one fewer when the
                // digits rounded up to a power of ten (99840 written 1e+05)
                fn = size_t(exponent);
                if (fn <= sn) {   // otherwise the scientific form wins: below 10^12, an integer of 64 bits
                    fn = size_t(std::to_chars(fixed, fixed + sizeof fixed, uint64_t(std::nearbyint(x))).ptr - fixed);
                }
            } else if (exponent >= 0) {
                for (int k = 0; size_t(k) < count; ++k) {
                    if (k == exponent + 1) {
                        fixed[fn++] = '.';
                    }
                    fixed[fn++] = digits[k];
                }
            } else {
                fixed[fn++] = '0';
                fixed[fn++] = '.';
                for (int k = 0; k < -exponent - 1; ++k) {
                    fixed[fn++] = '0';
                }
                copy_bytes(fixed + fn, digits, count);
                fn += count;
            }
            if (fn <= sn) {
                copy_bytes(p, fixed, fn);
                p += fn;
            } else {
                copy_bytes(p, sci, sn);
                p += sn;
            }
            return size_t(p - out);
        }
    }

    size_t binary16_text(uint16_t bits, char* out) noexcept {
        return half_text<Binary16Format>(bits, out);
    }

    size_t bfloat16_text(uint16_t bits, char* out) noexcept {
        return half_text<BFloat16Format>(bits, out);
    }

    expected<uint16_t, number_error> binary16_parse(std::string_view text) noexcept {
        return parse_half<Binary16Format>(text);
    }

    expected<uint16_t, number_error> bfloat16_parse(std::string_view text) noexcept {
        return parse_half<BFloat16Format>(text);
    }
}

namespace sgcl::inline v1 {
    namespace {
        template<class A, class B>
        void same_size(const slice<A>& from, const slice<B>& to) {
            if (from.size() != to.size()) {
                throw length_error("sgcl::convert: the slices differ in size");
            }
        }

#if defined(SGCL_CPU_X86)
        // F16C behind the wide gate (VCVTPH2PS, VCVTPS2PH to nearest even):
        // the scalar conversions' bits, NaNs included; the count done, a
        // multiple of 8
        SGCL_TARGET_X86_WIDE size_t binary16_to_float_f16c(const uint16_t* src, float* dst, size_t n) noexcept {
            size_t i = 0;
            for (; i + 8 <= n; i += 8) {
                _mm256_storeu_ps(dst + i, _mm256_cvtph_ps(_mm_loadu_si128(reinterpret_cast<const __m128i*>(src + i))));
            }
            return i;
        }

        SGCL_TARGET_X86_WIDE size_t float_to_binary16_f16c(const float* src, uint16_t* dst, size_t n) noexcept {
            size_t i = 0;
            for (; i + 8 <= n; i += 8) {
                _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i), _mm256_cvtps_ph(_mm256_loadu_ps(src + i), _MM_FROUND_TO_NEAREST_INT));
            }
            return i;
        }
#endif
    }

    void convert(const slice<const float16>& from, const slice<float>& to) {
        same_size(from, to);
        const auto* src = reinterpret_cast<const uint16_t*>(from.data());
        float* dst = to.data();
        const size_t n = from.size();
        size_t i = 0;
#if defined(SGCL_CPU_ARM64)
        // FCVTL: four at a time, eight a turn
        for (; i + 8 <= n; i += 8) {
            const float16x8_t h = vreinterpretq_f16_u16(vld1q_u16(src + i));
            vst1q_f32(dst + i, vcvt_f32_f16(vget_low_f16(h)));
            vst1q_f32(dst + i + 4, vcvt_high_f32_f16(h));
        }
#elif defined(SGCL_CPU_X86)
        if (n >= 8 && detail::cpu::wide()) {
            i = binary16_to_float_f16c(src, dst, n);
        }
#endif
        for (; i < n; ++i) {
            dst[i] = detail::binary16_to_float(src[i]);
        }
    }

    void convert(const slice<const float>& from, const slice<float16>& to) {
        same_size(from, to);
        const float* src = from.data();
        auto* dst = reinterpret_cast<uint16_t*>(to.data());
        const size_t n = from.size();
        size_t i = 0;
#if defined(SGCL_CPU_ARM64)
        // FCVTN, to nearest even as the scalar FCVT
        for (; i + 8 <= n; i += 8) {
            const float16x4_t low = vcvt_f16_f32(vld1q_f32(src + i));
            const float16x8_t both = vcvt_high_f16_f32(low, vld1q_f32(src + i + 4));
            vst1q_u16(dst + i, vreinterpretq_u16_f16(both));
        }
#elif defined(SGCL_CPU_X86)
        if (n >= 8 && detail::cpu::wide()) {
            i = float_to_binary16_f16c(src, dst, n);
        }
#endif
        for (; i < n; ++i) {
            dst[i] = detail::float_to_binary16(src[i]);
        }
    }

    void convert(const slice<const bfloat16>& from, const slice<float>& to) {
        same_size(from, to);
        const auto* src = reinterpret_cast<const uint16_t*>(from.data());
        float* dst = to.data();
        const size_t n = from.size();
        size_t i = 0;
#if defined(SGCL_CPU_ARM64)
        // each value moved to the upper half of a float's bits
        for (; i + 8 <= n; i += 8) {
            const uint16x8_t h = vld1q_u16(src + i);
            vst1q_f32(dst + i, vreinterpretq_f32_u32(vshll_n_u16(vget_low_u16(h), 16)));
            vst1q_f32(dst + i + 4, vreinterpretq_f32_u32(vshll_high_n_u16(h, 16)));
        }
#endif
        for (; i < n; ++i) {
            dst[i] = detail::bfloat16_to_float(src[i]);
        }
    }

    void convert(const slice<const float>& from, const slice<bfloat16>& to) {
        same_size(from, to);
        const auto* src = reinterpret_cast<const uint32_t*>(from.data());
        auto* dst = reinterpret_cast<uint16_t*>(to.data());
        const size_t n = from.size();
        size_t i = 0;
#if defined(SGCL_CPU_ARM64)
        // to nearest even as the scalar form: x + 0x7fff + the kept half's
        // last bit, the upper half taken; a NaN's upper half made quiet
        const uint32x4_t round = vdupq_n_u32(0x7fff);
        const uint32x4_t one = vdupq_n_u32(1);
        const uint32x4_t infinity = vdupq_n_u32(0x7f800000u);
        const uint32x4_t magnitude = vdupq_n_u32(0x7fffffffu);
        const uint32x4_t quiet = vdupq_n_u32(0x400000u);
        const auto four = [&](uint32x4_t x) {
            const uint32x4_t nan = vcgtq_u32(vandq_u32(x, magnitude), infinity);
            const uint32x4_t rounded = vaddq_u32(vaddq_u32(x, round), vandq_u32(vshrq_n_u32(x, 16), one));
            return vshrn_n_u32(vbslq_u32(nan, vorrq_u32(x, quiet), rounded), 16);
        };
        for (; i + 8 <= n; i += 8) {
            vst1q_u16(dst + i, vcombine_u16(four(vld1q_u32(src + i)), four(vld1q_u32(src + i + 4))));
        }
#endif
        for (; i < n; ++i) {
            dst[i] = detail::float_to_bfloat16(std::bit_cast<float>(src[i]));
        }
    }

    // Out of line (DESIGN 823): the buffer on the stack of each call
    string to_string(float16 value) noexcept {
        char out[detail::HalfTextSize];
        return string(std::string_view(out, detail::binary16_text(value.bits(), out)));
    }

    string to_string(bfloat16 value) noexcept {
        char out[detail::HalfTextSize];
        return string(std::string_view(out, detail::bfloat16_text(value.bits(), out)));
    }
}
