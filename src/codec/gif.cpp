//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/codec/gif.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/error.h>
#include <sgcl/codec/frames.h>
#include <sgcl/codec/gif.h>
#include <sgcl/codec/image.h>
#include <sgcl/codec/options.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <src/codec/detail/gif_codec.h>
#include <src/codec/detail/gif_encoder.h>
#include <src/codec/detail/input.h>
#include <src/codec/detail/output.h>

namespace sgcl::inline v1::codec {
    auto gif::encode(const image& im, const options& o) noexcept -> expected<vector<byte>, error> {
        vector<byte> out;
        detail::VectorSink sink{out, nullopt};
        if (!detail::GifEncoder<detail::VectorSink>(sink, o).still(im)) {
            return unexpected(*sink.failure);
        }
        return out;
    }

    auto gif::encode(const image& im, const io::writer& out, const options& o) -> expected<void, error> {
        detail::WriterSink sink{out, 0, nullopt};
        if (!detail::GifEncoder<detail::WriterSink>(sink, o).still(im)) {
            return unexpected(*sink.failure);
        }
        return {};
    }

    auto gif::encode(span<const frame> animation, const options& o) noexcept -> expected<vector<byte>, error> {
        vector<byte> out;
        detail::VectorSink sink{out, nullopt};
        if (!detail::GifEncoder<detail::VectorSink>(sink, o).animation(animation)) {
            return unexpected(*sink.failure);
        }
        return out;
    }

    auto gif::encode(span<const frame> animation, const io::writer& out, const options& o) -> expected<void, error> {
        detail::WriterSink sink{out, 0, nullopt};
        if (!detail::GifEncoder<detail::WriterSink>(sink, o).animation(animation)) {
            return unexpected(*sink.failure);
        }
        return {};
    }
}

namespace sgcl::inline v1::codec {
    expected<image, error> gif::decode(span<const byte> data, const decode_options& o) noexcept {
        detail::MemoryInput in(data);
        return detail::gif_first(in, o);
    }
}

namespace sgcl::inline v1::codec {
    expected<image, error> gif::decode(const io::reader& in, const decode_options& o) {
        detail::ReaderInput source(in);
        return detail::gif_first(source, o);
    }
}

namespace sgcl::inline v1::codec {
    expected<codec::frames, error> gif::_frames(const slice<const byte>& data, const decode_options& o) noexcept {
        return detail::gif_frames<detail::MemoryInput>(data, data, o);
    }

    // Bytes without an owner, copied once into a managed buffer of their
    // own, which the frames' state keeps through the slice (DESIGN 1011)
    expected<codec::frames, error> gif::frames(span<const byte> data, const decode_options& o) noexcept {
        return _frames(sgcl::detail::copy_into_slice(data), o);
    }
}

namespace sgcl::inline v1::codec {
    expected<codec::frames, error> gif::frames(const io::reader& in, const decode_options& o) {
        (void)io::detail::kept(in, "codec::gif::frames", "reader");   // an empty reader refused at the call, before anything is made (DESIGN 782)
        return detail::gif_frames<detail::ReaderInput>(slice<const byte>(), in, o);
    }
}
