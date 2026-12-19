//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/flate.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/compress/detail/stream.h>
#include <sgcl/compress/flate.h>
#include <sgcl/compress/limits.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/detail/tables.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <src/compress/detail/stream_state.h>

namespace sgcl::inline v1::compress {
    auto flate::compress(span<const byte> data) noexcept -> vector<byte> {
        return compress(data, options{});
    }

    auto flate::compress(span<const byte> data, const options& o) noexcept -> vector<byte> {
        return detail::compress_all(detail::bytes(data), data.size(), o.level.value(), detail::FlateFormat(), o.dictionary);
    }

    auto flate::decompress(span<const byte> data) noexcept -> expected<vector<byte>, error> {
        return decompress(data, options{}, limits{});
    }

    auto flate::decompress(span<const byte> data, const limits& l) noexcept -> expected<vector<byte>, error> {
        return decompress(data, options{}, l);
    }

    auto flate::decompress(span<const byte> data, const options& o) noexcept -> expected<vector<byte>, error> {
        return decompress(data, o, limits{});
    }

    auto flate::decompress(span<const byte> data, const options& o, const limits& l) noexcept -> expected<vector<byte>, error> {
        return detail::decompress_all(detail::bytes(data), data.size(), l, detail::FlateFormat(), o.dictionary);
    }
}

// The streams' bodies, instantiated for this format (detail/stream_state.h), exported: the
// public classes inherit these members, which the instantiation's mark
// exports (template arguments hidden in the library would hide them; DESIGN 931)
namespace sgcl::inline v1::compress::detail {
    template class SGCL_API DeflateWriter<flate::writer, FlateFormat>;
    template class SGCL_API InflateReader<flate::reader, FlateFormat>;
}

namespace sgcl::inline v1::compress::detail {
    void use_deflate64(const flate::reader& r) noexcept {
        io::detail::HandleAccess::state(r)->use_deflate64();
    }
}

namespace sgcl::inline v1::io::detail {
    template<>
    const WriterTable& writer_table<compress::detail::DeflateWriterState<compress::detail::FlateFormat>>() noexcept {
        return make_writer_table<compress::detail::DeflateWriterState<compress::detail::FlateFormat>>();
    }

    template<>
    const ReaderTable& reader_table<compress::detail::InflateReaderState<compress::detail::FlateFormat>>() noexcept {
        return make_reader_table<compress::detail::InflateReaderState<compress::detail::FlateFormat>>();
    }
}
