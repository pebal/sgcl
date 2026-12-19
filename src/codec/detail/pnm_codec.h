//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the decoder and the encoder of
// sgcl/codec/pnm.h, which its source and the module's other sources
// instantiate
#include <sgcl/codec/error.h>
#include <sgcl/codec/image.h>
#include <sgcl/codec/options.h>
#include <sgcl/codec/pixels.h>
#include <sgcl/codec/pnm.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <src/codec/detail/input.h>
#include <src/codec/detail/output.h>
#include <sgcl/codec/detail/pixels.h>
#include <sgcl/core/detail/bytes.h>

#include <algorithm>
#include <bit>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <system_error>

namespace sgcl::inline v1::codec {
    namespace detail {
        // The Netpbm decoder (netpbm.sourceforge.net's pbm, pgm, ppm and pam
        // pages) over an input of MemoryInput's shape: P1 to P6, plain and
        // raw, and P7 (PAM: DEPTH 1 to 4, TUPLTYPE read past, the depth
        // telling gray, gray with alpha, RGB and RGBA). A maxval of 255 or
        // 65535 gives the samples as they are, 8 or 16 bits; another the
        // samples scaled to 8 bits (maxval under 256) or 16, to the nearest;
        // a sample past maxval is taken as maxval. PBM is gray8, 1 black.
        template<class Input>
        class PnmDecoder {
        public:
            SGCL_INLINE_HOT PnmDecoder(Input& in, const decode_options& o) noexcept
            : _in(in), _o(o) {
            }

