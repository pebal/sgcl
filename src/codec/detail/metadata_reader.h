//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/codec/error.h>
#include <sgcl/codec/metadata.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/string.h>
#include <sgcl/encoding/xml.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

// The reading of a file's metadata (metadata.h): EXIF (CIPA DC-008, the
// TIFF structure of IFD0, the Exif IFD and the GPS IFD) and XMP (ISO
// 16684-1, RDF/XML in the namespaces of Adobe's XMP Specification Part 2:
// tiff, exif, exifEX, aux, xmp, photoshop, dc), found in the containers
// of JPEG, PNG, WebP, TIFF and HEIF without decoding their pixels.
//
// Lenient inside the blocks, as exiftool and ImageIO are: a field of a
// wrong type, a value past the block or an impossible date is absent, and
// the rest of the block is read. Lenient in the containers too: a file
// that breaks after its metadata gives what came before the break.
namespace sgcl::inline v1::codec {
    namespace detail {
        // A date and a time as a file writes it, before a zone is chosen
        struct MetaStamp {
            int year = 0;
            int month = 0;
            int day = 0;
            int hour = 0;
            int minute = 0;
            int second = 0;
            uint32_t nanoseconds = 0;
            bool has_offset = false;
            int32_t offset = 0;   // seconds east of UTC
        };

        // What metadata holds (sgcl/codec/metadata.h; the library's alone: DESIGN 571 point 2)
        struct MetadataState;

        // max_metadata and the 4 bytes of an EXIF item's offset ahead of
        // its block, saturated: a max_metadata of SIZE_MAX (no limit)
        // wrapped to 3 and refused every item
        SGCL_INLINE_HOT constexpr uint64_t meta_most(size_t max_metadata) noexcept {
            return max_metadata > SIZE_MAX - 4 ? UINT64_MAX : uint64_t(max_metadata) + 4;
        }

        // ---------------------------------------------------------------
        // Small readers of text

        SGCL_INLINE_HOT bool meta_digit(char c) noexcept {
            return c >= '0' && c <= '9';
        }

        // n digits at p as a number; false when one is not a digit
        SGCL_API bool meta_number(std::string_view s, size_t at, size_t n, int& out) noexcept;

        // A stamp whose fields make a date and a time of the calendar
        SGCL_API bool meta_plausible(const MetaStamp& t) noexcept;

        // An offset "+hh:mm", "-hh:mm" (EXIF's OffsetTime*, XMP's TZD
        // also "Z", "+hhmm" and "+hh"); false for anything else
        SGCL_API bool meta_offset(std::string_view s, int32_t& seconds) noexcept;

        // Digits of a fraction of a second, "123" as 123 000 000 ns; the
        // digits past nine dropped, anything else ending them
        SGCL_API uint32_t meta_fraction(std::string_view s) noexcept;

        // EXIF's "YYYY:MM:DD HH:MM:SS" (dashes taken for the colons of the
        // date, as some writers put them); blanks and zeros are absent
        SGCL_API optional<MetaStamp> meta_exif_stamp(std::string_view s) noexcept;

        // XMP's dates (ISO 8601 as XMP's Part 1 takes it): YYYY-MM-DD,
        // then THH:MM, :SS, .s and a TZD; a year or a month alone is too
        // little for a datetime and is absent
        SGCL_API optional<MetaStamp> meta_xmp_stamp(std::string_view s) noexcept;

        // A string as a file writes it: trailing NULs and spaces trimmed
        // (Make is often padded), bytes that are not UTF-8 taken as
        // Latin-1; empty is absent
        SGCL_API optional<string> meta_text(const uint8_t* p, size_t n) noexcept;

        // ---------------------------------------------------------------
        // EXIF: the TIFF structure

        class ExifReader {
        public:
            ExifReader(const uint8_t* p, size_t n, MetadataState& s) noexcept : _p(p), _n(n), _s(s) {
            }

            bool xmp_past_limit = false;   // tag 700 past limits.max_metadata

