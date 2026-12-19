//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/codec/qoi.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/error.h>
#include <sgcl/codec/image.h>
#include <sgcl/codec/options.h>
#include <sgcl/codec/qoi.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <src/codec/detail/input.h>
#include <src/codec/detail/output.h>
#include <src/codec/detail/qoi_codec.h>

namespace sgcl::inline v1::codec {
    auto qoi::decode(span<const byte> data, const decode_options& o) noexcept -> expected<image, error> {
        detail::MemoryInput in(data);
        return detail::QoiDecoder<detail::MemoryInput>(in, o).run();
    }

    auto qoi::decode(const io::reader& in, const decode_options& o) -> expected<image, error> {
        detail::ReaderInput source(in);
        return detail::QoiDecoder<detail::ReaderInput>(source, o).run();
    }

    auto qoi::encode(const image& im) noexcept -> expected<vector<byte>, error> {
        vector<byte> out;
        detail::VectorSink sink{out, nullopt};
        detail::qoi_encode(im, sink);
        return out;
    }

    auto qoi::encode(const image& im, const io::writer& out) -> expected<void, error> {
        detail::WriterSink sink{out, 0, nullopt};
        if (!detail::qoi_encode(im, sink)) {
            return unexpected(*sink.failure);
        }
        return {};
    }
}
