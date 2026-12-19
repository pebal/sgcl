//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/blocking.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/compress/error.h>
#include <sgcl/compress/bzip2.h>
#include <sgcl/compress/gzip.h>
#include <sgcl/compress/level.h>
#include <sgcl/compress/limits.h>
#include <sgcl/compress/lz4.h>
#include <sgcl/compress/xz.h>
#include <sgcl/compress/zstd.h>
#include <sgcl/compress/detail/files.h>
#include <sgcl/compress/family.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/family.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/detail/path.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/io/file.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/family.h>
#include <sgcl/io/functions.h>
#include <sgcl/io/mixin/reader.h>
#include <sgcl/io/mixin/writer.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/stream.h>
#include <sgcl/io/writer.h>
#include <sgcl/time/datetime.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/time/zone.h>

#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace sgcl::inline v1::compress::tar {
    using error = compress::error;

    // What an entry of the archive is. A type flag the list has no name
    // for is a file, as POSIX says of ustar ('7', contiguous, among them);
    // GNU's 'D' (a directory with the listing of an incremental dump as
    // its data) is a directory, the listing stepped over.
    enum class kind : uint8_t {
        file,
        directory,
        symlink,
        hardlink,
        char_device,
        block_device,
        fifo
    };

    // One entry: what the headers before its data say, the ustar header,
    // the pax records (the archive's global ones and the entry's own) and
    // GNU's long names merged into one. The names are the archive's bytes
    // as they are: nothing is checked or cleaned when the archive is read,
    // and is_local() says whether a name may be joined to a directory.
    // size is the bytes of data the entry has in the archive, which the
    // reader gives and the writer takes: 0 for everything but a file (the
    // size a header of a directory or a link may carry is not data, where
    // Go gives it).
    struct entry {
        string name;
        string link_name;                   // the target of a symlink or a hard link
        tar::kind type = tar::kind::file;
        uint64_t size = 0;
        io::permissions mode = io::permissions::none;
        time::datetime modified;            // in UTC, to the nanosecond a pax record gives
        optional<time::datetime> accessed;  // when the archive has them: pax, GNU, star
        optional<time::datetime> changed;
        int64_t uid = 0;
        int64_t gid = 0;
        string user_name;
        string group_name;
        uint32_t dev_major = 0;             // of a char_device or a block_device
        uint32_t dev_minor = 0;
        vector<pair<string, string>> pax;   // the pax records none of the fields above holds, in order ("comment", "SCHILY.xattr.user.a")

        // Whether name, and link_name where there is one, stay inside the
        // directory the archive is unpacked to (Go's filepath.IsLocal): not
        // empty, not absolute, no ".." that climbs out of it, no backslash
        // (a separator on Windows). A symlink's target is taken from the
        // directory of the link, a hard link's from the archive's root.
        SGCL_API bool is_local() const noexcept;

        friend bool operator==(const entry& a, const entry& b) = default;
    };

    class reader;
    class writer;
}

namespace sgcl::inline v1::compress::detail {
    struct TarReaderState;
    struct TarWriterState;
}

namespace sgcl::inline v1::compress::detail {
    using namespace sgcl::detail;

    inline constexpr size_t TarBlock = 512;
    inline constexpr size_t TarMaxSpecial = size_t(1) << 20;   // a pax header, a GNU long name: 1 MiB, as Go
    inline constexpr int64_t TarMaxOctal11 = (int64_t(1) << 33) - 1;   // eleven octal digits: the size and the time of ustar
    inline constexpr int64_t TarMaxOctal7 = (int64_t(1) << 21) - 1;    // seven: the ids, the mode, the devices

    SGCL_INLINE_HOT uint64_t tar_padding(uint64_t n) noexcept {
        return (TarBlock - n % TarBlock) % TarBlock;
    }