            // The block from its byte-order mark; with_xmp: tag 700 of
            // IFD0 read as an XMP packet too (a TIFF file's)
            SGCL_API void run(bool with_xmp, string* xmp, size_t max_xmp) noexcept;

        private:
            struct Entry {
                unsigned type;
                uint32_t count;
                uint64_t bytes;     // count × the type's size
                uint64_t at;        // where the value lies in the block
            };

            SGCL_INLINE_HOT uint32_t _u16(uint64_t at) const noexcept {
                return _little ? uint32_t(_p[at]) | uint32_t(_p[at + 1]) << 8 : uint32_t(_p[at]) << 8 | uint32_t(_p[at + 1]);
            }

            SGCL_INLINE_HOT uint32_t _u32(uint64_t at) const noexcept {
                return _little ? _u16(at) | _u16(at + 2) << 16 : _u16(at) << 16 | _u16(at + 2);
            }

            SGCL_API static unsigned _size(unsigned type) noexcept;

            // Each entry of the IFD at `at` whose value lies in the block
            template<class F>
            void _walk(uint64_t at, F&& f) noexcept {
                if (at < 8 || at + 2 > _n) {
                    return;
                }
                const uint32_t count = _u16(at);
                for (uint32_t i = 0; i < count; ++i) {
                    const uint64_t e = at + 2 + 12 * uint64_t(i);
                    if (e + 12 > _n) {
                        return;
                    }
                    Entry en;
                    en.type = _u16(e + 2);
                    en.count = _u32(e + 4);
                    const unsigned size = _size(en.type);
                    if (size == 0) {
                        continue;
                    }
                    en.bytes = uint64_t(en.count) * size;
                    en.at = en.bytes <= 4 ? e + 8 : _u32(e + 8);
                    if (en.at > _n || en.bytes > _n - en.at) {
                        continue;
                    }
                    f(_u16(e), en);
                }
            }

            // An IFD's offset: a LONG, an IFD (13) or a SHORT, as written
            SGCL_API uint64_t _pointer(const Entry& e) const noexcept;

            const uint8_t* _value(const Entry& e) const noexcept {
                return _p + e.at;
            }

            SGCL_API void _text(const Entry& e, optional<string>& out) noexcept;

            SGCL_API void _stamp(const Entry& e, optional<MetaStamp>& out) noexcept;

            // The i-th value as a number, of any numeric type; false for a
            // rational of denominator 0, or a type that is not one
            SGCL_API bool _number(const Entry& e, uint32_t i, double& v) const noexcept;

            SGCL_API void _real(const Entry& e, optional<double>& out, bool positive) const noexcept;

            SGCL_API void _whole(const Entry& e, optional<uint32_t>& out) const noexcept;

            SGCL_API static void _complete(optional<MetaStamp>& t, const optional<string>& offset, const optional<string>& sub) noexcept;

            // Degrees of three rationals: degrees, minutes, seconds
            SGCL_API bool _degrees(const Entry& e, double& out) const noexcept;

            SGCL_API void _gps(uint64_t at) noexcept;

            const uint8_t* _p;
            size_t _n;
            MetadataState& _s;
            bool _little = true;
            optional<uint32_t> _image_width, _image_height;
        };

        // ---------------------------------------------------------------
        // XMP: RDF/XML

        inline constexpr std::string_view XmpRdf = "http://www.w3.org/1999/02/22-rdf-syntax-ns#";
        inline constexpr std::string_view XmpTiff = "http://ns.adobe.com/tiff/1.0/";
        inline constexpr std::string_view XmpExif = "http://ns.adobe.com/exif/1.0/";
        inline constexpr std::string_view XmpExifEx = "http://cipa.jp/exif/1.0/";
        inline constexpr std::string_view XmpAux = "http://ns.adobe.com/exif/1.0/aux/";
        inline constexpr std::string_view XmpBasic = "http://ns.adobe.com/xap/1.0/";
        inline constexpr std::string_view XmpPhotoshop = "http://ns.adobe.com/photoshop/1.0/";
        inline constexpr std::string_view XmpDc = "http://purl.org/dc/elements/1.1/";