            expected<image, error> run() noexcept(NothrowInput<Input>) {
                if (_o.want && !valid(*_o.want)) {
                    return unexpected(error(errc::invalid_argument, 0, "pnm: decode_options.want outside the list"));
                }
                int c0 = _get(), c1 = _get();
                if (c0 == 'P' && (c1 == 'F' || c1 == 'f')) {
                    return _pfm(c1 == 'F');
                }
                if (c0 != 'P' || c1 < '1' || c1 > '7') {
                    return unexpected(_bad(0, "pnm: not a Netpbm signature (P1 to P7, PF, Pf)"));
                }
                const int kind = c1 - '0';
                uint32_t w = 0, h = 0, maxval = 1, depth = 1;
                if (kind == 7) {
                    if (!_pam_header(w, h, depth, maxval)) {
                        return unexpected(_err);
                    }
                } else {
                    if (!_number(w) || !_number(h)) {
                        return unexpected(_err);
                    }
                    if (kind != 1 && kind != 4 && !_number(maxval)) {
                        return unexpected(_err);
                    }
                    depth = kind == 3 || kind == 6 ? 3 : 1;
                    // (the one whitespace byte after the header ended its last number)
                    if (kind >= 4 && _ended_by_end) {
                        return unexpected(_short());
                    }
                }
                if (maxval < 1 || maxval > 65535) {
                    return unexpected(_bad(_in.offset(), "pnm: a maxval outside 1..65535"));
                }
                if (depth < 1 || depth > 4) {
                    return unexpected(_bad(_in.offset(), "pnm: a PAM depth outside 1..4"));
                }
                if (auto e = check_size(w, h, _o.limits, 3)) {
                    return unexpected(*e);
                }
                const bool bits = kind == 1 || kind == 4;
                const bool wide = maxval > 255;
                static constexpr pixel_format formats8[5] = {pixel_format::gray8, pixel_format::gray8, pixel_format::gray_alpha8, pixel_format::rgb8, pixel_format::rgba8};
                static constexpr pixel_format formats16[5] = {pixel_format::gray16, pixel_format::gray16, pixel_format::gray_alpha16, pixel_format::rgb16, pixel_format::rgba16};
                const pixel_format native = bits ? pixel_format::gray8 : wide ? formats16[depth] : formats8[depth];
                const pixel_format f = _o.want ? *_o.want : native;
                // the least the pixels take: P1 a character a pixel, P2 and P3
                // a digit and a separator a sample (none after the last), P4
                // a bit a pixel, the raw kinds their bytes (from a stream a
                // sixteenth of it, pixels_ahead)
                const uint64_t n = uint64_t(w) * h * depth;
                const uint64_t least = kind == 1 ? n
                                     : kind <= 3 ? 2 * n - 1
                                     : kind == 4 ? uint64_t(h) * ((uint64_t(w) + 7) / 8)
                                                 : n * (wide ? 2 : 1);
                if (!_holds(pixels_ahead<Input>(least))) {
                    return unexpected(_err);
                }
                image out(w, h, f);
                auto& s = ImageAccess::state(out);
                note_output(s.pixels.size());   // what the decoder makes, for the fuzzing's memory mode (input.h)
                const ConvertRow convert = f == native ? nullptr : converter(native, f);
                const size_t samples = size_t(w) * depth;
                const size_t row_bytes = size_t(w) * bytes_per_pixel(native);
                std::unique_ptr<uint8_t[]> row(new uint8_t[std::max(row_bytes, (size_t(w) + 7) / 8 + 1)]);
                std::unique_ptr<uint8_t[]> raw(new uint8_t[samples * (wide ? 2 : 1) + 1]);
                const bool exact = maxval == 255 || maxval == 65535;
                for (uint32_t y = 0; y < h; ++y) {
                    uint8_t* dst8 = row.get();
                    if (bits) {
                        if (kind == 4) {
                            const size_t n = (size_t(w) + 7) / 8;
                            if (!_read(raw.get(), n)) {
                                return unexpected(_short());
                            }
                            for (uint32_t x = 0; x < w; ++x) {
                                dst8[x] = (raw[x >> 3] >> (7 - (x & 7))) & 1 ? 0 : 255;
                            }
                        } else {
                            for (uint32_t x = 0; x < w; ++x) {
                                int c;
                                do {
                                    c = _get();
                                    if (c == '#') {
                                        _comment();
                                        c = ' ';
                                    }
                                } while (_space(c));
                                if (c != '0' && c != '1') {
                                    return unexpected(c < 0 ? _short() : _bad(_in.offset(), "pnm: a PBM pixel other than 0 or 1"));
                                }
                                dst8[x] = c == '1' ? 0 : 255;
                            }
                        }
                    } else if (kind >= 4) {
                        const size_t n = samples * (wide ? 2 : 1);
                        if (!_read(raw.get(), n)) {
                            return unexpected(_short());
                        }
                        if (wide) {
                            uint16_t* d = reinterpret_cast<uint16_t*>(dst8);
                            for (size_t i = 0; i < samples; ++i) {
                                const uint32_t v = std::min<uint32_t>(uint32_t(raw[2 * i]) << 8 | raw[2 * i + 1], maxval);
                                const uint16_t sv = exact ? uint16_t(v) : uint16_t((v * 65535u + maxval / 2) / maxval);
                                std::memcpy(d + i, &sv, 2);
                            }
                        } else if (exact) {
                            sgcl::detail::copy_bytes(dst8, raw.get(), samples);
                        } else {
                            for (size_t i = 0; i < samples; ++i) {
                                const uint32_t v = std::min<uint32_t>(raw[i], maxval);
                                dst8[i] = uint8_t((v * 255u + maxval / 2) / maxval);
                            }
                        }
                    } else {
                        // plain: numbers in text
                        for (size_t i = 0; i < samples; ++i) {
                            uint32_t v;
                            if (!_number(v)) {
                                return unexpected(_err);
                            }
                            v = std::min(v, maxval);
                            if (wide) {
                                const uint16_t sv = exact ? uint16_t(v) : uint16_t((v * 65535u + maxval / 2) / maxval);
                                std::memcpy(dst8 + 2 * i, &sv, 2);
                            } else {
                                dst8[i] = exact ? uint8_t(v) : uint8_t((v * 255u + maxval / 2) / maxval);
                            }
                        }
                    }
                    std::byte* d = s.pixels.data() + size_t(y) * s.stride;
                    if (convert) {
                        convert(reinterpret_cast<const std::byte*>(dst8), d, w);
                    } else {
                        sgcl::detail::copy_bytes(d, dst8, row_bytes);
                    }
                }
                return out;
            }

