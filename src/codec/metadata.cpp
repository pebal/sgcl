//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/codec/metadata.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/error.h>
#include <sgcl/codec/metadata.h>
#include <sgcl/codec/options.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/reader.h>
#include <src/codec/detail/input.h>
#include <src/codec/detail/metadata_reader.h>
#include <src/codec/metadata_state.h>
#include <sgcl/codec/format.h>
#include <sgcl/io/file.h>
#include <sgcl/time/date.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>

namespace sgcl::inline v1::codec {
    metadata::metadata()
    : _s(make_tracked<detail::MetadataState>()) {
    }

    expected<metadata, error> metadata::read(span<const byte> file, const limits& l) noexcept {
        metadata m;
        error err;
        // meta_scan throws nothing here (DESIGN 1151), nor meta_fill under
        // from_exif: the one call on their way that may rethrow a waited
        // task's exception is a reader's refill, and the XMP packet is read
        // by xml::parse of the text (xmp_read), a viewed state with no
        // reader, whose _fill answers the end without a refill, under the
        // default options; the other decoders on the way (inflate,
        // brotli::decompress) take the bytes in memory and throw nothing
        // rules-lint: ok E7: no refill on meta_scan's way: XMP is parsed from its text, the other decoders take bytes in memory (DESIGN 1151, the reason above)
        if (!detail::meta_scan(reinterpret_cast<const uint8_t*>(file.data()), file.size(), l.max_metadata, *m._s, err)) {
            return unexpected(err);
        }
        return m;
    }

    namespace detail {
        // The parts of a stream that can hold metadata, gathered in memory
        // (memory survey E10: the whole stream was, twice over by its
        // vector's doubling): JPEG's segments up to its scan (none follow
        // it: meta_jpeg stops there), PNG's chunks but its image data (IDAT,
        // fdAT: read and dropped), WebP's chunks but its images (VP8, VP8L,
        // ALPH, ANMF), its RIFF size set to what is kept; any other format
        // (TIFF's offsets, HEIF's boxes reach anywhere) whole. Within the
        // stream limit
        class MetaGather {
        public:
            MetaGather(ReaderInput& in, uint64_t most) noexcept
            : _in(in), _most(most) {
            }

            optional<error> run() {
                auto head = _in.head(16);
                if (!head) {
                    return *_in.failure;
                }
                const auto fmt = sniff(*head);
                if (fmt == format::jpeg) {
                    return _jpeg();
                }
                if (fmt == format::png) {
                    return _png();
                }
                if (fmt == format::webp) {
                    return _webp();
                }
                return _rest();
            }

            vector<byte> all;

        private:
            // n bytes kept (keep) or read over (keep false); false at the
            // stream's end before them (what came is kept), the error set
            // when the stream failed or the limit was passed
            bool _take(uint64_t n, bool keep) {
                while (n) {
                    const uint8_t* p;
                    size_t got;
                    if (!_in.peek(size_t(std::min<uint64_t>(n, 65536)), p, got)) {
                        _error = *_in.failure;
                        return false;
                    }
                    if (got == 0) {
                        return false;
                    }
                    if (keep) {
                        if (all.size() + got > _most) {
                            _error = error(errc::too_large, all.size());
                            return false;
                        }
                        all.insert(all.end(), reinterpret_cast<const byte*>(p), reinterpret_cast<const byte*>(p) + got);
                    }
                    _in.consume(got);
                    n -= got;
                }
                return true;
            }

            // The last n bytes kept
            const uint8_t* _last(size_t n) const noexcept {
                return reinterpret_cast<const uint8_t*>(all.data()) + all.size() - n;
            }

            optional<error> _jpeg() {
                if (!_take(2, true)) {
                    return _error;
                }
                for (;;) {
                    if (!_take(1, true)) {
                        return _error;
                    }
                    if (_last(1)[0] != 0xFF) {
                        return _error;
                    }
                    uint8_t m;
                    do {
                        if (!_take(1, true)) {
                            return _error;
                        }
                        m = _last(1)[0];
                        if (m == 0xFF) {
                            all.resize(all.size() - 1);   // fill before the marker: dropped
                        }
                    } while (m == 0xFF);
                    if (m == 0xD8 || m == 0x01 || (m >= 0xD0 && m <= 0xD7)) {
                        continue;
                    }
                    if (m == 0xDA || m == 0xD9) {
                        return _error;   // the scan, or the end: nothing after it is read
                    }
                    if (!_take(2, true)) {
                        return _error;
                    }
                    const uint8_t* q = _last(2);
                    const size_t len = size_t(q[0]) << 8 | q[1];
                    if (len < 2 || !_take(len - 2, true)) {
                        return _error;
                    }
                }
            }

            optional<error> _png() {
                if (!_take(8, true)) {
                    return _error;
                }
                for (;;) {
                    if (!_take(8, true)) {
                        return _error;
                    }
                    const uint8_t* h = _last(8);
                    const uint64_t len = uint64_t(h[0]) << 24 | uint64_t(h[1]) << 16 | uint64_t(h[2]) << 8 | h[3];
                    const bool image = std::memcmp(h + 4, "IDAT", 4) == 0 || std::memcmp(h + 4, "fdAT", 4) == 0;
                    const bool end = std::memcmp(h + 4, "IEND", 4) == 0;
                    if (image) {
                        all.resize(all.size() - 8);
                    }
                    if (!_take(len + 4, !image) || end) {
                        return _error;
                    }
                }
            }