        // The properties read, by namespace and local name
        enum class XmpField : uint8_t {
            none, make, model, lens_make, lens_model, aux_lens, software, creator_tool, artist, copyright, description,
            date_original, date_created, date_digitized, create_date, date_time, modify_date, exposure_time, f_number,
            iso, sensitivity, exposure_bias, focal_length, focal_35mm, flash, width, height, image_width, image_height,
            orientation, gps_latitude, gps_longitude, gps_altitude, gps_altitude_ref, gps_time, rating, shutter, aperture
        };

        SGCL_API XmpField xmp_field(std::string_view ns, std::string_view local) noexcept;

        // The values of XMP's properties, as text, gathered before they
        // are typed (the order the packet gives them in does not matter)
        struct XmpValues {
            std::string v[size_t(XmpField::aperture) + 1];
            bool have[size_t(XmpField::aperture) + 1] = {};
            optional<bool> fired;

            void put(XmpField f, std::string_view text) {
                if (f == XmpField::none || have[size_t(f)]) {
                    return;
                }
                have[size_t(f)] = true;
                v[size_t(f)] = std::string(text);
            }
        };

        SGCL_INLINE_HOT std::string_view meta_view(const string& s) noexcept {
            return std::string_view(s.data(), s.size());
        }

        SGCL_INLINE_HOT std::string_view meta_local(std::string_view qname) noexcept {
            const size_t colon = qname.find(':');
            return colon == std::string_view::npos ? qname : qname.substr(colon + 1);
        }

        // The value of a property element: its text, or the items of an
        // rdf:Seq or rdf:Bag inside joined by "; " (as EXIF's Artist joins
        // several, and ImageIO joins dc:creator), or of an rdf:Alt the
        // x-default item (else the first)
        SGCL_API optional<string> xmp_value(const encoding::xml& e);

        // exif:Flash's field Fired, as an attribute or an element of the
        // structure, at any depth of it: an element's attributes, then its
        // element children in order, each a Fired or walked the same way,
        // depth first. The walk ends at the first Fired, and when a child's
        // walk ends with out.fired set (one set before the call too: then
        // the first children down alone are walked). A loop over a stack of
        // the elements open, not a call a level: a structure nests as deep
        // as the file says (DESIGN 545). The tree is immutable and e holds
        // it, so the stack points into its lists of children
        SGCL_API bool xmp_fired_attribute(const encoding::xml& e, XmpValues& out) noexcept;

        SGCL_API void xmp_fired(const encoding::xml& e, XmpValues& out);

        // Every rdf:Description of the tree, its properties as attributes
        // and as elements: an element's attributes when it is a
        // Description, then its element children in order, depth first; a
        // property element of a Description is read as a value and not
        // walked into. A loop over a stack of the elements open, as
        // xmp_fired's (DESIGN 545): every level xml::parse takes is walked
        // (its max_depth, 512 by default; the stack 32 bytes a level), where
        // the recursion before stopped silently past 64
        SGCL_API void xmp_walk(const encoding::xml& e, XmpValues& out);

        // "1/125", "0.008", "28/10"
        SGCL_API optional<double> xmp_real(std::string_view s) noexcept;

        // XMP's GPSCoordinate: "DDD,MM,SSk" or "DDD,MM.mmk", k one of
        // NSEW (Part 2, 1.2.7.4); a plain signed decimal too
        SGCL_API optional<double> xmp_coordinate(std::string_view s) noexcept;

        // The packet's properties into the fields EXIF left empty
        SGCL_API void xmp_read(const string& packet, MetadataState& s);

        // ---------------------------------------------------------------
        // The containers

