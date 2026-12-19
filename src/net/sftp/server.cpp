//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/sftp/server.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/blocking.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/connection_buffer.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/virtual_fs.h>
#include <sgcl/io/writer.h>
#include <sgcl/net/error.h>
#include <sgcl/net/sftp/detail/codes.h>
#include <sgcl/net/sftp/types.h>
#include <sgcl/net/ssh/server.h>
#include <src/net/sftp/detail/protocol.h>
#include <src/net/ssh/detail/wire.h>

#include <sgcl/net/sftp/server.h>
#include <src/net/sftp/server_state.h>
#include <src/net/sftp/detail/server_core.h>
#include <algorithm>
#include <sys/stat.h>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::net::sftp {
    namespace detail {
        expected<void, io::error> serve_session(const ssh::server_session& s, const io::fs& tree, const server_options& o, const string& root) {
            ServerCore core(tree, o, s.user());
            io::reader in = s.input();
            io::writer out = s.output();
            // the input read in chunks, every whole request in a chunk served
            // before the next read, their answers written as one: a client
            // keeping many requests in flight costs one read and one write
            // per chunk, not per request
            // The input's room: 64 KiB to begin with (what the client's
            // pipelined requests and an SSH channel's packets take), grown
            // for a packet past it by doubling, never past the declared
            // packet's size, and given back once the packet was served and
            // nothing is buffered (DESIGN 561): a session keeps 64 KiB
            // between requests, whatever the largest WRITE was
            constexpr size_t InputRoom = size_t(64) << 10;
            Bytes input(InputRoom), reply;
            size_t head = 0, end = 0;
            for (;;) {
                bool more = false;
                while (end - head >= 4) {
                    const uint32_t n = load32(input.data() + head);
                    if (n == 0 || n > MaxPacket) {
                        return unexpected(serve_error(net::make_error_code(net::errc::sftp_protocol), root, "a packet of a length out of range"));
                    }
                    if (end - head - 4 < n) {
                        break;
                    }
                    if (!core.handle(input.data() + head + 4, n, reply)) {
                        return unexpected(serve_error(net::make_error_code(net::errc::sftp_protocol), root, "a packet that breaks the protocol (or no INIT first)"));
                    }
                    head += 4 + size_t(n);
                    if (reply.size() >= MaxPacket) {
                        more = true;   // the answers so far go out before more requests are served
                        break;
                    }
                }
                if (!reply.empty()) {
                    auto w = out.write(ssh::detail::bytes_of(reply));
                    if (!w) {
                        return unexpected(w.error());
                    }
                    sgcl::detail::clear_buffer(reply, size_t(1) << 20);   // a batch's answers up to MaxPacket and one more: kept
                }
                if (more) {
                    continue;
                }
                if (head > 0) {
                    sgcl::detail::move_bytes(input.data(), input.data() + head, end - head);
                    end -= head;
                    head = 0;
                }
                const size_t want = end >= 4 ? 4 + size_t(load32(input.data())) : 0;   // at most MaxPacket + 4: checked above
                if (end == 0 && input.size() > InputRoom) {
                    Bytes(InputRoom).swap(input);   // back to its usual size after a large request
                } else if (input.size() < std::max(want, end + 4096)) {
                    input.resize(std::min(std::max(want, input.size() * 2), size_t(MaxPacket) + 4));
                }
                auto r = in.read(ssh::detail::mutable_bytes_of(input.data() + end, input.size() - end));
                if (!r) {
                    return unexpected(r.error());
                }
                if (*r == 0) {
                    if (end == 0) {
                        return {};   // the client's end
                    }
                    return unexpected(serve_error(make_error_code(io::errc::unexpected_eof), root, "a packet cut short"));
                }
                end += *r;
            }
        }
    }

    expected<void, io::error> serve(const ssh::server_session& s, const string& root, const server_options& o) {
        io::detail::held(s, "net::ssh::server_session");   // an empty session: its logic_error at the call (DESIGN 1100)
        struct ::stat st;
        if (::stat(root.c_str(), &st) != 0) {
            return unexpected(detail::serve_error(error_code(errno, std::system_category()), root, "the root"));
        }
        if (!S_ISDIR(st.st_mode)) {
            return unexpected(detail::serve_error(error_code(ENOTDIR, std::system_category()), root, "the root"));
        }
        auto tree = io::dir_fs(root);
        if (!tree) {
            return unexpected(detail::serve_error(tree.error().code(), root, "the root"));
        }
        // the tree this call made is closed when its serving ends, on every
        // end (the client's, an error, a throw): its directory's descriptor
        // goes back at once, not at a collection (RULES 3.13; the io
        // review's D7)
        struct Closing {
            const io::fs& tree;

            ~Closing() {
                (void)tree.close();
            }
        } closing{*tree};
        return detail::serve_session(s, *tree, o, root);
    }

    expected<void, io::error> serve(const ssh::server_session& s, const io::fs& tree, const server_options& o) {
        (void)io::detail::kept(tree, "net::sftp::serve", "fs");   // an empty tree refused at the call (DESIGN 782; EBADF "no tree" before)
        io::detail::held(s, "net::ssh::server_session");   // an empty session: its logic_error at the call (DESIGN 1100)
        return detail::serve_session(s, tree, o, string("io::fs"));
    }
}

namespace sgcl::inline v1::net::sftp {
    namespace {
        async::task<expected<void, io::error>> co_serve_root(ssh::server_session s, string root, server_options o) noexcept {
            co_return co_await async::spawn_blocking([s, root, o] { return serve(s, root, o); });
        }

        async::task<expected<void, io::error>> co_serve_tree(ssh::server_session s, io::fs tree, server_options o) noexcept {
            co_return co_await async::spawn_blocking([s, tree, o] { return serve(s, tree, o); });
        }
    }

    async::task<expected<void, io::error>> async_serve(ssh::server_session s, string root, server_options o) {
        io::detail::held(s, "net::ssh::server_session");   // an empty session: its logic_error at the call, before a task (DESIGN 1100)
        return co_serve_root(std::move(s), std::move(root), std::move(o));
    }

    async::task<expected<void, io::error>> async_serve(ssh::server_session s, io::fs tree, server_options o) {
        (void)io::detail::kept(tree, "net::sftp::serve", "fs");   // at the call, before the task (DESIGN 782)
        io::detail::held(s, "net::ssh::server_session");   // an empty session: its logic_error at the call, before a task (DESIGN 1100)
        return co_serve_tree(std::move(s), std::move(tree), std::move(o));
    }
}
