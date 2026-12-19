//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/snappy.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/compress/detail/codec_stream.h>
#include <sgcl/compress/detail/snappy.h>
#include <sgcl/compress/detail/stream.h>
#include <sgcl/compress/error.h>
#include <sgcl/compress/limits.h>
#include <sgcl/compress/snappy.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/checked.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/tables.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <src/compress/detail/codec_stream_state.h>

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace sgcl::inline v1::compress {
    auto snappy::compress(span<const byte> data) noexcept -> vector<byte> {
        detail::LentOutput lent;   // the thread's room, kept from call to call
        std::vector<uint8_t>& out = lent.out();
        out.reserve(detail::snappy_bound(data.size()) + data.size() / detail::SnappyFragment * 8 + 16);
        detail::snappy_compress_framed(out, detail::bytes(data), data.size());
        return detail::to_vector(out.data(), out.size());
    }

    auto snappy::compress_block(span<const byte> data) -> vector<byte> {
        if (!sgcl::detail::fits<uint32_t>(data.size())) {
            throw std::invalid_argument("compress::snappy::compress_block: fewer than 2^32 bytes");
        }
        std::vector<uint8_t> out(detail::snappy_bound(data.size()) + detail::SnappyOutSlack);
        detail::LentSnappy c;
        const uint8_t* end = c->compress(detail::bytes(data), data.size(), out.data());
        return detail::to_vector(out.data(), size_t(end - out.data()));
    }

    auto snappy::decompressed_size(span<const byte> block) noexcept -> expected<uint64_t, error> {
        uint64_t length;
        if (!detail::snappy_varint(detail::bytes(block), block.size(), length)) {
            return unexpected<error>(error(block.size() < 5 ? errc::unexpected_end : errc::corrupt, 0,
                                           string("snappy: a block's length that cannot be read")));
        }
        return length;
    }
}

namespace sgcl::inline v1::compress {
    auto snappy::decompress(span<const byte> data) noexcept -> expected<vector<byte>, error> {
        return decompress(data, limits{});
    }

    auto snappy::decompress_block(span<const byte> data) noexcept -> expected<vector<byte>, error> {
        return decompress_block(data, limits{});
    }
}

// The streams' bodies, instantiated for this format (detail/codec_stream_state.h), exported: the
// public classes inherit these members, which the instantiation's mark
// exports (template arguments hidden in the library would hide them; DESIGN 931)
namespace sgcl::inline v1::compress::detail {
    template class SGCL_API CodecWriter<snappy::writer, SnappyFramedEncoder, detail::NoOptions>;
    template class SGCL_API CodecReader<snappy::reader, SnappyFramedDecoder, detail::NoOptions>;
}

namespace sgcl::inline v1::io::detail {
    template<>
    const WriterTable& writer_table<compress::detail::CodecWriterState<compress::detail::SnappyFramedEncoder, compress::detail::NoOptions>>() noexcept {
        return make_writer_table<compress::detail::CodecWriterState<compress::detail::SnappyFramedEncoder, compress::detail::NoOptions>>();
    }

    template<>
    const ReaderTable& reader_table<compress::detail::CodecReaderState<compress::detail::SnappyFramedDecoder, compress::detail::NoOptions>>() noexcept {
        return make_reader_table<compress::detail::CodecReaderState<compress::detail::SnappyFramedDecoder, compress::detail::NoOptions>>();
    }
}
