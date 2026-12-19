//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/slog/syslog.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/detail/os.h>
#include <sgcl/core/string.h>
#include <sgcl/io/writer.h>
#include <sgcl/slog/syslog.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>

namespace sgcl::inline v1::slog {
    namespace detail {
        // The sends in flight on a socket and its close (RULES 3.13: the
        // descriptor released by close(), not left to the collector): a
        // count and two bits in one word. The descriptor is closed once,
        // by close() when no send is in flight, else by the last send's
        // end, so that a number the system hands out again never takes a
        // datagram of this handler. A send after the close finds it closed
        struct SocketUse {
            static constexpr uint32_t Closed = 1u << 31;   // close() called
            static constexpr uint32_t Done = 1u << 30;     // the descriptor closed (claimed once)
            static constexpr uint32_t Count = Done - 1;

            std::atomic<uint32_t> word{0};

            // A send begins: false once closed (the message dropped). Paired
            // with leave() either way
            SGCL_INLINE_HOT bool enter() noexcept {
                return !(word.fetch_add(1, std::memory_order_acquire) & Closed);
            }

            // A send ends: true when the caller closes the descriptor now
            SGCL_INLINE_HOT bool leave() noexcept {
                const uint32_t u = word.fetch_sub(1, std::memory_order_acq_rel) - 1;
                return (u & Closed) && (u & Count) == 0 && _claim();
            }

            // close(): true when the caller closes the descriptor now (no
            // send in flight), false when the last send does or a close
            // came before
            SGCL_INLINE_HOT bool close() noexcept {
                const uint32_t u = word.fetch_or(Closed, std::memory_order_acq_rel);
                return !(u & Closed) && (u & Count) == 0 && _claim();
            }

            // Whether the descriptor was closed (the destructor's net)
            SGCL_INLINE_HOT bool done() const noexcept {
                return word.load(std::memory_order_acquire) & Done;
            }

        private:
            SGCL_INLINE_HOT bool _claim() noexcept {
                return !(word.fetch_or(Done, std::memory_order_acq_rel) & Done);
            }
        };

        struct SyslogState {
            int fd = -1;
            // plain: a name (the local socket's path) (DESIGN 886)
            std::string socket_path;      // the local socket's path, for the reconnection
            std::mutex reconnect_lock;
            io::writer out;
            std::mutex out_lock;
            SyslogOptions o;   // the format resolved: never automatic
            string app;
            string host;
            int pid = 0;
            std::atomic<uint64_t> dropped{0};
            SocketUse use;                // the local socket's sends and close
            bool closed = false;          // the remote writer let go of, by close() or a write that failed or came back short (under out_lock)

            // The net: a socket close() did not close, closed by the sweep
            // (nothing sends then: the state is unreachable)
            ~SyslogState() {
                if (fd >= 0 && !use.done()) {
                    ::close(fd);
                }
            }
        };
    }
}
namespace sgcl::inline v1::slog {
    namespace detail {
        struct JournalState {
            int fd = -1;
            string identifier;
            int pid = 0;
            std::atomic<uint64_t> dropped{0};
            SocketUse use;   // the socket's sends and close

            ~JournalState() {
                if (fd >= 0 && !use.done()) {
                    ::close(fd);
                }
            }
        };
    }
}
