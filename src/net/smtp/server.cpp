//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/smtp/server.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/email.h>
#include <sgcl/encoding/error.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/dmarc.h>
#include <sgcl/net/error.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/sasl.h>
#include <sgcl/net/smtp/envelope.h>
#include <sgcl/net/smtp/sender_checks.h>
#include <sgcl/net/smtp/server.h>
#include <sgcl/async/wait_group.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/tls.h>
#include <src/net/smtp/detail/machine.h>
#include <src/net/smtp/detail/wire.h>
#include <src/net/smtp/sender_checks_state.h>
#include <src/net/connection_state.h>
#include <src/net/smtp/server_state.h>
#include <src/net/detail/lent.h>
#include <src/net/detail/thrown.h>
#include <src/net/detail/run_hostname.h>   // the host name the run gives (DESIGN 1461)
#include <sgcl/crypto/secure_zero.h>

#include <algorithm>

#include <cstddef>
#include <iostream>
#include <atomic>
#include <exception>
#include <mutex>
#include <string_view>
#include <unistd.h>
#include <utility>

namespace sgcl::inline v1::net::smtp {
    auto message::_get() const -> detail::MessageState& {
        return *io::detail::held(_s, "net::smtp::message");
    }

    auto message::envelope() const -> const smtp::envelope& {
        return _get().env;
    }

    auto message::read(span<byte> buffer) const -> expected<size_t, io::error> {
        detail::MessageState& s = _get();
        size_t n = std::min(buffer.size(), s.data.size() - s.at);
        if (n) {
            sgcl::detail::copy_bytes(buffer.data(), s.data.data() + s.at, n);
        }
        s.at += n;
        return n;
    }

    size_t message::size() const {
        return _get().data.size();
    }

    auto message::bytes() const -> vector<byte> {
        const detail::MessageState& s = _get();
        const auto* p = reinterpret_cast<const byte*>(s.data.data());
        return vector<byte>(p, p + s.data.size());
    }

    auto message::sender_verdict() const -> const optional<smtp::sender_verdict>& {
        return _get().auth;
    }

    auto message::email() const -> expected<encoding::email, encoding::error> {
        return encoding::email::parse(_get().data);
    }

    auto message::email(const encoding::email::limits& l) const -> expected<encoding::email, encoding::error> {
        return encoding::email::parse(_get().data, l);
    }

    namespace detail {
        auto MessageAccess::make(const smtp::envelope& env, string data, optional<smtp::sender_verdict> auth) -> smtp::message {
            tracked_ptr s = make_tracked<MessageState>();
            s->env = env;
            s->auth = std::move(auth);
            s->data = std::move(data);   // adopted: the message is the string it was read into
            return smtp::message(s);
        }

        async::task<smtp::reply> run_handler(tracked_ptr<SmtpServerImpl> s, tracked_ptr<SmtpServerSettings> cfg, smtp::message m) noexcept {
            ServerHandler h;
            {
                std::lock_guard<std::mutex> g(s->lock);
                h = s->handler;
            }
            try {
                if (h.awaited) {
                    co_return co_await h.awaited(m);
                }
                if (h.plain) {
                    co_return h.plain(m);
                }
                co_return smtp::reply();
            } catch (const std::exception& e) {
                cfg->report(string::concat("a handler threw: ", e.what()));
            } catch (...) {
                cfg->report(string("a handler threw"));
            }
            co_return smtp::reply{451, string("4.3.0"), string("Error processing the message")};
        }

        void _bind_channel(ServerMachine& m, const net::connection& c) {
            if (!m.cfg.scram_credentials) {
                return;
            }
            auto e = sasl::channel_binding_data(c, sasl::channel_binding::tls_exporter);
            auto p = sasl::channel_binding_data(c, sasl::channel_binding::tls_server_end_point);
            m.set_channel(e ? std::move(*e) : vector<byte>(), p ? std::move(*p) : vector<byte>());
        }

        constinit std::atomic<void (*)()> server_close_test_hook = {nullptr};
        constinit std::atomic<void (*)()> server_link_test_hook = {nullptr};
        constinit std::atomic<void (*)()> server_look_test_hook = {nullptr};
        constinit std::atomic<void (*)()> server_closing_test_hook = {nullptr};

        // A callable of the program threw inside a peer's unit: on_error
        // told "<what><peer>" with the exception's text (DESIGN 1244). Out
        // of line, called from the coroutine's catch: the peer's text is
        // built in a buffer of this call's own stack, which a coroutine
        // frame would otherwise keep the address of across its suspensions
        // (DESIGN 823, tools/coro_stack_spill.py)
        SGCL_NOINLINE void smtp_report_thrown(const SmtpServerSettings& cfg, std::string_view what, const net::endpoint& peer, const std::exception_ptr& e) {
            cfg.report(net::detail::thrown_text(string::concat(what, peer.to_string()), e));
        }

