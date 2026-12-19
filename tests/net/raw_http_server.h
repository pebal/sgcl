//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A server of HTTP/1.1 on plain sockets for the tests of an answer that
// comes before the request's body is read (DESIGN 1057): the client's
// (tests/net/http/early_response.cpp) and s3's (tests/net/s3/early_answer.cpp).
// Nothing of the library's on its side, no tracked word: a count of the
// reactor's waits in such a test is the client's alone.
#pragma once

#include <tests/common/eventually.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <sys/sysctl.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <string>
#include <thread>
#include <vector>

namespace sgcl_test {
    // A server of plain sockets on a thread of its own, one connection at a
    // time: it reads a request's head and hands the connection to the
    // test's `serve` with the bytes of the body that came after the head.
    // The socket is closed after `serve` returns (a close with unread bytes
    // is a reset, as the probe of DESIGN 1057 had it). Every wait has a net
    // of 30 s and ends with the object
    struct RawServer {
        using Serve = std::function<void(RawServer&, int fd, const std::string& head, std::string& rest)>;

        Serve serve;
        int listener = -1;
        uint16_t port = 0;
        std::atomic<int> conns{0};
        std::atomic<int> ended{0};
        std::atomic<size_t> body_read{0};      // the body's bytes the server took in, every connection's
        std::atomic<size_t> last_read{0};      // ...the last connection's
        std::atomic<bool> stop{false};
        std::atomic<bool> release{false};      // a held connection let go
        std::thread thread;

        // rcvbuf: the accepted sockets' receive buffer (0: the system's)
        explicit RawServer(Serve s, int rcvbuf = 0)
        : serve(std::move(s)) {
            listener = ::socket(AF_INET, SOCK_STREAM, 0);
            if (rcvbuf) {
                ::setsockopt(listener, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof rcvbuf);   // inherited by the accepted sockets
            }
            sockaddr_in a{};
            a.sin_family = AF_INET;
            a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            ::bind(listener, reinterpret_cast<sockaddr*>(&a), sizeof a);
            socklen_t n = sizeof a;
            ::getsockname(listener, reinterpret_cast<sockaddr*>(&a), &n);
            port = ntohs(a.sin_port);
            ::listen(listener, 8);
            thread = std::thread([this] { run(); });
        }

        RawServer(const RawServer&) = delete;
        RawServer& operator=(const RawServer&) = delete;

        ~RawServer() {
            stop = true;
            release = true;
            thread.join();
            ::close(listener);
        }

        sgcl::string url(const std::string& path = "/") const {
            return sgcl::string("http://127.0.0.1:" + std::to_string(port) + path);
        }

        void run() {
            while (!stop) {
                pollfd p{listener, POLLIN, 0};
                if (::poll(&p, 1, 20) <= 0) {
                    continue;
                }
                const int fd = ::accept(listener, nullptr, nullptr);
                if (fd < 0) {
                    continue;
                }
                const int on = 1;
                ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
                ++conns;
                last_read = 0;
                std::string in;
                size_t end;
                bool whole = true;
                while ((end = in.find("\r\n\r\n")) == std::string::npos) {
                    if (!more(fd, in)) {
                        whole = false;
                        break;
                    }
                }
                if (whole) {
                    std::string head = in.substr(0, end + 4);
                    std::string rest = in.substr(end + 4);
                    count(rest.size());
                    serve(*this, fd, head, rest);
                }
                ::close(fd);
                ++ended;
            }
        }

        void count(size_t n) {
            body_read += n;
            last_read += n;
        }

        // Readable within the net (30 s) and the server's life
        bool readable(int fd) {
            const auto until = std::chrono::steady_clock::now() + test_wait::hang_net();
            while (!stop && std::chrono::steady_clock::now() < until) {
                pollfd p{fd, POLLIN, 0};
                if (::poll(&p, 1, 20) > 0) {
                    return true;
                }
            }
            return false;
        }

        // More bytes into `in`; false at the end, an error or the net
        bool more(int fd, std::string& in) {
            if (!readable(fd)) {
                return false;
            }
            char buf[16384];
            const ssize_t k = ::recv(fd, buf, sizeof buf, 0);
            if (k <= 0) {
                return false;
            }
            in.append(buf, size_t(k));
            return true;
        }

