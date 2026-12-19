//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/codec/barcode.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/barcode.h>
#include <sgcl/codec/error.h>
#include <sgcl/codec/image.h>
#include <sgcl/codec/pixels.h>
#include <sgcl/codec/structured_append.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/math/geometry.h>
#include <src/codec/barcode_state.h>
#include <src/codec/detail/aztec.h>
#include <src/codec/detail/barcode_linear.h>
#include <src/codec/detail/barcode_more.h>
#include <src/codec/detail/barcode_reader.h>
#include <src/codec/detail/databar.h>
#include <src/codec/detail/datamatrix.h>
#include <src/codec/detail/linear_decoder.h>
#include <src/codec/detail/pdf417.h>
#include <src/codec/detail/scan_found.h>
#include <src/codec/detail/scan_image.h>
#include <src/codec/detail/svg.h>
#include <src/core/detail/string_builder.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace sgcl::inline v1::codec {
    auto barcode::type() const noexcept -> kind {
        return _s->kind;
    }

    uint32_t barcode::width() const noexcept {
        return _s->width;
    }

    uint32_t barcode::height() const noexcept {
        return _s->height;
    }

    bool barcode::linear() const noexcept {
        return _s->bar_height != 0;
    }

    bool barcode::dark(uint32_t x, uint32_t y) const {
        if (x >= width() || y >= height()) {
            throw out_of_range("sgcl::codec::barcode::dark: a module past the symbol");
        }
        return _s->modules[size_t(y) * width() + x] != 0;
    }

    uint32_t barcode::quiet_zone() const noexcept {
        return _s->quiet;
    }

    auto barcode::text() const -> string {
        return _s->text;
    }

    auto barcode::to_image(uint32_t scale, uint32_t border, uint32_t bar_height) const -> image {
        if (scale == 0) {
            throw invalid_argument("sgcl::codec::barcode::to_image: a scale of 0");
        }
        const auto& sym = *_s;
        const uint64_t rows = linear() ? (bar_height ? bar_height : sym.bar_height) : sym.height;
        const uint64_t w = (uint64_t(sym.width) + 2 * uint64_t(border)) * scale, h = (rows + 2 * uint64_t(border)) * scale;
        if (w > 0x7FFFFFFF || h > 0x7FFFFFFF) {
            throw length_error("sgcl::codec::barcode::to_image: larger than an image holds");
        }
        image out(uint32_t(w), uint32_t(h), pixel_format::gray8);
        // a row of pixels made once for each row of modules (once for a
        // linear symbol, whose rows are its one row), its dark runs
        // filled whole, then copied to its pixel rows; the border's rows
        // one light row
        std::vector<uint8_t> row(static_cast<size_t>(w)), light(static_cast<size_t>(w), uint8_t(255));
        auto make = [&](uint32_t sy) {
            std::fill(row.begin(), row.end(), uint8_t(255));
            const uint8_t* m = sym.modules.data() + size_t(sy) * sym.width;
            for (uint32_t mx = 0; mx < sym.width;) {
                if (!m[mx]) {
                    ++mx;
                    continue;
                }
                uint32_t end = mx;
                while (end < sym.width && m[end]) {
                    ++end;
                }
                std::fill_n(row.begin() + ptrdiff_t((uint64_t(mx) + border) * scale), size_t(end - mx) * scale, uint8_t(0));
                mx = end;
            }
        };
        if (linear()) {
            make(0);
        }
        for (uint64_t my = 0; my < rows + 2 * uint64_t(border); ++my) {
            const bool inside = my >= border && my < border + rows;
            if (inside && !linear()) {
                make(uint32_t(my - border));
            }
            const uint8_t* src = inside ? row.data() : light.data();
            for (uint32_t k = 0; k < scale; ++k) {
                sgcl::detail::copy_bytes(out.row(uint32_t(my * scale + k)).data(), src, size_t(w));
            }
        }
        return out;
    }

    auto barcode::to_svg(uint32_t border, uint32_t bar_height) const -> string {
        const auto& sym = *_s;
        const uint64_t rows = linear() ? (bar_height ? bar_height : sym.bar_height) : sym.height;
        const uint64_t w = uint64_t(sym.width) + 2 * uint64_t(border), h = rows + 2 * uint64_t(border);
        const uint32_t drawn = linear() ? 1 : sym.height;
        const uint64_t tall = linear() ? rows : 1;
        // made once at a bound of its size: the head and the tail, and a
        // dark run at most every other module of a row drawn, each
        // "M<x> <y>h<n>v<tall>h-<n>z" of at most its numbers' digits
        const size_t run = 7 + detail::svg_digits(w) + detail::svg_digits(h) + 2 * detail::svg_digits(sym.width) + detail::svg_digits(tall);
        sgcl::detail::StringBuilder out;
        out.reserve(detail::SvgHeadAndTail + size_t(drawn) * ((size_t(sym.width) + 1) / 2) * run);
        detail::svg_head(out, w, h);
        for (uint32_t y = 0; y < drawn; ++y) {
            const uint8_t* m = sym.modules.data() + size_t(y) * sym.width;
            for (uint32_t x = 0; x < sym.width;) {
                if (!m[x]) {
                    ++x;
                    continue;
                }
                uint32_t end = x;
                while (end < sym.width && m[end]) {
                    ++end;
                }
                detail::svg_run(out, uint64_t(x) + border, uint64_t(y) + border, end - x, tall);
                x = end;
            }
        }
        out.append("\"/></svg>\n");
        return out.finish();
    }

    expected<barcode, error> barcode::_made(expected<detail::BarcodeSymbol, error>&& r) {
        if (!r) {
            return unexpected(r.error());
        }
        return barcode(std::move(*r));
    }

    // A symbol made with an add-on after it
    static expected<detail::BarcodeSymbol, error> with_add_on(expected<detail::BarcodeSymbol, error>&& r, string_view add_on) {
        if (!r) {
            return r;
        }
        auto added = detail::ean_add_on(*r, add_on);
        if (!added) {
            return unexpected(added.error());
        }
        return r;
    }

    // The kinds a reading looks for, one bit each, checked once a call: a
    // value past the last kind would shift a bit past the word's 64
    static detail::LinearKinds kinds_of(const barcode::read_options& o) {
        if (o.kinds.empty()) {
            return ~detail::LinearKinds(0);
        }
        detail::LinearKinds k = 0;
        for (barcode::kind t : o.kinds) {
            if (unsigned(t) > unsigned(barcode::kind::databar_expanded)) {
                throw invalid_argument("sgcl::codec::barcode::read: a kind outside barcode::kind");
            }
            k |= detail::linear_bit(t);
        }
        return k;
    }

    static std::vector<detail::BarcodeRead> barcodes_found(const image& img, const barcode::read_options& o, detail::ScanStatus& status) {
        const detail::ScanLuma luma = detail::scan_luma(img);
        return detail::barcode_read(luma, kinds_of(o), o.code39, o.fast, 0, status);
    }

    barcode barcode::_of(detail::BarcodeRead&& r) {
        barcode b(std::move(r.symbol));
        auto& s = *b._s;
        const std::string text = r.found.text(), data = r.found.data();
        s.text = string(text.data(), text.size());
        s.data = string(data.data(), data.size());
        s.gs1 = r.found.gs1;
        s.read = true;
        s.has_part = r.found.has_part;
        s.part_index = r.found.part_index;
        s.part_count = r.found.part_count;
        s.part_id = std::move(r.found.part_id);
        for (int i = 0; i < 4; ++i) {
            s.corners[2 * i] = r.found.corners[i].x;
            s.corners[2 * i + 1] = r.found.corners[i].y;
        }
        return b;
    }

    expected<barcode, error> barcode::read(const image& img, const read_options& o) {
        detail::ScanStatus status;
        std::vector<detail::BarcodeRead> found = barcodes_found(img, o, status);
        if (found.empty()) {
            if (status.damaged) {
                return unexpected(error(errc::checksum, 0, "barcode: a symbol past its error correction"));
            }
            return unexpected(error(errc::not_found, 0, "barcode: no barcode in the image"));
        }
        detail::scan_centre_first(found, double(img.width()), double(img.height()));
        return _of(std::move(found.front()));
    }

    vector<barcode> barcode::read_all(const image& img, const read_options& o) {
        detail::ScanStatus status;
        std::vector<detail::BarcodeRead> found = barcodes_found(img, o, status);
        detail::scan_reading_order(found);
        vector<barcode> out;
        out.reserve(found.size());
        for (auto& f : found) {
            out.push_back(_of(std::move(f)));
        }
        return out;
    }

    auto barcode::data() const -> vector<byte> {
        const string& d = _s->data;
        vector<byte> out;
        out.reserve(d.size());
        for (char c : d) {
            out.push_back(byte(uint8_t(c)));
        }
        return out;
    }

    auto barcode::corners() const noexcept -> array<math::point, 4> {
        const double* c = _s->corners;
        if (!_s->read) {
            const float w = float(_s->width), h = float(_s->height);
            return {math::point(0, 0), math::point(w, 0), math::point(w, h), math::point(0, h)};
        }
        return {math::point(float(c[0]), float(c[1])), math::point(float(c[2]), float(c[3])), math::point(float(c[4]), float(c[5])),
                math::point(float(c[6]), float(c[7]))};
    }

    auto barcode::add_on() const -> string {
        return string(_s->add_on.data(), _s->add_on.size());
    }

    bool barcode::gs1() const noexcept {
        return _s->gs1;
    }

    auto barcode::part() const -> optional<structured_append> {
        if (!_s->has_part) {
            return nullopt;
        }
        return structured_append{_s->part_index, _s->part_count, string(_s->part_id.data(), _s->part_id.size())};
    }

    expected<barcode, error> barcode::gs1_datamatrix(string_view text) {
        return _made(detail::datamatrix_gs1_encode(text));
    }

    expected<barcode, error> barcode::ean13(string_view digits, string_view add_on) {
        return _made(with_add_on(detail::ean13_encode(digits), add_on));
    }

    expected<barcode, error> barcode::upca(string_view digits, string_view add_on) {
        return _made(with_add_on(detail::upca_encode(digits), add_on));
    }

    expected<barcode, error> barcode::upce(string_view digits, string_view add_on) {
        return _made(with_add_on(detail::upce_encode(digits), add_on));
    }

    expected<barcode, error> barcode::code39(string_view text, const code39_options& o) {
        return _made(detail::code39_encode(text, o));
    }

    expected<barcode, error> barcode::code93(string_view text) {
        return _made(detail::code93_encode(text));
    }

    expected<barcode, error> barcode::codabar(string_view text) {
        return _made(detail::codabar_encode(text));
    }

    expected<barcode, error> barcode::databar(string_view gtin, const databar_options& o) {
        return _made(detail::databar_encode(gtin, o));
    }

    expected<barcode, error> barcode::databar_expanded(string_view text, const databar_expanded_options& o) {
        return _made(detail::databar_expanded_encode(text, o));
    }

    expected<barcode, error> barcode::_aztec(const std::vector<uint8_t>& data, const aztec_options& o, std::string text) {
        if (o.correction < 5 || o.correction > 95) {
            throw invalid_argument("sgcl::codec::barcode::aztec: a correction outside 5..95");
        }
        return _made(detail::aztec_encode(data, o, std::move(text)));
    }

    expected<barcode, error> barcode::_pdf417(const std::vector<uint8_t>& data, const pdf417_options& o, std::string text) {
        if (o.level < -1 || o.level > 8) {
            throw invalid_argument("sgcl::codec::barcode::pdf417: a level outside -1..8");
        }
        if (o.columns > 30) {
            throw invalid_argument("sgcl::codec::barcode::pdf417: more than 30 columns");
        }
        return _made(detail::pdf417_encode(data, o, std::move(text)));
    }

    // The plain symbol a writer or the reader built, copied in once: its
    // modules at their exact count, its text, its data (a symbol made of
    // text carries the text itself: the same string)
    barcode::barcode(detail::BarcodeSymbol&& sym)
    : _s(make_tracked<detail::BarcodeState>()) {
        auto& s = *_s;
        s.kind = sym.kind;
        s.width = sym.width;
        s.height = sym.height;
        s.quiet = sym.quiet;
        s.bar_height = sym.bar_height;
        s.gs1 = sym.gs1;
        s.modules = vector<uint8_t>(sym.modules.data(), sym.modules.data() + sym.modules.size());
        s.text = string(sym.text.data(), sym.text.size());
        s.data = sym.data.empty() ? s.text : string(sym.data.data(), sym.data.size());
        s.add_on = std::move(sym.add_on);
    }
}

