//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/zlib.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/compress/detail/stream.h>
#include <sgcl/compress/limits.h>
#include <sgcl/compress/zlib.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/detail/tables.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <src/compress/detail/stream_state.h>

#include <cstdint>

namespace sgcl::inline v1::compress {
    auto zlib::compress(span<const byte> data) noexcept -> vector<byte> {
        return compress(data, options{});
    }

    auto zlib::compress(span<const byte> data, const options& o) noexcept -> vector<byte> {
        return detail::compress_all(detail::bytes(data), data.size(), o.level.value(), _format(o), o.dictionary);
    }

    auto zlib::decompress(span<const byte> data) noexcept -> expected<vector<byte>, error> {
        return decompress(data, options{}, limits{});
    }

    auto zlib::decompress(span<const byte> data, const limits& l) noexcept -> expected<vector<byte>, error> {
        return decompress(data, options{}, l);
    }

    auto zlib::decompress(span<const byte> data, const options& o) noexcept -> expected<vector<byte>, error> {
        return decompress(data, o, limits{});
    }

    auto zlib::decompress(span<const byte> data, const options& o, const limits& l) noexcept -> expected<vector<byte>, error> {
        return detail::decompress_all(detail::bytes(data), data.size(), l, detail::ZlibFormat(), o.dictionary);
    }
}

// The streams' bodies, instantiated for this format (detail/stream_state.h), exported: the
// public classes inherit these members, which the instantiation's mark
// exports (template arguments hidden in the library would hide them; DESIGN 931)
namespace sgcl::inline v1::compress::detail {
    template class SGCL_API DeflateWriter<zlib::writer, ZlibFormat>;
    template class SGCL_API InflateReader<zlib::reader, ZlibFormat>;
}

namespace sgcl::inline v1::compress {
    auto zlib::reader::dictionary_id() const -> optional<uint32_t> {
        return io::detail::held(io::detail::HandleAccess::state(*this), "compress::zlib::reader")->format().dictionary_id;
    }
}

namespace sgcl::inline v1::io::detail {
    template<>
    const WriterTable& writer_table<compress::detail::DeflateWriterState<compress::detail::ZlibFormat>>() noexcept {
        return make_writer_table<compress::detail::DeflateWriterState<compress::detail::ZlibFormat>>();
    }

    template<>
    const ReaderTable& reader_table<compress::detail::InflateReaderState<compress::detail::ZlibFormat>>() noexcept {
        return make_reader_table<compress::detail::InflateReaderState<compress::detail::ZlibFormat>>();
    }
}
