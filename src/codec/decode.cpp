//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/codec/decode.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/decode.h>
#include <sgcl/codec/bmp.h>
#include <sgcl/codec/error.h>
#include <sgcl/codec/exr.h>
#include <sgcl/codec/format.h>
#include <sgcl/codec/frames.h>
#include <sgcl/codec/gif.h>
#include <sgcl/codec/hdr.h>
#include <sgcl/codec/ico.h>
#include <sgcl/codec/image.h>
#include <sgcl/codec/jpeg.h>
#include <sgcl/codec/options.h>
#include <sgcl/codec/png.h>
#include <sgcl/codec/pnm.h>
#include <sgcl/codec/qoi.h>
#include <sgcl/codec/tiff.h>
#include <sgcl/codec/webp.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/reader.h>
#include <src/codec/detail/apng.h>
#include <src/codec/detail/heif_apple.h>
#include <src/codec/detail/input.h>
#include <src/codec/detail/jxl_apple.h>
#include <src/codec/detail/jpeg_decoder.h>
#include <src/codec/detail/png_decoder.h>
#include <src/codec/detail/webp_container.h>
#include <src/codec/detail/pnm_codec.h>
#include <src/codec/detail/qoi_codec.h>
#include <src/codec/detail/hdr_codec.h>
#include <src/codec/detail/gif_codec.h>
#include <src/codec/detail/exr_codec.h>
#include <src/codec/detail/bmp_codec.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::codec {
    expected<image, error> decode(span<const byte> data, const decode_options& o) noexcept {
        auto f = sniff(data);
        if (!f) {
            return unexpected(detail::unknown_format());
        }
        switch (*f) {
            case format::png:
                return png::decode(data, o);
            case format::jpeg:
                return jpeg::decode(data, o);
            case format::gif:
                return gif::decode(data, o);
            case format::webp: {
                detail::MemoryInput in(data);
                return detail::webp_first(in, o);
            }
            case format::heif:
            case format::avif:
                return detail::heif_decode_bytes(data, o);
            case format::bmp:
                return bmp::decode(data, o);
            case format::tiff:
                return tiff::decode(data, o);
            case format::ico:
                return ico::decode(data, o);
            case format::qoi:
                return qoi::decode(data, o);
            case format::pnm:
                return pnm::decode(data, o);
            case format::jxl:
                return detail::jxl_decode_bytes(data, o);
            case format::hdr:
                return hdr::decode(data, o);
            case format::exr:
                return exr::decode(data, o);
        }
        return unexpected(detail::unknown_format());
    }

    expected<image, error> decode(const io::reader& in, const decode_options& o) {
        detail::ReaderInput source(in);
        auto head = source.head(detail::SniffBytes);
        if (!head) {
            return unexpected(*source.failure);
        }
        auto f = sniff(*head);
        if (!f) {
            return unexpected(detail::unknown_format());
        }
        switch (*f) {
            case format::png:
                return detail::PngDecoder<detail::ReaderInput>(source, o).run();
            case format::jpeg:
                return detail::JpegDecoder<detail::ReaderInput>(source, o).run();
            case format::gif:
                return detail::gif_first(source, o);
            case format::webp:
                return detail::webp_first(source, o);
            case format::heif:
            case format::avif:
                return detail::heif_decode_stream(source, o);
            case format::jxl:
                return detail::jxl_decode_stream(source, o);
            case format::bmp:
                return detail::BmpDecoder<detail::ReaderInput>(source, o).run();
            case format::qoi:
                return detail::QoiDecoder<detail::ReaderInput>(source, o).run();
            case format::pnm:
                return detail::PnmDecoder<detail::ReaderInput>(source, o).run();
            case format::hdr:
                return detail::HdrDecoder<detail::ReaderInput>(source, o).run();
            case format::exr:
                return detail::exr_read_all(source, o);
            case format::tiff:
            case format::ico: {
                // read to the end: their directories point anywhere in the
                // file; at most what tiff::decode and ico::decode read of a
                // stream
                const uint64_t most = *f == format::tiff ? detail::stream_limit(o.limits, 8)
                                                         : std::max<uint64_t>(detail::stream_limit(o.limits, 4, 65536), 1u << 20);
                vector<byte> all;
                for (;;) {
                    const uint8_t* p;
                    size_t got;
                    if (!source.peek(65536, p, got)) {
                        return unexpected(*source.failure);
                    }
                    if (got == 0) {
                        break;
                    }
                    if (all.size() + got > most) {
                        return unexpected(error(errc::too_large, all.size()));
                    }
                    all.insert(all.end(), reinterpret_cast<const byte*>(p), reinterpret_cast<const byte*>(p) + got);
                    source.consume(got);
                }
                return *f == format::tiff ? tiff::decode(all.as_slice(), o) : ico::decode(all.as_slice(), o);
            }
        }
        return unexpected(detail::unknown_format());
    }

    expected<codec::frames, error> decode_frames(const io::reader& in, const decode_options& o) {
        (void)io::detail::kept(in, "codec::decode_frames", "reader");   // an empty reader refused at the call, before anything is made (DESIGN 782)
        detail::ReaderInput source(in);
        auto head = source.head(12);
        if (!head) {
            return unexpected(*source.failure);
        }
        auto f = sniff(*head);
        if (f == format::gif) {
            return detail::gif_frames<detail::ReaderInput>(slice<const byte>(), source, o);
        }
        if (f == format::webp) {
            return detail::webp_frames<detail::ReaderInput>(slice<const byte>(), source, o);
        }
        if (f == format::png) {
            return detail::apng_frames(source, o);
        }
        return unexpected(detail::not_animated());
    }
}

namespace sgcl::inline v1::codec {
    // The bytes with their owner: the format told by the signature, then its
    // own entry over the same slice, which the frames keep
    expected<codec::frames, error> detail::decode_frames_from(const slice<const byte>& data, const decode_options& o) noexcept {
        auto f = sniff(data);
        if (f == format::gif) {
            return gif::_frames(data, o);
        }
        if (f == format::webp) {
            return webp::_frames(data, o);
        }
        if (f == format::png) {
            return png::_frames(data, o);
        }
        return unexpected(detail::not_animated());
    }

    // Bytes without an owner: the signature told on the caller's bytes, so
    // that a file of another format is refused before anything is copied;
    // an animation's copied once into a managed buffer of its own, which the
    // frames' state keeps through the slice
    expected<codec::frames, error> decode_frames(span<const byte> data, const decode_options& o) noexcept {
        auto f = sniff(data);
        if (f != format::gif && f != format::webp && f != format::png) {
            return unexpected(detail::not_animated());
        }
        return detail::decode_frames_from(sgcl::detail::copy_into_slice(data), o);
    }
}