namespace sgcl::inline v1::codec {
    expected<barcode, error> barcode::code128(string_view text) {
        return _made(detail::code128_encode(text));
    }
}

namespace sgcl::inline v1::codec {
    expected<barcode, error> barcode::gs1_128(string_view text) {
        return _made(detail::gs1_128_encode(text));
    }
}

namespace sgcl::inline v1::codec {
    expected<barcode, error> barcode::ean13(string_view digits) {
        return _made(detail::ean13_encode(digits));
    }
}

namespace sgcl::inline v1::codec {
    expected<barcode, error> barcode::ean8(string_view digits) {
        return _made(detail::ean8_encode(digits));
    }
}

namespace sgcl::inline v1::codec {
    expected<barcode, error> barcode::upca(string_view digits) {
        return _made(detail::upca_encode(digits));
    }
}

namespace sgcl::inline v1::codec {
    expected<barcode, error> barcode::upce(string_view digits) {
        return _made(detail::upce_encode(digits));
    }
}

namespace sgcl::inline v1::codec {
    expected<barcode, error> barcode::itf(string_view digits) {
        return _made(detail::itf_encode(digits));
    }
}

namespace sgcl::inline v1::codec {
    expected<barcode, error> barcode::datamatrix(string_view text) {
        if (text.size() > detail::DataMatrixMostBytes) {   // before the copy (DESIGN 1009)
            return unexpected(detail::datamatrix_too_large());
        }
        return _made(detail::datamatrix_encode(std::string(text)));
    }
}

