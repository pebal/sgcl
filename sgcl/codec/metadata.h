//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/codec/error.h>
#include <sgcl/codec/options.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/reader.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>

#include <cstdint>

namespace sgcl::inline v1::codec::detail {
    // What metadata holds: the raw blocks and every field read, the
    // EXIF's first and the XMP's where EXIF has none
    struct MetadataState;   // src/codec/metadata_state.h (the library's alone)
    // A date and a time as a file writes it, before a zone is chosen
    struct MetaStamp;       // src/codec/detail/metadata_reader.h (the library's)
}

namespace sgcl::inline v1::codec {
    // Where a photo was taken (metadata::location)
    struct location {
        double latitude = 0;          // degrees, north positive
        double longitude = 0;         // degrees, east positive
        optional<double> altitude;    // meters above sea level, negative below
    };
}

namespace sgcl::inline v1::codec {
    // What a file says about its picture, typed: EXIF (IFD0, the Exif IFD
    // and the GPS IFD of CIPA DC-008) and XMP (the tiff, exif, exifEX,
    // aux, xmp, photoshop and dc namespaces), read from JPEG, PNG, WebP,
    // TIFF, HEIF and AVIF without decoding their pixels, or from an
    // image's EXIF block. Each field is EXIF's where EXIF has it and
    // XMP's otherwise; absent (nullopt) where neither has it, or has it
    // in a form that does not read.
    //
    //     codec::metadata m = codec::metadata::load("photo.jpg").value();
    //     if (auto taken = m.date_time_original()) { ... }
    //     if (auto place = m.location()) { place->latitude ... }
    //
    // A handle of one tracked word: a copy shares the fields, which never
    // change once read.
    class metadata {
    public:
        // Nothing known: every field absent
        SGCL_API metadata();

        // The metadata of a file in memory, of any format the module
        // sniffs (none for GIF, BMP, ICO, QOI and the Netpbm formats);
        // errc::unsupported for bytes of no format the module reads,
        // errc::too_large for an EXIF block or an XMP packet past
        // l.max_metadata
        SGCL_API static expected<metadata, error> read(span<const byte> file, const limits& l = {}) noexcept;

        // The file from a stream: JPEG, PNG and WebP keep only the parts that
        // can hold metadata, any other format is read to its end first (a
        // TIFF's or a HEIF's metadata lies anywhere in it); errc::too_large
        // for a stream longer than eight bytes a pixel of l.max_pixels and
        // 64 MB
        SGCL_API static expected<metadata, error> read(const io::reader& in, const limits& l = {});

        // The file at path: errc::io when it does not read
        SGCL_API static expected<metadata, error> load(string_view path, const limits& l = {});

        // From an EXIF block as image::exif() holds it (the TIFF
        // structure, from its byte-order mark) and an XMP packet
        SGCL_API static metadata from_exif(span<const byte> exif, const string& xmp = {}) noexcept;

        // The camera and the picture, each the text the metadata keeps (a
        // reference into its state, valid while the metadata or a copy of
        // it lives; a copy of the result shares the text)
        SGCL_API const optional<string>& make() const noexcept;

        SGCL_API const optional<string>& model() const noexcept;

        SGCL_API const optional<string>& lens_make() const noexcept;

        SGCL_API const optional<string>& lens_model() const noexcept;

        SGCL_API const optional<string>& software() const noexcept;

        SGCL_API const optional<string>& artist() const noexcept;

        SGCL_API const optional<string>& copyright() const noexcept;

        SGCL_API const optional<string>& description() const noexcept;

        // When: in a fixed zone of the file's offset, or, for a time the
        // file gives without one, a time of z (UTC unless another is)
        SGCL_API optional<time::datetime> date_time_original(const time::zone& z = time::zone::utc()) const;

        SGCL_API optional<time::datetime> date_time_digitized(const time::zone& z = time::zone::utc()) const;

        SGCL_API optional<time::datetime> date_time(const time::zone& z = time::zone::utc()) const;

        // Exposure
        SGCL_API optional<double> exposure_time() const noexcept;

        SGCL_API optional<double> f_number() const noexcept;

        SGCL_API optional<uint32_t> iso() const noexcept;

        SGCL_API optional<double> exposure_bias() const noexcept;

        SGCL_API optional<double> focal_length() const noexcept;

        SGCL_API optional<uint32_t> focal_length_35mm() const noexcept;

        SGCL_API optional<bool> flash_fired() const noexcept;

        // Where, and the time of the GPS fix (UTC)
        SGCL_API optional<codec::location> location() const noexcept;

        SGCL_API optional<time::datetime> gps_time() const;

        // The image as the metadata describes it
        SGCL_API unsigned orientation() const noexcept;

        SGCL_API optional<uint32_t> width() const noexcept;

        SGCL_API optional<uint32_t> height() const noexcept;

        SGCL_API optional<int> rating() const noexcept;

        // The blocks as the file holds them; xmp() the packet the metadata
        // keeps, valid while the metadata or a copy of it lives
        SGCL_API slice<const byte> exif() const noexcept;

        SGCL_API const string& xmp() const noexcept;

    private:
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT metadata(sgcl::detail::FromWord, const tracked_ptr<detail::MetadataState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::MetadataState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::MetadataState>& _handle_word() const noexcept {
            return _s;
        }

        SGCL_API static optional<time::datetime> _at(const optional<detail::MetaStamp>& t, const time::zone& z);

        tracked_ptr<detail::MetadataState> _s;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::codec::metadata) == 8);
    static_assert(alignof(sgcl::codec::metadata) == 8);
}
#endif
// ABI layout end
