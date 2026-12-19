//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// compress: the families of the module (DESIGN 650, 734, 790; MIXINS.md §9):
// every member lists its family by its line and meets the contract
// (compress/family.h), a type outside the family does not, a look-alike of
// the program's with the methods and no line is refused and so is a liar
// with the line and not the contract (membership is nominal); the streams
// list the compress tag alone and are io's reader or writer and closer by
// its implication, while a class that lists io's tags alone is no
// compressed stream; every operation of every family is called through the
// form the library uses — a template parameter for the compressors (a
// family of types), `const req::declares<F> auto&` (`auto&` where it
// writes) for the archives and the writers, io::reader and io::writer for
// the streams' io operations — on every member and on a minimal class of
// the test's own with the line and the contract alone, the guard that
// nothing asks more of a member than its contract; the provider
// mixin::compressor in the form of MIXINS §6 and its text forms, which give
// what compress of the text's bytes gives; the members keep their layout
// and their manners; zip::archive and sevenzip::archive in the atomic
// protocol.
#include <sgcl/io/buffered.h>
#include <tests/compress/common.h>
#include <sgcl/core/atomic.h>
#include <sgcl/core/atomic_ref.h>

#include <fstream>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <typeinfo>

using namespace compress_test;

namespace {
    using sgcl::byte;
    using sgcl::slice;
    using sgcl::vector;
    using sgcl::req::declares;
    namespace cf = compress::family;

    // ------------------------------------------------------------ the program's classes, one of each kind per family
    // A minimal class per family: the line and the contract, nothing else
    // (a program's member); a look-alike: the contract without the line; a
    // liar: the line without the whole contract

    // A "compression" that stores: a byte 0x5A before the data. Its text
    // forms are the provider's, named back in beside its own compress
    struct MinCompressor
    : public compress::mixin::compressor<MinCompressor> {
        using families = sgcl::families<cf::compressor>;

        static vector<byte> compress(span<const byte> data) noexcept {
            vector<byte> out(data.size() + 1);
            out[0] = byte(0x5A);
            std::copy(data.begin(), data.end(), out.begin() + 1);
            return out;
        }

        using compressor::compress;

        static sgcl::expected<vector<byte>, compress::error> decompress(span<const byte> data) noexcept {
            if (data.empty() || data[0] != byte(0x5A)) {
                return sgcl::unexpected<compress::error>(compress::error(compress::errc::corrupt, 0, "min: no mark"));
            }
            return vector<byte>(data.begin() + 1, data.end());
        }
    };

    struct LookAlikeCompressor {
        static vector<byte> compress(const slice<const byte>&) noexcept;
        static sgcl::expected<vector<byte>, compress::error> decompress(const slice<const byte>&) noexcept;
    };

    struct LiarCompressor {   // no decompress
        using families = sgcl::families<cf::compressor>;

        static vector<byte> compress(const slice<const byte>&) noexcept;
    };

    // An archive of one entry, "only", whose data are the bytes it was made
    // from; open(path) reads the file whole
    struct MinArchive {
        using families = sgcl::families<cf::archive>;

        static sgcl::expected<MinArchive, compress::error> open(const sgcl::string& path) {
            auto f = io::open(path);
            if (!f) {
                return sgcl::unexpected<compress::error>(compress::error(f.error(), 0));
            }
            auto all = io::read_all(*f);
            (void)f->close();
            if (!all) {
                return sgcl::unexpected<compress::error>(compress::error(all.error(), 0));
            }
            return MinArchive{*all};
        }

        static sgcl::expected<MinArchive, compress::error> from(const slice<const byte>& data) {
            return MinArchive{vector<byte>(data.begin(), data.end())};
        }

        vector<sgcl::string> entries() const {
            return vector<sgcl::string>{sgcl::string("only")};
        }

        // an entry's name is read, as the contract asks it (a view, DESIGN 967)
        sgcl::optional<sgcl::string> find(std::string_view name) const {
            return name == "only" ? sgcl::optional<sgcl::string>(sgcl::string(name)) : sgcl::nullopt;
        }

        sgcl::expected<io::reader, compress::error> reader(std::string_view name) const {
            if (!find(name)) {
                return sgcl::unexpected<compress::error>(compress::error(compress::errc::invalid_argument, 0, "min: no entry"));
            }
            return io::reader(io::buffer(data.as_slice()));
        }

        sgcl::expected<vector<byte>, compress::error> read(std::string_view name) const {
            if (!find(name)) {
                return sgcl::unexpected<compress::error>(compress::error(compress::errc::invalid_argument, 0, "min: no entry"));
            }
            return data;
        }

        vector<byte> data;
    };

    struct LookAlikeArchive {
        static sgcl::expected<LookAlikeArchive, compress::error> open(const sgcl::string&);
        static sgcl::expected<LookAlikeArchive, compress::error> from(const slice<const byte>&);
        slice<const compress::zip::entry> entries() const noexcept;
        sgcl::optional<compress::zip::entry> find(std::string_view) const noexcept;
        sgcl::expected<io::reader, compress::error> reader(std::string_view) const;
        sgcl::expected<vector<byte>, compress::error> read(std::string_view) const;
    };

    struct LiarArchive {   // no reader
        using families = sgcl::families<cf::archive>;

        static sgcl::expected<LiarArchive, compress::error> open(const sgcl::string&);
        static sgcl::expected<LiarArchive, compress::error> from(const slice<const byte>&);
        slice<const compress::zip::entry> entries() const noexcept;
        sgcl::optional<compress::zip::entry> find(std::string_view) const noexcept;
        sgcl::expected<vector<byte>, compress::error> read(std::string_view) const;
    };

    // An archive writer that keeps the names of the files added; a file
    // that does not open is the error of that call alone
    struct MinArchiveWriter {
        using families = sgcl::families<cf::archive_writer>;

        // the path read, as the contract asks it (a view, DESIGN 967)
        sgcl::expected<void, compress::error> add_file(std::string_view path) {
            if (error) {
                return sgcl::unexpected<compress::error>(*error);
            }
            auto f = io::open(sgcl::string(path));
            if (!f) {
                return sgcl::unexpected<compress::error>(compress::error(f.error(), 0));   // this call's alone
            }
            (void)f->close();
            names.push_back(std::string(path));
            return {};
        }

