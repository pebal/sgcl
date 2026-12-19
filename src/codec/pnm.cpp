//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/codec/pnm.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/error.h>
#include <sgcl/codec/image.h>
#include <sgcl/codec/options.h>
#include <sgcl/codec/pnm.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <src/codec/detail/input.h>
#include <src/codec/detail/output.h>
#include <src/codec/detail/pnm_codec.h>

namespace sgcl::inline v1::codec {
    auto pnm::decode(span<const byte> data, const decode_options& o) noexcept -> expected<image, error> {
        detail::MemoryInput in(data);
        return detail::PnmDecoder<detail::MemoryInput>(in, o).run();
    }

    auto pnm::decode(const io::reader& in, const decode_options& o) -> expected<image, error> {
        detail::ReaderInput source(in);
        return detail::PnmDecoder<detail::ReaderInput>(source, o).run();
    }

    auto pnm::encode(const image& im, const options& o) noexcept -> expected<vector<byte>, error> {
        vector<byte> out;
        detail::VectorSink sink{out, nullopt};
        if (!detail::pnm_encode(im, o, sink)) {
            return unexpected(*sink.failure);
        }
        return out;
    }

    auto pnm::encode(const image& im, const io::writer& out, const options& o) -> expected<void, error> {
        detail::WriterSink sink{out, 0, nullopt};
        if (!detail::pnm_encode(im, o, sink)) {
            return unexpected(*sink.failure);
        }
        return {};
    }
}