    // A text field: to its first NUL, or the whole field
    SGCL_INLINE_HOT std::string_view tar_string(const uint8_t* p, size_t n) noexcept {
        auto end = static_cast<const uint8_t*>(std::memchr(p, 0, n));
        return std::string_view(reinterpret_cast<const char*>(p), end ? size_t(end - p) : n);
    }

    // An octal field: spaces and NULs around the digits, as every tar
    // writes some; false for anything else. An empty field is 0.
    SGCL_API bool tar_octal(const uint8_t* p, size_t n, int64_t& out) noexcept;

    // A numeric field: octal, or base-256 (GNU, star) when the first
    // byte's top bit is set, the next bit the sign of a two's complement
    // number; false for a number past 64 bits
    SGCL_API bool tar_numeric(const uint8_t* p, size_t n, int64_t& out) noexcept;

    // A decimal of a pax record: an optional sign and digits, in 64 bits
    SGCL_API bool tar_decimal(std::string_view s, int64_t& out) noexcept;

    // Seconds and a part of one, saturated at the ends of a datetime
    SGCL_INLINE_HOT time::datetime tar_time(int64_t seconds, int64_t nanos) noexcept {
        __int128 v = (__int128)seconds * 1000000000 + nanos;
        int64_t ns = v < INT64_MIN ? INT64_MIN : v > INT64_MAX ? INT64_MAX : int64_t(v);
        return time::datetime::from_unix_nano(ns, time::zone::utc());
    }

    // A pax time: seconds, and a fraction of any length after a dot (the
    // digits past the ninth dropped); the fraction of "-1.5" is taken
    // away, as the seconds are negative
    SGCL_API bool tar_pax_time(std::string_view s, time::datetime& out) noexcept;

    SGCL_INLINE_HOT int64_t tar_floor_div(int64_t a, int64_t b) noexcept {
        int64_t q = a / b;
        return (a % b != 0 && (a < 0) != (b < 0)) ? q - 1 : q;
    }

    // A time as a pax record writes it: the seconds, and the fraction
    // without its trailing zeros; before 1970 the sign in front of both
    SGCL_API std::string tar_format_pax_time(int64_t ns) noexcept;

    using TarRecords = std::vector<pair<std::string, std::string>>;

    SGCL_INLINE_HOT bool tar_known_key(std::string_view k) noexcept {
        return k == "path" || k == "linkpath" || k == "size" || k == "uid" || k == "gid" || k == "uname" || k == "gname" || k == "mtime" || k == "atime" || k == "ctime";
    }

    // A record the format allows: a key with no '=' and no NUL, and no NUL
    // in the value of the four records that stand for ustar's strings
    // (other values may hold one: an extended attribute's does)
    SGCL_INLINE_HOT bool tar_valid_record(std::string_view k, std::string_view v) noexcept {
        if (k.empty() || k.find('=') != std::string_view::npos || k.find('\0') != std::string_view::npos) {
            return false;
        }
        if (k == "path" || k == "linkpath" || k == "uname" || k == "gname") {
            return v.find('\0') == std::string_view::npos;
        }
        return true;
    }

    // The records of an extended header, "%d %s=%s\n" each, the length
    // counting itself, into an empty `out`; false for anything else. A key
    // again is the last one's value, in the place of the first: found by
    // an index of the keys (views of p's bytes), so that a header of k
    // keys costs O(k), not O(k²) (audit compress-a 2)
    SGCL_API bool tar_parse_records(const uint8_t* p, size_t n, TarRecords& out) noexcept;

    // The global records ('g' headers) apply to every entry after them, so
    // each such entry gets a copy of them: what the copies take altogether
    // is held to the archive's bytes read times this, plus TarMaxSpecial,
    // so that one global header of 1 MiB before many entries of 512 bytes
    // costs a bounded multiple of the archive and not 1 MiB an entry (a
    // git archive's comment, 60 bytes an entry, stays far below)
    inline constexpr uint64_t TarGlobalCopyRatio = 16;
    inline constexpr uint64_t TarRecordCost = 8;   // a record's own cost in that count, past its key and value

