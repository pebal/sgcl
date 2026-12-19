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

#include <cstdint>

namespace sgcl::inline v1::codec {
    namespace detail {
        struct QrState;   // src/codec/qr_state.h (the library's alone)
        class QrSymbol;   // src/codec/detail/qr_encoder.h (the library's)
        struct QrRead;    // src/codec/detail/qr_decoder.h (the library's)

        // (values only ever appended; detection: Micro QR M1's error detection alone)
        enum class QrLevel : uint8_t { low, medium, quartile, high, detection };

        struct QrOptions {
            QrLevel level = QrLevel::medium;
            int min_version = 1;
            int max_version = 40;
            int mask = -1;
            bool boost_level = true;
            bool kanji = true;
            bool eci = true;
            bool micro = false;   // a Micro QR symbol, M1..M4 (versions 1..4)
        };

        // How qr::read looks: `fast` takes the first pass only (the local
        // threshold at full size, both polarities), for a camera's frames
        struct QrReadOptions {
            bool fast = false;
        };

        // The characters of a text: code points of UTF-8, or each byte one
        // character when the text is not UTF-8
    }

    // A QR code (ISO/IEC 18004:2015, Model 2): the data in the fewest bits
    // of the four modes, the smallest symbol that holds it at the level of
    // error correction asked, the mask of least penalty; its modules,
    // drawn into an image or written as SVG. And read: the QR codes of an
    // image, photographed or drawn, with their message and corners; Micro
    // QR (M1..M4) made and read alike.
    //
    //     codec::qr::encode("https://example.com")->to_image().save("qr.png");
    //
    // A handle of one tracked word: a copy shares the modules, which never
    // change once made.
    class qr {
    public:
        using families = sgcl::families<family::symbol>;

        using level = detail::QrLevel;
        using options = detail::QrOptions;
        using read_options = detail::QrReadOptions;

        // A text, UTF-8: cut into numeric, alphanumeric, byte and Kanji
        // segments for the fewest bits, an ECI of UTF-8 in front when a
        // byte segment holds what is not ASCII; errc::too_large when a
        // symbol of max_version does not hold it. invalid_argument for
        // options outside their ranges. A text (a literal, a pointer, a
        // string, a text slice, a std::string, a view) is read through its
        // view, bytes through the span below: no argument converts to both
        // (DESIGN 966)
        SGCL_API static expected<qr, error> encode(string_view text, const options& o = {});

        // Bytes as they are, in one byte segment
        SGCL_API static expected<qr, error> encode(span<const byte> data, const options& o = {});

        // The QR code nearest the image's centre, read: its message, its
        // version, level and mask, its modules as written, its corners.
        // Any pixel format, a transparent pixel light; turned, tilted,
        // mirrored, light on dark. errc::not_found when no QR code is there,
        // errc::checksum when one is and its error correction fails,
        // errc::unsupported for a symbol of Hanzi mode
        SGCL_API static expected<qr, error> read(const image& img, const read_options& o = {});

        // Every QR code of the image, in reading order (top to bottom, then
        // left to right); none, empty. Symbols past their correction are
        // left out
        SGCL_API static vector<qr> read_all(const image& img, const read_options& o = {});

        // The message as UTF-8: each segment by its ECI (bytes without one
        // UTF-8 when they are, else ISO-8859-1), Kanji as its characters,
        // GS1 element strings as "(01)…(17)…"; of a symbol made, the text
        // given (or the bytes)
        SGCL_API string text() const;

        // The message's bytes as the symbol carries them: byte segments
        // raw, Kanji as Shift JIS pairs, FNC1 as GS (0x1D); of a symbol made,
        // the bytes it was made of
        SGCL_API vector<byte> data() const;

        // Where the symbol is: its top left, top right, bottom right and
        // bottom left as written (turned with it), in the image's pixels;
        // of a symbol made, in modules: (0, 0) … (size, size)
        SGCL_API array<math::point, 4> corners() const noexcept;

        // FNC1 in the first position: GS1 data (false for a symbol made)
        SGCL_API bool gs1() const noexcept;

        // The symbol's structured append; none for one not in a sequence
        // (and for a symbol made: the writer makes none)
        SGCL_API optional<structured_append> part() const;

        // Modules a side: 17 + 4 · version (Micro QR: 9 + 2 · version)
        SGCL_API uint32_t size() const noexcept;

        SGCL_API int version() const noexcept;

        // A Micro QR symbol (M1..M4: version() 1..4)
        SGCL_API bool micro() const noexcept;

        // The level written: the one asked, or higher where boost_level
        // found room for it
        SGCL_API level correction() const noexcept;

        SGCL_API int mask() const noexcept;

        // Whether the module at column x, row y is dark
        SGCL_API bool dark(uint32_t x, uint32_t y) const;

        // The symbol as gray8, each module scale × scale pixels, dark 0 and
        // light 255, with a light border of `border` modules (the quiet zone
        // the standard asks for is 4). invalid_argument for a scale of 0
        SGCL_API image to_image(uint32_t scale = 8, uint32_t border = 4) const;

        // The symbol as SVG: a light square and one path of the dark
        // modules, a row's run of them a rectangle, one unit a module
        SGCL_API string to_svg(uint32_t border = 4) const;

    private:
        friend struct sgcl::detail::HandleWord;

        SGCL_API explicit qr(detail::QrSymbol&& sym);

        // A symbol read: its symbol and what reading found of it
        SGCL_API static qr _of(detail::QrRead&& r);

        SGCL_INLINE_HOT qr(sgcl::detail::FromWord, const tracked_ptr<detail::QrState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::QrState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::QrState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::QrState> _s;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::codec::qr) == 8);
    static_assert(alignof(sgcl::codec::qr) == 8);
}
#endif
// ABI layout end
