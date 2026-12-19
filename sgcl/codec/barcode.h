//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/codec/error.h>
#include <sgcl/codec/image.h>
#include <sgcl/codec/family.h>
#include <sgcl/codec/structured_append.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/math/geometry.h>

#include <concepts>
#include <cstdint>
#include <string>
#include <vector>

namespace sgcl::inline v1::codec {
    namespace detail {
        struct BarcodeState;   // src/codec/barcode_state.h (the library's alone)
        struct BarcodeSymbol;  // src/codec/detail/barcode_linear.h (the library's)
        struct BarcodeRead;    // src/codec/detail/scan_found.h (the library's)

        // (values only ever appended: the public API is frozen from 1.0.0)
        enum class BarcodeKind : uint8_t {
            code128, gs1_128, ean13, ean8, upca, upce, itf, datamatrix, aztec, pdf417,
            code39, code93, codabar, databar, databar_expanded
        };

        struct AztecOptions {
            int correction = 23;   // percent of the codewords for error correction, 5..95 (3 more always)
            bool compact = true;   // allow the compact form (1..4 layers)
        };

        struct Pdf417Options {
            int level = -1;          // error correction 0..8; -1 the standard's recommendation for the data's size
            uint32_t columns = 0;    // data columns 1..30; 0 chosen for a symbol about three times as wide as tall
            bool compact = false;    // compact (truncated) PDF417
        };

        struct Code39Options {
            bool check = false;        // the mod 43 check character
            bool full_ascii = false;   // ASCII 0..127 by shift pairs
        };

        struct DataBarOptions {
            bool stacked = false;     // two rows
            bool truncated = false;   // 13 modules tall (with stacked: Stacked, else Stacked Omnidirectional)
        };

        struct DataBarExpandedOptions {
            uint32_t segments = 0;    // segments a row (2..20, even): Expanded Stacked; 0 one row
        };

        // How barcode::read looks: the kinds (none: every one), `fast` the
        // first pass only (camera frames), how a Code 39 symbol is read (its
        // check, full ASCII)
        struct BarcodeReadOptions {
            vector<BarcodeKind> kinds;
            bool fast = false;
            Code39Options code39;
        };

        // How barcode::to_image draws, by name, in the order of the
        // positional to_image(): the pixels of a module, the light border in
        // modules (unset: the symbology's quiet zone), a linear symbol's bars
        // in modules (0: the nominal height). Outside the class, as the
        // other options, so that `= {}` of to_image can use its defaults
        struct BarcodeImageOptions {
            uint32_t scale = 2;
            optional<uint32_t> border;
            uint32_t bar_height = 0;
        };
    }

    // A barcode: the linear symbologies of shops and logistics (Code 128
    // and GS1-128, EAN-13, EAN-8, UPC-A, UPC-E with their add-ons,
    // Interleaved 2 of 5, Code 39, Code 93, Codabar, GS1 DataBar) and the
    // 2D ones of labels, tickets and cards (Data Matrix ECC 200, Aztec,
    // PDF417), made as modules, drawn into an image or written as SVG, and
    // read from images, photographed or drawn. QR codes are qr's.
    //
    //     codec::barcode::ean13("590123412345")->to_image(3).save("ean.png");
    //
    // A handle of one tracked word: a copy shares the modules, which never
    // change once made.
    class barcode {
    public:
        using families = sgcl::families<family::symbol>;

        using kind = detail::BarcodeKind;
        using aztec_options = detail::AztecOptions;
        using pdf417_options = detail::Pdf417Options;
        using image_options = detail::BarcodeImageOptions;
        using read_options = detail::BarcodeReadOptions;
        using code39_options = detail::Code39Options;
        using databar_options = detail::DataBarOptions;
        using databar_expanded_options = detail::DataBarExpandedOptions;

        // Code 128 of ASCII text (0..127), the code sets chosen for the
        // fewest characters; errc::invalid_argument past 127 or for no text
        SGCL_API static expected<barcode, error> code128(string_view text);

        // GS1-128: element strings as "(01)09501101530003(17)140704(10)AB-123",
        // FNC1 first and after each of a variable length but the last;
        // errc::invalid_argument for an AI of other than 2..4 digits, an
        // element of another length than its AI's, a character outside GS1's
        SGCL_API static expected<barcode, error> gs1_128(string_view text);