        sgcl::expected<void, compress::error> add(const sgcl::string& name, sgcl::span<const std::byte> data) {
            if (error) {
                return sgcl::unexpected<compress::error>(*error);
            }
            names.push_back(std::string(name.as_string_view()));
            sizes.push_back(data.size());
            return {};
        }

        sgcl::expected<void, compress::error> close() {
            if (error) {
                return sgcl::unexpected<compress::error>(*error);
            }
            closed = true;
            return {};
        }

        bool is_closed() const noexcept {
            return closed;
        }

        const sgcl::optional<compress::error>& last_error() const noexcept {
            return error;
        }

        // The task forms: the work at the first resumption, the arguments
        // kept in the frame (a slice with its owner, a string)
        sgcl::async::task<sgcl::expected<void, compress::error>> async_add(sgcl::string name, sgcl::slice<const std::byte> data) {
            co_return add(name, data.as_span());
        }

        sgcl::async::task<sgcl::expected<void, compress::error>> async_add_file(sgcl::string path) {
            co_return add_file(path.as_string_view());
        }

        sgcl::async::task<sgcl::expected<void, compress::error>> async_close() {
            co_return close();
        }

        std::vector<std::string> names;
        std::vector<size_t> sizes;
        sgcl::optional<compress::error> error;
        bool closed = false;
    };

    struct LookAlikeArchiveWriter {
        sgcl::expected<void, compress::error> add(const sgcl::string&, sgcl::span<const std::byte>);
        sgcl::expected<void, compress::error> add_file(std::string_view);
        sgcl::expected<void, compress::error> close();
        bool is_closed() const noexcept;
        const sgcl::optional<compress::error>& last_error() const noexcept;
        sgcl::async::task<sgcl::expected<void, compress::error>> async_add(sgcl::string, sgcl::slice<const std::byte>);
        sgcl::async::task<sgcl::expected<void, compress::error>> async_add_file(sgcl::string);
        sgcl::async::task<sgcl::expected<void, compress::error>> async_close();
    };

    // The shape of the writers before DESIGN 1023: add_file, close and
    // last_error alone, declared; the contract refuses it
    struct OldShapeArchiveWriter {
        using families = sgcl::families<cf::archive_writer>;

        sgcl::expected<void, compress::error> add_file(std::string_view);
        sgcl::expected<void, compress::error> close();
        const sgcl::optional<compress::error>& last_error() const noexcept;
    };

    struct LiarArchiveWriter {   // no last_error
        using families = sgcl::families<cf::archive_writer>;

        sgcl::expected<void, compress::error> add_file(std::string_view);
        sgcl::expected<void, compress::error> close();
    };

    // The streams of a "compression" that flips every byte (x ^ 0x5A): an io
    // stream that closes by the compress tag's implication, last_error and
    // reset its own. The reader's source is closed by its close
    struct MinInflater {
        using families = sgcl::families<cf::stream_reader>;

        explicit MinInflater(const io::reader& in)
        : in(in) {
        }

        sgcl::expected<size_t, io::error> read(span<byte> out) {
            auto n = in.read(out);
            if (!n) {
                error = compress::error(n.error(), 0);
                return n;
            }
            for (size_t i = 0; i < *n; ++i) {
                out[i] ^= byte(0x5A);
            }
            return n;
        }

        sgcl::expected<void, io::error> close() {
            closed = true;
            return {};
        }

        const sgcl::optional<compress::error>& last_error() const noexcept {
            return error;
        }

        void reset(const io::reader& r) {
            in = r;
            error = sgcl::nullopt;
            closed = false;
        }

        io::reader in;
        sgcl::optional<compress::error> error;
        bool closed = false;
    };

    struct MinDeflater {
        using families = sgcl::families<cf::stream_writer>;

        explicit MinDeflater(const io::writer& out)
        : out(out) {
        }

        sgcl::expected<size_t, io::error> write(span<const byte> in) {
            if (closed) {
                return sgcl::unexpected<io::error>(io::error(io::errc::closed, "write"));
            }
            std::vector<byte> flipped(in.begin(), in.end());
            for (auto& b : flipped) {
                b ^= byte(0x5A);
            }
            auto n = out.write(span<const byte>(flipped.data(), flipped.size()));
            if (!n && !error) {
                error = n.error();
            }
            return n;
        }

        sgcl::expected<void, io::error> close() {
            closed = true;
            return {};
        }

        bool is_closed() const noexcept {
            return closed;
        }

        const sgcl::optional<io::error>& last_error() const noexcept {
            return error;
        }

        void reset(const io::writer& w) {
            out = w;
            error = sgcl::nullopt;
            closed = false;
        }

        io::writer out;
        sgcl::optional<io::error> error;
        bool closed = false;
    };

    // io's tags alone, with the whole of the compress contract: an io stream
    // that closes, no compressed stream (the tag is not listed)
    struct IoOnlyInflater : MinInflater {
        using families = sgcl::families<io::family::closer, io::family::reader>;
        using MinInflater::MinInflater;
    };

    struct IoOnlyDeflater : MinDeflater {
        using families = sgcl::families<io::family::closer, io::family::writer>;
        using MinDeflater::MinDeflater;
    };

    // The compress tag and its contract, and no read: the tag says io's
    // reader and the io contract refuses it, at io's use (DESIGN 786 §3.10)
    struct NoReadInflater {
        using families = sgcl::families<cf::stream_reader>;

        sgcl::expected<void, io::error> close();
        const sgcl::optional<compress::error>& last_error() const noexcept;
        void reset(const io::reader&);
    };

    struct LookAlikeInflater {
        sgcl::expected<size_t, io::error> read(span<byte>);
        sgcl::expected<void, io::error> close();
        const sgcl::optional<compress::error>& last_error() const noexcept;
        void reset(const io::reader&);
    };

    struct LiarInflater {   // no reset
        using families = sgcl::families<cf::stream_reader>;

