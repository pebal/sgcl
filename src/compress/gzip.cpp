//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/gzip.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/compress/detail/stream.h>
#include <sgcl/compress/error.h>
#include <sgcl/compress/gzip.h>
#include <sgcl/compress/level.h>
#include <sgcl/compress/limits.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/hash/crc32.h>
#include <sgcl/io/detail/beneath.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/detail/tables.h>
#include <sgcl/io/error.h>
#include <sgcl/io/file.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/functions.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>
#include <src/compress/detail/stream_state.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::compress::detail {
    auto GzipFormat::header(const uint8_t* p, size_t n) noexcept -> Parsed {
        if (n < 10) {
            return Parsed::need();
        }
        if (_scanned > n || _text_end[0] >= n || _text_end[1] >= n) {
            _parsed(Parsed::need());   // fewer bytes than before: not the header searched, start anew
        }
        if (p[0] != 0x1F || p[1] != 0x8B) {
            return _parsed(Parsed::fail(errc::invalid_header, "gzip: not a gzip stream"));
        }
        if (p[2] != 8) {
            return _parsed(Parsed::fail(errc::unsupported, "gzip: compression method other than deflate"));
        }
        uint8_t flags = p[3];
        if (flags & 0xE0) {
            return _parsed(Parsed::fail(errc::invalid_header, "gzip: reserved header flags set"));
        }
        size_t at = 10;
        size_t extra_at = 0, xlen = 0;
        if (flags & 4) {
            if (n < at + 2) {
                return n >= MaxHeader ? _parsed(Parsed::fail(errc::too_large, "gzip: header longer than 1 MiB")) : Parsed::need();
            }
            xlen = size_t(p[at]) | size_t(p[at + 1]) << 8;
            at += 2;
            if (n < at + xlen) {
                return Parsed::need();
            }
            extra_at = at;
            at += xlen;
        }
        size_t text_at[2] = {0, 0};
        for (int field = 0; field < 2; ++field) {
            if (!(flags & (field == 0 ? 8 : 16))) {
                continue;
            }
            if (!_text_end[field]) {
                // the text's NUL looked for within the header's first
                // MaxHeader bytes alone, in a stream's header and in one
                // whole in memory alike: a name or comment past it is
                // refused, never searched for or converted (DESIGN 1016;
                // before, memory's took one of any length, and one past 2
                // GiB threw from its conversion)
                const size_t bound = std::min(n, MaxHeader);
                const size_t from = std::max(at, _scanned);
                auto end = from < bound ? static_cast<const uint8_t*>(std::memchr(p + from, 0, bound - from)) : nullptr;
                if (!end) {
                    _scanned = bound;   // no NUL before bound: the next call looks past it
                    return n >= MaxHeader ? _parsed(Parsed::fail(errc::too_large, "gzip: header longer than 1 MiB")) : Parsed::need();
                }
                _text_end[field] = size_t(end - p);
            }
            text_at[field] = at;
            at = _text_end[field] + 1;
        }
        if (flags & 2) {
            if (n < at + 2) {
                return Parsed::need();
            }
            // the header's CRC-16: the low half of the CRC-32 of the header before it
            uint16_t want = uint16_t(p[at] | p[at + 1] << 8);
            if (uint16_t(hash::crc32::of(span<const byte>(reinterpret_cast<const byte*>(p), at))) != want) {
                return _parsed(Parsed::fail(errc::checksum, "gzip: header CRC-16 mismatch"));
            }
            at += 2;
        }
        // whole: its fields
        gzip_header h;
        uint32_t mtime = le32(p + 4);
        if (mtime) {
            h.modified = time::datetime::from_unix(int64_t(mtime), time::zone::utc());
        }
        h.os = p[9];
        if (flags & 4) {
            h.extra = to_vector(p + extra_at, xlen);
        }
        for (int field = 0; field < 2; ++field) {
            if (flags & (field == 0 ? 8 : 16)) {
                (field == 0 ? h.name : h.comment) = gzip_text(p + text_at[field], _text_end[field] - text_at[field]);
            }
        }
        _parsed(Parsed::need());
        head = h;
        sum = hash::crc32();
        size = 0;
        return Parsed::done(at);
    }

    error gzip_io_error(const io::error& e) noexcept {
        if (&e.code().category() == &compress_category()) {
            return no_place(errc(e.code().value()), string(e.message()));
        }
        return no_place(e);
    }

    auto GzipOutput::open(const string& out_path, const io::file_info& info) noexcept -> expected<void, error> {
        const int fd = temp.open(out_path.as_string_view(), static_cast<mode_t>(io::detail::safe_mode(static_cast<unsigned>(info.mode), false)));
        if (fd < 0) {
            return unexpected(no_place(io::last_error("open", out_path)));
        }
        file.emplace(io::from_fd(fd, out_path));
        return {};
    }

    auto GzipOutput::finish(const string& out_path, const io::file_info& info) noexcept -> expected<void, error> {
        const auto secs = std::chrono::floor<std::chrono::seconds>(info.modified.time_since_epoch());
        struct timespec times[2];
        times[0].tv_sec = 0;
        times[0].tv_nsec = UTIME_OMIT;
        times[1].tv_sec = static_cast<time_t>(secs.count());
        times[1].tv_nsec = static_cast<long>((info.modified.time_since_epoch() - secs).count());
        (void)io::detail::FileAccess::with_fd(*file, [&](int fd) noexcept { (void)::futimens(fd, times); });
        auto closed = file->close();
        file.reset();
        if (!closed) {
            return unexpected(no_place(closed.error()));
        }
        if (!temp.commit()) {
            return unexpected(no_place(io::last_error("rename", out_path)));
        }
        return {};
    }

    // The path is read: the file opened from it is closed before the
    // return, so its copy, made once here, sits beside the system calls
    // (DESIGN 962 Q4, 967)
    expected<void, error> gzip_compress_file(string_view path_view, compress::level level, bool keep) {
        const string path(path_view);
        auto info = io::stat(path);
        if (!info) {
            return unexpected(no_place(info.error()));
        }
        auto in = io::open(path);
        if (!in) {
            return unexpected(no_place(in.error()));
        }
        const string out_path = path + ".gz";
        GzipOutput out;
        if (auto opened = out.open(out_path, *info); !opened) {
            (void)in->close();
            return opened;
        }
        gzip::options o;
        o.level = level;
        std::string_view name = path.as_string_view();
        if (auto slash = name.rfind('/'); slash != std::string_view::npos) {
            name.remove_prefix(slash + 1);
        }
        o.header.name = string(name);
        o.header.modified = time::datetime::from_unix_nano(int64_t(info->modified.time_since_epoch().count()), time::zone::utc());
        o.header.os = 3;   // Unix, as gzip(1) there writes
        expected<void, error> r;
        {
            gzip::writer z(*out.file, o);   // a handle: a value of it binds its state (DESIGN 872)
            auto copied = io::copy(z, *in);
            if (!copied) {
                r = unexpected(gzip_io_error(copied.error()));
            }
            if (auto c = z.close(); r && !c) {
                r = unexpected(gzip_io_error(c.error()));
            }
        }
        (void)in->close();
        if (!r) {
            return r;   // the temporary removed by out
        }
        if (auto done = out.finish(out_path, *info); !done) {
            return done;
        }
        if (!keep) {
            if (auto removed = io::remove(path); !removed) {
                return unexpected(no_place(removed.error()));
            }
        }
        return {};
    }

    expected<void, error> gzip_decompress_file(string_view path, bool keep) {
        std::string_view name = path;
        if (name.size() <= 3 || name.substr(name.size() - 3) != ".gz") {
            return unexpected(no_place(errc::invalid_argument, string("gzip: a name that does not end in .gz: ") + path));
        }
        auto info = io::stat(path);
        if (!info) {
            return unexpected(no_place(info.error()));
        }
        auto in = io::open(string(path));
        if (!in) {
            return unexpected(no_place(in.error()));
        }
        const string out_path = string(name.substr(0, name.size() - 3));
        GzipOutput out;
        if (auto opened = out.open(out_path, *info); !opened) {
            (void)in->close();
            return opened;
        }
        expected<void, error> r;
        {
            gzip::reader z(*in);   // a handle: a value of it binds its state (DESIGN 872)
            auto copied = io::copy(*out.file, z);
            if (!copied) {
                // the data's error or in's, as the reader keeps it where it
                // was found; else the file written failed
                r = unexpected(z.last_error() ? *z.last_error() : no_place(copied.error()));
            }
        }
        (void)in->close();
        if (!r) {
            return r;   // the temporary removed by out
        }
        if (auto done = out.finish(out_path, *info); !done) {
            return done;
        }
        if (!keep) {
            if (auto removed = io::remove(path); !removed) {
                return unexpected(no_place(removed.error()));
            }
        }
        return {};
    }
}