        async::task<> serve_connection(tracked_ptr<SmtpServerImpl> s, tracked_ptr<SmtpServerSettings> cfg, net::connection c, bool implicit_tls) noexcept {
            tracked_ptr node = make_tracked<SmtpServerConn>(c);
            if (auto hook = server_link_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                hook();
            }
            if (!s->link(node)) {
                // close() or shutdown() began before this connection was
                // linked, past their collection of the list: closed with no
                // greeting
                (void)co_await c.async_close();
                s->running.done();
                co_return;
            }
            // past the limit, or past the share of the peer's address
            // (max_connections_per_address, DESIGN 1044; checked second):
            // 421 and the end, before a block or a machine is made (RFC 5321
            // §3.8 lets a server answer 421 at the start); a connection that
            // can only hold a slot holds no more than this. A connection
            // without an IP address (a Unix socket's) counts in no address
            const size_t active = s->active.fetch_add(1) + 1;
            bool refused = cfg->max_connections && active > cfg->max_connections;
            ip_address peer;   // the address this connection holds a place of; none (is_valid() false) when it holds none
            if (!refused && cfg->max_connections_per_address) {
                const ip_address a = c.remote_endpoint().address().unmap();
                if (a.is_v4() || a.is_v6()) {
                    if (s->enter_address(a, cfg->max_connections_per_address)) {
                        peer = a;
                    } else {
                        refused = true;
                    }
                }
            }
            if (refused) {
                c.set_write_deadline(sgcl::clock::now() + cfg->timeout);
                (void)co_await net::detail::async_lent_write(c, std::string_view("421 4.3.2 Too many connections\r\n"));
                (void)co_await c.async_close();
                s->active.fetch_sub(1);
                s->unlink(node);
                s->running.done();
                co_return;
            }
            tracked_ptr block = make_tracked<SmtpBlock>();
            ServerMachine m;
            m.cfg = cfg->machine;
            m.cfg.tls_offered = cfg->starttls.has_value() && !implicit_tls;
            m.env.client = c.remote_endpoint();
            m.env.tls = implicit_tls;
            if (implicit_tls) {
                _bind_channel(m, c);
            }
            m.greet();
            size_t block_used = 0;   // the most bytes a read put in the block since it was zeroed
            // a hook of the program's that throws inside the session (auth,
            // scram_credentials, on_sender, on_recipient, which the machine
            // calls) ends this session alone (DESIGN 1244): its input zeroed,
            // on_error told, the replies made before the throw and a 421
            // written, the connection closed and its places, its list entry
            // and its running mark given back as at any end; the server goes
            // on. A catch, not a guard whose destructor would run on the
            // sweep's thread for a frame found unreachable (RULES 3.8)
            std::exception_ptr thrown;
            try {
            for (;;) {
                MachineStep step = m.step();
                if (m.took_secret()) {
                    // an AUTH line or answer taken: the machine zeroed its
                    // input's bytes, the block they were read into is zeroed
                    // too (RULES 3.17, DESIGN 975)
                    crypto::detail::secure_zero(block->data(), block_used);
                    block_used = 0;
                }
                if (!m.out.empty()) {
                    // what the socket takes at once without a frame (net's
                    // start_write); m.out is not touched until the rest is written
                    c.set_write_deadline(sgcl::clock::now() + cfg->timeout);
                    auto st = net::detail::ConnectionAccess::impl(c).start_lent_write(
                        span<const byte>(reinterpret_cast<const byte*>(m.out.data()), m.out.size()));
                    expected<size_t, io::error> w = std::move(st.done);
                    if (st.rest) {
                        w = co_await std::move(*st.rest);
                    }
                    m.out.clear();
                    if (!w) {
                        break;
                    }
                }
                if (step == MachineStep::close) {
                    break;
                }
                if (step == MachineStep::message) {
                    // the message as it was read, its own string: the checks
                    // and the handler share it, nothing copied
                    string data = m.take_data();
                    optional<smtp::sender_verdict> auth;
                    if (cfg->checks) {
                        auth = co_await smtp::async_check_sender(data, m.env, *cfg->checks);
                        if (cfg->checks->reject && auth->dmarc && auth->dmarc->status == dmarc::status::fail && auth->dmarc->disposition == dmarc::policy::reject) {
                            m.message_done(smtp::reply{550, string("5.7.1"), string::concat("Rejected by the DMARC policy of ", auth->dmarc->domain)});
                            continue;
                        }
                        if (cfg->checks->add_header) {
                            data = with_results_string(data.as_string_view(), auth->results(cfg->checks->authserv_id));   // one copy: the field put first
                        }
                    }
                    smtp::message msg = MessageAccess::make(m.env, std::move(data), std::move(auth));
                    smtp::reply r = co_await run_handler(s, cfg, msg);
                    m.message_done(r);
                    continue;
                }
                if (step == MachineStep::starttls) {
                    c.set_deadline(time_point());
                    auto t = co_await net::tls::async_server(c, *cfg->starttls);
                    if (!t) {
                        break;
                    }
                    c = *t;   // the node keeps the raw connection: closing it ends this one
                    m.tls_started();
                    _bind_channel(m, c);
                    continue;
                }
                // more input
                if (auto hook = server_look_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                    hook();
                }
                if (s->shutting_down.load()) {
                    // close() stores closed before shutting_down: a session
                    // that sees its shutting_down sees closed too, and ends
                    // without a word, as close() ends the sessions at once
                    // (its page); before, a session at this look while
                    // close() went on to its connections wrote the 421 of
                    // a shutdown first (DESIGN 1665)
                    if (s->closed.load()) {
                        break;
                    }
                    m.shutdown("421 4.3.2 Service shutting down");
                    continue;
                }
                node->state.store(SmtpServerConn::idle);
                if (s->shutting_down.load()) {
                    break;
                }
                c.set_read_deadline(sgcl::clock::now() + cfg->timeout);
                expected<size_t, io::error> r = size_t(0);
                for (;;) {   // the read without a frame of its own (net's try_read), as http's server reads
                    bool slow = false;
                    auto& impl = net::detail::ConnectionAccess::impl(c);
                    auto t = impl.try_read(span<byte>(block->data(), block->size()), slow);
                    if (slow) {
                        r = co_await net::detail::async_lent_read(c, span<byte>(block->data(), block->size()));
                        break;
                    }
                    if (!t) {
                        r = net::detail::fail(t);
                        break;
                    }
                    if (*t) {
                        r = **t;
                        break;
                    }
                    if (auto ready = co_await impl.raw_readable(); !ready) {
                        r = net::detail::fail(ready);
                        break;
                    }
                }
                int expected_state = SmtpServerConn::idle;
                if (!node->state.compare_exchange_strong(expected_state, SmtpServerConn::active)) {
                    break;   // the shutdown took it while it waited
                }
                if (!r) {
                    if (r.error().is_timeout()) {
                        m.shutdown("421 4.4.2 Timeout, closing");
                        continue;
                    }
                    break;
                }
                if (*r == 0) {
                    break;
                }
                block_used = std::max(block_used, *r);
                m.feed(std::string_view(reinterpret_cast<const char*>(block->data()), *r));
            }
            } catch (...) {
                thrown = std::current_exception();
            }
            // what the session never answered (an AUTH line cut by the end)
            // zeroed with it, in the input and in the block
            m.discard_input();
            crypto::detail::secure_zero(block->data(), block_used);
            if (thrown) {
                smtp_report_thrown(*cfg, "a hook of a session of ", m.env.client, thrown);
                thrown = std::exception_ptr();
                // RFC 5321 §3.8: a 421 before the server closes the channel
                m.out += "421 4.3.0 Internal error, closing the connection\r\n";
                c.set_write_deadline(sgcl::clock::now() + cfg->timeout);
                (void)co_await net::detail::async_lent_write(c, std::string_view(m.out));
                m.out.clear();
            }
            (void)co_await c.async_close();
            if (peer.is_valid()) {
                s->leave_address(peer);   // the place of its address given back
            }
            s->active.fetch_sub(1);
            s->unlink(node);
            s->running.done();
        }
    }