        // The bytes written whole, `piece` at a time with a pause between
        // (0: at once); false when the client went
        static bool send_all(int fd, const std::string& bytes, size_t piece = 0, std::chrono::milliseconds pause = std::chrono::milliseconds(0)) {
            for (size_t at = 0; at < bytes.size();) {
                const size_t n = piece ? std::min(piece, bytes.size() - at) : bytes.size() - at;
                const ssize_t k = ::send(fd, bytes.data() + at, n, 0);
                if (k <= 0) {
                    return false;
                }
                at += size_t(k);
                if (piece && at < bytes.size()) {
                    std::this_thread::sleep_for(pause);
                }
            }
            return true;
        }

        // The body read and counted until the client's end (or `limit`
        // bytes); slowly: a millisecond's pause every 16 KB, so that a
        // client that went on sending would still be sending when it ends
        void drain(int fd, size_t limit = SIZE_MAX, bool slowly = false) {
            char buf[16384];
            size_t since = 0;
            size_t got = 0;
            while (got < limit && readable(fd)) {
                const ssize_t k = ::recv(fd, buf, std::min(sizeof buf, limit - got), 0);
                if (k <= 0) {
                    return;
                }
                count(size_t(k));
                got += size_t(k);
                since += size_t(k);
                if (slowly && since >= (16u << 10)) {
                    since = 0;
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
            }
        }

        // The body read and counted to the client's end as fast as it comes:
        // a megabyte a call, no pause (a lingering close at full speed)
        void drain_fast(int fd) {
            std::vector<char> buf(size_t(1) << 20);
            while (readable(fd)) {
                const ssize_t k = ::recv(fd, buf.data(), buf.size(), 0);
                if (k <= 0) {
                    return;
                }
                count(size_t(k));
            }
        }

        // The body of a Content-Length read whole (what came with the head first)
        bool read_body(int fd, const std::string& head, std::string& rest) {
            size_t length = 0;
            if (auto cl = head.find("Content-Length: "); cl != std::string::npos) {
                length = std::stoul(head.substr(cl + 16));
            }
            while (rest.size() < length) {
                const size_t before = rest.size();
                if (!more(fd, rest)) {
                    return false;
                }
                count(rest.size() - before);
            }
            return true;
        }

        // Nothing read until the test lets go (or the net)
        void hold() {
            const auto until = std::chrono::steady_clock::now() + test_wait::hang_net();
            while (!release && std::chrono::steady_clock::now() < until) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
    };

    // The most bytes a refused body may still put on the way after the
    // answer (DESIGN 1057): what was on the way when it was written (the
    // client's send buffer and the server's receive buffer, each grown to
    // its system's maximum on the loopback), the bytes a client writes
    // unwatched when no write waits (`unwatched`), and two pieces of a
    // write's call (the one going when the answer was read, the one whose
    // deadline look came just before). What the client sends while the
    // watch's task waits to be run is what is left of the slack (measured
    // 0.5-1.5 MB in all against a peer draining at full speed)
    inline size_t after_answer_bound(size_t piece, size_t unwatched) {
#if defined(__APPLE__)
        int snd = 0;
        int rcv = 0;
        size_t n = sizeof(int);
        const bool s = ::sysctlbyname("net.inet.tcp.autosndbufmax", &snd, &n, nullptr, 0) == 0;
        n = sizeof(int);
        const bool r = ::sysctlbyname("net.inet.tcp.autorcvbufmax", &rcv, &n, nullptr, 0) == 0;
        if (s && r && snd > 0 && rcv > 0) {
            return size_t(snd) + size_t(rcv) + unwatched + 2 * piece;   // 4 MiB + 4 MiB + 1 MiB + 512 KB on Darwin 25.5
        }
#endif
        return (size_t(16) << 20) + unwatched + 2 * piece;   // UNTESTED: Linux's tcp_wmem and tcp_rmem maxima (4 MiB, 6 MiB) by default
    }
}
