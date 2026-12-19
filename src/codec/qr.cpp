//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/codec/qr.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/error.h>
#include <sgcl/codec/image.h>
#include <sgcl/codec/pixels.h>
#include <sgcl/codec/qr.h>
#include <sgcl/codec/structured_append.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/utf8.h>
#include <sgcl/core/vector.h>
#include <sgcl/math/geometry.h>
#include <src/codec/detail/qr_encoder.h>
#include <src/codec/detail/qr_micro.h>
#include <src/codec/detail/scan_found.h>
#include <src/codec/detail/scan_image.h>
#include <src/codec/qr_state.h>
#include <src/codec/detail/svg.h>
#include <src/core/detail/string_builder.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::codec {
    namespace detail {
        std::vector<QrChar> qr_chars(std::string_view s, bool utf8) {
            std::vector<QrChar> out;
            out.reserve(s.size());
            for (size_t i = 0; i < s.size();) {
                const uint8_t c = uint8_t(s[i]);
                if (!utf8 || c < 0x80) {
                    out.push_back({c, uint32_t(i), 1});
                    ++i;
                    continue;
                }
                const int n = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : 2;
                uint32_t cp = c & (0xFF >> (n + 1));
                for (int k = 1; k < n; ++k) {
                    cp = cp << 6 | (uint8_t(s[i + size_t(k)]) & 0x3F);
                }
                out.push_back({cp, uint32_t(i), uint8_t(n)});
                i += size_t(n);
            }
            return out;
        }

        void qr_check(const QrOptions& o) {
            if (int(o.level) > 4 || (o.level == QrLevel::detection && !o.micro)) {
                throw invalid_argument("sgcl::codec::qr: options.level outside the list (detection is Micro QR M1's alone)");
            }
            if (o.micro && o.level == QrLevel::high) {
                throw invalid_argument("sgcl::codec::qr: Micro QR has no level high");
            }
            if (o.micro && (o.mask < -1 || o.mask > 3)) {
                throw invalid_argument("sgcl::codec::qr: a Micro QR mask outside -1..3");
            }
            if (o.min_version < 1 || o.max_version > 40 || o.min_version > o.max_version) {
                throw invalid_argument("sgcl::codec::qr: versions outside 1 <= min_version <= max_version <= 40");
            }
            if (o.mask < -1 || o.mask > 7) {
                throw invalid_argument("sgcl::codec::qr: options.mask outside -1..7");
            }
        }

        uint64_t qr_capacity_bits(const QrOptions& o) noexcept {
            if (o.micro) {
                int bits = 0;
                for (int v = 1; v <= std::min(4, o.max_version); ++v) {
                    bits = std::max(bits, qr_micro_capacity(v, o.level).data_bits);
                }
                return uint64_t(bits);
            }
            return uint64_t(qr_data_codewords(o.max_version, o.level)) * 8;
        }

        expected<QrSymbol, error> qr_make(const QrOptions& o, auto&& segments_for) {
            if (o.micro) {
                // the smallest Micro version whose modes and capacity hold
                // the segments at the level (M1: detection only)
                const std::vector<QrSegment> segs = segments_for(1);
                for (int v = std::max(1, o.min_version); v <= std::min(4, o.max_version); ++v) {
                    const QrMicroCapacity cap = qr_micro_capacity(v, o.level);
                    const long long bits = qr_micro_bits_of(segs, v);
                    if (cap.data_bits == 0 || bits < 0 || bits > cap.data_bits) {
                        continue;
                    }
                    QrLevel level = o.level;
                    if (o.boost_level && level != QrLevel::detection) {
                        for (int l = int(o.level) + 1; l <= 2; ++l) {
                            const QrMicroCapacity c = qr_micro_capacity(v, QrLevel(l));
                            if (c.data_bits && bits <= c.data_bits) {
                                level = QrLevel(l);
                            }
                        }
                    }
                    QrSymbol sym;
                    qr_micro_build(sym, qr_micro_codewords(segs, v, level), v, level, o.mask);
                    return sym;
                }
                return unexpected(error(errc::too_large, 0, "qr: more data than a Micro QR symbol (M4 at most) holds at its level"));
            }
            int version = 0;
            std::vector<QrSegment> segs;
            long long bits = 0;
            int group = -1;
            for (int v = o.min_version; v <= o.max_version; ++v) {
                const int g = v <= 9 ? 0 : v <= 26 ? 1 : 2;
                if (g != group) {
                    segs = segments_for(v);
                    group = g;
                }
                bits = qr_bits_of(segs, v);
                if (bits >= 0 && bits <= qr_data_codewords(v, o.level) * 8LL) {
                    version = v;
                    break;
                }
            }
            if (version == 0) {
                return unexpected(error(errc::too_large, 0, "qr: more data than a symbol of max_version holds at its level"));
            }
            QrLevel level = o.level;
            if (o.boost_level) {
                for (int l = int(o.level) + 1; l <= 3; ++l) {
                    if (bits <= qr_data_codewords(version, QrLevel(l)) * 8LL) {
                        level = QrLevel(l);
                    }
                }
            }
            const size_t capacity = size_t(qr_data_codewords(version, level)) * 8;
            std::vector<bool> stream;
            stream.reserve(capacity);
            for (const auto& s : segs) {
                static constexpr uint32_t indicator[5] = {1, 2, 4, 8, 7};
                qr_append(stream, indicator[int(s.mode)], 4);
                if (s.mode != QrMode::eci) {
                    qr_append(stream, s.count, qr_count_bits(s.mode, version));
                }
                stream.insert(stream.end(), s.bits.begin(), s.bits.end());
            }
            qr_append(stream, 0, int(std::min<size_t>(4, capacity - stream.size())));   // the terminator
            qr_append(stream, 0, int((8 - stream.size() % 8) % 8));
            for (uint32_t pad = 0xEC; stream.size() < capacity; pad ^= 0xEC ^ 0x11) {
                qr_append(stream, pad, 8);
            }
            std::vector<uint8_t> data(capacity / 8, 0);
            for (size_t i = 0; i < capacity; ++i) {
                data[i >> 3] = uint8_t(data[i >> 3] | (stream[i] ? 0x80 >> (i & 7) : 0));
            }
            QrSymbol sym;
            sym.build(data, version, level, o.mask);
            return sym;
        }
    }

    expected<qr, error> qr::encode(string_view text, const options& o) {
        detail::qr_check(o);
        // a byte of text is at least 10/3 bits (numeric): more bytes
        // than the largest symbol asked holds so never fit, refused
        // before the text is cut into segments (12 bytes and more a
        // byte of work)
        if (text.size() > detail::qr_capacity_bits(o) * 3 / 10 + 2) {
            return unexpected(error(errc::too_large, 0, "qr: more data than a symbol of max_version holds at its level"));
        }
        const std::string_view s = text;
        const bool utf8 = sgcl::utf8::valid(s);
        const std::vector<detail::QrChar> chars = detail::qr_chars(s, utf8);
        auto made = detail::qr_make(o, [&](int v) {
            std::vector<detail::QrSegment> segs = detail::qr_segments(s, chars, v, o.kanji && utf8);
            bool wide = false;
            for (const auto& g : segs) {
                if (g.mode == detail::QrMode::byte) {
                    for (size_t i = 0; i < g.bits.size(); i += 8) {
                        wide |= g.bits[i];   // a byte of 0x80 or more
                    }
                }
            }
            if (wide && utf8 && o.eci && !o.micro) {
                detail::QrSegment eci{detail::QrMode::eci, 0, {}};
                detail::qr_append(eci.bits, 26, 8);   // ECI 000026: UTF-8
                segs.insert(segs.begin(), std::move(eci));
            }
            return segs;
        });
        if (!made) {
            return unexpected(made.error());
        }
        qr q(std::move(*made));
        q._s->text.assign(s.data(), s.size());
        q._s->data.assign(s.data(), s.size());
        q._s->note();
        return q;
    }

    expected<qr, error> qr::encode(span<const byte> data, const options& o) {
        detail::qr_check(o);
        // 8 bits a byte: more bytes than the largest symbol asked holds
        // refused before they are made bits
        if (data.size() > detail::qr_capacity_bits(o) / 8) {
            return unexpected(error(errc::too_large, 0, "qr: more data than a symbol of max_version holds at its level"));
        }
        auto made = detail::qr_make(o, [&](int) {
            detail::QrSegment s{detail::QrMode::byte, uint32_t(data.size()), {}};
            s.bits.reserve(data.size() * 8);
            for (byte b : data) {
                detail::qr_append(s.bits, uint8_t(b), 8);
            }
            return std::vector<detail::QrSegment>{std::move(s)};
        });
        if (!made) {
            return unexpected(made.error());
        }
        qr q(std::move(*made));
        q._s->data.assign(reinterpret_cast<const char*>(data.data()), data.size());
        q._s->text = q._s->data;
        q._s->note();
        return q;
    }

    // The QR codes of an image read (want 0: all of them), and how the
    // reading went
    static std::vector<detail::QrRead> qr_found(const image& img, bool fast, size_t want, detail::ScanStatus& status) {
        const detail::ScanLuma luma = detail::scan_luma(img);
        return detail::qr_read(luma, fast, want, status);
    }

    qr qr::_of(detail::QrRead&& r) {
        qr q(std::move(r.symbol));
        auto& s = *q._s;
        s.data = r.found.data();
        s.text = r.found.text();
        s.read = true;
        s.gs1 = r.found.gs1;
        s.has_part = r.found.has_part;
        s.part_index = r.found.part_index;
        s.part_count = r.found.part_count;
        s.part_id = std::move(r.found.part_id);
        for (int i = 0; i < 4; ++i) {
            s.corners[2 * i] = r.found.corners[i].x;
            s.corners[2 * i + 1] = r.found.corners[i].y;
        }
        s.note();
        return q;
    }

    expected<qr, error> qr::read(const image& img, const read_options& o) {
        detail::ScanStatus status;
        std::vector<detail::QrRead> found = qr_found(img, o.fast, 1, status);
        if (found.empty()) {
            if (status.unsupported) {
                return unexpected(error(errc::unsupported, 0, "qr: Hanzi mode (GB 2312) is not read yet"));
            }
            if (status.damaged) {
                return unexpected(error(errc::checksum, 0, "qr: a QR code past its error correction"));
            }
            return unexpected(error(errc::not_found, 0, "qr: no QR code in the image"));
        }
        return _of(std::move(found.front()));
    }

    vector<qr> qr::read_all(const image& img, const read_options& o) {
        detail::ScanStatus status;
        std::vector<detail::QrRead> found = qr_found(img, o.fast, 0, status);
        detail::scan_reading_order(found);
        vector<qr> out;
        out.reserve(found.size());
        for (auto& f : found) {
            out.push_back(_of(std::move(f)));
        }
        return out;
    }

    auto qr::text() const -> string {
        return string(_s->text.data(), _s->text.size());
    }

    auto qr::data() const -> vector<byte> {
        vector<byte> out;
        out.reserve(_s->data.size());
        for (char c : _s->data) {
            out.push_back(byte(uint8_t(c)));
        }
        return out;
    }

    auto qr::corners() const noexcept -> array<math::point, 4> {
        const double* c = _s->corners;
        if (!_s->read) {
            const float n = float(_s->symbol.size);
            return {math::point(0, 0), math::point(n, 0), math::point(n, n), math::point(0, n)};
        }
        return {math::point(float(c[0]), float(c[1])), math::point(float(c[2]), float(c[3])), math::point(float(c[4]), float(c[5])),
                math::point(float(c[6]), float(c[7]))};
    }

    bool qr::gs1() const noexcept {
        return _s->gs1;
    }

    auto qr::part() const -> optional<structured_append> {
        if (!_s->has_part) {
            return nullopt;
        }
        return structured_append{_s->part_index, _s->part_count, string(_s->part_id.data(), _s->part_id.size())};
    }

    bool qr::micro() const noexcept {
        return _s->symbol.micro;
    }

    uint32_t qr::size() const noexcept {
        return uint32_t(_s->symbol.size);
    }

    int qr::version() const noexcept {
        return _s->symbol.version;
    }

    auto qr::correction() const noexcept -> level {
        return _s->symbol.level;
    }

    int qr::mask() const noexcept {
        return _s->symbol.mask;
    }

    bool qr::dark(uint32_t x, uint32_t y) const {
        if (x >= size() || y >= size()) {
            throw out_of_range("sgcl::codec::qr::dark: a module past the symbol");
        }
        return _s->symbol.at(int(x), int(y)) != 0;
    }

    auto qr::to_image(uint32_t scale, uint32_t border) const -> image {
        if (scale == 0) {
            throw invalid_argument("sgcl::codec::qr::to_image: a scale of 0");
        }
        const uint64_t side = (uint64_t(size()) + 2 * uint64_t(border)) * scale;
        if (side > 0x7FFFFFFF) {
            throw length_error("sgcl::codec::qr::to_image: larger than an image holds");
        }
        image out(uint32_t(side), uint32_t(side), pixel_format::gray8);
        const auto& sym = _s->symbol;
        std::vector<uint8_t> row(static_cast<size_t>(side));
        for (uint32_t my = 0; my < uint32_t(side / scale); ++my) {
            std::fill(row.begin(), row.end(), uint8_t(255));
            if (my >= border && my < border + size()) {
                for (uint32_t mx = 0; mx < size(); ++mx) {
                    if (sym.at(int(mx), int(my - border))) {
                        std::fill_n(row.begin() + ptrdiff_t((mx + border) * scale), scale, uint8_t(0));
                    }
                }
            }
            for (uint32_t k = 0; k < scale; ++k) {
                sgcl::detail::copy_bytes(out.row(my * scale + k).data(), row.data(), row.size());
            }
        }
        return out;
    }

    auto qr::to_svg(uint32_t border) const -> string {
        const uint64_t side = uint64_t(size()) + 2 * uint64_t(border);
        const auto& sym = _s->symbol;
        // made once at a bound of its size: the head and the tail, and a
        // dark run at most every other module of a row, each
        // "M<x> <y>h<n>v1h-<n>z" of at most its numbers' digits
        const size_t run = 8 + 2 * detail::svg_digits(side) + 2 * detail::svg_digits(uint64_t(sym.size));
        sgcl::detail::StringBuilder out;
        out.reserve(detail::SvgHeadAndTail + size_t(sym.size) * ((size_t(sym.size) + 1) / 2) * run);
        detail::svg_head(out, side, side);
        for (int y = 0; y < sym.size; ++y) {
            for (int x = 0; x < sym.size;) {
                if (!sym.at(x, y)) {
                    ++x;
                    continue;
                }
                int end = x;
                while (end < sym.size && sym.at(end, y)) {
                    ++end;
                }
                detail::svg_run(out, uint64_t(x) + border, uint64_t(y) + border, uint32_t(end - x), 1);
                x = end;
            }
        }
        out.append("\"/></svg>\n");
        return out.finish();
    }

    qr::qr(detail::QrSymbol&& sym)
    : _s(make_tracked<detail::QrState>()) {
        _s->symbol = std::move(sym);
        _s->note();
    }
}
