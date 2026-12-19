//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the decoder and the encoder of
// sgcl/codec/hdr.h, which its source and the module's other sources
// instantiate
#include <sgcl/codec/error.h>
#include <sgcl/codec/image.h>
#include <sgcl/codec/options.h>
#include <sgcl/codec/pixels.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <src/codec/detail/input.h>
#include <src/codec/detail/output.h>
#include <sgcl/codec/detail/pixels.h>
#include <sgcl/core/detail/bytes.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace sgcl::inline v1::codec {
    namespace detail {
        // The bytes of an input taken one at a time or in runs, through the
        // window its last peek gave: no call per byte
        template<class Input>
        class ByteWindow {
        public:
            SGCL_INLINE_HOT explicit ByteWindow(Input& in) noexcept
            : _in(in) {
            }

            // The next byte, false at the end or on a failed stream
            SGCL_INLINE_HOT bool get(uint8_t& b) noexcept(NothrowInput<Input>) {
                if (_at == _end && !_refill()) {
                    return false;
                }
                b = *_at++;
                return true;
            }

            // n bytes into out
            bool take(uint8_t* out, size_t n) noexcept(NothrowInput<Input>) {
                while (n > 0) {
                    if (_at == _end && !_refill()) {
                        return false;
                    }
                    const size_t k = std::min(n, size_t(_end - _at));
                    sgcl::detail::copy_bytes(out, _at, k);
                    _at += k;
                    out += k;
                    n -= k;
                }
                return true;
            }

            // The offset of the next byte; the window given back to the input
            SGCL_INLINE_HOT uint64_t offset() const noexcept {
                return _in.offset() + uint64_t(_at - _start);
            }

            SGCL_INLINE_HOT bool failed() const noexcept {
                return _io;
            }

        private:
            bool _refill() noexcept(NothrowInput<Input>) {
                _in.consume(size_t(_end - _start));
                _start = _at = _end = nullptr;
                const uint8_t* p;
                size_t got;
                if (!_in.peek(65536, p, got)) {
                    _io = true;
                    return false;
                }
                if (got == 0) {
                    return false;
                }
                _start = _at = p;
                _end = p + got;
                return true;
            }

            Input& _in;
            const uint8_t* _start = nullptr;
            const uint8_t* _at = nullptr;
            const uint8_t* _end = nullptr;
            bool _io = false;
        };

        // The light of an RGBE pixel: each mantissa m times 2^(e - 136), 0
        // for an exponent of 0 (as ImageIO, ffmpeg and stb read it; Radiance's
        // own colr_color adds ½ to m)
        SGCL_INLINE_HOT void rgbe_to_float(const uint8_t* p, float* out) noexcept {
            const float f = p[3] ? std::ldexp(1.0f, int(p[3]) - 136) : 0.0f;
            out[0] = float(p[0]) * f;
            out[1] = float(p[1]) * f;
            out[2] = float(p[2]) * f;
        }

        // And back: the exponent of the brightest channel, each mantissa
        // rounded to the nearest (a pixel read from RGBE written as it was);
        // negative and NaN channels 0, past the largest RGBE (255 · 2^119) the
        // largest. The plain form in double, for the lightest pixels
        inline void float_to_rgbe_slow(double r, double g, double b, uint8_t* p) noexcept {
            const double c[3] = {r, g, b};
            const double v = std::max({r, g, b});
            int e = 0;
            if (v > 0) {
                (void)std::frexp(v, &e);   // v = m · 2^e, m in [0.5, 1)
            }
            double scale = std::ldexp(1.0, 8 - e);
            if (std::floor(v * scale + 0.5) >= 256.0) {
                ++e;
                scale *= 0.5;
            }
            if (!(v > 0) || e + 128 < 1) {
                p[0] = p[1] = p[2] = p[3] = 0;
                return;
            }
            for (int i = 0; i < 3; ++i) {
                p[i] = uint8_t(std::floor(c[i] * scale + 0.5));
            }
            p[3] = uint8_t(e + 128);
        }

        SGCL_INLINE_HOT void float_to_rgbe(float r, float g, float b, uint8_t* p) noexcept {
            constexpr float Most = 255.0f * 0x1p119f;
            r = r > 0 ? (r < Most ? r : Most) : 0.0f;
            g = g > 0 ? (g < Most ? g : Most) : 0.0f;
            b = b > 0 ? (b < Most ? b : Most) : 0.0f;
            const float v = std::max({r, g, b});
            if (v < 0x1p-100f) {
                float_to_rgbe_slow(r, g, b, p);
                return;
            }
            // the exponent from the float's bits: v = m · 2^e, m in [0.5, 1);
            // the scale 2^(8 - e) made the same way, every product exact
            int e = int((std::bit_cast<uint32_t>(v) >> 23) & 0xff) - 126;
            float scale = std::bit_cast<float>(uint32_t(127 + 8 - e) << 23);
            if (v * scale + 0.5f >= 256.0f) {
                ++e;
                scale *= 0.5f;
            }
            p[0] = uint8_t(r * scale + 0.5f);
            p[1] = uint8_t(g * scale + 0.5f);
            p[2] = uint8_t(b * scale + 0.5f);
            p[3] = uint8_t(e + 128);
        }

        // The same over runs of pixels, the vector road (NEON, SSE2; else
        // the plain one): rgbe_to_float of n pixels into 3n floats, the
        // scale 2^(e - 136) built from its bits (normal from e = 10; the
        // groups with a smaller exponent go pixel by pixel); float_to_rgbe
        // of n pixels (3n floats) into four planes of n bytes (R, G, B, E:
        // what the RLE writer reads) or into n RGBE words, the groups with
        // a channel past the fast form's range (v < 2^-100) pixel by pixel.
        // The same bytes and floats as the pixel functions
        SGCL_API void rgbe_to_float_run(const uint8_t* p, float* out, size_t n) noexcept;

        SGCL_API void float_to_rgbe_run(const float* f, size_t n, uint8_t* planes, bool planar) noexcept;

        // Radiance's XYZ to its RGB, the standard primaries of its
        // color.h (red 0.640 0.330, green 0.290 0.600, blue 0.150 0.060,
        // white 1/3 1/3), the matrix computed from them
        inline constexpr float XyzToRgb[9] = {2.5653128f, -1.1668496f, -0.3984632f, -1.0221082f, 1.9782866f, 0.0438216f, 0.0747244f, -0.2519396f, 1.1772152f};

        // The Radiance decoder (Ward's format, as Radiance's color.c and
        // header.c read it) over an input of MemoryInput's shape: "#?" and a
        // program's name, the header's lines to an empty one (FORMAT=
        // 32-bit_rle_rgbe or 32-bit_rle_xyze; the others read past), the
        // resolution line in any of its eight orientations, then the
        // scanlines: the run-length form (2 2 and the length, then each of
        // the four channels in runs), or flat pixels with the old runs (1
        // 1 1 n). rgb_f32 unless decode_options.want asks for another.
        template<class Input>
        class HdrDecoder {
        public:
            SGCL_INLINE_HOT HdrDecoder(Input& in, const decode_options& o) noexcept
            : _in(in), _w(in), _o(o) {
            }

            expected<image, error> run() noexcept(NothrowInput<Input>) {
                if (_o.want && !valid(*_o.want)) {
                    return unexpected(error(errc::invalid_argument, 0, "hdr: decode_options.want outside the list"));
                }
                std::string line;
                if (!_line(line)) {
                    return unexpected(_failure());
                }
                if (line.size() < 2 || line[0] != '#' || line[1] != '?') {
                    return unexpected(error(errc::corrupt, 0, "hdr: not a Radiance signature (#?)"));
                }
                bool xyz = false;
                for (;;) {
                    if (!_line(line)) {
                        return unexpected(_failure());
                    }
                    if (line.empty()) {
                        break;
                    }
                    if (line.compare(0, 7, "FORMAT=") == 0) {
                        size_t end = line.find_last_not_of(" \t\r");
                        const std::string f = line.substr(7, end == std::string::npos ? 0 : end - 6);
                        if (f == "32-bit_rle_xyze") {
                            xyz = true;
                        } else if (f != "32-bit_rle_rgbe") {
                            return unexpected(error(errc::unsupported, _w.offset(), "hdr: a FORMAT other than 32-bit_rle_rgbe or 32-bit_rle_xyze"));
                        }
                    }
                }
                if (!_line(line)) {
                    return unexpected(_failure());
                }
                // "-Y N +X M": the first axis's scanlines, the second's pixels
                char s1, a1, s2, a2;
                uint32_t n1, n2;
                if (!_resolution(line, s1, a1, n1, s2, a2, n2)) {
                    return unexpected(error(errc::corrupt, _w.offset(), "hdr: not a resolution line"));
                }
                const uint32_t width = a1 == 'X' ? n1 : n2, height = a1 == 'Y' ? n1 : n2;
                if (auto e = check_size(width, height, _o.limits, _w.offset())) {
                    return unexpected(*e);
                }
                const pixel_format native = pixel_format::rgb_f32;
                const pixel_format f = _o.want ? *_o.want : native;
                const ConvertRow convert = f == native ? nullptr : converter(native, f);
                const size_t bpp = bytes_per_pixel(f);
                const size_t length = n2;   // a scanline's pixels
                // a picture whose scanlines are rows (Y first) is converted a
                // row at a time; one of columns (X first) is written into
                // the image a pixel at a time, down its column
                const bool rows = a1 == 'Y';
                const bool reverse = rows ? s2 == '-' : s2 == '+';   // X runs left to right with +, Y top to bottom with -
                std::unique_ptr<float[]> line_f;   // a scanline as light, once the image is made
                // The image is made from the lines decoded, not from the
                // resolution line (DESIGN 560's rule a, 561 (3)): until a
                // sixteenth of them are here their RGBE waits in `staged`
                // (4 bytes a pixel, grown by doubling, at most that
                // sixteenth), so a claim the data does not follow costs
                // what came (a 51-byte file claiming 4000 × 4000 made
                // 192 MB). Old runs stay (a line of 8 bytes may be a
                // scanline of any length): limits.max_pixels bounds them
                const uint32_t made_at = std::max<uint32_t>(1, n1 / 16);   // the lines decoded when the image is made
                optional<image> out;
                std::byte* px = nullptr;
                size_t stride = 0;
                // one scanline's RGBE as light into the image, the i-th of n1
                auto put = [&](uint32_t i, const uint8_t* line) noexcept {
                    if (!reverse && !xyz) {
                        rgbe_to_float_run(line, line_f.get(), length);
                    }
                    for (size_t j = 0; j < length && (reverse || xyz); ++j) {
                        float* d = line_f.get() + 3 * (reverse ? length - 1 - j : j);
                        rgbe_to_float(line + 4 * j, d);
                        if (xyz) {
                            const float x = d[0], y = d[1], z = d[2];
                            d[0] = XyzToRgb[0] * x + XyzToRgb[1] * y + XyzToRgb[2] * z;
                            d[1] = XyzToRgb[3] * x + XyzToRgb[4] * y + XyzToRgb[5] * z;
                            d[2] = XyzToRgb[6] * x + XyzToRgb[7] * y + XyzToRgb[8] * z;
                        }
                    }
                    if (rows) {
                        const uint32_t y = s1 == '-' ? i : height - 1 - i;
                        std::byte* dst = px + size_t(y) * stride;
                        if (convert) {
                            convert(reinterpret_cast<const std::byte*>(line_f.get()), dst, width);
                        } else {
                            sgcl::detail::copy_bytes(dst, line_f.get(), length * 12);
                        }
                    } else {
                        // a column: x by the first sign, y down the image
                        const uint32_t x = s1 == '+' ? i : width - 1 - i;
                        std::byte* dst = px + size_t(x) * bpp;
                        for (size_t j = 0; j < length; ++j, dst += stride) {
                            if (convert) {
                                convert(reinterpret_cast<const std::byte*>(line_f.get() + 3 * j), dst, 1);
                            } else {
                                std::memcpy(dst, line_f.get() + 3 * j, 12);
                            }
                        }
                    }
                };
                std::vector<uint8_t> staged;
                const size_t line_bytes = length * 4;
                std::unique_ptr<uint8_t[]> rgbe;
                for (uint32_t i = 0; i < n1; ++i) {
                    if (out) {
                        if (!_scanline(rgbe.get(), length)) {
                            return unexpected(_err ? *_err : _failure());
                        }
                        put(i, rgbe.get());
                        continue;
                    }
                    if (staged.size() + line_bytes > staged.capacity()) {
                        const size_t had = staged.capacity();
                        staged.reserve(std::min(size_t(made_at) * line_bytes, std::max(staged.capacity() * 2, staged.size() + line_bytes)));
                        note_output(staged.capacity() - had);
                    }
                    staged.resize(staged.size() + line_bytes);
                    if (!_scanline(staged.data() + size_t(i) * line_bytes, length)) {
                        return unexpected(_err ? *_err : _failure());
                    }
                    if (i + 1 == made_at) {
                        out.emplace(width, height, f);
                        line_f.reset(new float[length * 3]);
                        auto& s = ImageAccess::state(*out);
                        note_output(s.pixels.size());   // what the decoder makes, for the fuzzing's memory mode (input.h)
                        px = s.pixels.data();
                        stride = s.stride;
                        for (uint32_t k = 0; k <= i; ++k) {
                            put(k, staged.data() + size_t(k) * line_bytes);
                        }
                        std::vector<uint8_t>().swap(staged);
                        rgbe.reset(new uint8_t[line_bytes]);
                    }
                }
                return std::move(*out);
            }

        private:
            // A line of the header to its line feed (a carriage return before
            // it dropped), at most limits.max_metadata bytes of header in all
            bool _line(std::string& line) noexcept(NothrowInput<Input>) {
                line.clear();
                uint8_t c;
                for (;;) {
                    if (!_w.get(c)) {
                        return false;
                    }
                    if (++_header > _o.limits.max_metadata || _header > (64u << 20)) {
                        _err = error(errc::too_large, _w.offset(), "hdr: a header past limits.max_metadata");
                        return false;
                    }
                    if (c == '\n') {
                        if (!line.empty() && line.back() == '\r') {
                            line.pop_back();
                        }
                        return true;
                    }
                    line.push_back(char(c));
                }
            }

            static bool _resolution(const std::string& l, char& s1, char& a1, uint32_t& n1, char& s2, char& a2, uint32_t& n2) noexcept {
                size_t i = 0;
                auto axis = [&](char& sign, char& a, uint32_t& n) {
                    while (i < l.size() && (l[i] == ' ' || l[i] == '\t')) {
                        ++i;
                    }
                    if (i + 2 > l.size() || (l[i] != '-' && l[i] != '+') || (l[i + 1] != 'X' && l[i + 1] != 'Y')) {
                        return false;
                    }
                    sign = l[i];
                    a = l[i + 1];
                    i += 2;
                    while (i < l.size() && (l[i] == ' ' || l[i] == '\t')) {
                        ++i;
                    }
                    uint64_t v = 0;
                    const size_t start = i;
                    while (i < l.size() && l[i] >= '0' && l[i] <= '9' && v <= 0xFFFFFFFFu) {
                        v = v * 10 + uint64_t(l[i] - '0');
                        ++i;
                    }
                    if (i == start || v > 0xFFFFFFFFu) {
                        return false;
                    }
                    n = uint32_t(v);
                    return true;
                };
                if (!axis(s1, a1, n1) || !axis(s2, a2, n2) || a1 == a2) {
                    return false;
                }
                while (i < l.size() && (l[i] == ' ' || l[i] == '\t')) {
                    ++i;
                }
                return i == l.size();
            }

            // A scanline of `length` RGBE pixels, either form
            bool _scanline(uint8_t* out, size_t length) noexcept(NothrowInput<Input>) {
                uint8_t first[4];
                if (!_w.take(first, 4)) {
                    return false;
                }
                if (length >= 8 && length <= 0x7fff && first[0] == 2 && first[1] == 2 && (first[2] & 0x80) == 0) {
                    if ((size_t(first[2]) << 8 | first[3]) != length) {
                        _err = error(errc::corrupt, _w.offset(), "hdr: a run-length scanline of another length");
                        return false;
                    }
                    for (int c = 0; c < 4; ++c) {
                        size_t x = 0;
                        while (x < length) {
                            uint8_t n;
                            if (!_w.get(n)) {
                                return false;
                            }
                            if (n > 128) {
                                const size_t run = n - 128;
                                uint8_t v;
                                if (run > length - x) {
                                    _err = error(errc::corrupt, _w.offset(), "hdr: a run past the scanline");
                                    return false;
                                }
                                if (!_w.get(v)) {
                                    return false;
                                }
                                for (size_t k = 0; k < run; ++k) {
                                    out[4 * (x + k) + size_t(c)] = v;
                                }
                                x += run;
                            } else {
                                if (n == 0 || n > length - x) {
                                    _err = error(errc::corrupt, _w.offset(), "hdr: a literal of 0 bytes or past the scanline");
                                    return false;
                                }
                                uint8_t lit[128];
                                if (!_w.take(lit, n)) {
                                    return false;
                                }
                                for (size_t k = 0; k < n; ++k) {
                                    out[4 * (x + k) + size_t(c)] = lit[k];
                                }
                                x += n;
                            }
                        }
                    }
                    return true;
                }
                // flat pixels, with the old runs: 1 1 1 n repeats the pixel
                // before n times, n shifted by 8 more for each run in a row
                size_t x = 0;
                unsigned shift = 0;
                const uint8_t* p = first;
                uint8_t px[4];
                for (;;) {
                    if (p[0] == 1 && p[1] == 1 && p[2] == 1) {
                        if (x == 0 || shift > 24) {
                            _err = error(errc::corrupt, _w.offset(), "hdr: an old run with no pixel before it, or one too long");
                            return false;
                        }
                        const size_t run = size_t(p[3]) << shift;
                        if (run > length - x) {
                            _err = error(errc::corrupt, _w.offset(), "hdr: an old run past the scanline");
                            return false;
                        }
                        for (size_t k = 0; k < run; ++k) {
                            std::memcpy(out + 4 * (x + k), out + 4 * (x - 1), 4);
                        }
                        x += run;
                        shift += 8;
                    } else {
                        std::memcpy(out + 4 * x, p, 4);
                        ++x;
                        shift = 0;
                    }
                    if (x == length) {
                        return true;
                    }
                    if (!_w.take(px, 4)) {
                        return false;
                    }
                    p = px;
                }
            }

            error _failure() noexcept {
                if (_err) {
                    return *_err;
                }
                if (_w.failed() && _in.failure) {
                    return *_in.failure;
                }
                return error(errc::unexpected_end, _w.offset(), "hdr: the data ends before the last pixel");
            }

            Input& _in;
            ByteWindow<Input> _w;
            const decode_options& _o;
            optional<error> _err;
            uint64_t _header = 0;
        };

        // One channel of a scanline in the run-length form: runs of 4 or
        // more equal bytes (to 127) as 128 + n and the byte, the rest as
        // literals of at most 128; at most n + n / 128 + 1 bytes written
        SGCL_API uint8_t* hdr_channel(const uint8_t* v, size_t n, uint8_t* out) noexcept;

        // The encoder: "#?RADIANCE", FORMAT=32-bit_rle_rgbe, "-Y h +X w",
        // each scanline in the run-length form where its width is 8 to
        // 32767 (what the form holds) and flat otherwise; the light of each
        // pixel (an integer image's through image::convert's rules, sRGB)
        template<class Sink>
        bool hdr_encode(const image& im, Sink& sink) noexcept(NothrowSink<Sink>) {
            const auto& s = ImageAccess::state(im);
            const uint32_t w = s.width, h = s.height;
            const std::string head = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y " + std::to_string(h) + " +X " + std::to_string(w) + "\n";
            if (!sink.put(reinterpret_cast<const uint8_t*>(head.data()), head.size())) {
                return false;
            }
            const ConvertRow convert = s.format == pixel_format::rgb_f32 ? nullptr : converter(s.format, pixel_format::rgb_f32);
            std::unique_ptr<float[]> row(new float[size_t(w) * 3]);
            std::unique_ptr<uint8_t[]> planes(new uint8_t[size_t(w) * 4]);
            std::unique_ptr<uint8_t[]> out(new uint8_t[4 * (size_t(w) + size_t(w) / 128 + 1) + 4]);
            const bool rle = w >= 8 && w <= 0x7fff;
            const uint8_t* pixels = reinterpret_cast<const uint8_t*>(s.pixels.data());
            for (uint32_t y = 0; y < h; ++y) {
                const uint8_t* src = pixels + size_t(y) * s.stride;
                const float* f = reinterpret_cast<const float*>(src);   // a row of floats, at an address of 4
                if (convert) {
                    convert(reinterpret_cast<const std::byte*>(src), reinterpret_cast<std::byte*>(row.get()), w);
                    f = row.get();
                }
                uint8_t* o = out.get();
                if (rle) {
                    float_to_rgbe_run(f, w, planes.get(), true);
                    *o++ = 2;
                    *o++ = 2;
                    *o++ = uint8_t(w >> 8);
                    *o++ = uint8_t(w);
                    for (int c = 0; c < 4; ++c) {
                        o = hdr_channel(planes.get() + size_t(c) * w, w, o);
                    }
                } else {
                    float_to_rgbe_run(f, w, o, false);
                    o += 4 * size_t(w);
                }
                if (!sink.put(out.get(), size_t(o - out.get()))) {
                    return false;
                }
            }
            return true;
        }
    }
}
