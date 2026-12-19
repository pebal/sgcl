//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/codec/pixels.h>   // pixel_format, transfer
#include <sgcl/codec/detail/float_pixels.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1::codec::detail {
    inline constexpr unsigned PixelFormatCount = 13;

    SGCL_INLINE_HOT constexpr bool valid(pixel_format f) noexcept {
        return static_cast<unsigned>(f) < PixelFormatCount;
    }

    SGCL_INLINE_HOT constexpr unsigned channels(pixel_format f) noexcept {
        switch (f) {
            case pixel_format::gray8: case pixel_format::gray16: return 1;
            case pixel_format::gray_alpha8: case pixel_format::gray_alpha16: return 2;
            case pixel_format::rgb8: case pixel_format::rgb16: return 3;
            case pixel_format::rgba8: case pixel_format::rgba16: case pixel_format::cmyk8: return 4;
            case pixel_format::rgb_f16: case pixel_format::rgb_f32: return 3;
            case pixel_format::rgba_f16: case pixel_format::rgba_f32: return 4;
        }
        return 0;
    }

    // 16-bit integer channels
    SGCL_INLINE_HOT constexpr bool wide(pixel_format f) noexcept {
        return f >= pixel_format::gray16 && f <= pixel_format::rgba16;
    }

    // Float channels, binary16 or binary32
    SGCL_INLINE_HOT constexpr bool floating(pixel_format f) noexcept {
        return f >= pixel_format::rgb_f16 && f <= pixel_format::rgba_f32;
    }

    SGCL_INLINE_HOT constexpr bool half(pixel_format f) noexcept {
        return f == pixel_format::rgb_f16 || f == pixel_format::rgba_f16;
    }

    SGCL_INLINE_HOT constexpr bool gray(pixel_format f) noexcept {
        return f == pixel_format::gray8 || f == pixel_format::gray_alpha8 || f == pixel_format::gray16 || f == pixel_format::gray_alpha16;
    }

    SGCL_INLINE_HOT constexpr bool alpha(pixel_format f) noexcept {
        return f == pixel_format::gray_alpha8 || f == pixel_format::rgba8 || f == pixel_format::gray_alpha16 || f == pixel_format::rgba16 ||
               f == pixel_format::rgba_f16 || f == pixel_format::rgba_f32;
    }

    SGCL_INLINE_HOT constexpr unsigned bytes_per_pixel(pixel_format f) noexcept {
        return channels(f) * (wide(f) || half(f) ? 2 : floating(f) ? 4 : 1);
    }

    // The integer format a float image goes to where a file holds only
    // integers: 16 bits a channel (deep), or 8, alpha kept
    SGCL_INLINE_HOT constexpr pixel_format integer_of(pixel_format f, bool deep) noexcept {
        if (!floating(f)) {
            return f;
        }
        return alpha(f) ? (deep ? pixel_format::rgba16 : pixel_format::rgba8) : (deep ? pixel_format::rgb16 : pixel_format::rgb8);
    }

    // 8 bits to 16 and back: v * 257 is exact (255 to 65535), the way
    // back the nearest 8-bit value, round(v / 257)
    SGCL_INLINE_HOT constexpr uint16_t widen(uint8_t v) noexcept {
        return static_cast<uint16_t>(v * 257u);
    }

    SGCL_INLINE_HOT constexpr uint8_t narrow(uint16_t v) noexcept {
        return static_cast<uint8_t>((v * 255u + 32895u) >> 16);
    }

    // The luma of Rec. 601 (0.299, 0.587, 0.114 in 16-bit fixed point,
    // the weights summing to 65536 so that a gray pixel keeps its value),
    // for 8- and 16-bit channels alike: 65535 * 65536 + 32768 fits 32 bits
    template<class T>
    SGCL_INLINE_HOT constexpr T luma(T r, T g, T b) noexcept {
        return static_cast<T>((19595u * r + 38470u * g + 7471u * b + 32768u) >> 16);
    }

    // CMYK to RGB without a profile: each channel is what the ink and the
    // black leave of the white, (1 - c)(1 - k), to the nearest value; and
    // the way back, black as what the brightest channel lacks
    SGCL_INLINE_HOT constexpr uint8_t cmyk_channel(uint8_t ink, uint8_t k) noexcept {
        return static_cast<uint8_t>(((255u - ink) * (255u - k) + 127u) / 255u);
    }

    template<class T>
    struct Rgba {
        T r, g, b, a;
    };

    template<class T>
    constexpr T channel_max = std::is_same_v<T, uint8_t> ? T(255) : T(65535);

    // A channel of the source at the depth T of the conversion
    template<class T>
    SGCL_INLINE_HOT T read_channel8(const std::byte* p) noexcept {
        auto v = static_cast<uint8_t>(*p);
        if constexpr (std::is_same_v<T, uint8_t>) {
            return v;
        } else {
            return widen(v);
        }
    }

    template<class T>
    SGCL_INLINE_HOT T read_channel16(const std::byte* p) noexcept {
        uint16_t v;
        std::memcpy(&v, p, 2);
        if constexpr (std::is_same_v<T, uint16_t>) {
            return v;
        } else {
            return narrow(v);
        }
    }

    template<class T>
    SGCL_INLINE_HOT void write_channel8(std::byte* p, T v) noexcept {
        if constexpr (std::is_same_v<T, uint8_t>) {
            *p = static_cast<std::byte>(v);
        } else {
            *p = static_cast<std::byte>(narrow(v));
        }
    }

    template<class T>
    SGCL_INLINE_HOT void write_channel16(std::byte* p, T v) noexcept {
        uint16_t w;
        if constexpr (std::is_same_v<T, uint16_t>) {
            w = v;
        } else {
            w = widen(v);
        }
        std::memcpy(p, &w, 2);
    }

    template<pixel_format S, class T>
    inline Rgba<T> load_pixel(const std::byte* p) noexcept {
        constexpr T full = channel_max<T>;
        if constexpr (S == pixel_format::cmyk8) {
            auto k = static_cast<uint8_t>(p[3]);
            uint8_t r = cmyk_channel(static_cast<uint8_t>(p[0]), k);
            uint8_t g = cmyk_channel(static_cast<uint8_t>(p[1]), k);
            uint8_t b = cmyk_channel(static_cast<uint8_t>(p[2]), k);
            if constexpr (std::is_same_v<T, uint8_t>) {
                return {r, g, b, full};
            } else {
                return {widen(r), widen(g), widen(b), full};
            }
        } else {
            constexpr unsigned size = wide(S) ? 2 : 1;
            auto at = [&](unsigned i) {
                if constexpr (wide(S)) {
                    return read_channel16<T>(p + i * size);
                } else {
                    return read_channel8<T>(p + i * size);
                }
            };
            if constexpr (gray(S)) {
                T v = at(0);
                return {v, v, v, alpha(S) ? at(1) : full};
            } else {
                return {at(0), at(1), at(2), alpha(S) ? at(3) : full};
            }
        }
    }

    // A gray source into a gray destination keeps its value as it is; a
    // color source into gray takes its luma
    template<pixel_format D, bool GraySource, class T>
    inline void store_pixel(std::byte* p, const Rgba<T>& c) noexcept {
        if constexpr (D == pixel_format::cmyk8) {
            uint8_t r, g, b;
            if constexpr (std::is_same_v<T, uint8_t>) {
                r = c.r; g = c.g; b = c.b;
            } else {
                r = narrow(c.r); g = narrow(c.g); b = narrow(c.b);
            }
            unsigned w = r > g ? r : g;
            w = w > b ? w : b;
            if (w == 0) {
                p[0] = p[1] = p[2] = std::byte{0};
                p[3] = std::byte{255};
                return;
            }
            p[0] = static_cast<std::byte>(((w - r) * 255u + w / 2) / w);
            p[1] = static_cast<std::byte>(((w - g) * 255u + w / 2) / w);
            p[2] = static_cast<std::byte>(((w - b) * 255u + w / 2) / w);
            p[3] = static_cast<std::byte>(255u - w);
        } else {
            constexpr unsigned size = wide(D) ? 2 : 1;
            auto put = [&](unsigned i, T v) {
                if constexpr (wide(D)) {
                    write_channel16<T>(p + i * size, v);
                } else {
                    write_channel8<T>(p + i * size, v);
                }
            };
            if constexpr (gray(D)) {
                put(0, GraySource ? c.r : luma<T>(c.r, c.g, c.b));
                if constexpr (alpha(D)) {
                    put(1, c.a);
                }
            } else {
                put(0, c.r);
                put(1, c.g);
                put(2, c.b);
                if constexpr (alpha(D)) {
                    put(3, c.a);
                }
            }
        }
    }

    using ConvertRow = void (*)(const std::byte* src, std::byte* dst, size_t count) noexcept;

    // A pixel of a float format, linear light, alpha 1 where it has none
    template<pixel_format S>
    SGCL_INLINE_HOT Rgba<float> load_float(const std::byte* p) noexcept {
        float v[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        if constexpr (half(S)) {
            for (unsigned i = 0; i < channels(S); ++i) {
                uint16_t h;
                std::memcpy(&h, p + 2 * i, 2);
                v[i] = half_to_float(h);
            }
        } else {
            std::memcpy(v, p, 4 * channels(S));
        }
        return {v[0], v[1], v[2], v[3]};
    }

    template<pixel_format D>
    SGCL_INLINE_HOT void store_float(std::byte* p, const Rgba<float>& c) noexcept {
        const float v[4] = {c.r, c.g, c.b, c.a};
        if constexpr (half(D)) {
            for (unsigned i = 0; i < channels(D); ++i) {
                const uint16_t h = float_to_half(v[i]);
                std::memcpy(p + 2 * i, &h, 2);
            }
        } else {
            std::memcpy(p, v, 4 * channels(D));
        }
    }

    // An integer channel's light, and a light as an integer channel: by
    // the sRGB curve, or linear (alpha always linear)
    template<class T, bool Srgb>
    SGCL_INLINE_HOT float to_light(T v, const Srgb8Tables& t, const float* t16) noexcept {
        if constexpr (!Srgb) {
            return float(v) / float(channel_max<T>);
        } else if constexpr (std::is_same_v<T, uint8_t>) {
            return t.to_linear[v];
        } else {
            return t16[v];
        }
    }

    template<class T, bool Srgb>
    SGCL_INLINE_HOT T from_light(float v, const Srgb8Tables& t) noexcept {
        if constexpr (std::is_same_v<T, uint8_t>) {
            return Srgb ? light_to_srgb8(v, t) : light_to_linear8(v);
        } else {
            return Srgb ? light_to_srgb16(v) : light_to_linear16(v);
        }
    }

    template<pixel_format S, pixel_format D, bool Srgb>
    void convert_pixels(const std::byte* src, std::byte* dst, size_t count) noexcept {
        constexpr unsigned sb = bytes_per_pixel(S);
        constexpr unsigned db = bytes_per_pixel(D);
        if constexpr (S == D) {
            sgcl::detail::copy_bytes(dst, src, count * sb);
        } else if constexpr (floating(S) && floating(D)) {
            for (size_t i = 0; i < count; ++i) {
                store_float<D>(dst + i * db, load_float<S>(src + i * sb));
            }
        } else if constexpr (floating(S)) {
            // to the integers: each channel encoded at the destination's
            // depth, then stored as an integer pixel of that depth is (gray
            // the luma of the encoded values, CMYK through RGB)
            using T = std::conditional_t<wide(D), uint16_t, uint8_t>;
            const Srgb8Tables& t = srgb8_tables();
            for (size_t i = 0; i < count; ++i) {
                const Rgba<float> c = load_float<S>(src + i * sb);
                const Rgba<T> e{from_light<T, Srgb>(c.r, t), from_light<T, Srgb>(c.g, t), from_light<T, Srgb>(c.b, t), from_light<T, false>(c.a, t)};
                store_pixel<D, false, T>(dst + i * db, e);
            }
        } else if constexpr (floating(D)) {
            using T = std::conditional_t<wide(S), uint16_t, uint8_t>;
            const Srgb8Tables& t = srgb8_tables();
            const float* t16 = Srgb && wide(S) ? srgb16_table() : nullptr;
            for (size_t i = 0; i < count; ++i) {
                const Rgba<T> c = load_pixel<S, T>(src + i * sb);
                store_float<D>(dst + i * db, {to_light<T, Srgb>(c.r, t, t16), to_light<T, Srgb>(c.g, t, t16), to_light<T, Srgb>(c.b, t, t16),
                                              to_light<T, false>(c.a, t, t16)});
            }
        } else {
            using T = std::conditional_t<wide(S) || wide(D), uint16_t, uint8_t>;
            for (size_t i = 0; i < count; ++i) {
                store_pixel<D, gray(S)>(dst + i * db, load_pixel<S, T>(src + i * sb));
            }
        }
    }

    // The transfer matters only between an integer and a float format:
    // the other pairs share one function in both tables
    template<pixel_format S, pixel_format D, bool Srgb>
    inline constexpr ConvertRow convert_entry = convert_pixels<S, D, Srgb && floating(S) != floating(D)>;

    struct ConvertRows {
        ConvertRow f[PixelFormatCount * PixelFormatCount];
    };

    template<bool Srgb, size_t... I>
    SGCL_INLINE_HOT constexpr ConvertRows make_convert_table(std::index_sequence<I...>) noexcept {
        return ConvertRows{{convert_entry<static_cast<pixel_format>(I / PixelFormatCount), static_cast<pixel_format>(I % PixelFormatCount), Srgb>...}};
    }

    // The tables, and the 338 conversions they point to, made once in the
    // library (src/codec/detail/pixels.cpp), not in every program's
    // compilation (DESIGN 570)
    SGCL_API extern const ConvertRows ConvertTable;
    SGCL_API extern const ConvertRows ConvertTableLinear;

    // The conversion of `count` pixels of format s into format d: what
    // image::convert does row by row, and what a decoder does with each
    // row it makes when decode_options.want asks for another format
    // (transfer::srgb there)
    SGCL_INLINE_HOT ConvertRow converter(pixel_format s, pixel_format d, transfer t = transfer::srgb) noexcept {
        const unsigned at = static_cast<unsigned>(s) * PixelFormatCount + static_cast<unsigned>(d);
        return t == transfer::linear ? ConvertTableLinear.f[at] : ConvertTable.f[at];
    }
}