        private:
            // PFM (the Portable Float Map of Netpbm's pfm page): "PF" (RGB)
            // or "Pf" (gray), the sides, a scale whose sign tells the byte
            // order (negative little-endian) and whose size is not applied
            // (as Netpbm, ImageIO and ffmpeg read it), then the rows of
            // floats from the bottom. rgb_f32, gray as three equal channels
            // Whether the data left can hold the n bytes the pixels take at
            // least, before the image the header claims is made (DESIGN 548
            // a): a file that cannot would end in its pixels, unexpected_end
            // at once
            bool _holds(uint64_t n) noexcept(NothrowInput<Input>) {
                bool there;
                if (!_in.ahead(n, there)) {
                    _io = true;
                    _err = _short();
                    return false;
                }
                if (!there) {
                    _err = _short();
                    return false;
                }
                return true;
            }

            expected<image, error> _pfm(bool color) noexcept(NothrowInput<Input>) {
                uint32_t w = 0, h = 0;
                if (!_number(w) || !_number(h)) {
                    return unexpected(_err);
                }
                if (_ended_by_end) {
                    return unexpected(_short());
                }
                char token[64];
                size_t n = 0;
                int c;
                do {
                    c = _get();
                } while (_space(c));
                while (c >= 0 && !_space(c)) {
                    if (n == sizeof token) {
                        return unexpected(_bad(_in.offset(), "pnm: a PFM scale past 64 characters"));
                    }
                    token[n++] = char(c);
                    c = _get();
                }
                if (c < 0) {
                    return unexpected(_short());
                }
                double scale = 0;
                const auto parsed = std::from_chars(token, token + n, scale);
                if (n == 0 || parsed.ec != std::errc() || parsed.ptr != token + n || !(scale != 0) || scale != scale) {
                    return unexpected(_bad(_in.offset(), "pnm: a PFM scale that is not a number other than 0"));
                }
                const bool little = scale < 0;
                if (auto e = check_size(w, h, _o.limits, 3)) {
                    return unexpected(*e);
                }
                const pixel_format native = pixel_format::rgb_f32;
                const pixel_format f = _o.want ? *_o.want : native;
                if (!_holds(pixels_ahead<Input>(uint64_t(w) * h * (color ? 3 : 1) * 4))) {
                    return unexpected(_err);
                }
                image out(w, h, f);
                auto& s = ImageAccess::state(out);
                note_output(s.pixels.size());   // what the decoder makes, for the fuzzing's memory mode (input.h)
                const ConvertRow convert = f == native ? nullptr : converter(native, f);
                const unsigned depth = color ? 3 : 1;
                const size_t bytes = size_t(w) * depth * 4;
                std::unique_ptr<uint8_t[]> raw(new uint8_t[bytes]);
                std::unique_ptr<float[]> row(new float[size_t(w) * 3]);
                const bool swap = little != (std::endian::native == std::endian::little);
                for (uint32_t y = 0; y < h; ++y) {
                    if (!_read(raw.get(), bytes)) {
                        return unexpected(_short());
                    }
                    for (size_t i = 0; i < size_t(w) * depth; ++i) {
                        uint32_t v;
                        std::memcpy(&v, raw.get() + 4 * i, 4);
                        v = swap ? __builtin_bswap32(v) : v;
                        const float x = std::bit_cast<float>(v);
                        if (color) {
                            row[i] = x;
                        } else {
                            row[3 * i] = row[3 * i + 1] = row[3 * i + 2] = x;
                        }
                    }
                    std::byte* d = s.pixels.data() + size_t(h - 1 - y) * s.stride;
                    if (convert) {
                        convert(reinterpret_cast<const std::byte*>(row.get()), d, w);
                    } else {
                        sgcl::detail::copy_bytes(d, row.get(), size_t(w) * 12);
                    }
                }
                return out;
            }

            static bool _space(int c) noexcept {
                return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
            }

            // A byte, -1 at the end (or a failed stream, its error kept)
            int _get() noexcept(NothrowInput<Input>) {
                const uint8_t* p;
                size_t got;
                if (!_in.peek(1, p, got)) {
                    _io = true;
                    return -1;
                }
                if (got == 0) {
                    return -1;
                }
                const int c = *p;
                _in.consume(1);
                return c;
            }

            void _comment() noexcept(NothrowInput<Input>) {
                int c;
                do {
                    c = _get();
                } while (c >= 0 && c != '\n' && c != '\r');
            }

