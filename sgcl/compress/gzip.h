//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/coroutine.h>
#include <sgcl/compress/detail/stream.h>
#include <sgcl/compress/error.h>
#include <sgcl/compress/family.h>
#include <sgcl/compress/level.h>
#include <sgcl/compress/limits.h>
#include <sgcl/compress/mixin/compressor.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/hash/crc32.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/async/blocking.h>
#include <sgcl/io/detail/beneath.h>
#include <sgcl/io/file.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <sgcl/time/datetime.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>

namespace sgcl::inline v1::compress {
    // gzip's header (RFC 1952): every field optional. The name and the
    // comment are ISO 8859-1 in the format; a program's are UTF-8 and are
    // converted both ways where ISO 8859-1 holds them, and are written as
    // their UTF-8 bytes where it does not, as gzip(1) writes a file's name
    // (detail::gzip_text_bytes); read, bytes that are UTF-8 are taken as
    // they are. A NUL in either is invalid_argument when written.
    struct gzip_header {
        string name;
        string comment;
        optional<time::datetime> modified;
        vector<byte> extra;
        uint8_t os = 255;   // 255: unknown, as Go writes
    };
}

namespace sgcl::inline v1::compress::detail {
    struct GzipFormat {
        static constexpr const char* name = "gzip";
        static constexpr bool members = true;
        static constexpr bool refuses = true;
        static constexpr size_t MaxHeader = size_t(1) << 20;
        gzip_header head;
        hash::crc32 sum;
        uint32_t size = 0;

        template<class Out>
        const char* start(Out& out, int lvl) noexcept {
            auto name = gzip_text_bytes(head.name);
            auto comment = gzip_text_bytes(head.comment);
            if (name.find('\0') != std::string::npos) {
                return "gzip: a name with a NUL";
            }
            if (comment.find('\0') != std::string::npos) {
                return "gzip: a comment with a NUL";
            }
            if (head.extra.size() > 65535) {
                return "gzip: an extra field longer than 65535 bytes";
            }
            uint8_t flags = 0;
            if (!head.extra.empty()) flags |= 4;
            if (!name.empty()) flags |= 8;
            if (!comment.empty()) flags |= 16;
            out.push_back(0x1F);
            out.push_back(0x8B);
            out.push_back(8);
            out.push_back(flags);
            int64_t t = head.modified ? head.modified->unix_seconds() : 0;
            put_le32(out, t > 0 && t <= int64_t(UINT32_MAX) ? uint32_t(t) : 0);
            out.push_back(lvl == level::smallest ? 2 : lvl == level::fastest ? 4 : 0);
            out.push_back(head.os);
            if (flags & 4) {
                out.push_back(uint8_t(head.extra.size()));
                out.push_back(uint8_t(head.extra.size() >> 8));
                auto e = reinterpret_cast<const uint8_t*>(head.extra.data());
                out.insert(out.end(), e, e + head.extra.size());
            }
            if (flags & 8) {
                out.insert(out.end(), name.begin(), name.end());
                out.push_back(0);
            }
            if (flags & 16) {
                out.insert(out.end(), comment.begin(), comment.end());
                out.push_back(0);
            }
            return nullptr;
        }

        SGCL_INLINE_HOT void update(const uint8_t* p, size_t n) noexcept {
            sum.update(span<const byte>(reinterpret_cast<const byte*>(p), n));
            size += uint32_t(n);
        }

        template<class Out>
        SGCL_INLINE_HOT void finish(Out& out) noexcept {
            put_le32(out, sum.value());
            put_le32(out, size);
        }

        // A header whose name or comment ends past its first MaxHeader
        // bytes (1 MiB) is errc::too_large, in a stream and in memory
        // alike, so a text converted (gzip_text) is under 1 MiB and the
        // parse throws nothing (DESIGN 1016; before, a text in memory of any
        // length was taken, and one past 2 GiB threw length_error). A
        // stream gives the header again, from its first byte,
        // with more bytes after it each time until it is whole: the ends
        // of the name and the comment found are kept, the search for the
        // next goes on where the last one stopped, and nothing is copied
        // or converted before the header is whole, so a header that comes
        // a byte a read is looked at once, not once a byte (audit compress-a 6)
        SGCL_API Parsed header(const uint8_t* p, size_t n) noexcept;

        SGCL_INLINE_HOT Parsed trailer(const uint8_t* p, size_t n) noexcept {
            if (n < 8) {
                return Parsed::need();
            }
            if (le32(p) != sum.value()) {
                return Parsed::fail(errc::checksum, "gzip: CRC-32 mismatch");
            }
            if (le32(p + 4) != size) {
                return Parsed::fail(errc::corrupt, "gzip: length in the trailer does not match the data");
            }
            return Parsed::done(8);
        }