namespace sgcl::inline v1::compress::detail {
    GzipOutput::~GzipOutput() {
        if (file) {
            (void)file->close();
        }
    }
}

namespace sgcl::inline v1::compress {
    auto gzip::reader::header() const -> expected<gzip::header, error> {
        auto f = io::detail::held(io::detail::HandleAccess::state(*this), "compress::gzip::reader")->header_now();
        if (!f) {
            return unexpected<error>(f.error());
        }
        return (*f)->head;
    }

    namespace {
        // The task of async_header: `keep` holds the state, which the task
        // alone writes (DESIGN 866)
        async::task<expected<gzip::header, error>> co_header(tracked_ptr<detail::InflateReaderState<detail::GzipFormat>> keep) noexcept {
            auto f = co_await keep->co_header_now(keep);
            if (!f) {
                co_return unexpected<error>(f.error());
            }
            co_return (*f)->head;
        }
    }

    auto gzip::reader::async_header() const -> async::task<expected<gzip::header, error>> {
        return co_header(io::detail::held(io::detail::HandleAccess::state(*this), "compress::gzip::reader"));   // at the call, before the task
    }
}

namespace sgcl::inline v1::compress {
    auto gzip::compress(span<const byte> data) noexcept -> vector<byte> {
        return compress(data, options{});
    }