    server::server() noexcept
    : _impl(make_tracked<detail::SmtpServerImpl>()) {
    }

    void server::close() const {
        _impl->closed.store(true);   // first: a session's look at shutting_down (serve_connection)
        _impl->shutting_down.store(true);
        if (auto hook = detail::server_closing_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
            hook();
        }
        _impl->close_listeners();
        for (auto& n : _impl->snapshot()) {
            (void)n->c.close();
        }
        if (auto hook = detail::server_close_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
            hook();
        }
    }

    void server::_set_handler(detail::ServerHandler out) {
        std::lock_guard<std::mutex> g(_impl->lock);
        _impl->handler = std::move(out);
    }

    auto server::_co_serve(tracked_ptr<detail::SmtpServerImpl> impl, tracked_ptr<detail::SmtpServerSettings> cfg, net::listener l,
                                                            bool implicit_tls) noexcept -> async::task<expected<void, io::error>> {
        if (impl->shutting_down.load()) {
            (void)l.close();
            co_return io::detail::fail(net::detail::net_error(net::errc::server_closed, "serve", l.local_endpoint().to_string()));
        }
        {
            std::lock_guard<std::mutex> g(impl->lock);
            impl->listeners.push_back(l);
        }
        if (impl->shutting_down.load()) {
            (void)l.close();
        }
        for (;;) {
            auto c = co_await l.async_accept();
            if (!c) {
                if (impl->shutting_down.load()) {
                    co_return io::detail::fail(net::detail::net_error(net::errc::server_closed, "serve", l.local_endpoint().to_string()));
                }
                if (!async::detail::runtime_exiting()) {   // the end of the program (async/scheduler.h: runtime_exit) is no failure to report
                    cfg->report(string("accept: ") + c.error().message());
                }
                co_return io::detail::fail(c);
            }
            impl->running.add();
            async::go(detail::serve_connection(impl, cfg, *c, implicit_tls || net::tls::state_of(*c).has_value()));
        }
    }