namespace sgcl::inline v1::codec {
    expected<barcode, error> barcode::datamatrix(span<const byte> data) {
        if (data.size() > detail::DataMatrixMostBytes) {   // before the copy (DESIGN 1009)
            return unexpected(detail::datamatrix_too_large());
        }
        return _made(detail::datamatrix_encode(std::string(reinterpret_cast<const char*>(data.data()), data.size())));
    }
}

namespace sgcl::inline v1::codec {
    expected<barcode, error> barcode::aztec(string_view text, const aztec_options& o) {
        return _aztec(std::vector<uint8_t>(text.begin(), text.end()), o, std::string(text));
    }
}

namespace sgcl::inline v1::codec {
    expected<barcode, error> barcode::aztec(span<const byte> data, const aztec_options& o) {
        const auto* p = reinterpret_cast<const uint8_t*>(data.data());
        return _aztec(std::vector<uint8_t>(p, p + data.size()), o, std::string(reinterpret_cast<const char*>(p), data.size()));
    }
}

namespace sgcl::inline v1::codec {
    expected<barcode, error> barcode::pdf417(string_view text, const pdf417_options& o) {
        return _pdf417(std::vector<uint8_t>(text.begin(), text.end()), o, std::string(text));
    }
}

namespace sgcl::inline v1::codec {
    expected<barcode, error> barcode::pdf417(span<const byte> data, const pdf417_options& o) {
        const auto* p = reinterpret_cast<const uint8_t*>(data.data());
        return _pdf417(std::vector<uint8_t>(p, p + data.size()), o, std::string(reinterpret_cast<const char*>(p), data.size()));
    }
}
