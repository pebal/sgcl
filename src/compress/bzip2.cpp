//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/bzip2.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/compress/bzip2.h>
#include <sgcl/compress/detail/bzip2.h>
#include <sgcl/compress/detail/bzip2_encode.h>
#include <sgcl/compress/detail/codec_stream.h>
#include <sgcl/compress/detail/stream.h>
#include <sgcl/compress/error.h>
#include <sgcl/compress/limits.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/tables.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <src/compress/bzip2_state.h>
#include <src/compress/detail/codec_stream_state.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace sgcl::inline v1::compress {
    auto bzip2::compress(span<const byte> data, const options& o) noexcept -> vector<byte> {
        detail::LentOutput lent;   // the thread's room, kept from call to call
        std::vector<uint8_t>& out = lent.out();
        out.reserve(data.size() / 3 + 64);
        auto e = std::make_unique<detail::Bzip2Encoder>(o);
        e->write(detail::bytes(data), data.size(), out);
        e->finish(out);
        return detail::to_vector(out.data(), out.size());
    }

    auto bzip2::decompress(span<const byte> data, const limits& l) noexcept -> expected<vector<byte>, error> {
        const uint8_t* p = detail::bytes(data);
        const uint8_t* end = p + data.size();
        // bytes that are no stream refused before the decoder (its tables,
        // 130 KB) is made, as the decoder would refuse them (quality-1 Q3)
        if (data.size() >= 4 && (p[0] != 'B' || p[1] != 'Z' || p[2] != 'h' || p[3] < '1' || p[3] > '9')) {
            return unexpected<error>(error(errc::invalid_header, 0, string(p[0] == 'B' && p[1] == 'Z' && p[2] == 'h' ? "bzip2: block size outside 1..9" : "bzip2: not a bzip2 stream")));
        }
        auto d = std::make_unique<detail::Bzip2Decoder>();
        d->reset();
        // one byte past the limit: a block whose last symbols make
        // nothing more must not be taken for more than the limit
        uint64_t ceiling = l.max_size == UINT64_MAX ? UINT64_MAX : l.max_size + 1;
        // no room until the first block has decoded symbols to put there:
        // bytes that are no stream are refused with nothing set aside
        size_t capacity = 0;
        std::unique_ptr<uint8_t[]> out;
        size_t total = 0;
        for (;;) {
            auto st = d->decode(p, end, true, out.get(), total, capacity);
            if (st == detail::Bzip2Status::done) {
                break;
            }
            if (st == detail::Bzip2Status::failed) {
                return unexpected<error>(error(d->error, d->offset(), string(d->error_text)));
            }
            if (!out) {
                capacity = size_t(std::min<uint64_t>(std::max<uint64_t>(uint64_t(data.size()) * 6, 1 << 16), ceiling));
                out.reset(new uint8_t[capacity]);
                continue;
            }
            if (capacity >= ceiling) {
                return unexpected<error>(error(errc::too_large, d->offset(), "bzip2: decompressed data past the limit"));
            }
            size_t grown = size_t(std::min<uint64_t>({uint64_t(capacity) * 2, ceiling, uint64_t(SIZE_MAX)}));
            std::unique_ptr<uint8_t[]> bigger(new uint8_t[grown]);
            sgcl::detail::copy_bytes(bigger.get(), out.get(), total);
            out = std::move(bigger);
            capacity = grown;
        }
        if (total > l.max_size) {
            return unexpected<error>(error(errc::too_large, d->offset(), "bzip2: decompressed data past the limit"));
        }
        return detail::to_vector(out.get(), total);
    }
}

namespace sgcl::inline v1::compress {
    auto bzip2::compress(span<const byte> data) noexcept -> vector<byte> {
        return compress(data, options{});
    }

    auto bzip2::decompress(span<const byte> data) noexcept -> expected<vector<byte>, error> {
        return decompress(data, limits{});
    }
}

// The streams' bodies, instantiated for this format (detail/codec_stream_state.h), exported: the
// public classes inherit these members, which the instantiation's mark
// exports (template arguments hidden in the library would hide them; DESIGN 931)
namespace sgcl::inline v1::compress::detail {
    template class SGCL_API CodecWriter<bzip2::writer, Bzip2Encoder, bzip2::options>;
    template class SGCL_API CodecReader<bzip2::reader, Bzip2StreamDecoder, NoOptions>;
}

namespace sgcl::inline v1::io::detail {
    template<>
    const WriterTable& writer_table<compress::detail::CodecWriterState<compress::detail::Bzip2Encoder, compress::bzip2::options>>() noexcept {
        return make_writer_table<compress::detail::CodecWriterState<compress::detail::Bzip2Encoder, compress::bzip2::options>>();
    }

    template<>
    const ReaderTable& reader_table<compress::detail::CodecReaderState<compress::detail::Bzip2StreamDecoder, compress::detail::NoOptions>>() noexcept {
        return make_reader_table<compress::detail::CodecReaderState<compress::detail::Bzip2StreamDecoder, compress::detail::NoOptions>>();
    }
}