        // GS1 DataMatrix (medicine packs, the EU's FMD; part marking):
        // element strings as gs1_128 takes them, "(01)…(17)…(10)…(21)…",
        // FNC1 first and after each of a variable length but the last, in
        // the smallest square symbol; errc::invalid_argument for an AI of
        // other than 2..4 digits or an element of another length than its
        // AI's, errc::too_large past 144 × 144
        SGCL_API static expected<barcode, error> gs1_datamatrix(string_view text);

        // The barcode nearest the image's centre, read: every kind of
        // `kinds` (none: all of them), turned, tilted, light on dark; its
        // text, bytes, modules as written and corners. errc::not_found when
        // none is there, errc::checksum when a 2D symbol is and its error
        // correction fails. QR codes are qr::read's
        SGCL_API static expected<barcode, error> read(const image& img, const read_options& o = {});

        // Every barcode of the image of the kinds asked, in reading order
        // (top to bottom, then left to right); none, empty
        SGCL_API static vector<barcode> read_all(const image& img, const read_options& o = {});

        // EAN-13 of 12 digits (the check digit added) or 13 (it checked)
        SGCL_API static expected<barcode, error> ean13(string_view digits);

        // EAN-8 of 7 digits or 8
        SGCL_API static expected<barcode, error> ean8(string_view digits);

        // UPC-A of 11 digits or 12
        SGCL_API static expected<barcode, error> upca(string_view digits);

        // UPC-E of 6 digits (number system 0), 7 (the number system first)
        // or 8 (and the check digit last, checked)
        SGCL_API static expected<barcode, error> upce(string_view digits);

        // Interleaved 2 of 5 of an even number of digits, as given (ITF-14:
        // the 14 digits with their check)
        SGCL_API static expected<barcode, error> itf(string_view digits);

        // EAN-13 with an add-on of 2 or 5 digits (a magazine's issue, a
        // book's price) nine modules after it
        SGCL_API static expected<barcode, error> ean13(string_view digits, string_view add_on);

        // UPC-A with an add-on
        SGCL_API static expected<barcode, error> upca(string_view digits, string_view add_on);

        // UPC-E with an add-on
        SGCL_API static expected<barcode, error> upce(string_view digits, string_view add_on);

        // Code 39 (automotive, defence, health labels): digits, A–Z, space
        // and - . $ / + %, between its start and stop; o.check adds the mod
        // 43 check character, o.full_ascii takes any ASCII (as shift pairs,
        // which a reader set to full ASCII reads back); invalid_argument for
        // a character outside them
        SGCL_API static expected<barcode, error> code39(string_view text, const code39_options& o = {});

        // Code 93: any ASCII 0..127, its two check characters added
        SGCL_API static expected<barcode, error> code93(string_view text);

        // Codabar (libraries, blood banks, airbills): digits and - $ : / . +
        // between the start and stop letters A..D given at both ends
        // ("A40156B") or A and A
        SGCL_API static expected<barcode, error> codabar(string_view text);

        // GS1 DataBar Omnidirectional of a GTIN (13 digits, the check added;
        // 14, checked; or "(01)" and 14), as Truncated, Stacked or Stacked
        // Omnidirectional by o
        SGCL_API static expected<barcode, error> databar(string_view gtin, const databar_options& o = {});

        // GS1 DataBar Expanded of element strings as gs1_128 takes them (in
        // rows of o.segments: Expanded Stacked); errc::too_large past its 22
        // characters
        SGCL_API static expected<barcode, error> databar_expanded(string_view text, const databar_expanded_options& o = {});

        // Data Matrix ECC 200, the smallest square symbol; errc::too_large
        // past 144 × 144. A text (a literal, a pointer, a string, a text
        // slice, a std::string, a view) is read through its view, bytes
        // through the span: no argument converts to both, so each takes its
        // own form, and so for aztec and pdf417 (DESIGN 966)
        SGCL_API static expected<barcode, error> datamatrix(string_view text);

        SGCL_API static expected<barcode, error> datamatrix(span<const byte> data);

        // Aztec, compact or full, the smallest symbol that holds the data
        // with o.correction percent of check words and 3 more;
        // errc::too_large past 32 layers. invalid_argument for a correction
        // outside 5..95
        SGCL_API static expected<barcode, error> aztec(string_view text, const aztec_options& o = {});

        SGCL_API static expected<barcode, error> aztec(span<const byte> data, const aztec_options& o = {});

