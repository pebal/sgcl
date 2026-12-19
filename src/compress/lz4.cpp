//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/lz4.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/compress/detail/codec_stream.h>
#include <sgcl/compress/detail/lz4_block.h>
#include <sgcl/compress/detail/lz4_frame.h>
#include <sgcl/compress/detail/stream.h>
#include <sgcl/compress/limits.h>
#include <sgcl/compress/lz4.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/tables.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <src/compress/detail/codec_stream_state.h>

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace sgcl::inline v1::compress {
    auto lz4::compress(span<const byte> data, const options& o) -> vector<byte> {
        auto s = detail::Lz4Settings::of(o);
        if (s.error) {
            throw std::invalid_argument(std::string("compress::lz4: ") + s.error);
        }
        return _compress(data, o);
    }

    auto lz4::decompress(span<const byte> data, const options& o, const limits& l) noexcept -> expected<vector<byte>, error> {
        const uint8_t* p = detail::bytes(data);
        if (o.dictionary.empty()) {
            return detail::lz4_decompress_all(p, data.size(), l);
        }
        detail::Lz4FrameDecoder d(o, l);
        return detail::decompress_with(d, p, data.size(), l, data.size() * 4);
    }

    auto lz4::compress_block(span<const byte> data, const options& o) -> vector<byte> {
        if (data.size() > detail::Lz4BlockInputMax) {
            throw std::invalid_argument("compress::lz4::compress_block: at most 0x7E000000 bytes");
        }
        auto s = detail::Lz4Settings::of(o);
        return detail::lz4_compress_raw(detail::bytes(data), data.size(), s.level, s.dictionary);
    }

    auto lz4::_compress(span<const byte> data, const options& o) noexcept -> vector<byte> {
        const uint8_t* p = detail::bytes(data);
        const size_t n = data.size();
        detail::LentOutput lent;   // the thread's room, kept from call to call
        std::vector<uint8_t>& out = lent.out();
        out.reserve(detail::lz4_bound(n) + 64);
        if (o.dictionary.empty()) {
            detail::lz4_compress_frame(out, detail::Lz4Settings::of(o), p, n);
        } else {
            detail::Lz4FrameEncoder enc(o);
            const uint64_t size = n;
            enc.start(out, &size);
            enc.write(p, n, out);
            enc.finish(out);
        }
        return detail::to_vector(out.data(), out.size());
    }
}

namespace sgcl::inline v1::compress {
    auto lz4::decompress_block(span<const byte> data, size_t max_size, const options& o) noexcept -> expected<vector<byte>, error> {
        auto s = detail::Lz4Settings::of(o);
        return detail::lz4_decompress_raw(detail::bytes(data), data.size(), max_size, s.dictionary);
    }
}

namespace sgcl::inline v1::compress {
    auto lz4::compress(span<const byte> data) noexcept -> vector<byte> {
        return _compress(data, options{});
    }

    auto lz4::decompress(span<const byte> data) noexcept -> expected<vector<byte>, error> {
        return decompress(data, options{}, limits{});
    }

    auto lz4::decompress(span<const byte> data, const limits& l) noexcept -> expected<vector<byte>, error> {
        return decompress(data, options{}, l);
    }

    auto lz4::decompress(span<const byte> data, const options& o) noexcept -> expected<vector<byte>, error> {
        return decompress(data, o, limits{});
    }

    auto lz4::compress_block(span<const byte> data) -> vector<byte> {
        return compress_block(data, options{});
    }

    auto lz4::decompress_block(span<const byte> data, size_t max_size) noexcept -> expected<vector<byte>, error> {
        return decompress_block(data, max_size, options{});
    }
}

// The streams' bodies, instantiated for this format (detail/codec_stream_state.h), exported: the
// public classes inherit these members, which the instantiation's mark
// exports (template arguments hidden in the library would hide them; DESIGN 931)
namespace sgcl::inline v1::compress::detail {
    template class SGCL_API CodecWriter<lz4::writer, Lz4FrameEncoder, lz4::options>;
    template class SGCL_API CodecReader<lz4::reader, Lz4FrameDecoder, lz4::options>;
}

namespace sgcl::inline v1::io::detail {
    template<>
    const WriterTable& writer_table<compress::detail::CodecWriterState<compress::detail::Lz4FrameEncoder, compress::lz4::options>>() noexcept {
        return make_writer_table<compress::detail::CodecWriterState<compress::detail::Lz4FrameEncoder, compress::lz4::options>>();
    }

    template<>
    const ReaderTable& reader_table<compress::detail::CodecReaderState<compress::detail::Lz4FrameDecoder, compress::lz4::options>>() noexcept {
        return make_reader_table<compress::detail::CodecReaderState<compress::detail::Lz4FrameDecoder, compress::lz4::options>>();
    }
}