    auto gzip::decompress(span<const byte> data) noexcept -> expected<vector<byte>, error> {
        return decompress(data, limits{});
    }

    expected<void, error> gzip::compress_file(string_view path) {
        return compress_file(path, file_options{});
    }

    expected<void, error> gzip::compress_file(string_view path, const file_options& o) {
        return detail::gzip_compress_file(path, o.level, o.keep);
    }

    async::task<expected<void, error>> gzip::async_compress_file(string path) noexcept {
        return async_compress_file(std::move(path), file_options{});
    }

    async::task<expected<void, error>> gzip::async_compress_file(string path, file_options o) noexcept {
        return detail::gzip_compress_file_task(std::move(path), o.level, o.keep);
    }

    expected<void, error> gzip::decompress_file(string_view path) {
        return decompress_file(path, file_options{});
    }

    expected<void, error> gzip::decompress_file(string_view path, const file_options& o) {
        return detail::gzip_decompress_file(path, o.keep);
    }

    async::task<expected<void, error>> gzip::async_decompress_file(string path) noexcept {
        return async_decompress_file(std::move(path), file_options{});
    }

    async::task<expected<void, error>> gzip::async_decompress_file(string path, file_options o) noexcept {
        return detail::gzip_decompress_file_task(std::move(path), o.keep);
    }
}

// The streams' bodies, instantiated for this format (detail/stream_state.h), exported: the
// public classes inherit these members, which the instantiation's mark
// exports (template arguments hidden in the library would hide them; DESIGN 931)
namespace sgcl::inline v1::compress::detail {
    template class SGCL_API DeflateWriter<gzip::writer, GzipFormat>;
    template class SGCL_API InflateReader<gzip::reader, GzipFormat>;
}

namespace sgcl::inline v1::io::detail {
    template<>
    const WriterTable& writer_table<compress::detail::DeflateWriterState<compress::detail::GzipFormat>>() noexcept {
        return make_writer_table<compress::detail::DeflateWriterState<compress::detail::GzipFormat>>();
    }

    template<>
    const ReaderTable& reader_table<compress::detail::InflateReaderState<compress::detail::GzipFormat>>() noexcept {
        return make_reader_table<compress::detail::InflateReaderState<compress::detail::GzipFormat>>();
    }
}