            // A decimal number of the header or a plain raster, after
            // whitespace and comments; false with the error kept
            bool _number(uint32_t& v) noexcept(NothrowInput<Input>) {
                int c;
                do {
                    c = _get();
                    if (c == '#') {
                        _comment();
                        c = ' ';
                    }
                } while (_space(c));
                if (c < '0' || c > '9') {
                    _err = c < 0 ? _short() : _bad(_in.offset(), "pnm: a number expected");
                    return false;
                }
                uint64_t n = 0;
                while (c >= '0' && c <= '9') {
                    n = n * 10 + uint64_t(c - '0');
                    if (n > 0xFFFFFFFFu) {
                        _err = _bad(_in.offset(), "pnm: a number past 32 bits");
                        return false;
                    }
                    c = _get();
                }
                _ended_by_end = c < 0;
                if (c >= 0 && !_space(c) && c != '#') {
                    _err = _bad(_in.offset(), "pnm: a number followed by what is not whitespace");
                    return false;
                }
                if (c == '#') {
                    _comment();
                }
                v = uint32_t(n);
                return true;
            }

            // PAM's header: lines of a keyword and its value, to ENDHDR
            bool _pam_header(uint32_t& w, uint32_t& h, uint32_t& depth, uint32_t& maxval) noexcept(NothrowInput<Input>) {
                bool have_w = false, have_h = false, have_d = false, have_m = false;
                std::string line;
                for (;;) {
                    line.clear();
                    int c;
                    while ((c = _get()) >= 0 && c != '\n') {
                        if (line.size() < 256) {
                            line.push_back(char(c));
                        }
                    }
                    if (c < 0 && line.empty()) {
                        _err = _short();
                        return false;
                    }
                    size_t a = 0;
                    while (a < line.size() && _space(line[a])) {
                        ++a;
                    }
                    if (a == line.size() || line[a] == '#') {
                        if (c < 0) {
                            _err = _short();
                            return false;
                        }
                        continue;
                    }
                    size_t b = a;
                    while (b < line.size() && !_space(line[b])) {
                        ++b;
                    }
                    const std::string key = line.substr(a, b - a);
                    if (key == "ENDHDR") {
                        break;
                    }
                    if (key == "TUPLTYPE") {
                        continue;
                    }
                    uint64_t n = 0;
                    size_t k = b;
                    while (k < line.size() && _space(line[k])) {
                        ++k;
                    }
                    const size_t start = k;
                    while (k < line.size() && line[k] >= '0' && line[k] <= '9' && n <= 0xFFFFFFFFu) {
                        n = n * 10 + uint64_t(line[k] - '0');
                        ++k;
                    }
                    if (k == start || n > 0xFFFFFFFFu) {
                        _err = _bad(_in.offset(), "pnm: a PAM header line without its number");
                        return false;
                    }
                    if (key == "WIDTH") {
                        w = uint32_t(n);
                        have_w = true;
                    } else if (key == "HEIGHT") {
                        h = uint32_t(n);
                        have_h = true;
                    } else if (key == "DEPTH") {
                        depth = uint32_t(n);
                        have_d = true;
                    } else if (key == "MAXVAL") {
                        maxval = uint32_t(n);
                        have_m = true;
                    } else {
                        _err = _bad(_in.offset(), "pnm: an unknown PAM header line");
                        return false;
                    }
                    if (c < 0) {
                        _err = _short();
                        return false;
                    }
                }
                if (!have_w || !have_h || !have_d || !have_m) {
                    _err = _bad(_in.offset(), "pnm: a PAM header without WIDTH, HEIGHT, DEPTH or MAXVAL");
                    return false;
                }
                return true;
            }

            bool _read(uint8_t* out, size_t n) noexcept(NothrowInput<Input>) {
                while (n > 0) {
                    const uint8_t* p;
                    size_t got;
                    if (!_in.peek(n, p, got)) {
                        _io = true;
                        return false;
                    }
                    if (got == 0) {
                        return false;
                    }
                    sgcl::detail::copy_bytes(out, p, got);
                    _in.consume(got);
                    out += got;
                    n -= got;
                }
                return true;
            }

            error _bad(uint64_t at, const char* what) noexcept {
                return error(errc::corrupt, at, string(what));
            }