        sgcl::expected<size_t, io::error> read(span<byte>);
        sgcl::expected<void, io::error> close();
        const sgcl::optional<compress::error>& last_error() const noexcept;
    };

    struct LiarDeflater {   // no is_closed
        using families = sgcl::families<cf::stream_writer>;

        sgcl::expected<size_t, io::error> write(span<const byte>);
        sgcl::expected<void, io::error> close();
        const sgcl::optional<io::error>& last_error() const noexcept;
        void reset(const io::writer&);
    };

    // ------------------------------------------------------------ membership
    // compressor: the ten formats of one stream with the data in memory
    static_assert(declares<compress::flate, cf::compressor> && declares<compress::zlib, cf::compressor> && declares<compress::gzip, cf::compressor>
                  && declares<compress::bzip2, cf::compressor> && declares<compress::lzma, cf::compressor> && declares<compress::xz, cf::compressor>
                  && declares<compress::lz4, cf::compressor> && declares<compress::snappy, cf::compressor> && declares<compress::zstd, cf::compressor>
                  && declares<compress::brotli, cf::compressor>);
    static_assert(declares<const compress::zlib&, cf::compressor>);   // as a parameter sees it
    static_assert(declares<MinCompressor, cf::compressor>);
    static_assert(!declares<compress::lzw, cf::compressor>);           // the order and the width of the codes: no form of data alone
    static_assert(!declares<compress::level, cf::compressor>);
    static_assert(!declares<compress::zlib::writer, cf::compressor>);
    static_assert(!declares<compress::zip::archive, cf::compressor>);
    static_assert(!declares<LookAlikeCompressor, cf::compressor>);
    static_assert(!declares<LiarCompressor, cf::compressor>);

    // archive
    static_assert(declares<compress::zip::archive, cf::archive> && declares<compress::sevenzip::archive, cf::archive>);
    static_assert(declares<MinArchive, cf::archive>);
    static_assert(!declares<compress::tar::reader, cf::archive>);      // a stream of entries: no directory, no find
    static_assert(!declares<compress::zip::writer, cf::archive>);
    static_assert(!declares<compress::zlib, cf::archive>);
    static_assert(!declares<LookAlikeArchive, cf::archive>);
    static_assert(!declares<LiarArchive, cf::archive>);

    // archive_writer
    static_assert(declares<compress::zip::writer, cf::archive_writer> && declares<compress::sevenzip::writer, cf::archive_writer>
                  && declares<compress::tar::writer, cf::archive_writer>);
    static_assert(declares<MinArchiveWriter, cf::archive_writer>);
    static_assert(!declares<OldShapeArchiveWriter, cf::archive_writer>);
    // its io line beside; a closer no more: it closes with the archive's
    // compress::error, as the other two (DESIGN 1023)
    static_assert(declares<compress::tar::writer, io::family::writer> && !declares<compress::tar::writer, io::family::closer>);
    static_assert(!declares<compress::tar::reader, cf::archive_writer>);
    static_assert(!declares<compress::zip::archive, cf::archive_writer>);
    static_assert(!declares<compress::gzip::writer, cf::archive_writer>);
    static_assert(!declares<sgcl::io::writer, cf::archive_writer>);
    static_assert(!declares<LookAlikeArchiveWriter, cf::archive_writer>);
    static_assert(!declares<LiarArchiveWriter, cf::archive_writer>);

    // stream_writer and stream_reader: the eleven formats' streams, and by
    // the implication io's writer (reader) and closer
    template<class W>
    constexpr bool stream_writer_member = declares<W, cf::stream_writer> && declares<W, io::family::writer> && declares<W, io::family::closer>
                                          && !declares<W, cf::stream_reader> && !declares<W, io::family::reader>;

    template<class R>
    constexpr bool stream_reader_member = declares<R, cf::stream_reader> && declares<R, io::family::reader> && declares<R, io::family::closer>
                                          && !declares<R, cf::stream_writer> && !declares<R, io::family::writer>;

    static_assert(stream_writer_member<compress::flate::writer> && stream_writer_member<compress::zlib::writer> && stream_writer_member<compress::gzip::writer>
                  && stream_writer_member<compress::bzip2::writer> && stream_writer_member<compress::lzw::writer> && stream_writer_member<compress::lzma::writer>
                  && stream_writer_member<compress::xz::writer> && stream_writer_member<compress::lz4::writer> && stream_writer_member<compress::snappy::writer>
                  && stream_writer_member<compress::zstd::writer> && stream_writer_member<compress::brotli::writer> && stream_writer_member<MinDeflater>);
    static_assert(stream_reader_member<compress::flate::reader> && stream_reader_member<compress::zlib::reader> && stream_reader_member<compress::gzip::reader>
                  && stream_reader_member<compress::bzip2::reader> && stream_reader_member<compress::lzw::reader> && stream_reader_member<compress::lzma::reader>
                  && stream_reader_member<compress::xz::reader> && stream_reader_member<compress::lz4::reader> && stream_reader_member<compress::snappy::reader>
                  && stream_reader_member<compress::zstd::reader> && stream_reader_member<compress::brotli::reader> && stream_reader_member<MinInflater>);
    static_assert(!declares<compress::tar::writer, cf::stream_writer>);
    static_assert(!declares<compress::zip::writer, cf::stream_writer>);
    static_assert(!declares<compress::zlib, cf::stream_writer>);
    static_assert(!declares<sgcl::io::writer, cf::stream_writer>);
    static_assert(!declares<sgcl::io::buffered_writer, cf::stream_writer>);
    static_assert(!declares<compress::tar::reader, cf::stream_reader>);
    static_assert(!declares<sgcl::io::reader, cf::stream_reader>);
    static_assert(!declares<sgcl::io::buffered_reader, cf::stream_reader>);
    // io's tags alone: an io stream that closes, not a compressed one
    static_assert(declares<IoOnlyInflater, io::family::reader> && declares<IoOnlyInflater, io::family::closer> && !declares<IoOnlyInflater, cf::stream_reader>);
    static_assert(declares<IoOnlyDeflater, io::family::writer> && declares<IoOnlyDeflater, io::family::closer> && !declares<IoOnlyDeflater, cf::stream_writer>);
    // the compress tag without io's contract: no io reader, so no io::reader of it
    static_assert(declares<NoReadInflater, cf::stream_reader> && !declares<NoReadInflater, io::family::reader>);
    static_assert(!std::is_constructible_v<io::reader, const sgcl::tracked_ptr<NoReadInflater>&>);
    static_assert(std::is_constructible_v<io::reader, const sgcl::tracked_ptr<MinInflater>&>);
    static_assert(!declares<LookAlikeInflater, cf::stream_reader> && !declares<LookAlikeInflater, io::family::reader>);
    static_assert(!declares<LiarInflater, cf::stream_reader>);
    static_assert(!declares<LiarDeflater, cf::stream_writer>);