    auto server::_co_shutdown(tracked_ptr<detail::SmtpServerImpl> impl) noexcept -> async::task<> {
        impl->shutting_down.store(true);
        impl->close_listeners();
        for (auto& n : impl->snapshot()) {
            int expected = detail::SmtpServerConn::idle;
            if (n->state.compare_exchange_strong(expected, detail::SmtpServerConn::closed)) {
                (void)co_await n->c.async_close();
            }
        }
        co_await impl->running;
    }
}

namespace sgcl::inline v1::net::smtp {
    namespace detail {
        void SmtpServerSettings::report(const string& what) const {
            if (on_error) {
                // a hook of the log that throws never skips a connection's
                // cleanup (DESIGN 1144, as http's and dns's report)
                try {
                    on_error(what);
                } catch (...) {
                }
            } else {
                std::cerr << "smtp: " << what.as_string_view() << std::endl;
            }
        }
    }

    async::task<reply> server::_awaited_void(async::task<> t) noexcept {
        co_await std::move(t);
        co_return reply();
    }

    auto server::_settings() const -> tracked_ptr<detail::SmtpServerSettings> {
        tracked_ptr cfg = make_tracked<detail::SmtpServerSettings>();
        auto& m = cfg->machine;
        if (!hostname.empty()) {
            m.hostname = hostname;
        } else {
            char name[256] = {};
            m.hostname = net::detail::run_hostname(name, sizeof name - 1) == 0 && name[0] ? string(name) : string("localhost");
        }
        m.max_message_bytes = max_message_bytes;
        m.max_recipients = max_recipients ? max_recipients : 1;
        m.max_line_bytes = max_line_bytes ? max_line_bytes : 512;
        m.max_errors = max_errors ? max_errors : 1;
        m.max_junk_commands = max_junk_commands ? max_junk_commands : 1;
        m.auth_offered = bool(auth) || bool(scram_credentials);
        m.allow_insecure_auth = allow_insecure_auth;
        m.auth = auth;
        m.scram_credentials = scram_credentials;
        m.on_sender = on_sender;
        m.on_recipient = on_recipient;
        cfg->starttls = starttls;
        cfg->checks = sender_checks;
        if (cfg->checks && cfg->checks->authserv_id.empty()) {
            cfg->checks->authserv_id = m.hostname;
        }
        cfg->timeout = timeout > duration::zero() ? timeout : 5 * minute;
        cfg->max_connections = max_connections;
        cfg->max_connections_per_address = max_connections_per_address;
        cfg->on_error = on_error;
        return cfg;
    }

    auto server::async_serve(const net::listener& l) const -> async::task<expected<void, io::error>> {
        io::detail::held(l, "net::listener");   // an empty listener: its logic_error at the call, before a task (DESIGN 1100)
        return _co_serve(_impl, _settings(), l, false);
    }

    auto server::_co_serve_address(tracked_ptr<detail::SmtpServerImpl> impl, tracked_ptr<detail::SmtpServerSettings> cfg,
                                                                    string address) noexcept -> async::task<expected<void, io::error>> {
        auto l = co_await net::tcp::async_listen(address);
        if (!l) {
            co_return io::detail::fail(l);
        }
        co_return co_await _co_serve(impl, cfg, *l, false);
    }

    auto server::_co_serve_tls(tracked_ptr<detail::SmtpServerImpl> impl, tracked_ptr<detail::SmtpServerSettings> cfg, string address,
                                                                net::tls::config c) noexcept -> async::task<expected<void, io::error>> {
        auto l = co_await net::tls::async_listen(address, c);
        if (!l) {
            co_return io::detail::fail(l);
        }
        co_return co_await _co_serve(impl, cfg, *l, true);
    }
}

namespace sgcl::inline v1::net::smtp {
    auto message::async_read(const slice<byte>& buffer) const -> async::task<expected<size_t, io::error>> {
        (void)_get();   // an empty message: the logic_error at the call, before the task
        return _co_read(*this, buffer);
    }

    auto message::_co_read(smtp::message m, slice<byte> buffer) noexcept -> async::task<expected<size_t, io::error>> {
        co_return m.read(buffer);
    }
}