        SGCL_INLINE_HOT void reset() noexcept {
            sum = hash::crc32();
            size = 0;
            _parsed(Parsed::need());
        }

    private:
        // the search of a header given again (header()): the end of the
        // name and of the comment found (0: not yet), and how far the
        // search for the one not found has looked
        size_t _text_end[2] = {0, 0};
        size_t _scanned = 0;

        // The search forgotten (a header parsed, or refused): the next
        // header starts anew
        SGCL_INLINE_HOT Parsed _parsed(Parsed r) noexcept {
            _text_end[0] = _text_end[1] = 0;
            _scanned = 0;
            return r;
        }
    };
}

namespace sgcl::inline v1::compress {
    // gzip (RFC 1952): DEFLATE between a header — a name, a comment, a
    // time, an extra field — and the CRC-32 and the length of the data;
    // .gz files and HTTP's Content-Encoding. A gzip stream may be several
    // members one after another (cat a.gz b.gz), which a reader reads as
    // one stream, as gunzip and Go do, unless given gzip::single_member.
    class gzip
    : public mixin::compressor<gzip> {
    public:
        using families = sgcl::families<family::compressor>;

        using error = compress::error;
        using header = gzip_header;

        struct options {
            compress::level level;
            gzip::header header;
        };

        struct single_member_t {
            explicit single_member_t() = default;
        };
        static constexpr single_member_t single_member{};

        class writer;
        class reader;

        // What compress_file and decompress_file take besides the path
        struct file_options {
            compress::level level;   // compress_file: 6 by default
            bool keep = true;        // the original stays; false removes it once the other is whole, as gzip(1) without -k
        };

        // A file compressed beside itself, as gzip(1): path + ".gz", with
        // the file's name in the header (its bytes as they are past ISO
        // 8859-1, as gzip(1) writes them) and its time and mode on the new
        // file. A .gz there already is written over. (The overloads without
        // options stand for a default argument, which a nested struct with
        // member initializers cannot be inside its class.)
        SGCL_API static expected<void, error> compress_file(string_view path);
        SGCL_API static expected<void, error> compress_file(string_view path, const file_options& o);
        SGCL_API static async::task<expected<void, error>> async_compress_file(string path) noexcept;
        SGCL_API static async::task<expected<void, error>> async_compress_file(string path, file_options o) noexcept;

        // The reverse, as gunzip: path without its ".gz" (another name is
        // errc::invalid_argument), every member, the time of the .gz on the
        // file made
        SGCL_API static expected<void, error> decompress_file(string_view path);
        SGCL_API static expected<void, error> decompress_file(string_view path, const file_options& o);
        SGCL_API static async::task<expected<void, error>> async_decompress_file(string path) noexcept;
        SGCL_API static async::task<expected<void, error>> async_decompress_file(string path, file_options o) noexcept;

        SGCL_API static vector<byte> compress(span<const byte> data) noexcept;

        // A header the format cannot write — a name or a comment with a
        // NUL, an extra field past 65535 bytes — is the program's mistake:
        // std::invalid_argument (the writer's first write reports it as
        // errc::invalid_argument)
        SGCL_INLINE_HOT static vector<byte> compress(span<const byte> data, const options& o) {
            detail::GzipFormat f;
            f.head = o.header;
            return detail::compress_all(detail::bytes(data), data.size(), o.level.value(), f, {});
        }

        // Text — a string, a text slice, a std::string, a literal, a
        // std::string_view: the provider's compress(string_view) and its
        // form with the options (mixin/compressor.h), the text's bytes
        // where they lie
        using compressor::compress;

        // Every member, one after another; a header's name or comment past
        // its first 1 MiB is errc::too_large (GzipFormat::MaxHeader)
        SGCL_API static expected<vector<byte>, error> decompress(span<const byte> data) noexcept;

        SGCL_INLINE_HOT static expected<vector<byte>, error> decompress(span<const byte> data, const limits& l) noexcept {
            // the length of the last member is the size to expect
            size_t hint = data.size() >= 18 ? detail::le32(detail::bytes(data) + data.size() - 4) : 0;
            return detail::decompress_all(detail::bytes(data), data.size(), l, detail::GzipFormat(), {}, std::min<size_t>(hint, size_t(l.max_size)));
        }
    };

    // Writes the header before the first bytes; a header the format
    // cannot write (a NUL in the name or the comment, an extra field past
    // 65535 bytes) fails that first write (or close) with
    // errc::invalid_argument. A handle of one word (DESIGN 872): a copy is
    // the same writer, a moved-from writer the same writer; a
    // default-constructed one is empty
    class gzip::writer final
    : public detail::DeflateWriter<gzip::writer, detail::GzipFormat> {
    public:
        using families = sgcl::families<family::stream_writer>;

        using DeflateWriter::DeflateWriter;

        writer() noexcept = default;

        SGCL_INLINE_HOT explicit writer(const io::writer& out)
        : writer(out, options{}) {
        }

        SGCL_INLINE_HOT writer(const io::writer& out, const options& o)
        : DeflateWriter(out, o.level.value(), _format(o), {}) {
        }

    private:
        SGCL_INLINE_HOT static detail::GzipFormat _format(const options& o) noexcept {
            detail::GzipFormat f;
            f.head = o.header;
            return f;
        }
    };