    // ------------------------------------------------------------ the members' layout and manners, as before (f101b1b45)
    // A compressor is an empty aggregate of static functions, trivially
    // copied; the streams and the archives are one word copied without a
    // throw (the streams handles since DESIGN 872: a copy is the same
    // stream, a default-constructed one empty); sevenzip::writer is one
    // word moved only
    template<class T>
    constexpr bool empty_value = std::is_empty_v<T> && std::is_aggregate_v<T> && std::is_standard_layout_v<T> && std::is_trivially_copyable_v<T>
                                 && std::is_nothrow_default_constructible_v<T> && std::is_nothrow_copy_constructible_v<T>
                                 && std::is_nothrow_move_constructible_v<T> && std::is_nothrow_copy_assignable_v<T> && sizeof(T) == 1;

    template<class T, size_t Size>
    constexpr bool moved_only = sizeof(T) == Size && !std::is_copy_constructible_v<T> && !std::is_copy_assignable_v<T> && !std::is_default_constructible_v<T>
                                && std::is_nothrow_move_constructible_v<T> && std::is_nothrow_move_assignable_v<T> && !std::is_aggregate_v<T>;

    static_assert(empty_value<compress::flate> && empty_value<compress::zlib> && empty_value<compress::gzip> && empty_value<compress::bzip2>
                  && empty_value<compress::lzma> && empty_value<compress::xz> && empty_value<compress::lz4> && empty_value<compress::snappy>
                  && empty_value<compress::zstd> && empty_value<compress::brotli>);
    static_assert(requires { compress::zlib{}; compress::brotli{}; });
    template<class T>
    constexpr bool stream_handle = sizeof(T) == 8 && std::is_nothrow_default_constructible_v<T> && std::is_nothrow_copy_constructible_v<T>
                                   && std::is_nothrow_copy_assignable_v<T> && std::is_nothrow_move_constructible_v<T> && !std::is_aggregate_v<T>
                                   && sgcl::req::handle<T>;

    static_assert(stream_handle<compress::flate::writer> && stream_handle<compress::flate::reader>);
    static_assert(stream_handle<compress::zlib::writer> && stream_handle<compress::zlib::reader>);
    static_assert(stream_handle<compress::gzip::writer> && stream_handle<compress::gzip::reader>);
    static_assert(stream_handle<compress::bzip2::writer> && stream_handle<compress::bzip2::reader>);
    static_assert(stream_handle<compress::lzma::writer> && stream_handle<compress::lzma::reader>);
    static_assert(stream_handle<compress::xz::writer> && stream_handle<compress::xz::reader>);
    static_assert(stream_handle<compress::lz4::writer> && stream_handle<compress::lz4::reader>);
    static_assert(stream_handle<compress::snappy::writer> && stream_handle<compress::snappy::reader>);
    static_assert(stream_handle<compress::zstd::writer> && stream_handle<compress::zstd::reader>);
    static_assert(stream_handle<compress::brotli::writer> && stream_handle<compress::brotli::reader>);
    static_assert(stream_handle<compress::lzw::writer> && stream_handle<compress::lzw::reader>);
    static_assert(stream_handle<compress::tar::writer> && stream_handle<compress::tar::reader> && stream_handle<compress::zip::writer>);
    static_assert(moved_only<compress::sevenzip::writer, 8>);
    static_assert(sizeof(compress::zip::archive) == 8 && sizeof(compress::sevenzip::archive) == 8);
    static_assert(std::is_standard_layout_v<compress::zip::archive> && std::is_standard_layout_v<compress::sevenzip::archive>);
    static_assert(std::is_nothrow_copy_constructible_v<compress::zip::archive> && std::is_nothrow_copy_assignable_v<compress::zip::archive>
                  && std::is_nothrow_copy_constructible_v<compress::sevenzip::archive> && std::is_nothrow_copy_assignable_v<compress::sevenzip::archive>);
    static_assert(!std::is_default_constructible_v<compress::zip::archive> && !std::is_default_constructible_v<compress::sevenzip::archive>);
    // the streams' standard layout: one word each, the gzip pair's too
    static_assert(std::is_standard_layout_v<compress::flate::writer> && std::is_standard_layout_v<compress::zstd::reader>
                  && std::is_standard_layout_v<compress::gzip::writer> && std::is_standard_layout_v<compress::gzip::reader>);

    // ------------------------------------------------------------ the archives in the atomic protocol (RULES §4, DESIGN 786 Q11)
    // One word each, a copy sharing the directory: atomic<H> and
    // atomic_ref<H> are the word's atomics, and so are the streams' and
    // zip::writer's (DESIGN 872); sevenzip::writer is one word too but
    // moved only (the owner of an archive being written), so it is no
    // handle of the protocol
    static_assert(sgcl::req::handle<compress::zip::archive> && sgcl::req::handle<compress::sevenzip::archive>);
    static_assert(!sgcl::req::handle<compress::sevenzip::writer> && sgcl::req::handle<compress::zip::writer>);

    // ------------------------------------------------------------ the provider in the form of MIXINS §6
    // A public default constructor and a protected copy: no provider is
    // copied from outside, while its members stay empty aggregates copied
    // trivially (above); it declares nothing, the class's line does
    using Provider = compress::mixin::compressor<compress::zlib>;
    static_assert(std::is_nothrow_default_constructible_v<Provider> && !std::is_copy_constructible_v<Provider> && !std::is_copy_assignable_v<Provider>
                  && !std::is_move_constructible_v<Provider> && std::is_empty_v<Provider>);
    static_assert(!declares<Provider, cf::compressor>);
    static_assert(std::is_base_of_v<Provider, compress::zlib> && std::is_base_of_v<compress::mixin::compressor<MinCompressor>, MinCompressor>);

