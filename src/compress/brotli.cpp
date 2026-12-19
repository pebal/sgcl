//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/brotli.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/compress/brotli.h>
#include <sgcl/compress/detail/brotli_decode.h>
#include <sgcl/compress/detail/brotli_encode.h>
#include <sgcl/compress/detail/codec_stream.h>
#include <sgcl/compress/detail/stream.h>
#include <sgcl/compress/limits.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/tables.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <src/compress/detail/codec_stream_state.h>

#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace sgcl::inline v1::compress {
    auto brotli::compress(span<const byte> data, const options& o) -> vector<byte> {
        auto s = detail::BrotliSettings::of(o);
        if (s.error) {
            throw std::invalid_argument(std::string("compress::brotli: ") + s.error);
        }
        return _compress(data, o);
    }

    auto brotli::_compress(span<const byte> data, const options& o) noexcept -> vector<byte> {
        detail::LentOutput lent;   // the thread's room, kept from call to call
        std::vector<uint8_t>& out = lent.out();
        out.reserve(data.size() / 3 + 64);
        detail::brotli_compress_all(out, detail::BrotliSettings::of(o), detail::bytes(data), data.size());
        return detail::to_vector(out.data(), out.size());
    }
}

namespace sgcl::inline v1::compress {
    auto brotli::decompress(span<const byte> data, const limits& l) noexcept -> expected<vector<byte>, error> {
        auto d = std::make_unique<detail::BrotliDecoder>(l);
        return d->decompress_all(detail::bytes(data), data.size(), l);
    }
}

namespace sgcl::inline v1::compress {
    auto brotli::compress(span<const byte> data) noexcept -> vector<byte> {
        return _compress(data, options{});
    }

    auto brotli::decompress(span<const byte> data) noexcept -> expected<vector<byte>, error> {
        return decompress(data, limits{});
    }
}

// The streams' bodies, instantiated for this format (detail/codec_stream_state.h), exported: the
// public classes inherit these members, which the instantiation's mark
// exports (template arguments hidden in the library would hide them; DESIGN 931)
namespace sgcl::inline v1::compress::detail {
    template class SGCL_API CodecWriter<brotli::writer, BrotliFrameEncoder, brotli::options>;
    template class SGCL_API CodecReader<brotli::reader, BrotliDecoder, detail::NoOptions>;
}

namespace sgcl::inline v1::io::detail {
    template<>
    const WriterTable& writer_table<compress::detail::CodecWriterState<compress::detail::BrotliFrameEncoder, compress::brotli::options>>() noexcept {
        return make_writer_table<compress::detail::CodecWriterState<compress::detail::BrotliFrameEncoder, compress::brotli::options>>();
    }

    template<>
    const ReaderTable& reader_table<compress::detail::CodecReaderState<compress::detail::BrotliDecoder, compress::detail::NoOptions>>() noexcept {
        return make_reader_table<compress::detail::CodecReaderState<compress::detail::BrotliDecoder, compress::detail::NoOptions>>();
    }
}
