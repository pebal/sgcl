//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/codec/png.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/error.h>
#include <sgcl/codec/frames.h>
#include <sgcl/codec/image.h>
#include <sgcl/codec/options.h>
#include <sgcl/codec/png.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <src/codec/detail/apng.h>
#include <src/codec/detail/input.h>
#include <src/codec/detail/output.h>
#include <src/codec/detail/png_codec.h>
#include <src/codec/detail/png_decoder.h>

namespace sgcl::inline v1::codec {
    auto png::decode(span<const byte> data, const decode_options& o) noexcept -> expected<image, error> {
        detail::MemoryInput in(data);
        return detail::PngDecoder<detail::MemoryInput>(in, o).run();
    }

    auto png::decode(const io::reader& in, const decode_options& o) -> expected<image, error> {
        detail::ReaderInput source(in);
        return detail::PngDecoder<detail::ReaderInput>(source, o).run();
    }
}

namespace sgcl::inline v1::codec {
    expected<codec::frames, error> png::_frames(const slice<const byte>& data, const decode_options& o) noexcept {
        return detail::apng_frames(data, vector<byte>(), o);
    }

    // Bytes without an owner, copied once into a managed buffer of their
    // own, which the frames' state keeps through the slice (DESIGN 1011)
    expected<codec::frames, error> png::frames(span<const byte> data, const decode_options& o) noexcept {
        return _frames(sgcl::detail::copy_into_slice(data), o);
    }
}

namespace sgcl::inline v1::codec {
    expected<codec::frames, error> png::frames(const io::reader& in, const decode_options& o) {
        detail::ReaderInput source(in);
        return detail::apng_frames(source, o);
    }
}

namespace sgcl::inline v1::codec {
    expected<vector<byte>, error> png::encode(const image& im, const options& o) noexcept {
        vector<byte> out;
        detail::VectorSink sink{out, nullopt};
        if (!detail::png_still(im, o, sink)) {
            return unexpected(*sink.failure);
        }
        return out;
    }
}

namespace sgcl::inline v1::codec {
    expected<void, error> png::encode(const image& im, const io::writer& out, const options& o) {
        detail::WriterSink sink{out, 0, nullopt};
        if (!detail::png_still(im, o, sink)) {
            return unexpected(*sink.failure);
        }
        return {};
    }
}

namespace sgcl::inline v1::codec {
    expected<vector<byte>, error> png::encode(span<const frame> animation, const options& o) noexcept {
        vector<byte> out;
        detail::VectorSink sink{out, nullopt};
        if (!detail::png_animation(animation, o, sink)) {
            return unexpected(*sink.failure);
        }
        return out;
    }
}

namespace sgcl::inline v1::codec {
    expected<void, error> png::encode(span<const frame> animation, const io::writer& out, const options& o) {
        detail::WriterSink sink{out, 0, nullopt};
        if (!detail::png_animation(animation, o, sink)) {
            return unexpected(*sink.failure);
        }
        return {};
    }
}