    // ------------------------------------------------------------ the text forms of the provider
    // The forms for text: compress(string_view), which a literal, a
    // character array, a std::string_view, a text slice, a string and a
    // std::string each convert to (DESIGN 967); with the options where the
    // class has them, noexcept where its compress of bytes with the options
    // is (zlib, flate, bzip2: no option they cannot hold; the others throw
    // std::invalid_argument for one). The functions are asked with a view:
    // a literal's conversion to it (std::string_view's constructor from a
    // pointer) is not noexcept in libc++, so a call from a literal is not
    // either, though nothing in it throws
    template<class C>
    concept TextForm = requires { { C::compress("abc") } -> std::same_as<vector<byte>>; };

    template<class C>
    concept TextFormWithOptions = requires(const typename C::options& o) { { C::compress("abc", o) } -> std::same_as<vector<byte>>; };

    template<class C>
    constexpr bool nothrow_with_options = noexcept(C::compress(std::declval<std::string_view>(), std::declval<const typename C::options&>()));

    static_assert(TextForm<compress::flate> && TextForm<compress::zlib> && TextForm<compress::gzip> && TextForm<compress::bzip2> && TextForm<compress::lzma>
                  && TextForm<compress::xz> && TextForm<compress::lz4> && TextForm<compress::snappy> && TextForm<compress::zstd> && TextForm<compress::brotli>
                  && TextForm<MinCompressor>);
    static_assert(TextFormWithOptions<compress::flate> && TextFormWithOptions<compress::zlib> && TextFormWithOptions<compress::gzip>
                  && TextFormWithOptions<compress::bzip2> && TextFormWithOptions<compress::lzma> && TextFormWithOptions<compress::xz>
                  && TextFormWithOptions<compress::lz4> && TextFormWithOptions<compress::zstd> && TextFormWithOptions<compress::brotli>);
    template<class C, class O>
    concept CompressesTextWith = requires(const O& o) { C::compress("abc", o); };

    // O, the class named in the form with the options, is the class itself
    template<class C, class O>
    concept NamesAnotherClass = requires(const typename O::options& o) { C::template compress<O>("abc", o); };

    static_assert(!CompressesTextWith<compress::snappy, int>);   // snappy has no options
    static_assert(!CompressesTextWith<MinCompressor, int>);      // nor the program's class
    static_assert(!TextForm<compress::lzw>);
    static_assert(noexcept(compress::flate::compress(std::declval<std::string_view>())) && noexcept(compress::gzip::compress(std::declval<std::string_view>()))
                  && noexcept(compress::snappy::compress(std::declval<std::string_view>())) && noexcept(compress::lz4::compress(std::declval<const std::string_view&>()))
                  && noexcept(compress::brotli::compress(std::declval<std::string_view>())) && noexcept(MinCompressor::compress(std::declval<std::string_view>())));
    static_assert(noexcept(compress::zlib::compress(std::declval<const sgcl::string&>())), "a string's view: noexcept, as the string form was");
    static_assert(nothrow_with_options<compress::flate> && nothrow_with_options<compress::zlib> && nothrow_with_options<compress::bzip2>);
    static_assert(!nothrow_with_options<compress::gzip> && !nothrow_with_options<compress::lzma> && !nothrow_with_options<compress::xz>
                  && !nothrow_with_options<compress::lz4> && !nothrow_with_options<compress::zstd> && !nothrow_with_options<compress::brotli>);
    // The class of the options is the class's own, not another member's
    static_assert(CompressesTextWith<compress::zlib, compress::zlib::options>);
    static_assert(!CompressesTextWith<compress::zlib, compress::gzip::options>);
    static_assert(!NamesAnotherClass<compress::zlib, compress::gzip>);
    static_assert(NamesAnotherClass<compress::zlib, compress::zlib>);

    // 64 KB of noise and words in turns of 4 KB: high-entropy bytes next to
    // compressible ones (RULES pitfall 12)
    std::string mixed_text(size_t n) {
        std::mt19937 rng(650);
        std::string s(n, '\0');
        for (size_t i = 0; i < n; ++i) {
            s[i] = (i / 4096) % 2 ? char(rng()) : "the noise and words "[i % 20];
        }
        return s;
    }