            optional<error> _webp() {
                if (!_take(12, true)) {
                    return _error;
                }
                for (;;) {
                    if (!_take(8, true)) {
                        break;
                    }
                    const uint8_t* h = _last(8);
                    const uint64_t size = uint64_t(h[4]) | uint64_t(h[5]) << 8 | uint64_t(h[6]) << 16 | uint64_t(h[7]) << 24;
                    const bool image = std::memcmp(h, "VP8 ", 4) == 0 || std::memcmp(h, "VP8L", 4) == 0 || std::memcmp(h, "ALPH", 4) == 0 ||
                                       std::memcmp(h, "ANMF", 4) == 0;
                    if (image) {
                        all.resize(all.size() - 8);
                    }
                    if (!_take(size + (size & 1), !image)) {
                        break;
                    }
                }
                // the RIFF size of what is kept
                const uint32_t riff = uint32_t(std::min<uint64_t>(all.size() - 8, UINT32_MAX));
                auto* p = reinterpret_cast<uint8_t*>(all.data());
                p[4] = uint8_t(riff);
                p[5] = uint8_t(riff >> 8);
                p[6] = uint8_t(riff >> 16);
                p[7] = uint8_t(riff >> 24);
                return _error;
            }

            optional<error> _rest() {
                _take(UINT64_MAX, true);
                return _error;
            }

            ReaderInput& _in;
            uint64_t _most;
            optional<error> _error;
        };
    }

    expected<metadata, error> metadata::read(const io::reader& in, const limits& l) {
        detail::ReaderInput source(in);
        detail::MetaGather g(source, detail::stream_limit(l, 8));
        if (auto e = g.run()) {
            return unexpected(*e);
        }
        return read(g.all.as_slice(), l);
    }

    expected<metadata, error> metadata::load(string_view path, const limits& l) {
        auto bytes = io::read_file(path);
        if (!bytes) {
            return unexpected(error(bytes.error(), 0));
        }
        return read(bytes->as_slice(), l);
    }

    metadata metadata::from_exif(span<const byte> exif, const string& xmp) noexcept {
        metadata m;
        detail::MetaFound f;
        f.exif = exif.empty() ? nullptr : reinterpret_cast<const uint8_t*>(exif.data());
        f.exif_size = exif.size();
        f.xmp = xmp.empty() ? nullptr : reinterpret_cast<const uint8_t*>(xmp.data());
        f.xmp_size = xmp.size();
        f.xmp_text = xmp;   // meta_fill keeps a whole packet as this string, the caller's object (DESIGN 966)
        error ignored;
        // rules-lint: ok E7: no refill on meta_fill's way, as read() says (DESIGN 1151)
        detail::meta_fill(f, SIZE_MAX, *m._s, ignored);   // throws nothing (DESIGN 1151): read() says why
        return m;
    }

    auto metadata::make() const noexcept -> const optional<string>& {
        return _s->make;
    }

    auto metadata::model() const noexcept -> const optional<string>& {
        return _s->model;
    }

    auto metadata::lens_make() const noexcept -> const optional<string>& {
        return _s->lens_make;
    }

    auto metadata::lens_model() const noexcept -> const optional<string>& {
        return _s->lens_model;
    }

    auto metadata::software() const noexcept -> const optional<string>& {
        return _s->software;
    }

    auto metadata::artist() const noexcept -> const optional<string>& {
        return _s->artist;
    }

    auto metadata::copyright() const noexcept -> const optional<string>& {
        return _s->copyright;
    }

    auto metadata::description() const noexcept -> const optional<string>& {
        return _s->description;
    }

    auto metadata::date_time_original(const time::zone& z) const -> optional<time::datetime> {
        return _at(_s->original, z);
    }

    auto metadata::date_time_digitized(const time::zone& z) const -> optional<time::datetime> {
        return _at(_s->digitized, z);
    }

    auto metadata::date_time(const time::zone& z) const -> optional<time::datetime> {
        return _at(_s->modified, z);
    }

    auto metadata::exposure_time() const noexcept -> optional<double> {
        return _s->exposure_time;
    }

    auto metadata::f_number() const noexcept -> optional<double> {
        return _s->f_number;
    }

    auto metadata::iso() const noexcept -> optional<uint32_t> {
        return _s->iso;
    }

    auto metadata::exposure_bias() const noexcept -> optional<double> {
        return _s->exposure_bias;
    }

    auto metadata::focal_length() const noexcept -> optional<double> {
        return _s->focal_length;
    }

    auto metadata::focal_length_35mm() const noexcept -> optional<uint32_t> {
        return _s->focal_length_35mm;
    }

    auto metadata::flash_fired() const noexcept -> optional<bool> {
        return _s->flash_fired;
    }

    auto metadata::location() const noexcept -> optional<codec::location> {
        return _s->place;
    }

    auto metadata::gps_time() const -> optional<time::datetime> {
        return _at(_s->gps_time, time::zone::utc());
    }

    unsigned metadata::orientation() const noexcept {
        return _s->orientation ? _s->orientation : 1;
    }

    auto metadata::width() const noexcept -> optional<uint32_t> {
        return _s->width;
    }

    auto metadata::height() const noexcept -> optional<uint32_t> {
        return _s->height;
    }

    auto metadata::rating() const noexcept -> optional<int> {
        return _s->rating;
    }

    auto metadata::exif() const noexcept -> slice<const byte> {
        return std::as_const(_s->exif).as_slice();
    }

    auto metadata::xmp() const noexcept -> const string& {
        return _s->xmp;
    }

    auto metadata::_at(const optional<detail::MetaStamp>& t, const time::zone& z) -> optional<time::datetime> {
        if (!t) {
            return nullopt;
        }
        const time::zone zone = t->has_offset ? time::zone::fixed(duration(std::chrono::seconds(t->offset))) : z;
        const int second = t->second > 59 ? 59 : t->second;   // a leap second as the second before
        return time::date(t->year, t->month, t->day).at(t->hour, t->minute, second, zone) + duration(std::chrono::nanoseconds(t->nanoseconds));
    }
}