            error _short() noexcept {
                if (_io && _in.failure) {
                    return *_in.failure;
                }
                return error(errc::unexpected_end, _in.offset(), "pnm: the data ends before the last pixel");
            }

            Input& _in;
            const decode_options& _o;
            error _err;
            bool _io = false;
            bool _ended_by_end = false;   // the last number ended by the end of the data
        };

        // PFM: "Pf" for an image of a gray format, "PF" for any other (alpha
        // left out), the scale -1 (little-endian), the rows from the bottom,
        // each pixel's light (an integer image through image::convert's
        // rules, sRGB)
        template<class Sink>
        bool pfm_encode(const image& im, Sink& sink) noexcept(NothrowSink<Sink>) {
            const auto& s = ImageAccess::state(im);
            const bool color = !gray(s.format);
            const uint32_t w = s.width, h = s.height;
            const std::string head = std::string(color ? "PF\n" : "Pf\n") + std::to_string(w) + " " + std::to_string(h) + "\n-1.0\n";
            if (!sink.put(reinterpret_cast<const uint8_t*>(head.data()), head.size())) {
                return false;
            }
            const ConvertRow convert = s.format == pixel_format::rgb_f32 ? nullptr : converter(s.format, pixel_format::rgb_f32);
            std::unique_ptr<float[]> row(new float[size_t(w) * 3]);
            std::unique_ptr<uint8_t[]> out(new uint8_t[size_t(w) * 12]);
            const uint8_t* pixels = reinterpret_cast<const uint8_t*>(s.pixels.data());
            for (uint32_t y = h; y-- > 0;) {
                const uint8_t* src = pixels + size_t(y) * s.stride;
                const float* f = reinterpret_cast<const float*>(src);
                if (convert) {
                    convert(reinterpret_cast<const std::byte*>(src), reinterpret_cast<std::byte*>(row.get()), w);
                    f = row.get();
                }
                const size_t n = color ? size_t(w) * 3 : w;
                for (size_t i = 0; i < n; ++i) {
                    float x;
                    std::memcpy(&x, f + (color ? i : 3 * i), 4);
                    uint32_t v = std::bit_cast<uint32_t>(x);
                    v = std::endian::native == std::endian::little ? v : __builtin_bswap32(v);
                    std::memcpy(out.get() + 4 * i, &v, 4);
                }
                if (!sink.put(out.get(), n * 4)) {
                    return false;
                }
            }
            return true;
        }