    // The bytes of a text: what the slice of it holds
    vector<byte> bytes_of(std::string_view s) {
        return vector<byte>(from_range, span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size()));
    }

    std::string text_of(const slice<const byte>& b) {
        return std::string(reinterpret_cast<const char*>(b.data()), b.size());
    }

    // The text forms of one class against compress of the same bytes, and
    // decompressed back: a literal, an empty literal, a std::string_view
    // (empty, of a NUL inside, of 64 KB), a character array with a NUL inside
    // (read up to it, as a std::string_view made from it reads it: DESIGN
    // 980; an array without one is read past its end, as by std), a
    // std::string (empty and of 64 KB), a string, a text slice with its
    // owner and a piece of it
    template<class C>
    void text_forms_are_the_bytes_forms() {
        SCOPED_TRACE(typeid(C).name());
        auto same = [](const vector<byte>& got, std::string_view want) {
            EXPECT_EQ(text(got), text(C::compress(bytes_of(want))));
            auto back = C::decompress(got);
            ASSERT_TRUE(back);
            EXPECT_EQ(text(*back), std::string(want));
        };
        same(C::compress("hello, hello, hello"), "hello, hello, hello");
        same(C::compress(""), "");
        same(C::compress(std::string_view()), "");
        std::string with_nul("ab\0cd", 5);
        same(C::compress(std::string_view(with_nul)), with_nul);
        const char cut[] = {'a', 'b', '\0', 'c', 'd'};
        same(C::compress(cut), "ab");
        std::string large = mixed_text(65536);
        same(C::compress(std::string_view(large)), large);
        same(C::compress(large), large);   // a std::string
        same(C::compress(std::string()), "");
        sgcl::string owned(large);
        same(C::compress(owned), large);   // a string
        same(C::compress(owned.as_slice()), large);   // a text slice with its owner
        same(C::compress(owned.as_slice().subslice(0, 5)), large.substr(0, 5));   // and a piece of it
    }

    template<class C>
    void text_forms_with_options(const typename C::options& o) {
        SCOPED_TRACE(typeid(C).name());
        std::string large = mixed_text(65536);
        auto got = C::compress(std::string_view(large), o);
        EXPECT_EQ(text(got), text(C::compress(bytes_of(large), o)));
        auto back = C::decompress(got);
        ASSERT_TRUE(back);
        EXPECT_EQ(text(*back), large);
        EXPECT_EQ(text(C::compress("abc", o)), text(C::compress(bytes_of("abc"), o)));
        EXPECT_EQ(text(C::compress("", o)), text(C::compress(bytes_of(""), o)));
    }

    // ------------------------------------------------------------ every operation through the form the library uses
    // A compressor: a family of types, so a template parameter; the object
    // form calls the statics through an object
    template<class C>
    requires declares<C, cf::compressor>
    bool round_trips(const slice<const byte>& data) {
        auto packed = C::compress(data);
        auto back = C::decompress(packed);
        return back && std::equal(back->begin(), back->end(), data.begin(), data.end());
    }

    bool round_trips_through(const declares<cf::compressor> auto& c, const slice<const byte>& data) {
        auto back = c.decompress(c.compress(data));
        return back && std::equal(back->begin(), back->end(), data.begin(), data.end());
    }

    template<class C>
    void compressor_operations() {
        SCOPED_TRACE(typeid(C).name());
        std::string large = mixed_text(65536);
        EXPECT_TRUE(round_trips<C>(bytes_of(large)));
        EXPECT_TRUE(round_trips<C>(bytes_of("")));
        EXPECT_TRUE(round_trips_through(C{}, bytes_of("one line of text, one line of text")));
        EXPECT_FALSE(C::decompress(bytes_of("this is no stream of any format at all")));   // damaged data: an error, no throw
    }

    // An archive: made by from and by open through the type, read through
    // the object; every entry named, found, read whole and through a reader
    struct Listed {
        size_t entries = 0;
        bool found = false;
        std::string whole;
        std::string streamed;
        bool missing_refused = false;
    };

    Listed archive_operations(const declares<cf::archive> auto& a, const sgcl::string& name) {
        Listed l;
        for (auto& e : a.entries()) {
            (void)e;
            ++l.entries;
        }
        l.found = bool(a.find(name));
        auto whole = a.read(name);
        if (whole) {
            l.whole = text(*whole);
        }
        auto r = a.reader(name);
        if (r) {
            auto all = io::read_all(*r);
            if (all) {
                l.streamed = text(*all);
            }
        }
        l.missing_refused = !a.read(sgcl::string("no such entry")) && !a.reader(sgcl::string("no such entry"));
        return l;
    }

    template<class A>
    requires declares<A, cf::archive>
    void archive_of(const slice<const byte>& file, const sgcl::string& name, const std::string& want, const std::string& path) {
        SCOPED_TRACE(typeid(A).name());
        {
            auto a = A::from(file);
            ASSERT_TRUE(a);
            auto l = archive_operations(*a, name);
            EXPECT_EQ(l.entries, 1u);
            EXPECT_TRUE(l.found);
            EXPECT_EQ(l.whole, want);
            EXPECT_EQ(l.streamed, want);
            EXPECT_TRUE(l.missing_refused);
        }
        {
            std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(file.data()), std::streamsize(file.size()));
            auto a = A::open(sgcl::string(path));
            ASSERT_TRUE(a);
            auto l = archive_operations(*a, name);
            EXPECT_EQ(l.whole, want);
            EXPECT_EQ(l.streamed, want);
            std::remove(path.c_str());
        }
        EXPECT_FALSE(A::open(sgcl::string(path)));   // gone: the error of the open
    }

    // An archive writer, every operation of the contract: bytes added at
    // the call and by the task form, a file added at the call and by the
    // task form; a file that is not there: the error of that call alone, the
    // archive going on (nothing kept); the archive closed without an error,
    // at the call or by the task form
    template<class W>
    void archive_writer_operations(declares<cf::archive_writer> auto& w, const std::string& file, const std::string& file2, const std::string& missing,
                                   bool by_task) {
        SCOPED_TRACE(typeid(W).name());
        const std::string added = "the bytes added by name";
        EXPECT_TRUE(w.add(sgcl::string("added.txt"), bytes_of(added)));
        const sgcl::vector<std::byte> kept = compress_test::bytes("the bytes the task keeps");
        EXPECT_TRUE(w.async_add(sgcl::string("kept.txt"), kept.as_slice()).wait());
        EXPECT_TRUE(w.add_file(sgcl::string(file)));
        EXPECT_FALSE(w.last_error());
        EXPECT_TRUE(w.async_add_file(sgcl::string(file2)).wait());
        EXPECT_FALSE(w.add_file(sgcl::string(missing)));
        EXPECT_FALSE(w.async_add_file(sgcl::string(missing)).wait());
        EXPECT_FALSE(w.last_error());
        EXPECT_FALSE(w.is_closed());
        EXPECT_TRUE(by_task ? w.async_close().wait() : w.close());
        EXPECT_TRUE(w.is_closed());
        EXPECT_FALSE(w.last_error());
    }

    // A compressed stream: written through io::writer (its io family, by the
    // implication), closed, its last_error none; reset into another output
    // and written again; read back through io::reader, reset onto the other
    // and read again
    template<class W, class R, class MakeW, class MakeR>
    void stream_operations(MakeW make_writer, MakeR make_reader) {
        SCOPED_TRACE(typeid(W).name());
        const std::string one = mixed_text(20000);
        const std::string two = "the second stream, the same writer";
        io::buffer first;
        io::buffer second;
        sgcl::tracked_ptr<W> w = make_writer(io::writer(first));
        auto writes = [](declares<cf::stream_writer> auto& s, const io::writer& as_io, const std::string& t) {
            EXPECT_FALSE(s.is_closed());
            EXPECT_TRUE(io::write(as_io, bytes_of(t)));
            EXPECT_TRUE(s.close());
            EXPECT_TRUE(s.is_closed());
            EXPECT_FALSE(s.last_error());
        };
        writes(*w, io::writer(w), one);
        [&](declares<cf::stream_writer> auto& s) { s.reset(io::writer(second)); }(*w);
        writes(*w, io::writer(w), two);

        sgcl::tracked_ptr<R> r = make_reader(io::reader(first));
        auto reads = [](declares<cf::stream_reader> auto& s, const io::reader& as_io, const std::string& t) {
            auto all = io::read_all(as_io);
            ASSERT_TRUE(all);
            EXPECT_EQ(text(*all), t);
            EXPECT_FALSE(s.last_error());
            EXPECT_TRUE(s.close());
        };
        reads(*r, io::reader(r), one);
        [&](declares<cf::stream_reader> auto& s) { s.reset(io::reader(second)); }(*r);
        reads(*r, io::reader(r), two);
    }

    template<class F>
    void format_streams() {
        stream_operations<typename F::writer, typename F::reader>(
            [](const io::writer& out) { return sgcl::tracked_ptr<typename F::writer>(sgcl::make_tracked<typename F::writer>(out)); },
            [](const io::reader& in) { return sgcl::tracked_ptr<typename F::reader>(sgcl::make_tracked<typename F::reader>(in)); });
    }
}