        // What a container scan finds: the EXIF block (a range of the file
        // or bytes of its own) and the XMP packet
        struct MetaFound {
            const uint8_t* exif = nullptr;
            size_t exif_size = 0;
            bool exif_is_file = false;      // TIFF: the file is the structure
            std::vector<uint8_t> exif_own;  // an EXIF assembled from extents (HEIF)
            const uint8_t* xmp = nullptr;
            size_t xmp_size = 0;
            std::vector<uint8_t> xmp_own;   // an XMP assembled (HEIF) or decompressed (JPEG XL)
            string xmp_text;                // a PNG's compressed XMP, inflated once into its string (meta_inflate_text)
            bool past_limit = false;        // an item of HEIF past limits.max_metadata
        };

        SGCL_INLINE_HOT uint32_t meta_be32(const uint8_t* p) noexcept {
            return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
        }

        SGCL_INLINE_HOT uint32_t meta_le32(const uint8_t* p) noexcept {
            return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
        }

        SGCL_API void meta_jpeg(const uint8_t* p, size_t n, MetaFound& f) noexcept;

        // A zlib stream's text inflated into a string of its exact size:
        // the size counted first through a window of 96 KB, then the text
        // inflated straight into the string (the stream inflated twice, its
        // text written once; memory survey E10: a vector grown by doubling,
        // a copy of it and a copy into the string, 7 bytes a byte). false
        // for a stream that does not inflate or check, with too_large for
        // one past `most` bytes
        SGCL_API bool meta_inflate_text(const uint8_t* p, size_t n, size_t most, string& out, bool& too_large);

        // false with the error (too_large) when a compressed packet passes
        // the limit
        SGCL_API bool meta_png(const uint8_t* p, size_t n, MetaFound& f, size_t max_metadata, error& err);

        SGCL_API void meta_webp(const uint8_t* p, size_t n, MetaFound& f) noexcept;

        // HEIF and AVIF (ISO/IEC 23008-12, 14496-12): the meta box's items
        // of type Exif and of type mime "application/rdf+xml", through
        // iinf for their types and iloc for where their bytes lie (in the
        // file, construction method 0, or in idat, method 1)
        class MetaHeif {
        public:
            MetaHeif(const uint8_t* p, size_t n) noexcept : _p(p), _n(n) {
            }

            SGCL_API void run(MetaFound& f, size_t max_metadata);

        private:
            struct Item {
                uint32_t id;
                bool exif;
            };

            // The box at `at` within [.., end): its size and where its body
            // begins; false when it does not fit
            SGCL_API bool _box(uint64_t at, uint64_t end, uint64_t& size, uint64_t& body) const noexcept;

            SGCL_API uint64_t _uint(uint64_t& at, unsigned bytes, uint64_t end, bool& ok) const noexcept;

            SGCL_API void _meta(uint64_t at, uint64_t end, MetaFound& f, size_t max_metadata);

            SGCL_API void _iinf(uint64_t at, uint64_t end, std::vector<Item>& items);

            SGCL_API void _iloc(uint64_t at, uint64_t end, uint64_t idat, uint64_t idat_end, const std::vector<Item>& items, MetaFound& f, size_t max_metadata);

            const uint8_t* _p;
            size_t _n;
        };

        // The blocks into the state, then their fields: EXIF first, XMP
        // where EXIF has none. false with the error for a block past the
        // limit
        SGCL_API bool meta_fill(const MetaFound& f, size_t max_metadata, MetadataState& s, error& err);

        // JPEG XL's container (ISO/IEC 18181-2): the boxes "Exif" (4 bytes of
        // the TIFF header's offset, then the block) and "xml " (the XMP
        // packet) at its top level, or either compressed in a "brob" box
        // (its type, then a Brotli stream: what cjxl writes by default); a
        // bare codestream has none. false with the error (too_large) for a
        // compressed box past the limit
        SGCL_API bool meta_jxl(const uint8_t* p, size_t n, MetaFound& f, size_t max_metadata, error& err);

        // The metadata of a file of any format sniff knows
        SGCL_API bool meta_scan(const uint8_t* p, size_t n, size_t max_metadata, MetadataState& s, error& err);
    }
}
