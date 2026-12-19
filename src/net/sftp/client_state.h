//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/sftp/client.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/map.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/file.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <sgcl/net/error.h>
#include <sgcl/net/sftp/detail/codes.h>
#include <sgcl/net/sftp/types.h>
#include <sgcl/net/ssh/client.h>

#include <sgcl/net/sftp/client.h>
#include <src/net/sftp/detail/protocol.h>
#include <src/async/wake_walk.h>
#include <algorithm>
#include <atomic>
#include <mutex>
#include <string>
#include <vector>

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace sgcl::inline v1::net::sftp {
    namespace detail {
        using Reply = async::detail::ChannelState<Bytes>;

        inline io::error protocol_error(std::string_view what) noexcept {
            return io::error(net::make_error_code(net::errc::sftp_protocol), "sftp", string(what));
        }

        // The answers read and handed to their requests, until the session
        // ends
        SGCL_API async::task<void> read_loop(tracked_ptr<SftpConn> c) noexcept;

        // A request sent (its type, a fresh id, its fields): the channel its
        // answer comes on (the answer's type and payload)
        SGCL_API async::task<expected<tracked_ptr<Reply>, io::error>> co_send(tracked_ptr<SftpConn> c, uint8_t type, Bytes fields) noexcept;

        SGCL_API async::task<expected<Bytes, io::error>> co_await_reply(tracked_ptr<SftpConn> c, tracked_ptr<Reply> r) noexcept;

        // A STATUS answer as the error of op on path (OK: none)
        SGCL_API optional<io::error> status_of(const Bytes& reply, const char* op, std::string_view path);

        // An answer of a type, or the STATUS's error; its fields after the id
        SGCL_API expected<Reader, io::error> expect(const expected<Bytes, io::error>& reply, uint8_t type, const char* op, std::string_view path);
    }
    namespace detail {

        SGCL_INLINE_HOT uint32_t pflags_of(io::open_flags f) noexcept {
            uint32_t p = 0;
            if (f & io::open_flags::read) {
                p |= FxfRead;
            }
            if (f & io::open_flags::write) {
                p |= FxfWrite;
            }
            if (f & io::open_flags::append) {
                p |= FxfAppend | FxfWrite;
            }
            if (f & io::open_flags::create) {
                p |= FxfCreat;
            }
            if (f & io::open_flags::truncate) {
                p |= FxfTrunc;
            }
            if (f & io::open_flags::exclusive) {
                p |= FxfExcl;
            }
            if (!(p & (FxfRead | FxfWrite))) {
                p |= FxfRead;
            }
            return p;
        }

        // How many requests a whole-file transfer keeps in flight: about 8 MB
        // of them, 4 to 64
        SGCL_INLINE_HOT size_t window_of(size_t chunk) noexcept {
            return std::clamp<size_t>((size_t(8) << 20) / std::max<size_t>(chunk, 1), 4, 64);
        }
    }
}

namespace sgcl::inline v1::net::sftp {
    namespace detail {
        class SftpConn {
        public:
            ssh::client ssh;            // the connection when the client made it (closed with it)
            bool owns_ssh = false;
            ssh::session session;
            io::reader out;             // the server's answers
            io::writer in;              // the requests
            std::mutex m;
            map<uint32_t, tracked_ptr<Reply>> pending;   // under m
            uint32_t next_id = 1;                        // under m
            std::atomic<bool> failed{false};
            optional<io::error> error;                   // under m
            // plain: the server's extensions, one packet's (DESIGN 886)
            std::vector<std::string> extensions;         // the server's, with their versions after a '='
            sftp::limits lim;
            uint32_t max_read = 32768;
            uint32_t max_write = 32768;

            bool has(std::string_view name) const noexcept {
                for (const auto& e : extensions) {
                    if (std::string_view(e).substr(0, e.find('=')) == name) {
                        return true;
                    }
                }
                return false;
            }

            io::error current_error() {
                std::lock_guard<std::mutex> g(m);
                return error ? *error : io::error(io::errc::closed, "sftp");
            }

            void fail_with(const io::error& e) {
                vector<tracked_ptr<Reply>> all;
                {
                    std::lock_guard<std::mutex> g(m);
                    if (!error) {
                        error = e;
                    }
                    failed.store(true);
                    for (auto& [id, r] : pending) {
                        all.push_back(r);
                    }
                    pending.clear();
                }
                // Every reply closed, then the first error rethrown (DESIGN
                // 1119, 1130): a close whose wake cannot start the workers
                // (client::close on a program thread) has queued its task, and
                // the replies after it are off the table, so they are closed
                // here or never
                async::detail::WakeWalk walk;
                for (auto& r : all) {
                    walk([&r] { r->close(); });
                }
                walk.rethrow();
            }
        };
    }
}
namespace sgcl::inline v1::net::sftp {
    namespace detail {
        struct FileState {
            tracked_ptr<SftpConn> conn;
            std::string handle;   // plain: the server's handle of the file, one packet's string (DESIGN 886)
            string path;
            std::atomic<uint64_t> pos{0};
            std::atomic<bool> closed{false};

            // The stream an io::reader or io::writer made of a file binds
            // (io/stream.h: IsStreamHandle): the handle's operations, on
            // this state (always made by make_tracked)
            expected<size_t, io::error> read(span<byte> buffer);
            async::task<expected<size_t, io::error>> async_read(slice<byte> buffer) noexcept;
            expected<size_t, io::error> write(span<const byte> data);
            async::task<expected<size_t, io::error>> async_write(slice<const byte> data) noexcept;
            expected<void, io::error> close();
            async::task<expected<void, io::error>> async_close() noexcept;
            // and an io::random_source (DESIGN 783)
            expected<size_t, io::error> read_at(span<byte> buffer, uint64_t offset);
            async::task<expected<size_t, io::error>> async_read_at(slice<byte> buffer, uint64_t offset) noexcept;
            expected<uint64_t, io::error> seek(int64_t offset, io::seek_from from);
            expected<uint64_t, io::error> stream_size();
        };
    }
}
