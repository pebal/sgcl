//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/codec/jpeg.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/error.h>
#include <sgcl/codec/image.h>
#include <sgcl/codec/jpeg.h>
#include <sgcl/codec/options.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <src/codec/detail/input.h>
#include <src/codec/detail/jpeg_decoder.h>
#include <src/codec/detail/jpeg_encoder.h>
#include <src/codec/detail/jpeg_thumbnail.h>
#include <src/codec/detail/output.h>

#include <cstdint>
#include <utility>

namespace sgcl::inline v1::codec {
    auto jpeg::decode(span<const byte> data, const decode_options& o) noexcept -> expected<image, error> {
        if (o.max_size) {
            if (auto thumb = _thumbnail(data, o)) {
                return std::move(*thumb);
            }
        }
        detail::MemoryInput in(data);
        return detail::JpegDecoder<detail::MemoryInput>(in, o).run();
    }

    auto jpeg::decode(const io::reader& in, const decode_options& o) -> expected<image, error> {
        detail::ReaderInput source(in);
        return detail::JpegDecoder<detail::ReaderInput>(source, o).run();
    }

    auto jpeg::encode(const image& im, const io::writer& out, const options& o) -> expected<void, error> {
        detail::WriterSink sink{out, 0, nullopt};
        if (!detail::JpegEncoder<detail::WriterSink>(im, _settings(o), sink).run()) {
            return unexpected(*sink.failure);
        }
        return {};
    }

    auto jpeg::_thumbnail(span<const byte> data, const decode_options& o) noexcept -> optional<image> {
        detail::JpegHead head;
        if (!detail::jpeg_head(reinterpret_cast<const uint8_t*>(data.data()), data.size(), head) || !head.thumbnail) {
            return nullopt;
        }
        decode_options to = o;
        to.max_size = 0;
        to.metadata = false;
        detail::MemoryInput in(span<const byte>(reinterpret_cast<const byte*>(head.thumbnail), head.thumbnail_size));
        auto t = detail::JpegDecoder<detail::MemoryInput>(in, to).run();
        if (!t || !detail::thumbnail_fits(t->width(), t->height(), head.width, head.height, o.max_size)) {
            return nullopt;
        }
        if (o.metadata) {
            if (head.exif_size <= o.limits.max_metadata) {
                t->set_exif(span<const byte>(reinterpret_cast<const byte*>(head.exif), head.exif_size));
            }
            if (head.icc.size() <= o.limits.max_metadata) {
                t->set_icc(span<const byte>(reinterpret_cast<const byte*>(head.icc.data()), head.icc.size()));
            }
        }
        return std::move(*t);
    }

    auto jpeg::_encode(const image& im, const detail::JpegEncodeSettings& s) noexcept -> expected<vector<byte>, error> {
        vector<byte> out;
        detail::VectorSink sink{out, nullopt};
        if (!detail::JpegEncoder<detail::VectorSink>(im, s, sink).run()) {
            return unexpected(*sink.failure);
        }
        return out;
    }

    auto jpeg::_settings(const options& o) -> detail::JpegEncodeSettings {
        if (o.quality < 1 || o.quality > 100) {
            throw invalid_argument("sgcl::codec::jpeg::encode: quality outside 1..100");
        }
        if (o.subsampling != subsampling::s444 && o.subsampling != subsampling::s422 && o.subsampling != subsampling::s420) {
            throw invalid_argument("sgcl::codec::jpeg::encode: subsampling outside the list");
        }
        detail::JpegEncodeSettings s;
        s.quality = o.quality;
        s.h = o.subsampling == subsampling::s444 ? 1 : 2;
        s.v = o.subsampling == subsampling::s420 ? 2 : 1;
        s.optimize = o.optimize;
        s.progressive = o.progressive;
        return s;
    }
}

namespace sgcl::inline v1::codec {
    expected<vector<byte>, error> jpeg::encode(const image& im) noexcept {
        return _encode(im, _settings(options{}));
    }
}

namespace sgcl::inline v1::codec {
    expected<vector<byte>, error> jpeg::encode(const image& im, const options& o) {
        return _encode(im, _settings(o));
    }
}

namespace sgcl::inline v1::codec {
    expected<void, error> jpeg::encode(const image& im, const io::writer& out) {
        return encode(im, out, options{});
    }
}