    // The archive's global records: in the order they were first given,
    // indexed by key. A record taken away (an empty value) is left in its
    // place with an empty value and out of the index, and the list is made
    // anew when such records outnumber the live ones, so that a header
    // costs its own records, not the whole list (audit compress-a 2).
    struct TarGlobals {
        TarRecords records;
        std::unordered_map<std::string, size_t, KeyedHash, std::equal_to<>> index;
        uint64_t bytes = 0;   // the keys and values of the live records
        size_t live = 0;
        size_t heap = 0;      // the blocks of the strings past their inline room: the list's keys and values, the index's keys (a figure, DESIGN 1417)

        // The records of one 'g' header over them: a key again takes the
        // new value in its place, an empty value takes the record away
        SGCL_API void merge(TarRecords& r);

        // What a copy of them into an entry costs (TarGlobalCopyRatio)
        SGCL_INLINE_HOT uint64_t cost() const noexcept {
            return bytes + TarRecordCost * live;
        }
    };

    SGCL_API void tar_append_record(std::string& out, std::string_view k, std::string_view v) noexcept;

    // Whether a path stays below the directory it is joined to: its
    // elements walked, a ".." one level up, climbing out of the start
    // not local (Go's filepath.IsLocal, the same as cleaning the path
    // lexically and looking for a leading "..")
    SGCL_INLINE_HOT bool tar_is_local(std::string_view p) noexcept {
        return sgcl::io::detail::is_local_path(p);
    }

    SGCL_API bool tar_is_ascii(std::string_view s) noexcept;

    SGCL_INLINE_HOT std::string tar_entry_text(std::string_view name) noexcept {
        std::string s = "tar: entry ";
        s.append(name);
        s += ": ";
        return s;
    }
}

namespace sgcl::inline v1::compress::tar {


    // Reads an archive entry by entry, as Go's tar.Reader: next() goes to
    // the next entry's header, past whatever of the current one's data
    // was not read, and the reads give that entry's data, exactly its
    // size, then 0 — the stream functions of the mixin (read_all, copy_to)
    // read one entry. The archive may be v7, ustar, pax (an entry's
    // extended header and the global ones, which apply to every entry
    // after them), GNU (long names and links, base-256 numbers, the
    // access and change times) or star; a header's checksum is taken
    // unsigned or signed, as old Sun tar wrote it. The end is two blocks
    // of zeros, one block of zeros and the end of the data, or the end of
    // the data where a header would start, as Go takes it.
    //
    // An extended header or a GNU long name longer than 1 MiB is
    // errc::too_large, and the global records altogether no more; a size
    // that is negative or not a number is invalid_header; data that ends
    // inside an entry is unexpected_end, naming the entry. These stop the
    // reader: every call after gives the same error. A sparse file (GNU
    // 'S', a pax GNU.sparse record) and a GNU multi-volume part are
    // errc::unsupported, which stops only that entry: next() goes on to
    // the one after it.
    // A handle of one word (DESIGN 872): a copy is the same reader (the same
    // place in the archive), a moved-from reader the same reader; a
    // default-constructed one is empty: every operation but operator bool
    // and == throws std::logic_error at the call, an async form before a
    // task is made. The buffer and the records are let go of at the end of
    // the archive, a failure that stops the reader, or the close.
    class reader final
    : public io::mixin::reader<tar::reader> {
    public:
        using families = sgcl::families<io::family::closer, io::family::reader>;

        reader() noexcept = default;

        SGCL_API explicit reader(const io::reader& in);

        // The next entry, nullopt at the end of the archive
        SGCL_API expected<optional<entry>, error> next() const;

        SGCL_API async::task<expected<optional<entry>, error>> async_next() const;

        // The current entry's data; 0 at its end, and before the first
        // entry or after the last
        SGCL_API expected<size_t, io::error> read(span<byte> out) const;

        SGCL_API async::task<expected<size_t, io::error>> async_read(slice<byte> out) const;

        // Closes in, as buffered_reader's close does; the buffer and the
        // records let go of, every later next() and read io::errc::closed
        SGCL_API expected<void, io::error> close() const;

        SGCL_API async::task<expected<void, io::error>> async_close() const;

        // The whole of the last failure: its code, the byte of the archive
        // where it was found, the entry it was in
        SGCL_API const optional<error>& last_error() const;

        // Whether this handle holds a reader
        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return bool(_s);
        }