    // A handle of one word, as the writer
    class gzip::reader final
    : public detail::InflateReader<gzip::reader, detail::GzipFormat> {
    public:
        using families = sgcl::families<family::stream_reader>;

        using InflateReader::InflateReader;

        reader() noexcept = default;

        SGCL_INLINE_HOT explicit reader(const io::reader& in)
        : InflateReader(in, {}) {
        }

        SGCL_INLINE_HOT reader(const io::reader& in, gzip::single_member_t)
        : InflateReader(in, {}, true) {
        }

        // The header of the current member, read now if it was not yet
        SGCL_API expected<gzip::header, error> header() const;

        SGCL_API async::task<expected<gzip::header, error>> async_header() const;
    };
}

// The streams are handles: a stream made of one binds its state (io/detail/bind.h)
namespace sgcl::inline v1::io::detail {
    template<>
    inline constexpr bool IsStreamHandle<compress::gzip::writer> = true;

    template<>
    struct EmptyHandle<compress::gzip::writer> {
        static constexpr const char* name = "compress::gzip::writer";
    };

    template<>
    inline constexpr bool IsStreamHandle<compress::gzip::reader> = true;

    template<>
    struct EmptyHandle<compress::gzip::reader> {
        static constexpr const char* name = "compress::gzip::reader";
    };

    // the states' tables, made by the library where the states are complete (src/compress/gzip.cpp)
    template<>
    SGCL_API const WriterTable& writer_table<compress::detail::DeflateWriterState<compress::detail::GzipFormat>>() noexcept;

    template<>
    SGCL_API const ReaderTable& reader_table<compress::detail::InflateReaderState<compress::detail::GzipFormat>>() noexcept;
}

namespace sgcl::inline v1::compress::detail {
    // A failure of the copy into the gzip writer: the writer's own (a
    // header it cannot write) as its code, a failure of a file as
    // errc::io; neither has a place in any data (the file read is not
    // compressed, the .gz is what is written)
    SGCL_API error gzip_io_error(const io::error& e) noexcept;

    // The file a gzip_*_file call writes: a temporary beside out_path (io's
    // TempBeside: a name of its own made with O_EXCL, so never a file, a
    // symbolic link or a FIFO somebody put at out_path or beside it),
    // given the input's permission bits (no set-id bit; the umask
    // applied) and its modification time on the descriptor, and renamed
    // over out_path once whole. A link at out_path ("a.gz" -> a victim's
    // file) is replaced, never written through, and the input is never
    // truncated by an output that is a link to it (audit compress-enc 6).
    // Not committed, the temporary is removed
    struct GzipOutput {
        io::detail::TempBeside temp;
        optional<io::file> file;

        SGCL_API expected<void, error> open(const string& out_path, const io::file_info& info) noexcept;

        // the input's time set, the file closed and renamed over out_path
        SGCL_API expected<void, error> finish(const string& out_path, const io::file_info& info) noexcept;

        SGCL_API ~GzipOutput();
    };

    // Compressing a file: no error has a place, as nothing compressed is
    // read; every failure is of a file or of the writer
    SGCL_API expected<void, error> gzip_compress_file(string_view path, compress::level level, bool keep);

    // Decompressing a file: an error of the .gz's data (or of its read)
    // where the reader found it; a name, a file that does not open, a
    // failure of the file written with no place
    SGCL_API expected<void, error> gzip_decompress_file(string_view path, bool keep);
}

namespace sgcl::inline v1::compress {
    namespace detail {
        inline async::task<expected<void, error>> gzip_compress_file_task(string path, compress::level l, bool keep) noexcept {
            co_return co_await async::spawn_blocking([path, l, keep] { return gzip_compress_file(path, l, keep); });
        }

        inline async::task<expected<void, error>> gzip_decompress_file_task(string path, bool keep) noexcept {
            co_return co_await async::spawn_blocking([path, keep] { return gzip_decompress_file(path, keep); });
        }
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::compress::gzip_header) == 72);
    static_assert(alignof(sgcl::compress::gzip_header) == 8);
    static_assert(sizeof(sgcl::compress::gzip::writer) == 8);
    static_assert(alignof(sgcl::compress::gzip::writer) == 8);
    static_assert(sizeof(sgcl::compress::gzip::reader) == 8);
    static_assert(alignof(sgcl::compress::gzip::reader) == 8);
}
#endif
// ABI layout end