TEST(CompressFamilies_Tests, EveryCompressorThroughTheFamily) {
    compressor_operations<compress::flate>();
    compressor_operations<compress::zlib>();
    compressor_operations<compress::gzip>();
    compressor_operations<compress::bzip2>();
    compressor_operations<compress::lzma>();
    compressor_operations<compress::xz>();
    compressor_operations<compress::lz4>();
    compressor_operations<compress::snappy>();
    compressor_operations<compress::zstd>();
    compressor_operations<compress::brotli>();
    compressor_operations<MinCompressor>();
}

TEST(CompressFamilies_Tests, EveryArchiveThroughTheFamily) {
    sgcl_test::TempDir dir("families");
    const std::string want = mixed_text(10000);
    {
        io::buffer out;
        compress::zip::writer w{io::writer(out)};
        ASSERT_TRUE(w.add("a.txt", bytes_of(want)));
        ASSERT_TRUE(w.close());
        archive_of<compress::zip::archive>(out.data(), "a.txt", want, (dir.path() / "a.zip").string());
    }
    {
        io::buffer out;
        compress::sevenzip::writer w(out);
        w.add("a.txt", bytes_of(want), {});
        ASSERT_TRUE(w.close());
        archive_of<compress::sevenzip::archive>(out.data(), "a.txt", want, (dir.path() / "a.7z").string());
    }
    archive_of<MinArchive>(bytes_of(want), "only", want, (dir.path() / "a.min").string());
}

TEST(CompressFamilies_Tests, EveryArchiveWriterThroughTheFamily) {
    sgcl_test::TempDir dir("families");
    const std::string file = (dir.path() / "in.txt").string();
    const std::string data = "the data of a file added to an archive";
    std::ofstream(file, std::ios::binary) << data;
    const std::string file2 = (dir.path() / "in2.txt").string();
    const std::string data2 = "the data of a file the task form added";
    std::ofstream(file2, std::ios::binary) << data2;
    const std::string missing = (dir.path() / "missing.txt").string();
    // Every entry the operations add, as a reader of the format reads it
    const std::vector<std::pair<std::string, std::string>> want{
        {"added.txt", "the bytes added by name"}, {"kept.txt", "the bytes the task keeps"}, {"in.txt", data}, {"in2.txt", data2}};
    for (bool by_task : {false, true}) {
        SCOPED_TRACE(by_task ? "async_close" : "close");
        {
            io::buffer out;
            compress::zip::writer w{io::writer(out)};
            archive_writer_operations<compress::zip::writer>(w, file, file2, missing, by_task);
            auto a = compress::zip::archive::from(out.data());
            ASSERT_TRUE(a);
            EXPECT_EQ(a->entries().size(), want.size());
            for (const auto& [name, body] : want) {
                auto got = a->read(sgcl::string(name));
                ASSERT_TRUE(got) << name;
                EXPECT_EQ(text(*got), body);
            }
        }
        {
            io::buffer out;
            compress::sevenzip::writer w(out);
            archive_writer_operations<compress::sevenzip::writer>(w, file, file2, missing, by_task);
            auto a = compress::sevenzip::archive::from(out.data());
            ASSERT_TRUE(a);
            EXPECT_EQ(a->entries().size(), want.size());
            for (const auto& [name, body] : want) {
                auto got = a->read(sgcl::string(name));
                ASSERT_TRUE(got) << name;
                EXPECT_EQ(text(*got), body);
            }
        }
        {
            io::buffer out;
            compress::tar::writer w{io::writer(out)};
            archive_writer_operations<compress::tar::writer>(w, file, file2, missing, by_task);
            compress::tar::reader r{io::reader(out)};
            size_t at = 0;
            for (;;) {
                auto h = r.next();
                ASSERT_TRUE(h);
                if (!*h) {
                    break;
                }
                ASSERT_LT(at, want.size());
                EXPECT_EQ(std::string((*h)->name.as_string_view()), want[at].first);
                auto body = r.read_all();
                ASSERT_TRUE(body);
                EXPECT_EQ(text(*body), want[at].second);
                ++at;
            }
            EXPECT_EQ(at, want.size());
        }
        {
            MinArchiveWriter w;
            archive_writer_operations<MinArchiveWriter>(w, file, file2, missing, by_task);
            const std::vector<std::string> names{"added.txt", "kept.txt", file, file2};
            EXPECT_EQ(w.names, names);
        }
    }
    sgcl::async::scheduler::stop();
}