        // The same reader: the same state
        SGCL_INLINE_HOT friend bool operator==(const reader& a, const reader& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct io::detail::HandleAccess;
        friend struct sgcl::detail::HandleWord;

        // The handle's word, for the atomics (core/detail/handle_word.h)
        SGCL_INLINE_HOT reader(sgcl::detail::FromWord, const tracked_ptr<compress::detail::TarReaderState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<compress::detail::TarReaderState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<compress::detail::TarReaderState>& _handle_word() const noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<compress::detail::TarReaderState>& _stream_state() const noexcept {
            return _s;
        }

        tracked_ptr<compress::detail::TarReaderState> _s;
    };

    // Writes an archive entry by entry, as Go's tar.Writer: write_header
    // then exactly the entry's size in bytes through write (more is
    // errc::invalid_argument, nothing of it written), and close() the two
    // blocks of zeros that end the archive, out left open. A header is
    // ustar when the entry fits in one; otherwise a pax extended header
    // goes before it, with a record for each field that does not: a name
    // past ustar's (100 bytes, or a prefix of 155 and a name of 100 split
    // at a slash) or not ASCII, a link name likewise, a user or group name
    // past 32 bytes or not ASCII, an id past 2097151 or negative, a size
    // of 8 GiB or more, a time with a fraction of a second or outside
    // eleven octal digits (1970 to 2242), an access or change time, and
    // the entry's own records (entry::pax). With an extended header a
    // name past 100 bytes goes into it rather than into the prefix, and
    // the records are in the order of their keys, as Go writes them (the
    // same entries make Go's bytes). A header before the last entry's
    // data is whole, or a close, is errc::invalid_argument, and so is an
    // entry the format cannot hold: an empty name, a NUL in a name, a size
    // for a type that has no data, a device number past 2097151, a pax
    // record that is malformed, given twice or one of the fields'. Every
    // error the writer gives is kept as its first: a failure of out, and
    // the caller's too (a header or a write it cannot take, a write after
    // close); every write_header, write and close after it gives that
    // error at once and writes nothing, so an archive may be written
    // freely and checked once, at the close. None of these errors comes
    // from data read, so none has a place: the message is the words alone.
    // A handle of one word, as the reader; the names written are let go
    // of at the close or the first error.
    class writer final
    : public io::mixin::writer<tar::writer> {
    public:
        // An archive writer, and an io writer of the current entry's data;
        // not io's closer: its close() is the archive's, with the archive's
        // error, as zip's and 7z's (DESIGN 1023). An io::writer made of it
        // binds its state and closes it the same way, the error in io's
        // type (the compress category)
        using families = sgcl::families<family::archive_writer, io::family::writer>;

        using io::mixin::writer<tar::writer>::write;
        using io::mixin::writer<tar::writer>::async_write;

        writer() noexcept = default;

        SGCL_API explicit writer(const io::writer& out);

        SGCL_API expected<void, error> write_header(const entry& e) const;

        SGCL_API async::task<expected<void, error>> async_write_header(entry e) const;

        // The current entry's data: all of it, or nothing when it goes
        // past the entry's size
        SGCL_API expected<size_t, io::error> write(span<const byte> data) const;

        SGCL_API async::task<expected<size_t, io::error>> async_write(slice<const byte> data) const;

        // The file at path as a whole entry, its header and its data, with
        // its mode, its time and its size, read a block at a time: named
        // by the file's own name (path::base), or by `name`. Before
        // anything is written: a writer that failed, is closed or is in an
        // entry's data gives its error, and a path that is not a regular
        // file (links followed) or does not open is the error of this call
        // alone, the archive going on. Once the header is written, a read
        // that fails or a file that changed size leaves the entry short of
        // its header's size: kept, as every error of the archive
        SGCL_API expected<void, error> add_file(string_view path) const;

        SGCL_API expected<void, error> add_file(string_view path, const string& name) const;

        // The task's forms: the file's stat, open and close on the blocking
        // pool, its data read by the file's async_read
        SGCL_API async::task<expected<void, error>> async_add_file(string path) const;

        SGCL_API async::task<expected<void, error>> async_add_file(string path, string name) const;

        // A whole entry: its header (a file of the data's size, mode 0644,
        // modified now; a name ending in '/' a directory, 0755, which takes
        // no data: errc::invalid_argument, kept) and its data. The writer's
        // kept error, of this call or of one before it
        SGCL_API expected<void, error> add(const string& name, span<const byte> data) const;

        SGCL_API async::task<expected<void, error>> async_add(string name, slice<const byte> data) const;

        // The last entry's padding and two blocks of zeros; out stays
        // open. A second close does nothing; the kept error is the result
        // of every close after it.
        SGCL_API expected<void, error> close() const;

        SGCL_API async::task<expected<void, error>> async_close() const;

        // Whether close() was called (it ran, whether or not it succeeded)
        SGCL_API bool is_closed() const;

        // The first error the writer gave, kept (as the reader's
        // last_error): what every header, write and close after it gives
        SGCL_API const optional<error>& last_error() const;

        // Whether this handle holds a writer
        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return bool(_s);
        }

        // The same writer: the same state
        SGCL_INLINE_HOT friend bool operator==(const writer& a, const writer& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct io::detail::HandleAccess;
        friend struct sgcl::detail::HandleWord;

        // The handle's word, for the atomics (core/detail/handle_word.h)
        SGCL_INLINE_HOT writer(sgcl::detail::FromWord, const tracked_ptr<compress::detail::TarWriterState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<compress::detail::TarWriterState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<compress::detail::TarWriterState>& _handle_word() const noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<compress::detail::TarWriterState>& _stream_state() const noexcept {
            return _s;
        }

        // The task's forms: the state held by value for the whole of the
        // task, never this (DESIGN 866)
        SGCL_API static async::task<expected<void, error>> _co_add(tracked_ptr<compress::detail::TarWriterState> s, string name, slice<const byte> data) noexcept;

        SGCL_API static async::task<expected<void, error>> _co_add_file(tracked_ptr<compress::detail::TarWriterState> s, string path, string name) noexcept;

        tracked_ptr<compress::detail::TarWriterState> _s;
    };
}

// The streams are handles: a stream made of one binds its state (io/detail/bind.h)
namespace sgcl::inline v1::io::detail {
    template<>
    inline constexpr bool IsStreamHandle<compress::tar::reader> = true;

    template<>
    struct EmptyHandle<compress::tar::reader> {
        static constexpr const char* name = "compress::tar::reader";
    };

    template<>
    inline constexpr bool IsStreamHandle<compress::tar::writer> = true;

    template<>
    struct EmptyHandle<compress::tar::writer> {
        static constexpr const char* name = "compress::tar::writer";
    };

    // the states' tables, made by the library where the states are complete (src/compress/tar.cpp)
    template<>
    SGCL_API const ReaderTable& reader_table<compress::detail::TarReaderState>() noexcept;

    template<>
    SGCL_API const WriterTable& writer_table<compress::detail::TarWriterState>() noexcept;
}

namespace sgcl::inline v1::compress::detail {
    // What a tar file is wrapped in, by its first bytes: gzip (1f 8b),
    // xz (fd 37 7a 58 5a 00), bzip2 ("BZh"), zstd (28 b5 2f fd), lz4
    // (04 22 4d 18, the legacy 02 21 4c 18), or nothing. A skippable frame
    // (5? 2a 4d 18), which zstd and lz4 share, is a sign of neither.
    enum class TarWrap : uint8_t {
        none,
        gzip,
        xz,
        bzip2,
        zstd,
        lz4
    };

    SGCL_API TarWrap tar_wrap_of(const unsigned char* head, size_t got) noexcept;

    // By the first bytes of an open file, read from its start
    SGCL_API expected<TarWrap, error> tar_wrap_of(const io::file& f);

    // The archive's bytes as a stream, unwrapped
    SGCL_INLINE_HOT io::reader tar_input(const io::reader& f, TarWrap w) noexcept {
        switch (w) {
            case TarWrap::gzip: return io::reader(gzip::reader(f));
            case TarWrap::xz: return io::reader(xz::reader(f));
            case TarWrap::bzip2: return io::reader(bzip2::reader(f));
            case TarWrap::zstd: return io::reader(zstd::reader(f));
            case TarWrap::lz4: return io::reader(lz4::reader(f));
            default: return f;
        }
    }

    // What a tar file is to be wrapped in, by its name: .tar.gz and .tgz
    // gzip, .tar.xz and .txz xz, .tar.bz2, .tbz2 and .tbz bzip2, .tar.zst
    // and .tzst zstd, .tar.lz4 lz4
    SGCL_API TarWrap tar_wrap_by_name(std::string_view name) noexcept;

    // The level of a tool's -N for zstd, lz4 and bzip2, which have no 0
    // (and no huffman_only): their 1
    SGCL_INLINE_HOT int tar_tool_level(const optional<compress::level>& l, int fallback) noexcept {
        if (!l) {
            return fallback;
        }
        return l->value() < 1 ? 1 : l->value();
    }

    // The bytes of one pass over an archive: the stream unwrapped, and
    // whether it was wrapped (a wrapped one is read to its end)
    struct TarPass {
        io::reader input;
        bool wrapped = false;
    };

    // One pass over the archive: every entry given to f with the reader
    // standing at its data; the reader's error, or f's, ends it
    template<class F>
    expected<void, error> tar_each(TarPass& pass, F f) {
        tar::reader r(pass.input);
        for (;;) {
            auto e = r.next();
            if (!e) {
                return unexpected(e.error());
            }
            if (!*e) {
                break;
            }
            if (auto done = f(**e, r); !done) {
                return done;
            }
        }
        // the compressed stream read to its end past the archive's end
        // blocks: its checksum (zstd's XXH64, lz4's XXH32, gzip's and
        // bzip2's CRC, xz's check) is at the end, and is what finds a
        // byte changed in a file's data
        if (pass.wrapped) {
            if (auto rest = io::copy(io::discard, pass.input); !rest) {
                return unexpected(archive_error(rest.error()));
            }
        }
        return {};
    }

    // What both passes check of every entry, in the order of the archive:
    // its name and link stay inside (is_local), a symbolic link's target is
    // at most 4096 bytes (as zip's and 7z's are: what symlink takes on
    // Linux, and the bound of its resolution on disk), it goes through none
    // of the archive's symbolic links listed before it, the entries are at
    // most max_entries and their sizes at most max_size together (0: no
    // bound)
    struct TarExtractCheck {
        static constexpr size_t MaxTarget = 4096;

        uint64_t max_size;
        uint64_t max_entries;
        uint64_t total = 0;
        uint64_t count = 0;

        SGCL_API expected<void, error> operator()(const tar::entry& e, const ArchiveLinks& links) noexcept;
    };

    // The archive under the directory in two passes over the bytes
    // open(0) and open(1) give, the same archive read twice: the first
    // checks every entry and the chains of its links before anything is
    // written (a name against the links listed before it, a symbolic link
    // against the names listed before it: every name against every link,
    // in one reading), the second writes, checking every entry again (the
    // bytes of the second pass are not trusted to be the first's: a file
    // changed between the passes is caught where it differs). TreeWriter
    // makes every entry under the directory's descriptor, links never
    // followed, and the links last.
    template<class Open>
    expected<void, error> tar_extract_passes(Open open, string_view directory, uint64_t max_size, uint64_t max_entries) {
        auto first = open(0);
        if (!first) {
            return unexpected(first.error());
        }
        ArchiveLinks seen;
        TarExtractCheck check{max_size, max_entries};
        auto checked = tar_each(*first, [&](const tar::entry& e, const tar::reader&) -> expected<void, error> {
            if (auto ok = check(e, seen); !ok) {
                return ok;
            }
            // a link that a name listed before it goes through ("t/f", then
            // t -> ...), or the link's own name ("d/l/.." is the link d, and
            // goes through d): its name listed first, as zip and 7z check
            // every name against every link, the link's own among them
            seen.name(e.name.as_string_view());
            if (e.type == tar::kind::symlink && seen.named_through(e.name.as_string_view())) {
                return unexpected(no_place(errc::insecure_path, string("tar: an entry's name goes through a symbolic link of the archive listed after it: ") + e.name));
            }
            if (e.type == tar::kind::symlink) {
                seen.symlink(e.name.as_string_view(), e.link_name.as_string_view());
            } else if (e.type == tar::kind::hardlink) {
                seen.hardlink(e.name.as_string_view(), e.link_name.as_string_view());
            }
            return {};
        });
        if (!checked) {
            return checked;
        }
        if (const std::string* bad = seen.escaping()) {
            return unexpected(no_place(errc::insecure_path, string("tar: a link's target goes through a symbolic link of the archive: " + *bad)));
        }
        auto second = open(1);
        if (!second) {
            return unexpected(second.error());
        }
        TreeWriter out;
        if (auto started = out.start(directory); !started) {
            return started;
        }
        TarExtractCheck again{max_size, max_entries};
        auto written = tar_each(*second, [&](const tar::entry& e, const tar::reader& r) -> expected<void, error> {
            if (auto ok = again(e, out.links()); !ok) {
                return ok;
            }
            // and against every symbolic link of the first pass (which
            // refused a name listed before its link already: here for the
            // bytes of a second pass that differ)
            if (seen.through_link(e.name.as_string_view())) {
                return unexpected(no_place(errc::insecure_path, string("tar: an entry's name goes through a symbolic link of the archive: ") + e.name));
            }
            std::string_view name = e.name.as_string_view();
            switch (e.type) {
                case tar::kind::directory:
                    return out.directory(name, e.mode);
                case tar::kind::file:
                    return out.file(name, e.mode, optional<time::datetime>(e.modified), r, 0);
                case tar::kind::symlink:
                    out.symlink(name, e.link_name.as_string_view());
                    return {};
                case tar::kind::hardlink:
                    out.hardlink(name, e.link_name.as_string_view());
                    return {};
                default:
                    return {};   // a device or a fifo: made by root only, left out as Go's tools leave them
            }
        });
        if (!written) {
            return written;
        }
        return out.finish();
    }

    // The archive file opened once: both passes read that open file from
    // its start, never the path again (another file put at the path
    // between the passes is not read)
    SGCL_API expected<void, error> tar_extract(string_view archive_path, string_view directory, uint64_t max_size, uint64_t max_entries);

    SGCL_API expected<void, error> tar_create(string_view directory, string_view archive_path, const optional<compress::level>& level);
}

namespace sgcl::inline v1::compress::tar {
    // What extract and create take besides the paths
    struct options {
        // create: the level of the compressor around the archive. Unset,
        // each format's own tool's default: gzip 6, xz 6, bzip2 9, zstd 3,
        // lz4 1. Set, 0..9 as the tool's -N: gzip's and xz's as they are,
        // zstd -N, lz4 -N (2..9 its HC levels), bzip2 -N (blocks of N x 100
        // KB); 0 and huffman_only are zstd's, lz4's and bzip2's 1, and
        // huffman_only is xz's 0
        optional<compress::level> level;
        uint64_t max_size = limits{}.max_size;    // extract: the files' bytes together past which nothing is written (errc::too_large); 1 GiB, 0: none
        uint64_t max_entries = limits{}.max_entries;   // extract: the entries past which nothing is written (errc::too_large); 1 000 000, 0: none
    };

    namespace detail {
        inline async::task<expected<void, error>> tar_extract_task(string archive_path, string directory, uint64_t max, uint64_t entries) noexcept {
            co_return co_await async::spawn_blocking([archive_path, directory, max, entries] { return compress::detail::tar_extract(archive_path, directory, max, entries); });
        }

        inline async::task<expected<void, error>> tar_create_task(string directory, string archive_path, optional<compress::level> l) noexcept {
            co_return co_await async::spawn_blocking([directory, archive_path, l] { return compress::detail::tar_create(directory, archive_path, l); });
        }
    }

    // The archive unpacked under the directory: tar::extract("site.tar.gz",
    // "site"). gzip, xz, bzip2, zstd and lz4 around the archive are read by
    // its first bytes, whatever its name. Every name is checked before anything is
    // written: one that would leave the directory, or a link whose target
    // would, or a name or a target that goes through a symbolic link of the
    // archive (a chain such as "a" -> "." and "t" -> "a/.."), is
    // errc::insecure_path and nothing is written, in whatever order the
    // archive lists a name and the link it goes through; so is a total past
    // options::max_size (errc::too_large; 1 GiB by default, as decompress
    // has it: an archive comes from outside, tar -x has no bound, this one
    // has), more entries than options::max_entries (errc::too_large; a
    // million by default), and a symbolic link's target of more than 4096
    // bytes (errc::too_large). A name longer than the system's PATH_MAX is
    // the system's ENAMETOOLONG when it is reached. Directories, files with
    // their mode and time, symbolic and hard links (made last); a device or
    // a fifo is left out.
    // The mode without setuid and setgid (a directory keeps its sticky bit):
    // the owner is not restored, so the file is the unpacking user's. The
    // archive file is opened once and read twice, the second reading checked
    // again. Every entry is made with no link followed under the directory:
    // a link there already on the way is errc::insecure_path, and so is a
    // new link whose target would leave the directory through one. A file
    // there already is replaced.
    SGCL_API expected<void, error> extract(string_view archive_path, string_view directory, const options& o = {});

    // The same in a task, on the blocking pool
    SGCL_API async::task<expected<void, error>> async_extract(string archive_path, string directory, options o = {}) noexcept;

    // The directory packed into the archive: tar::create("site",
    // "site.tar.gz"). The name says what wraps the archive: .tar.gz and
    // .tgz gzip, .tar.xz and .txz xz, .tar.bz2, .tbz2 and .tbz bzip2,
    // .tar.zst and .tzst zstd, .tar.lz4 lz4 (at options::level), anything
    // else none.
    // The entries are named from the directory ("index.html", "css/",
    // "css/site.css"), as Go's AddFS names them, in lexical order, with
    // their mode and time; symbolic links as links, not followed; a
    // socket, a device or a fifo left out. A failure removes the file.
    SGCL_API expected<void, error> create(string_view directory, string_view archive_path, const options& o = {});

    SGCL_API async::task<expected<void, error>> async_create(string directory, string archive_path, options o = {}) noexcept;
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::compress::tar::entry) == 168);
    static_assert(alignof(sgcl::compress::tar::entry) == 8);
    static_assert(sizeof(sgcl::compress::tar::reader) == 8);
    static_assert(alignof(sgcl::compress::tar::reader) == 8);
    static_assert(sizeof(sgcl::compress::tar::writer) == 8);
    static_assert(alignof(sgcl::compress::tar::writer) == 8);
    static_assert(sizeof(sgcl::compress::tar::options) == 24);
    static_assert(alignof(sgcl::compress::tar::options) == 8);
}
#endif
// ABI layout end
