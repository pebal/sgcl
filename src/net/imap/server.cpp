//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/imap/server.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/error.h>
#include <sgcl/net/imap/backend.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/tls.h>
#include <src/net/imap/detail/io.h>
#include <src/net/imap/detail/server_state.h>

#include <sgcl/net/imap/server.h>
#include <src/net/imap/detail/server_state_state.h>
#include <src/net/imap/detail/session.h>
#include <mutex>

#include <atomic>
#include <cstddef>
#include <string>

namespace sgcl::inline v1::net::imap {
    server::server()
    : _impl(make_tracked<detail::ServerImpl>()) {
    }

    namespace detail {
        constinit std::atomic<void (*)()> server_close_test_hook = {nullptr};
        constinit std::atomic<void (*)()> server_link_test_hook = {nullptr};
        constinit std::atomic<void (*)()> server_look_test_hook = {nullptr};
        constinit std::atomic<void (*)()> server_closing_test_hook = {nullptr};
    }

    void server::close() const {
        _impl->closed.store(true);   // first: a session's look at shutting_down (detail/session.cpp)
        _impl->shutting_down.store(true);
        if (auto hook = detail::server_closing_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
            hook();
        }
        _impl->close_listeners();
        for (auto& e : _impl->snapshot()) {
            e->state.store(detail::ConnEntry::closed);
            (void)e->c.close();
        }
        if (auto hook = detail::server_close_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
            hook();
        }
    }

    size_t server::connections() const noexcept {
        return _impl->active.load();
    }

    void server::_watch(const tracked_ptr<detail::ServerImpl>& impl, const tracked_ptr<detail::ServerSettings>& cfg) {
        {
            std::lock_guard<std::mutex> g(impl->lock);
            if (impl->watching || !detail::BackendAccess::has_watch(cfg->backend)) {
                return;
            }
            impl->watching = true;
        }
        weak_ptr<detail::ServerImpl> weak(impl);
        detail::BackendAccess::watch(cfg->backend, detail::Watcher([weak](string_view user, string_view name) {
            if (detail::hub_change) {
                return;
            }
            if (tracked_ptr<detail::ServerImpl> s = weak.lock()) {
                s->changed_outside(user, name);
            }
        }));
    }

    auto server::_co_serve(tracked_ptr<detail::ServerImpl> impl, tracked_ptr<detail::ServerSettings> cfg, net::listener l) noexcept -> async::task<expected<void, io::error>> {
        if (impl->shutting_down.load()) {
            (void)l.close();
            co_return io::detail::fail(net::detail::net_error(net::errc::server_closed, "serve", l.local_endpoint().to_string()));
        }
        {
            std::lock_guard<std::mutex> g(impl->lock);
            impl->listeners.push_back(l);
        }
        _watch(impl, cfg);
        if (impl->shutting_down.load()) {
            (void)l.close();
        }
        for (;;) {
            auto c = co_await l.async_accept();
            if (!c) {
                if (impl->shutting_down.load()) {
                    co_return io::detail::fail(net::detail::net_error(net::errc::server_closed, "serve", l.local_endpoint().to_string()));
                }
                cfg->report(string("accept: ") + c.error().message());
                co_return io::detail::fail(c);
            }
            impl->running.add();
            const bool tls = net::tls::state_of(*c).has_value();
            async::go(detail::serve_connection(impl, cfg, *c, tls));
        }
    }

    auto server::_co_shutdown(tracked_ptr<detail::ServerImpl> impl) noexcept -> async::task<> {
        impl->shutting_down.store(true);
        impl->close_listeners();
        // the connections waiting for a command told BYE and closed; the
        // others end after the command they run
        for (auto& e : impl->snapshot()) {
            int expected_state = detail::ConnEntry::idle;
            if (e->state.compare_exchange_strong(expected_state, detail::ConnEntry::closed)) {
                // rules-lint: ok short: a fixed BYE
                std::string bye = "* BYE [UNAVAILABLE] Server shutting down\r\n";
                (void)co_await detail::write_all(e->c, bye);
                (void)co_await e->c.async_close();
            }
        }
        co_await impl->running;
    }
}

namespace sgcl::inline v1::net::imap {
    auto server::_settings() const -> tracked_ptr<detail::ServerSettings> {
        tracked_ptr cfg = make_tracked<detail::ServerSettings>(io::detail::nonempty(backend, "sgcl::net::imap::server: an empty backend"));
        cfg->check_password = check_password;
        cfg->check_token = check_token;
        cfg->scram_credentials = scram_credentials;
        cfg->tls = tls;
        cfg->idle_timeout = idle_timeout;
        cfg->login_timeout = login_timeout;
        cfg->poll_interval = poll_interval;
        cfg->max_literal = max_literal_bytes ? max_literal_bytes : 1;
        cfg->max_command = max_command_bytes ? max_command_bytes : 1024;
        cfg->max_connections = max_connections;
        cfg->max_connections_per_address = max_connections_per_address;
        cfg->max_auth_failures = max_auth_failures;
        cfg->compress = compress;
        cfg->id = id;
        cfg->greeting = greeting;
        cfg->on_error = on_error;
        return cfg;
    }

    auto server::_co_serve_tls(tracked_ptr<detail::ServerImpl> impl, tracked_ptr<detail::ServerSettings> cfg, string address,
                                                                net::tls::config c) noexcept -> async::task<expected<void, io::error>> {
        auto l = co_await net::tls::async_listen(address, c);
        if (!l) {
            co_return io::detail::fail(l);
        }
        co_return co_await _co_serve(impl, cfg, *l);
    }

    auto server::_co_serve_address(tracked_ptr<detail::ServerImpl> impl, tracked_ptr<detail::ServerSettings> cfg, string address) noexcept -> async::task<expected<void, io::error>> {
        auto l = co_await net::tcp::async_listen(address);
        if (!l) {
            co_return io::detail::fail(l);
        }
        co_return co_await _co_serve(impl, cfg, *l);
    }
}

namespace sgcl::inline v1::net::imap {
    auto server::async_serve(const string& address) const -> async::task<expected<void, io::error>> {
        return _co_serve_address(_impl, _settings(), address);
    }

    auto server::async_serve_tls(const string& address, const net::tls::config& c) const -> async::task<expected<void, io::error>> {
        return _co_serve_tls(_impl, _settings(), address, c);
    }

    auto server::async_serve(const net::listener& l) const -> async::task<expected<void, io::error>> {
        io::detail::held(l, "net::listener");   // an empty listener: its logic_error at the call, before a task (DESIGN 1100)
        return _co_serve(_impl, _settings(), l);
    }

    auto server::async_shutdown() const noexcept -> async::task<> {
        return _co_shutdown(_impl);
    }
}