        // The encoder: the kind asked (automatic by the image's format), raw
        // or plain, maxval 255 or 65535 by the image's depth (PBM: 1)
        template<class Sink>
        bool pnm_encode(const image& im, const PnmOptions& o, Sink& sink) noexcept(NothrowSink<Sink>) {
            const auto& s = ImageAccess::state(im);
            PnmKind kind = o.kind;
            if (kind == PnmKind::automatic) {
                kind = floating(s.format) ? PnmKind::pfm : alpha(s.format) ? PnmKind::pam : gray(s.format) ? PnmKind::pgm : PnmKind::ppm;
            }
            if (kind == PnmKind::pfm) {
                if (o.plain) {
                    sink.failure = error(errc::invalid_argument, 0, "pnm: PFM has no plain form");
                    return false;
                }
                return pfm_encode(im, sink);
            }
            if (kind == PnmKind::pam && o.plain) {
                sink.failure = error(errc::invalid_argument, 0, "pnm: PAM has no plain form");
                return false;
            }
            if (kind < PnmKind::automatic || kind > PnmKind::pfm) {
                sink.failure = error(errc::invalid_argument, 0, "pnm: options.kind outside the list");
                return false;
            }
            const bool wide16 = (wide(s.format) || floating(s.format)) && kind != PnmKind::pbm;
            pixel_format target;
            unsigned depth;
            switch (kind) {
                case PnmKind::pbm:
                case PnmKind::pgm:
                    target = wide16 ? pixel_format::gray16 : pixel_format::gray8;
                    depth = 1;
                    break;
                case PnmKind::ppm:
                    target = wide16 ? pixel_format::rgb16 : pixel_format::rgb8;
                    depth = 3;
                    break;
                default:
                    target = s.format == pixel_format::cmyk8 ? pixel_format::rgb8 : integer_of(s.format, true);
                    depth = channels(target);
                    break;
            }
            const uint32_t w = s.width, h = s.height;
            std::string head;
            if (kind == PnmKind::pam) {
                static const char* types[5] = {"", "GRAYSCALE", "GRAYSCALE_ALPHA", "RGB", "RGB_ALPHA"};
                head = "P7\nWIDTH " + std::to_string(w) + "\nHEIGHT " + std::to_string(h) + "\nDEPTH " + std::to_string(depth) +
                       "\nMAXVAL " + (wide16 ? "65535" : "255") + "\nTUPLTYPE " + types[depth] + "\nENDHDR\n";
            } else {
                const char magic = kind == PnmKind::pbm ? (o.plain ? '1' : '4') : kind == PnmKind::pgm ? (o.plain ? '2' : '5') : (o.plain ? '3' : '6');
                head = std::string("P") + magic + "\n" + std::to_string(w) + " " + std::to_string(h) + "\n";
                if (kind != PnmKind::pbm) {
                    head += wide16 ? "65535\n" : "255\n";
                }
            }
            if (!sink.put(reinterpret_cast<const uint8_t*>(head.data()), head.size())) {
                return false;
            }
            const ConvertRow convert = s.format == target ? nullptr : converter(s.format, target);
            const size_t row_bytes = size_t(w) * bytes_per_pixel(target);
            std::unique_ptr<uint8_t[]> row(new uint8_t[row_bytes]);
            std::string text;
            std::unique_ptr<uint8_t[]> out(new uint8_t[row_bytes + 8]);
            const uint8_t* pixels = reinterpret_cast<const uint8_t*>(s.pixels.data());
            for (uint32_t y = 0; y < h; ++y) {
                const uint8_t* src = pixels + size_t(y) * s.stride;
                if (convert) {
                    convert(reinterpret_cast<const std::byte*>(src), reinterpret_cast<std::byte*>(row.get()), w);
                    src = row.get();
                }
                const size_t samples = size_t(w) * depth;
                auto sample = [&](size_t i) -> uint32_t {
                    if (wide16) {
                        uint16_t v;
                        std::memcpy(&v, src + 2 * i, 2);
                        return v;
                    }
                    return src[i];
                };
                if (kind == PnmKind::pbm) {
                    // black where the gray is below half
                    if (o.plain) {
                        text.clear();
                        for (uint32_t x = 0; x < w; ++x) {
                            text += sample(x) < 128 ? '1' : '0';
                            text += (x + 1) % 35 == 0 || x + 1 == w ? '\n' : ' ';
                        }
                        if (!sink.put(reinterpret_cast<const uint8_t*>(text.data()), text.size())) {
                            return false;
                        }
                    } else {
                        const size_t n = (size_t(w) + 7) / 8;
                        sgcl::detail::fill_bytes(out.get(), 0, n);
                        for (uint32_t x = 0; x < w; ++x) {
                            out[x >> 3] = uint8_t(out[x >> 3] | (sample(x) < 128 ? 0x80 >> (x & 7) : 0));
                        }
                        if (!sink.put(out.get(), n)) {
                            return false;
                        }
                    }
                } else if (o.plain) {
                    text.clear();
                    size_t line = 0;
                    for (size_t i = 0; i < samples; ++i) {
                        const std::string v = std::to_string(sample(i));
                        if (line + v.size() + 1 > 70) {
                            text += '\n';
                            line = 0;
                        } else if (line > 0) {
                            text += ' ';
                            ++line;
                        }
                        text += v;
                        line += v.size();
                    }
                    text += '\n';
                    if (!sink.put(reinterpret_cast<const uint8_t*>(text.data()), text.size())) {
                        return false;
                    }
                } else if (wide16) {
                    for (size_t i = 0; i < samples; ++i) {
                        const uint32_t v = sample(i);
                        out[2 * i] = uint8_t(v >> 8);
                        out[2 * i + 1] = uint8_t(v);
                    }
                    if (!sink.put(out.get(), samples * 2)) {
                        return false;
                    }
                } else if (!sink.put(src, samples)) {
                    return false;
                }
            }
            return true;
        }
    }
}
