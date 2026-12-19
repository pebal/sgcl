//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/writer.h>
#include <sgcl/time/cron.h>
#include <sgcl/io/error.h>
#include <sgcl/io/file.h>
#include <sgcl/io/family.h>
#include <sgcl/io/mixin/writer.h>

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdint>
#include <string_view>
#include <utility>

#include <fcntl.h>
#include <unistd.h>

namespace sgcl::inline v1::slog {
    // When and how a rotating_file rotates: a plain value of fields (it
    // holds a cron, whose zone and text are tracked words)
    struct rotation {
        uint64_t max_size = uint64_t(100) << 20;   // bytes in the file before a write that would pass them rotates it; 0: no limit
        optional<time::cron> at;                   // rotated at these times too, in the cron's zone: time::cron("@daily")
        size_t keep = 7;                           // rotated files kept, the oldest removed; 0: all
        bool compress = false;                     // a rotated file gzipped beside itself (name.log.gz), on the blocking pool
        bool reopen_on_sighup = false;             // the path opened again at SIGHUP, after an outside tool moved the file
    };

    class rotating_file;

    // A log file that rotates itself: an io writer for slog::options::out
    // (or any io::writer), a handle of one word. A write is one write(2)
    // to the file opened for appending, from the calling thread, no lock:
    // slog's "one record, one write". A write that would take the file
    // past max_size, or that comes after the cron's next time, rotates it
    // first: one thread wins a flag, renames the file to
    // name-YYYY-MM-DDTHH-MM-SS.mmm.ext (UTC, as lumberjack names them: a
    // clock set back an hour in the autumn never sorts a newer file before
    // an older one; -1, -2 after it for a name taken), opens the path anew,
    // publishes it and closes the old descriptor: a write of another thread
    // that took the old one before the swap and is past its start ends in
    // the renamed file (the descriptor is let go of by the last operation
    // on it), one that comes to it after the close finds it closed and is
    // made again on the new file; none is lost. The gzip of the rotated
    // files and the removal of those past `keep` run on the blocking pool,
    // so the thread that logs pays a rename and an open; a file is gzipped
    // only once the writes in flight on its descriptor have ended (audit
    // io-slog 8: before, a record written after the gzip read the file to
    // its end went with the file it removed).
    //
    // A rotation that fails (the directory read-only, no descriptor left)
    // does not cost the record: it is written to the file the write had,
    // the failure said once on stderr (until a rotation succeeds), and the
    // rotation tried again by the next write that crosses. A rename that
    // went through and an open that did not leave the writes in the renamed
    // file; the next rotation opens the path, not renaming again (audit
    // io-slog 9: before, every write after it failed for good).
    namespace detail {
        // Whether `rest` is what a rotated file's name holds past "stem-",
        // its extension and ".gz" taken off: the 23 characters of the time,
        // YYYY-MM-DDTHH-MM-SS.mmm, then nothing or "-" and a number
        SGCL_API bool rotated_rest(std::string_view rest) noexcept;

        // The data and the name of a file on the medium: the file, or a
        // directory, opened for reading and synced (io's full_sync:
        // F_FULLFSYNC on macOS); false when it could not be
        SGCL_API bool sync_path(const string& path) noexcept;

        // A descriptor a rotation closed and the name of the file it wrote
        // (the base name of the rotated file, in the log's directory)
        struct RetiredFile {
            io::file file;
            string name;
        };

        struct RotatingState;   // src/slog/rotating_file_state.h (the library's alone)
        struct RotatingMake;
    }
}

namespace sgcl::inline v1::io::detail {
    // A rotating file is a stream handle (io/detail/bind.h): a value made of
    // one binds its state, as one made of an io::file binds the file's; the
    // table made by the library where the state is complete
    template<>
    SGCL_API const WriterTable& writer_table<slog::detail::RotatingState>() noexcept;
}

namespace sgcl::inline v1::slog {
    namespace detail {

        // The SIGHUP watch: a reopen at every signal until the stop or
        // until the file is gone (a weak pointer: a file dropped without
        // close() is not kept open by its watch)
        SGCL_API async::task<> rotating_watch(weak_ptr<RotatingState> file, async::channel<int> hup, async::stop_token stop);

        struct RotatingAccess;
    }

    class rotating_file
    : public io::mixin::writer<rotating_file> {
    public:
        using families = sgcl::families<io::family::closer, io::family::writer>;

        using io::mixin::writer<rotating_file>::write;
        using io::mixin::writer<rotating_file>::async_write;

        // The log file at path, opened for appending (made when absent), its
        // size the file's; an io::error when it cannot be opened, or, with
        // reopen_on_sighup, when the signals' pipe or thread cannot be made
        // (the file closed then: SIGHUP's default would end the process)
        [[nodiscard]] SGCL_API static expected<rotating_file, io::error> open(const string& path, const rotation& r = {}) noexcept;

        // The data appended by one write(2), the file rotated first when
        // the write would take it past max_size or comes after the cron's
        // next time; a rotation that fails leaves the data to the file the
        // write had (said once on stderr), never drops it
        SGCL_API expected<size_t, io::error> write(span<const byte> data) const;

        // write(data) in a task: run on the blocking pool (a write may
        // rotate: rename, open, compress), the job holding the slice and so
        // its owner, as io::writer does for a writer without an async_write
        // of its own; the mixin's async forms end here
        SGCL_API async::task<expected<size_t, io::error>> async_write(const slice<const byte>& data) const noexcept;

        // The file rotated now, whatever its size and the time
        SGCL_API expected<void, io::error> rotate() const;

        // The path opened again, after an outside tool (logrotate) moved
        // the file away; what reopen_on_sighup does at the signal
        SGCL_API expected<void, io::error> reopen() const;

        // The file closed and the SIGHUP watch stopped; a write after it is
        // errc::closed. A second close does nothing. Never throws: where
        // the workers cannot start, the watch's end waits for their next
        // start, the file closed all the same
        SGCL_API expected<void, io::error> close() const noexcept;

        SGCL_API string path() const noexcept;

        // The bytes in the current file (the writes of other threads at
        // that moment counted as they end)
        SGCL_API uint64_t size() const noexcept;

        SGCL_INLINE_HOT friend bool operator==(const rotating_file& a, const rotating_file& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct detail::RotatingAccess;
        friend struct detail::RotatingMake;
        friend struct io::detail::HandleAccess;

        SGCL_INLINE_HOT explicit rotating_file(tracked_ptr<detail::RotatingState> s) noexcept
        : _s(std::move(s)) {
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::RotatingState>& _stream_state() const noexcept {
            return _s;
        }

        tracked_ptr<detail::RotatingState> _s;
    };

}

namespace sgcl::inline v1::io::detail {
    template<>
    inline constexpr bool IsStreamHandle<slog::rotating_file> = true;
}

namespace sgcl::inline v1::slog {
    namespace detail {
        // The handle over a state, for the state's own write and close
        // (what a value made of the handle calls)
        struct RotatingMake {
            SGCL_INLINE_HOT static rotating_file make(tracked_ptr<RotatingState> s) noexcept {
                return rotating_file(std::move(s));
            }
        };
    }

    namespace detail {
        // The file the writes go to now, for the tests (a write held on
        // a descriptor through with_fd)
        struct RotatingAccess {
            SGCL_API static io::file current(const rotating_file& f) noexcept;
        };
    }
}
