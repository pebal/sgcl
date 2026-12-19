//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The families of compress (DESIGN 734, 786, 790, MIXINS.md §2–§3): a class
// is a member by one line in its body, `using families =
// sgcl::families<compress::family::compressor>;`, and its contract met,
// checked where it is passed (req::declares<T, compress::family::x>).
// Membership is nominal: a type with the methods and no line is refused.
// Every family is static — a compressor, an archive and an archive writer
// are called per buffer or per entry and are the library's; a compressor
// is a type of static functions (an empty aggregate), so a function over
// any of them takes it as a template parameter. The two families of the
// formats' streams imply io's: every member of stream_reader is a full
// io::family::reader and io::family::closer, every member of stream_writer
// a full io::family::writer and io::family::closer, so a function over any
// compressed stream takes it through io::reader or io::writer (io's values
// are their erasure), and what the tags add is reset and last_error. The
// shared code of the compressors is the provider compress::mixin::
// compressor<D> (the text forms of compress); the other families have none.
#pragma once

#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>   // the io tags the stream tags imply; aliases, slice, string, vector

#include <concepts>

namespace sgcl::inline v1::io {
    class reader;   // reader.h
    class writer;   // writer.h
}

namespace sgcl::inline v1::compress {
    class error;   // error.h
}

namespace sgcl::inline v1::compress::detail {
    // The contracts, each a concept (a compound requirement left unsatisfied
    // in a constexpr variable's initializer crashes Apple clang's AST dump,
    // which tools/header_budget.py and tools/inline_audit.py read; DESIGN 763
    // point 1)
    template<class T>
    concept CompressorContract = requires(span<const byte> b) {
        { T::compress(b) } -> std::same_as<vector<byte>>;
        { T::decompress(b) } -> std::same_as<expected<vector<byte>, error>>;
    };

    // The path an archive is opened from is kept (the archive holds the
    // file it opened, and the file its name), so open takes a string; an
    // entry's name is only read, so find, reader and read take a view, as
    // a writer's add_file takes the path of the file it reads and closes
    // (RULES 4 "Text in", DESIGN 967)
    template<class T>
    concept ArchiveContract = requires(const T& a, const string& path, string_view name, const slice<const byte>& b) {
        { T::open(path) } -> std::same_as<expected<T, error>>;
        { T::from(b) } -> std::same_as<expected<T, error>>;
        { a.entries() };
        { a.find(name) };
        { a.reader(name) } -> std::same_as<expected<io::reader, error>>;
        { a.read(name) } -> std::same_as<expected<vector<byte>, error>>;
    };

    // One shape for the three writers (DESIGN 1021 point 7, 1023): a whole
    // entry added, a file added, the archive ended, each with the writer's
    // kept error, in a thread and in a task; whether the close ran; the
    // first error. The name is given as a string, which a writer keeping it
    // takes as it is (zip, tar) and one only reading it as a view (7z); the
    // task forms keep their text, so they take a string by value
    template<class T>
    concept ArchiveWriterContract = requires(T& w, const T& c, const string& name, span<const byte> data, string_view path, const slice<const byte>& kept) {
        { w.add(name, data) } -> std::same_as<expected<void, error>>;
        { w.add_file(path) } -> std::same_as<expected<void, error>>;
        { w.close() } -> std::same_as<expected<void, error>>;
        { c.is_closed() } -> std::same_as<bool>;
        { c.last_error() } -> std::convertible_to<optional<error>>;
        { w.async_add(string(), kept) } -> std::same_as<async::task<expected<void, error>>>;
        { w.async_add_file(string()) } -> std::same_as<async::task<expected<void, error>>>;
        { w.async_close() } -> std::same_as<async::task<expected<void, error>>>;
    };

    template<class T>
    concept StreamReaderContract = requires(T& r, const T& c, const io::reader& in) {
        { c.last_error() } -> std::convertible_to<optional<error>>;   // the whole compress::error of the data
        { r.reset(in) };                                              // a new stream with the memory it has
    };

    template<class T>
    concept StreamWriterContract = requires(T& w, const T& c, const io::writer& out) {
        { c.last_error() } -> std::convertible_to<optional<io::error>>;
        { c.is_closed() } -> std::same_as<bool>;
        { w.reset(out) };
    };
}

// The tags, each with its contract over the full class: what a function
// over `req::declares<compress::family::x> auto&` (or a template parameter
// constrained so) may call by name
namespace sgcl::inline v1::compress::family {
    // A format of one stream with the whole of the data in memory either
    // way: compress(bytes) -> vector<byte> and decompress(bytes) ->
    // expected<vector<byte>, error>, static functions of the class (flate,
    // zlib, gzip, bzip2, lzma, xz, lz4, snappy, zstd, brotli; not lzw, whose
    // forms need the order and the width of the codes). A family of types:
    // its members are empty aggregates. mixin::compressor gives the text forms
    // of compress over the class's compress of bytes
    struct compressor {
        template<class T>
        static constexpr bool contract = detail::CompressorContract<T>;
    };

    // An archive to read, its directory read when it is opened: open(path)
    // and from(bytes) -> expected<T, error>, entries(), find(name),
    // reader(name) -> expected<io::reader, error>, read(name) ->
    // expected<vector<byte>, error> (zip::archive, sevenzip::archive; not
    // tar::reader, a stream of entries without a directory)
    struct archive {
        template<class T>
        static constexpr bool contract = detail::ArchiveContract<T>;
    };

    // An archive written entry after entry: add(name, data), add_file(path)
    // and close() -> expected<void, error> (the writer's first error, kept),
    // their task forms async_add, async_add_file and async_close,
    // is_closed() and last_error() (zip::writer, sevenzip::writer,
    // tar::writer)
    struct archive_writer {
        template<class T>
        static constexpr bool contract = detail::ArchiveWriterContract<T>;
    };

    // The reader of what a compressed stream read from another reader
    // decompresses to (the reader of flate, zlib, gzip, bzip2, lzw, lzma, xz,
    // lz4, snappy, zstd, brotli): an io stream that closes, by implication,
    // with last_error() the whole compress::error of the data and
    // reset(in) a new stream with the memory it has
    struct stream_reader {
        using implies = sgcl::families<io::family::reader, io::family::closer>;

        template<class T>
        static constexpr bool contract = detail::StreamReaderContract<T>;
    };

    // The writer that compresses what is written to it into another writer
    // (the writer of the same eleven formats): an io stream that closes, by
    // implication, with last_error() its first io::error, kept, is_closed()
    // and reset(out) a new stream into out with the memory it has
    struct stream_writer {
        using implies = sgcl::families<io::family::writer, io::family::closer>;

        template<class T>
        static constexpr bool contract = detail::StreamWriterContract<T>;
    };
}