        // PDF417 (boarding passes, driving licences, shipping documents):
        // text, bytes and digits compacted, o.level's Reed–Solomon (the
        // standard's recommendation unless told), the columns asked or a
        // symbol about three times as wide as tall, each row three modules
        // tall; errc::too_large past 928 codewords or 90 rows.
        // invalid_argument for a level outside -1..8 or columns past 30
        SGCL_API static expected<barcode, error> pdf417(string_view text, const pdf417_options& o = {});

        SGCL_API static expected<barcode, error> pdf417(span<const byte> data, const pdf417_options& o = {});

        SGCL_API kind type() const noexcept;

        // Modules across, and down (1 for a linear symbol)
        SGCL_API uint32_t width() const noexcept;

        SGCL_API uint32_t height() const noexcept;

        SGCL_API bool linear() const noexcept;

        // Whether the module at column x, row y is dark (a bar of a linear
        // symbol: row 0); out_of_range past the symbol
        SGCL_API bool dark(uint32_t x, uint32_t y) const;

        // The light margin the symbology asks for, in modules
        SGCL_API uint32_t quiet_zone() const noexcept;

        // What a reader shows: the digits with their check, the data as given
        SGCL_API string text() const;

        // The bytes the symbol carries: Code 128's control characters and
        // bytes past 127, a 2D symbol's binary data, GS1's GS (0x1D)
        // between element strings; of a symbol made, the data it was made of
        SGCL_API vector<byte> data() const;

        // Where the symbol is: its corners as written (turned with it), in
        // the image's pixels; a linear symbol's the lines that read it, from
        // its first bar to its last. Of a symbol made, in modules: (0, 0)
        // … (width, height)
        SGCL_API array<math::point, 4> corners() const noexcept;

        // The add-on's digits of an EAN-13, UPC-A or UPC-E; empty without one
        SGCL_API string add_on() const;

        // GS1 data: GS1-128, DataBar, or a 2D symbol of FNC1 in the first position
        SGCL_API bool gs1() const noexcept;

        // The symbol's structured append (Data Matrix, Aztec, Macro PDF417);
        // none for one not in a sequence (and for a symbol made)
        SGCL_API optional<structured_append> part() const;

        // The symbol as gray8, each module scale × scale pixels, dark 0 and
        // light 255, the quiet zone round it; a linear symbol's bars its
        // symbology's nominal height (EAN-13 69 modules, Code 128 15% of its
        // length and 32 at least). Any integer, taken as uint32_t; a
        // template only so that to_image({}) is the one below: braces
        // deduce no integer, where a uint32_t parameter would take {} as a
        // scale of 0
        image to_image(std::integral auto scale) const {
            return to_image(uint32_t(scale), quiet_zone(), 0);
        }

        // to_image() with the options named:
        // to_image({.scale = 3, .bar_height = 20}); to_image() and
        // to_image({}) are scale 2, the quiet zone and the nominal height
        image to_image(const image_options& o = {}) const {
            return to_image(o.scale, o.border ? *o.border : quiet_zone(), o.bar_height);
        }

        // With a border of `border` modules and, for a linear symbol, bars of
        // bar_height modules (0: the nominal height). invalid_argument for a
        // scale of 0, length_error past what an image holds
        SGCL_API image to_image(uint32_t scale, uint32_t border, uint32_t bar_height = 0) const;

        // The symbol as SVG, one unit a module: a light rectangle and one
        // path of the dark runs of each row (of the bars of a linear one)
        string to_svg() const {
            return to_svg(quiet_zone(), 0);
        }

        SGCL_API string to_svg(uint32_t border, uint32_t bar_height = 0) const;

    private:
        friend struct sgcl::detail::HandleWord;

        SGCL_API static expected<barcode, error> _made(expected<detail::BarcodeSymbol, error>&& r);

        SGCL_API static expected<barcode, error> _aztec(const std::vector<uint8_t>& data, const aztec_options& o, std::string text);

        SGCL_API static expected<barcode, error> _pdf417(const std::vector<uint8_t>& data, const pdf417_options& o, std::string text);

        SGCL_API explicit barcode(detail::BarcodeSymbol&& sym);

        // A symbol read: its symbol and what reading found of it
        SGCL_API static barcode _of(detail::BarcodeRead&& r);

        SGCL_INLINE_HOT barcode(sgcl::detail::FromWord, const tracked_ptr<detail::BarcodeState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::BarcodeState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::BarcodeState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::BarcodeState> _s;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::codec::barcode) == 8);
    static_assert(alignof(sgcl::codec::barcode) == 8);
}
#endif
// ABI layout end
