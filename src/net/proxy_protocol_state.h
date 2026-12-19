//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/proxy_protocol.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/event.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/async/semaphore.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/ip_set.h>
#include <src/net/connection_state.h>

#include <sgcl/net/proxy_protocol.h>
#include <sgcl/async/select.h>
#include <atomic>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace sgcl::inline v1::net::proxy_protocol {
    namespace detail {
        struct Settings {
            ip_set trusted;   // plain: the program's trusted networks, its configuration (net::ip_set, a value the program keeps in any memory) (DESIGN 886)
            bool required = true;
            duration header_timeout = std::chrono::seconds(5);
            size_t max_pending = 1024;
        };
    }
}
namespace sgcl::inline v1::net::proxy_protocol {
    namespace detail {
        class ProxyListenerImpl final : public net::detail::ListenerImpl {
        public:
            ProxyListenerImpl(const net::listener& inner, const tracked_ptr<Settings>& settings) noexcept
            : _inner(inner)
            , _settings(settings)
            , _ready(16)
            , _slots(settings->max_pending ? settings->max_pending : 1)
            , _bounded(settings->max_pending != 0) {
            }

            static void start(const tracked_ptr<ProxyListenerImpl>& self) {
                async::go(_loop(self));
            }

            expected<net::connection, io::error> _block_accept() override {
                auto c = _ready.receive().wait();
                if (!c) {
                    return unexpected(net::detail::closed_error("accept", describe()));
                }
                _release();
                return *c;
            }

            async::task<expected<net::connection, io::error>> _co_accept() noexcept override {
                auto c = co_await _ready.receive();
                if (!c) {
                    co_return unexpected(net::detail::closed_error("accept", describe()));
                }
                _release();
                co_return *c;
            }

            expected<void, io::error> close() noexcept override {
                auto r = _inner.close();
                {
                    // the loop's select and an accept waiting woken quietly:
                    // where the workers cannot start, a wake would end the
                    // program through the noexcept; the tasks are queued for
                    // their next start (DESIGN 1130)
                    async::detail::QuietWakes quiet;
                    _stop.set();
                    _ready.close();
                }
                while (auto c = _ready.try_receive()) {
                    (void)c->close();
                }
                return r;
            }

            bool is_closed() const noexcept override {
                return _inner.is_closed();
            }

            endpoint local_endpoint() const noexcept override {
                return _inner.local_endpoint();
            }

            string path() const noexcept override {
                return _inner.path();
            }

            string describe() const noexcept override {
                auto p = _inner.path();
                return string("proxy ") + (p.empty() ? _inner.local_endpoint().to_string() : p);
            }

            SGCL_INLINE_HOT uint64_t failed() const noexcept {
                return _failed.load(std::memory_order_relaxed);
            }

        private:
            // A slot given back: a connection handed out or dropped
            SGCL_INLINE_HOT void _release() noexcept {
                if (_bounded) {
                    async::detail::QuietWakes quiet;   // the loop waiting for a slot woken quietly (DESIGN 1130): noexcept, and an accept's caller has its connection already
                    _slots.release();
                }
            }

            static async::task<void> _loop(tracked_ptr<proxy_protocol::detail::ProxyListenerImpl> self) noexcept {
                std::chrono::milliseconds pause(0);
                for (;;) {
                    if (self->_bounded && !self->_slots.try_acquire()) {
                        bool got = false;   // a slot, or the close
                        co_await async::select(self->_slots.on_acquire([&got] { got = true; }), self->_stop.on_set([] {}));
                        if (!got) {
                            self->_ready.close();
                            co_return;
                        }
                    }
                    auto c = co_await self->_inner.async_accept();
                    if (!c) {
                        self->_release();
                        if (self->_inner.is_closed()) {
                            self->_ready.close();
                            co_return;
                        }
                        if (async::detail::runtime_exiting()) {
                            co_return;
                        }
                        // an error that may come back at once (the reactor cannot register the descriptor, an
                        // errno of no pause of its own): looked at again after a pause, never in a tight loop
                        pause = proxy_accept_pause(pause);
                        co_await async::select(self->_stop.on_set([] {}), async::timeout(sgcl::clock::now() + pause, [] {}));
                        continue;
                    }
                    pause = std::chrono::milliseconds(0);
                    async::go(_admit(self, *c));
                }
            }

            static async::task<void> _admit(tracked_ptr<proxy_protocol::detail::ProxyListenerImpl> self, net::connection c) noexcept {
                const Settings& s = *self->_settings;
                if (trusted(s, c.remote_endpoint())) {
                    c.set_read_deadline(sgcl::clock::now() + s.header_timeout);
                    auto h = co_await read_header(c);
                    c.set_read_deadline(time_point());
                    if (!h || (!*h && s.required)) {
                        self->_failed.fetch_add(1, std::memory_order_relaxed);
                        (void)c.close();
                        self->_release();
                        co_return;
                    }
                    if (*h) {
                        tracked_ptr<header> kept = make_tracked<header>(std::move(**h));
                        const bool addressed = kept->command == command::proxy;
                        ConnectionAccess::impl(c).adopt_proxy_header(kept, addressed ? kept->destination : endpoint(), addressed ? kept->source : endpoint());
                    }
                }
                if (!co_await self->_ready.send(c)) {
                    (void)c.close();
                    self->_release();
                }
            }

            net::listener _inner;
            tracked_ptr<Settings> _settings;
            async::channel<net::connection> _ready;
            async::semaphore _slots;   // max_pending's permits: one a connection taken and not yet handed out
            bool _bounded;
            async::event _stop;        // close(): the loop's waits end
            std::atomic<uint64_t> _failed = 0;
        };
    }
}