TEST(CompressFamilies_Tests, EveryCompressedStreamThroughTheFamily) {
    format_streams<compress::flate>();
    format_streams<compress::zlib>();
    format_streams<compress::gzip>();
    format_streams<compress::bzip2>();
    format_streams<compress::lzma>();
    format_streams<compress::xz>();
    format_streams<compress::lz4>();
    format_streams<compress::snappy>();
    format_streams<compress::zstd>();
    format_streams<compress::brotli>();
    stream_operations<compress::lzw::writer, compress::lzw::reader>(
        [](const io::writer& out) { return sgcl::tracked_ptr<compress::lzw::writer>(sgcl::make_tracked<compress::lzw::writer>(out, compress::lzw::order::lsb, 8)); },
        [](const io::reader& in) { return sgcl::tracked_ptr<compress::lzw::reader>(sgcl::make_tracked<compress::lzw::reader>(in, compress::lzw::order::lsb, 8)); });
    stream_operations<MinDeflater, MinInflater>(
        [](const io::writer& out) { return sgcl::tracked_ptr<MinDeflater>(sgcl::make_tracked<MinDeflater>(out)); },
        [](const io::reader& in) { return sgcl::tracked_ptr<MinInflater>(sgcl::make_tracked<MinInflater>(in)); });
}

TEST(CompressFamilies_Tests, AnArchiveIsAHandleOfTheAtomicProtocol) {
    auto made = [](const char* name) {
        io::buffer out;
        compress::zip::writer w{io::writer(out)};
        EXPECT_TRUE(w.add(name, bytes_of(name)));
        EXPECT_TRUE(w.close());
        auto a = compress::zip::archive::from(out.data());
        EXPECT_TRUE(a);
        return *a;
    };
    auto name_of = [](const compress::zip::archive& a) { return std::string(a.entries()[0].name.as_string_view()); };
    compress::zip::archive one = made("one.txt");
    compress::zip::archive two = made("two.txt");
    sgcl::atomic<compress::zip::archive> shared(one);
    EXPECT_EQ(name_of(shared.load()), "one.txt");
    shared.store(two);
    EXPECT_EQ(name_of(shared.load()), "two.txt");
    compress::zip::archive expected = one;   // not what is there: the exchange fails and loads two
    EXPECT_FALSE(shared.compare_exchange_strong(expected, one));
    EXPECT_EQ(name_of(expected), "two.txt");
    EXPECT_TRUE(shared.compare_exchange_strong(expected, one));
    EXPECT_EQ(name_of(shared.load()), "one.txt");
    // a copy shares the archive: the one loaded reads as the one stored
    auto data = shared.load().read("one.txt");
    ASSERT_TRUE(data);
    EXPECT_EQ(text(*data), "one.txt");
    io::buffer seven;
    {
        compress::sevenzip::writer w(seven);
        w.add("s.txt", bytes_of("seven"), {});
        ASSERT_TRUE(w.close());
    }
    auto s = compress::sevenzip::archive::from(seven.data());
    ASSERT_TRUE(s);
    auto slot = compress::sevenzip::archive::from(seven.data());
    ASSERT_TRUE(slot);
    sgcl::atomic_ref<compress::sevenzip::archive> ref(*slot);
    ref.store(*s);
    auto previous = ref.exchange(*s);
    EXPECT_EQ(previous.entries().size(), 1u);
    EXPECT_EQ(text(*slot->read("s.txt")), "seven");
}

TEST(CompressFamilies_Tests, TheTextFormsCompressTheBytesOfTheText) {
    text_forms_are_the_bytes_forms<compress::flate>();
    text_forms_are_the_bytes_forms<compress::zlib>();
    text_forms_are_the_bytes_forms<compress::gzip>();
    text_forms_are_the_bytes_forms<compress::bzip2>();
    text_forms_are_the_bytes_forms<compress::lzma>();
    text_forms_are_the_bytes_forms<compress::xz>();
    text_forms_are_the_bytes_forms<compress::lz4>();
    text_forms_are_the_bytes_forms<compress::snappy>();
    text_forms_are_the_bytes_forms<compress::zstd>();
    text_forms_are_the_bytes_forms<compress::brotli>();
    text_forms_are_the_bytes_forms<MinCompressor>();   // the program's class through the provider
}

TEST(CompressFamilies_Tests, TheTextFormsWithOptions) {
    text_forms_with_options<compress::flate>({.level = 9});
    text_forms_with_options<compress::zlib>({.level = 1});
    text_forms_with_options<compress::gzip>({.level = compress::level::huffman_only});
    text_forms_with_options<compress::bzip2>({.level = 1});
    text_forms_with_options<compress::lzma>({.level = 1});
    text_forms_with_options<compress::xz>({.level = 1});
    text_forms_with_options<compress::lz4>({.level = 9, .block_size = compress::lz4::block_size::kb64});
    text_forms_with_options<compress::zstd>({.level = 1});
    text_forms_with_options<compress::brotli>({.level = 5});
}

// The system's zlib reads what the text forms of flate, zlib and gzip make:
// the expected text is the literal's characters up to its NUL
TEST(CompressFamilies_Tests, TheTextFormsAgainstZlib) {
    const char t[] = "the collector, the pointer, the collector, the pointer";
    std::string out;
    ASSERT_TRUE(z_inflate(text(compress::flate::compress(t)), -15, out));
    EXPECT_EQ(out, t);
    ASSERT_TRUE(z_inflate(text(compress::zlib::compress(t, {.level = 9})), 15, out));
    EXPECT_EQ(out, t);
    ASSERT_TRUE(z_inflate(text(compress::gzip::compress(std::string_view(t))), 31, out));
    EXPECT_EQ(out, t);
}

// An option the format cannot hold throws through the form for text, as it
// did through the class's own (lz4's block size outside the list)
TEST(CompressFamilies_Tests, AnOptionTheFormatCannotHoldThrows) {
    compress::lz4::options o;
    o.block_size = compress::lz4::block_size(3);
    EXPECT_THROW((void)compress::lz4::compress("abc", o), std::invalid_argument);
    EXPECT_THROW((void)compress::lz4::compress(bytes_of("abc"), o), std::invalid_argument);
}
