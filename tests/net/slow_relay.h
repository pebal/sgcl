//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A relay on the loopback that forces partial writes on its clients (RULES
// §7 "Network writes"): it accepts on a port of the system's choice with a
// receive buffer of 4 KB, connects each connection on to the target port,
// and reads what the client sends slowly (a millisecond's pause every 16 KB),
// so that the client's writes meet a full buffer again and again; the other
// direction is passed at once. Made with `slow_target`, it is the other way
// round: the target's bytes are read slowly, through a receive buffer of
// 4 KB on the target's side (a millisecond's pause every 4 KB), so that the
// target's writes meet a full buffer, and the client's are passed at once.
// Plain POSIX sockets on threads of its own:
// nothing of the library's, no tracked word. Every thread ends and every
// socket closes with the object.
#pragma once

#include <sgcl/core/detail/settings.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

namespace sgcl_test {
    class SlowRelay {
    public:
        explicit SlowRelay(uint16_t target, bool slow_target = false)
        : _target(target)
        , _slow_target(slow_target) {
            _listen = ::socket(AF_INET, SOCK_STREAM, 0);
            const int small = 4096;
            ::setsockopt(_listen, SOL_SOCKET, SO_RCVBUF, &small, sizeof small);   // inherited by the accepted sockets
            sockaddr_in a{};
            a.sin_family = AF_INET;
            a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            ::bind(_listen, reinterpret_cast<sockaddr*>(&a), sizeof a);
            ::listen(_listen, 8);
            socklen_t len = sizeof a;
            ::getsockname(_listen, reinterpret_cast<sockaddr*>(&a), &len);
            _port = ntohs(a.sin_port);
            _accepting = std::thread([this] { accept_loop(); });
        }

        SlowRelay(const SlowRelay&) = delete;
        SlowRelay& operator=(const SlowRelay&) = delete;

        ~SlowRelay() {
            _stop.store(true);
            _accepting.join();
            std::vector<std::thread> pumps;
            {
                std::lock_guard<std::mutex> g(_lock);
                pumps.swap(_pumps);
            }
            for (auto& t : pumps) {
                t.join();
            }
            ::close(_listen);
        }

        uint16_t port() const noexcept {
            return _port;
        }

        // The bytes the clients sent through, in all (read by the test after its calls)
        size_t relayed() const noexcept {
            return _relayed.load();
        }

    private:
        void accept_loop() {
            while (!_stop.load()) {
                pollfd p{_listen, POLLIN, 0};
                if (::poll(&p, 1, 20) <= 0) {
                    continue;
                }
                const int in = ::accept(_listen, nullptr, nullptr);
                if (in < 0) {
                    continue;
                }
                const int out = ::socket(AF_INET, SOCK_STREAM, 0);
                if (_slow_target) {
                    const int small = 4096;
                    ::setsockopt(out, SOL_SOCKET, SO_RCVBUF, &small, sizeof small);   // before the connect: the window it offers
                }
                sockaddr_in a{};
                a.sin_family = AF_INET;
                a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
                a.sin_port = htons(_target);
                if (::connect(out, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) {
                    ::close(in);
                    ::close(out);
                    continue;
                }
                std::lock_guard<std::mutex> g(_lock);
                _pumps.emplace_back([this, in, out] { pump(in, out); });
            }
        }

        // Both directions until either side ends: the client's bytes read
        // 4 KB at a time with a pause every 16 KB, the target's passed on
        // (slow_target: the target's with a pause every 4 KB, the client's
        // passed on)
        void pump(int client, int target) {
            char buf[4096];
            size_t since = 0;
            bool open = true;
            while (open && !_stop.load()) {
                pollfd p[2] = {{client, POLLIN, 0}, {target, POLLIN, 0}};
                if (::poll(p, 2, 20) <= 0) {
                    continue;
                }
                for (int i = 0; i < 2 && open; ++i) {
                    if (!(p[i].revents & (POLLIN | POLLHUP | POLLERR))) {
                        continue;
                    }
                    const ssize_t n = ::read(p[i].fd, buf, sizeof buf);
                    if (n <= 0) {
                        open = false;
                        break;
                    }
                    const int to = i == 0 ? target : client;
                    for (ssize_t at = 0; at < n;) {
                        const ssize_t w = ::write(to, buf + at, size_t(n - at));
                        if (w <= 0) {
                            open = false;
                            break;
                        }
                        at += w;
                    }
                    if (i == 0) {
                        _relayed.fetch_add(size_t(n));
                    }
                    if (i == (_slow_target ? 1 : 0)) {
                        since += size_t(n);
                        if (since >= (_slow_target ? (4 << 10) : (16 << 10))) {
                            since = 0;
                            std::this_thread::sleep_for(std::chrono::milliseconds(1));
                        }
                    }
                }
            }
            ::close(client);
            ::close(target);
        }

        uint16_t _target;
        bool _slow_target = false;
        uint16_t _port = 0;
        int _listen = -1;
        // written by different threads: a cache line each (RULES §6)
        struct alignas(sgcl::config::cache_line_size) Flag {
            std::atomic<bool> value{false};
        };
        struct alignas(sgcl::config::cache_line_size) Count {
            std::atomic<size_t> value{0};
        };
        Flag _stop_flag;
        Count _relayed_count;
        std::atomic<bool>& _stop = _stop_flag.value;
        std::atomic<size_t>& _relayed = _relayed_count.value;
        std::mutex _lock;
        std::thread _accepting;
        std::vector<std::thread> _pumps;
    };
}
