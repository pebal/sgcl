//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/jsonrpc/peer.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/connection_buffer.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/jsonrpc/error.h>
#include <sgcl/net/jsonrpc/methods.h>

#include <sgcl/net/jsonrpc/peer.h>
#include <sgcl/encoding/json.h>
#include <src/encoding/detail/kind_values.h>
#include <sgcl/async/select.h>
#include <src/net/detail/limits.h>
#include <src/net/connection_state.h>   // ConnImpl::try_read, raw_readable: the frameless read
#include <src/net/jsonrpc/methods_state.h>
#include <src/net/jsonrpc/peer_state.h>
#include <src/net/detail/lent.h>
#include <src/core/detail/counted_memory.h>
#include <src/async/wake_walk.h>
#include <src/net/detail/thrown.h>
#include <sgcl/core/detail/text_checks.h>   // escape_controls (RULES 4 "Errors")
#include <algorithm>
#include <atomic>
#include <charconv>
#include <map>
#include <mutex>
#include <vector>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::net::jsonrpc {
    namespace detail {
        io::error rpc_ended(RpcPeerState& s) {
            std::lock_guard g(s.lock);
            return s.end ? *s.end : io::error(io::errc::closed, "jsonrpc", string());
        }

        void rpc_end(RpcPeerState& s, const io::error& e) {
            map<int64_t, tracked_ptr<RpcPending>> pending;
            map<string, async::stop_source> running;
            {
                std::lock_guard g(s.lock);
                if (!s.end) {
                    s.end = e;
                }
                pending = std::move(s.pending);
                s.pending = map<int64_t, tracked_ptr<RpcPending>>();
                running = std::move(s.running);
                s.running = map<string, async::stop_source>();
            }
            if (s.closed.exchange(true)) {
                return;
            }
            // Every waiter woken, then the first error rethrown (DESIGN 1119,
            // 1130): a wake that cannot start the workers (close() on a
            // program thread) has queued its task, and the waiters after it
            // are off the state, so they are woken here or never
            async::detail::WakeWalk walk;
            for (auto& [id, p] : pending) {
                walk([&p] { p->done.set_value(false); });
            }
            for (auto& [id, stop] : running) {
                walk([&stop] { stop.request_stop(); });
            }
            (void)s.link->close();
            walk([&s] { s.ended.set_value(true); });
            walk.rethrow();
        }

        void rpc_batch_refused(RpcPeerState& s, const json& msg) {
            vector<tracked_ptr<RpcPending>> hit;
            {
                std::lock_guard g(s.lock);
                if (s.batches.size() != 1) {
                    return;
                }
                for (int64_t id : s.batches.begin()->second) {
                    auto it = s.pending.find(id);
                    if (it != s.pending.end()) {
                        hit.push_back(it->second);
                        s.pending.erase(it);
                    }
                }
                s.batches.clear();
            }
            for (auto& p : hit) {
                p->response = msg;
                p->done.set_value(true);
            }
        }

        void rpc_response_in(RpcPeerState& s, const json& msg) {
            auto id = encoding::detail::number_int(msg["id"]);
            if (!id) {
                return;   // an id this side never sends: not ours
            }
            tracked_ptr<RpcPending> p;
            {
                std::lock_guard g(s.lock);
                auto it = s.pending.find(*id);
                if (it != s.pending.end()) {
                    p = it->second;
                    s.pending.erase(it);
                }
            }
            if (p) {
                p->response = msg;
                p->done.set_value(true);
            }
        }

        // A method of the program's that threw on the other side's request:
        // on_error told with the method's name (the peer's text, escaped),
        // the request answered -32603 "Internal error" (§5.1), nothing of
        // the exception's text sent (DESIGN 1244). A notification gets no
        // answer; a batch, one -32603 for each of its requests
        void rpc_method_threw(RpcPeerState& s, const json& msg, const std::exception_ptr& e) {
            std::string who;
            if (msg.is_object()) {
                who = "the method \"" + sgcl::detail::escape_controls(encoding::detail::string_or(msg["method"]).as_string_view()) + "\"";
            } else {
                who = "a method of a batch";
            }
            net::detail::tell_error(s.on_error, "jsonrpc", net::detail::thrown_text(who, e));
        }

        optional<string> rpc_internal_error(const json& msg) {
            const error internal(errc::internal_error, string("Internal error"));
            if (!msg.is_array()) {
                if (!msg.is_object() || !msg.contains(string("id")) || !rpc_id_valid(msg["id"])) {
                    return nullopt;
                }
                return rpc_response_error(msg["id"], internal).to_string();
            }
            vector<json> out;
            for (auto& e : msg.elements()) {
                if (e.is_object() && e.contains(string("id")) && rpc_id_valid(e["id"])) {
                    out.push_back(rpc_response_error(e["id"], internal));
                }
            }
            if (out.empty()) {
                return nullopt;
            }
            return json::array(out).to_string();
        }

        async::task<> rpc_serve_one(tracked_ptr<RpcPeerState> s, json msg) noexcept {
            async::stop_source stop;
            string key;
            bool has_id = msg.is_object() && msg.contains(string("id"));
            if (has_id) {
                key = msg["id"].to_string();
                std::lock_guard g(s->lock);
                s->running[key] = stop;
            }
            // a method of the program's that throws ends its request alone
            // (DESIGN 1244): on_error told, the request answered -32603, its
            // entry and its place of max_in_flight given back as at any end;
            // the peer goes on
            optional<string> r;
            try {
                if (auto a = co_await rpc_dispatch(s->methods, msg, stop.token())) {
                    r = a->to_string();
                }
            } catch (...) {
                rpc_method_threw(*s, msg, std::current_exception());
                r = rpc_internal_error(msg);
            }
            if (has_id) {
                std::lock_guard g(s->lock);
                s->running.erase(key);
            }
            if (r) {
                (void)co_await s->link->write(*r);
            }
            s->admission.leave();   // the place the reader took for it
        }

        async::task<> rpc_serve_batch(tracked_ptr<RpcPeerState> s, string text) noexcept {
            // a method that throws ends the batch alone, as rpc_serve_one a
            // request: each of its requests answered -32603, its place given
            // back (DESIGN 1244)
            optional<string> r;
            try {
                r = co_await rpc_handle_text(s->methods, text, async::stop_token());   // a copy of the handle: the text read again on a throw
            } catch (...) {
                const json none;
                rpc_method_threw(*s, none, std::current_exception());
                if (auto msg = json::parse(text)) {
                    r = rpc_internal_error(*msg);
                }
            }
            if (r) {
                (void)co_await s->link->write(*r);
            }
            s->admission.leave();
        }

        bool rpc_cancel_in(RpcPeerState& s, const json& msg) {
            if (s.cancel_method.empty() || !msg.is_object() || msg.contains(string("id")) || encoding::detail::string_or(msg["method"]) != s.cancel_method) {
                return false;
            }
            string key = msg["params"]["id"].to_string();
            async::stop_source stop;
            bool found = false;
            {
                std::lock_guard g(s.lock);
                auto it = s.running.find(key);
                if (it != s.running.end()) {
                    stop = it->second;
                    found = true;
                }
            }
            if (found) {
                stop.request_stop();
            }
            return true;
        }

        optional<string> rpc_busy(const json& msg) {
            const error busy(-32000, string("Server busy"));
            if (!msg.is_array()) {
                if (!msg.is_object() || !msg.contains(string("id")) || !rpc_id_valid(msg["id"])) {
                    return nullopt;
                }
                return rpc_response_error(msg["id"], busy).to_string();
            }
            vector<json> out;
            for (auto& e : msg.elements()) {
                if (e.is_object() && e.contains(string("id")) && rpc_id_valid(e["id"])) {
                    out.push_back(rpc_response_error(e["id"], busy));
                }
            }
            if (out.empty()) {
                return nullopt;
            }
            return json::array(out).to_string();
        }

        async::task<> rpc_read_loop(tracked_ptr<RpcPeerState> s) noexcept {
            io::error end(io::errc::closed, "jsonrpc", string());
            for (;;) {
                auto text = co_await s->link->read();
                if (!text) {
                    end = text.error();
                    break;
                }
                if (!*text) {
                    break;
                }
                auto msg = json::parse(**text);
                if (!msg) {
                    // a message that is no JSON: the specification's parse error, the connection goes on
                    (void)co_await s->link->write(rpc_response_error(json(nullptr), error(errc::parse_error, string("Parse error"))).to_string());
                    continue;
                }
                if (msg->is_array()) {
                    bool responses = !msg->empty() && (*msg)[0].is_object() && !(*msg)[0].contains(string("method"));
                    if (responses) {
                        for (auto& e : msg->elements()) {
                            rpc_response_in(*s, e);
                        }
                    } else if (s->methods->max_batch && msg->size() > s->methods->max_batch) {
                        // past max_batch: refused whole at once, no place taken (§6)
                        (void)co_await s->link->write(rpc_batch_too_large(*s->methods).to_string());
                    } else if (s->admission.try_enter()) {
                        async::go(rpc_serve_batch(s, std::move(**text)));
                    } else if (auto busy = rpc_busy(*msg)) {
                        (void)co_await s->link->write(*busy);
                    }
                    continue;
                }
                if (msg->is_object() && !msg->contains(string("method")) && (msg->contains(string("result")) || msg->contains(string("error")))) {
                    if (msg->contains(string("error")) && (*msg)["id"].is_null()) {
                        rpc_batch_refused(*s, *msg);   // a message of its own, not an element of a batch's answer
                    } else {
                        rpc_response_in(*s, *msg);
                    }
                    continue;
                }
                if (rpc_cancel_in(*s, *msg)) {
                    continue;
                }
                {
                    // a method that answers at once runs here, its answer written in turn; one that waits
                    // (add_task) in a task of its own. One that throws ends its request alone (DESIGN
                    // 1244): on_error told, the request answered -32603 (a notification nothing), the
                    // peer going on
                    RpcCall c;
                    bool threw = false;
                    optional<string> internal;
                    try {
                        c = rpc_check(*s->methods, *msg);
                    } catch (...) {
                        rpc_method_threw(*s, *msg, std::current_exception());
                        threw = true;
                        internal = rpc_internal_error(*msg);
                    }
                    if (threw) {
                        if (internal) {
                            (void)co_await s->link->write(*internal);
                        }
                        continue;
                    }
                    if (c.done) {
                        if (c.answer) {
                            (void)co_await s->link->write(c.answer->to_string());
                        }
                        continue;
                    }
                }
                if (!s->admission.try_enter()) {
                    if (auto busy = rpc_busy(*msg)) {
                        (void)co_await s->link->write(*busy);
                    }
                    continue;
                }
                async::go(rpc_serve_one(s, std::move(*msg)));
            }
            rpc_end(*s, end);
        }

        json rpc_request(int64_t id, const string& method, const json& params, bool notification) {
            json r = json::object({{string("jsonrpc"), json("2.0")}, {string("method"), json(method)}});
            if (!params.is_null()) {
                r = r.set(string("params"), params);
            }
            if (!notification) {
                r = r.set(string("id"), json(id));
            }
            return r;
        }

        expected<json, io::error> rpc_outcome(const json& response, const string& method) {
            if (response.contains(string("error"))) {
                const json& e = response["error"];
                auto code = encoding::detail::number_int(e["code"]);
                if (!e.is_object() || !code || !e["message"].is_string()) {
                    return unexpected(rpc_error(errc::malformed, string::concat("jsonrpc ", method), string("an error object that does not read")));
                }
                error err(int(*code), e["message"].as_string());
                if (e.contains(string("data"))) {
                    err.data = e["data"];
                }
                return unexpected(rpc_error(err, string::concat("jsonrpc ", method)));
            }
            if (!response.contains(string("result"))) {
                return unexpected(rpc_error(errc::malformed, string::concat("jsonrpc ", method), string("a response without result or error")));
            }
            return response["result"];
        }
    }

    auto peer::close() const -> expected<void, io::error> {
        const tracked_ptr<detail::RpcPeerState>& st = _state();   // an empty handle: logic_error here
        detail::rpc_end(*st, io::error(io::errc::closed, "jsonrpc", string()));
        return {};
    }

    peer peer::_start(tracked_ptr<detail::RpcLink> link, const options& o) {
        tracked_ptr s = make_tracked<detail::RpcPeerState>(o.max_in_flight);
        s->link = std::move(link);
        s->methods = detail::RpcMethodsAccess::state(o.methods);
        s->cancel_method = o.cancel_method;
        s->on_error = o.on_error;
        async::go(detail::rpc_read_loop(s));
        return peer(s);
    }

    auto peer::_co_call(tracked_ptr<detail::RpcPeerState> s, string method, json params, call_options o) noexcept -> async::task<expected<json, io::error>> {
        using namespace detail;
        tracked_ptr p = make_tracked<RpcPending>();
        int64_t id;
        {
            std::lock_guard g(s->lock);
            if (s->end) {
                co_return unexpected(*s->end);
            }
            id = ++s->next_id;
            s->pending[id] = p;
        }
        if (auto w = co_await s->link->write(rpc_request(id, method, params, false).to_string()); !w) {
            rpc_end(*s, w.error());
            co_return unexpected(w.error());
        }
        bool late = false, cancelled = false;
        auto stop = o.stop;
        bool can_stop = stop.stop_possible();   // an empty token has no case to wait on
        if (o.timeout > duration::zero() && can_stop) {
            co_await async::select(p->done.on_done([] {}), async::timeout(o.timeout, [&] { late = true; }), stop.on_stop([&] { cancelled = true; }));
        } else if (o.timeout > duration::zero()) {
            co_await async::select(p->done.on_done([] {}), async::timeout(o.timeout, [&] { late = true; }));
        } else if (can_stop) {
            co_await async::select(p->done.on_done([] {}), stop.on_stop([&] { cancelled = true; }));
        } else {
            (void)co_await p->done;
        }
        if ((late || cancelled) && !p->done.done()) {
            {
                std::lock_guard g(s->lock);
                s->pending.erase(id);
            }
            if (cancelled && !s->cancel_method.empty()) {
                (void)co_await s->link->write(rpc_request(0, s->cancel_method, json::object({{string("id"), json(id)}}), true).to_string());
            }
            co_return unexpected(io::error(error_code(cancelled ? ECANCELED : ETIMEDOUT, std::system_category()), string::concat("jsonrpc ", method), string()));
        }
        if (!p->done.result()) {
            co_return unexpected(rpc_ended(*s));
        }
        co_return rpc_outcome(p->response, method);
    }

    auto peer::_co_notify(tracked_ptr<detail::RpcPeerState> s, string method, json params) noexcept -> async::task<expected<void, io::error>> {
        if (s->closed.load()) {
            co_return unexpected(detail::rpc_ended(*s));
        }
        co_return co_await s->link->write(detail::rpc_request(0, method, params, true).to_string());
    }

    auto peer::_co_batch(tracked_ptr<detail::RpcPeerState> s, vector<batch_entry> entries,
                                                                                          call_options o) noexcept -> async::task<expected<vector<expected<json, io::error>>, io::error>> {
        using namespace detail;
        vector<int64_t> ids;
        vector<tracked_ptr<RpcPending>> waits;
        uint64_t batch = 0;      // its number in s->batches; 0: notifications only
        vector<json> requests;   // one array made of them at the end (json::push_back copies the array whole)
        requests.reserve(entries.size());
        {
            std::lock_guard g(s->lock);
            if (s->end) {
                co_return unexpected(*s->end);
            }
            for (auto& e : entries) {
                int64_t id = 0;
                if (!e.notification) {
                    id = ++s->next_id;
                    tracked_ptr p = make_tracked<RpcPending>();
                    s->pending[id] = p;
                    waits.push_back(p);
                }
                ids.push_back(id);
                requests.push_back(rpc_request(id, e.method, e.params, e.notification));
            }
            if (!waits.empty()) {   // calls awaited: the batch noted, so that a refusal of it whole ends them
                batch = ++s->next_batch;
                std::vector<int64_t>& calls = s->batches[batch];
                for (int64_t id : ids) {
                    if (id) {
                        calls.push_back(id);
                    }
                }
            }
        }
        auto forget = [&s, batch] {
            if (batch) {
                std::lock_guard g(s->lock);
                s->batches.erase(batch);
            }
        };
        if (entries.empty()) {
            co_return vector<expected<json, io::error>>();
        }
        if (auto w = co_await s->link->write(json::array(requests).to_string()); !w) {
            forget();
            rpc_end(*s, w.error());
            co_return unexpected(w.error());
        }
        time_point deadline = o.timeout > duration::zero() ? sgcl::clock::now() + o.timeout : time_point();
        for (auto& p : waits) {
            bool late = false;
            if (deadline != time_point()) {
                co_await async::select(p->done.on_done([] {}), async::timeout(deadline - sgcl::clock::now(), [&] { late = true; }));
            } else {
                (void)co_await p->done;
            }
            if (late && !p->done.done()) {
                std::lock_guard g(s->lock);
                for (int64_t id : ids) {
                    s->pending.erase(id);
                }
                s->batches.erase(batch);
                co_return unexpected(io::error(error_code(ETIMEDOUT, std::system_category()), "jsonrpc batch", string()));
            }
            if (!p->done.result()) {
                forget();
                co_return unexpected(rpc_ended(*s));
            }
        }
        forget();
        vector<expected<json, io::error>> out;
        size_t k = 0;
        for (size_t i = 0; i < entries.size(); ++i) {
            if (entries[i].notification) {
                continue;
            }
            out.push_back(rpc_outcome(waits[k++]->response, entries[i].method));
        }
        co_return out;
    }

    auto peer::_co_wait(tracked_ptr<detail::RpcPeerState> s) noexcept -> async::task<expected<void, io::error>> {
        (void)co_await s->ended;
        auto e = detail::rpc_ended(*s);
        if (e.code() == io::errc::closed) {
            co_return expected<void, io::error>();
        }
        co_return unexpected(e);
    }
}

namespace sgcl::inline v1::net::jsonrpc {
    namespace detail {
        int rpc_frame(std::string_view b, framing f, size_t max, size_t& from, size_t& length, size_t& used, const char*& why, size_t& scanned,
                             bool bodies) noexcept {
            if (f == framing::line) {
                size_t nl = b.find('\n', std::min(scanned, b.size()));
                if (nl == std::string_view::npos) {
                    scanned = b.size();
                    if (b.size() > max) {
                        why = "a message past max_message";
                        return -1;
                    }
                    return 0;
                }
                if (nl > max) {
                    why = "a message past max_message";
                    return -1;
                }
                from = 0;
                length = nl > 0 && b[nl - 1] == '\r' ? nl - 1 : nl;
                used = nl + 1;
                return 1;
            }
            const size_t resume = std::min(scanned, b.size());
            size_t head = b.find("\r\n\r\n", resume > 3 ? resume - 3 : 0);
            if (head == std::string_view::npos) {
                scanned = b.size();
                if (b.size() > 64 * 1024) {
                    why = "a head past its limit";
                    return -1;
                }
                return 0;
            }
            if (head + 4 > 64 * 1024) {
                why = "a head past its limit";
                return -1;
            }
            bool have = false;
            size_t n = 0;
            std::string_view h = b.substr(0, head);
            size_t at = 0;
            while (at <= h.size()) {
                size_t e = h.find("\r\n", at);
                std::string_view line = h.substr(at, e == std::string_view::npos ? std::string_view::npos : e - at);
                constexpr std::string_view Name = "content-length";
                if (line.size() > Name.size() && line[Name.size()] == ':') {
                    bool is = true;
                    for (size_t i = 0; i < Name.size() && is; ++i) {
                        is = char(line[i] | 0x20) == Name[i];
                    }
                    if (is) {
                        std::string_view v = line.substr(Name.size() + 1);
                        while (!v.empty() && (v[0] == ' ' || v[0] == '\t')) {
                            v.remove_prefix(1);
                        }
                        while (!v.empty() && (v.back() == ' ' || v.back() == '\t')) {
                            v.remove_suffix(1);
                        }
                        auto r = std::from_chars(v.data(), v.data() + v.size(), n);
                        if (v.empty() || r.ec != std::errc() || r.ptr != v.data() + v.size()) {
                            why = "a Content-Length that does not read";
                            return -1;
                        }
                        have = true;
                    }
                }
                if (e == std::string_view::npos) {
                    break;
                }
                at = e + 2;
            }
            if (!have) {
                why = "a message without Content-Length";
                return -1;
            }
            if (n > max) {
                why = "a message past max_message";
                return -1;
            }
            size_t body = head + 4;
            if (b.size() - body < n) {
                if (bodies) {
                    from = body;
                    length = n;
                    used = b.size();
                    return 2;
                }
                return 0;
            }
            from = body;
            length = n;
            used = body + n;
            return 1;
        }

        int rpc_frame(std::string_view b, framing f, size_t max, size_t& from, size_t& length, size_t& used, const char*& why) noexcept {
            size_t scanned = 0;
            return rpc_frame(b, f, max, from, length, used, why, scanned);
        }

        // One read of the connection into the link's block without a frame
        // of its own (ConnImpl::try_read): done with its result (the bytes,
        // 0 at the end, or the error); or `ready`, the connection's
        // readiness, for the caller to await in its own frame and try
        // again; or `slow`, when the connection cannot be read so (a
        // transport that cannot try, a read in progress) and the caller
        // awaits async_read. A link over a socket costs no coroutine frame
        // a read, however the peer cuts its bytes; before, every read took
        // the waiting way, the connection's frame and the transport's, 1120
        // B a piece of one byte (DESIGN 756)
        struct RpcReadStep {
            expected<size_t, io::error> result = size_t(0);
            bool done = false;
            bool slow = false;
            net::detail::Readiness ready;
        };

        RpcReadStep rpc_try_read(net::detail::ConnImpl& impl, span<byte> block) noexcept {
            RpcReadStep step;
            auto r = impl.try_read(block, step.slow);
            if (step.slow) {
                return step;
            }
            if (!r) {
                step.result = net::detail::fail(r);
                step.done = true;
                return step;
            }
            if (*r) {
                step.result = **r;
                step.done = true;
                return step;
            }
            step.ready = impl.raw_readable();
            return step;
        }

        auto RpcStreamLink::read() noexcept -> async::task<expected<optional<string>, io::error>> {
            auto& impl = net::detail::ConnectionAccess::impl(_c);
            // rules-lint: ok V3: _block is made once with the link and never assigned; rpc_read_loop's state holds the link for the whole read
            const span<byte> block(_block->data(), _block->size());
            for (;;) {
                size_t from = 0, length = 0, used = 0;
                const char* why = nullptr;
                const std::string_view b = std::string_view(_buf.data(), _buf.size()).substr(_at);
                int f = rpc_frame(b, _framing, _max, from, length, used, why, _scanned, true);
                if (f < 0) {
                    _let_go();
                    co_return unexpected(rpc_error(errc::malformed, "jsonrpc", string(why)));
                }
                if (f == 2) {
                    co_return co_await _read_body(b.substr(from), length);
                }
                if (f > 0) {
                    string text(b.substr(from, length));
                    _consumed(used);
                    if (text.empty()) {
                        continue;   // an empty line between messages
                    }
                    co_return optional<string>(std::move(text));
                }
                if (_at) {
                    // the rest to the front (move_bytes: the two runs may overlap)
                    sgcl::detail::move_bytes(_buf.data(), _buf.data() + _at, _buf.size() - _at);
                    _buf.truncate(_buf.size() - _at);
                    _at = 0;
                    if (_buf.capacity() > sgcl::detail::BufferKeep && _buf.size() <= sgcl::detail::BufferKeep / 2) {
                        _buf.shrink();   // a large message's room not kept under a short rest: a block of its size
                    }
                }
                expected<size_t, io::error> r = size_t(0);
                for (;;) {
                    auto step = rpc_try_read(impl, block);
                    if (step.done) {
                        r = std::move(step.result);
                        break;
                    }
                    if (step.slow) {
                        r = co_await net::detail::async_lent_read(_c, block);
                        break;
                    }
                    if (auto ready = co_await step.ready; !ready) {
                        r = net::detail::fail(ready);
                        break;
                    }
                }
                if (!r) {
                    _let_go();   // a message cut off: nothing more comes for it
                    if (r.error().code() == io::errc::closed || r.error().code() == io::errc::unexpected_eof) {
                        co_return optional<string>();
                    }
                    co_return unexpected(r.error());
                }
                if (*r == 0) {
                    _let_go();
                    co_return optional<string>();
                }
                _buf.append(reinterpret_cast<const char*>(_block->data()), *r);
            }
        }

        auto RpcStreamLink::write(string text) noexcept -> async::task<expected<void, io::error>> {
            if (text.size() > WriteWhole) {
                auto guard = co_await _write_lock.scoped_lock();
                if (_framing == framing::content_length) {
                    // rules-lint: ok short: a Content-Length line
                    const std::string head = "Content-Length: " + std::to_string(text.size()) + "\r\n\r\n";
                    if (auto w = co_await net::detail::async_lent_write(_c, span<const byte>(reinterpret_cast<const byte*>(head.data()), head.size())); !w) {
                        co_return unexpected(w.error());
                    }
                    if (auto w = co_await _c.async_write(text); !w) {
                        co_return unexpected(w.error());
                    }
                } else {
                    if (auto w = co_await _c.async_write(text); !w) {
                        co_return unexpected(w.error());
                    }
                    static constexpr char Lf = '\n';
                    if (auto w = co_await net::detail::async_lent_write(_c, span<const byte>(reinterpret_cast<const byte*>(&Lf), 1)); !w) {
                        co_return unexpected(w.error());
                    }
                }
                co_return expected<void, io::error>();
            }
            // rules-lint: ok the program's message, framed, held for the call it awaits
            std::string out;
            if (_framing == framing::content_length) {
                out = "Content-Length: " + std::to_string(text.size()) + "\r\n\r\n";
                out.append(text.as_string_view());
            } else {
                out.reserve(text.size() + 1);
                out.append(text.as_string_view());
                out += '\n';
            }
            auto guard = co_await _write_lock.scoped_lock();
            auto w = co_await net::detail::async_lent_write(_c, span<const byte>(reinterpret_cast<const byte*>(out.data()), out.size()));
            if (!w) {
                co_return unexpected(w.error());
            }
            co_return expected<void, io::error>();
        }

        auto RpcStreamLink::close() noexcept -> expected<void, io::error> {
            return _c.close();
        }

        void RpcStreamLink::_consumed(size_t used) noexcept {
            _at += used;
            _scanned = 0;
            if (_at == _buf.size()) {
                _buf.truncate(0);
                if (_buf.capacity() > sgcl::detail::BufferKeep) [[unlikely]] {
                    _buf.let_go();   // a large message's room given back (clear_buffer's rule)
                }
                _at = 0;
            }
        }

        void RpcStreamLink::_let_go() noexcept {
            _buf.let_go();
            _at = 0;
            _scanned = 0;
        }

        void RpcStreamBuffer::append(const char* p, size_t n) noexcept {
            if (n > _capacity - _size) [[unlikely]] {
                // at most a message (the link's max) and a read's block past
                // it: the framing refuses a message past its max before more
                // is read
                const size_t room = std::max({_size + n, _capacity * 2, size_t(256)});
                _data = static_cast<char*>(sgcl::detail::counted_realloc(_data, _capacity, room));
                _capacity = room;
            }
            if (n) {
                sgcl::detail::copy_bytes(_data + _size, p, n);
                _size += n;
            }
        }

        void RpcStreamBuffer::shrink() noexcept {
            if (!_size) {
                let_go();
            } else if (_capacity > _size) {
                _data = static_cast<char*>(sgcl::detail::counted_realloc(_data, _capacity, _size));
                _capacity = _size;
            }
        }

        void RpcStreamBuffer::let_go() noexcept {
            if (!_data) {
                return;
            }
            sgcl::detail::counted_free(_data, _capacity);
            _data = nullptr;
            _size = 0;
            _capacity = 0;
        }

        auto RpcStreamLink::_read_body(std::string_view have, size_t length) noexcept -> async::task<expected<optional<string>, io::error>> {
            _body.begin(length, have.size());
            _body.append(have.data(), have.size());
            _consumed(_buf.size() - _at);
            auto& impl = net::detail::ConnectionAccess::impl(_c);
            // rules-lint: ok V3: _block is made once with the link and never assigned; rpc_read_loop's state holds the link for the whole read
            const span<byte> block(_block->data(), _block->size());
            while (_body.missing()) {
                expected<size_t, io::error> r = size_t(0);
                for (;;) {
                    auto step = rpc_try_read(impl, block);
                    if (step.done) {
                        r = std::move(step.result);
                        break;
                    }
                    if (step.slow) {
                        r = co_await net::detail::async_lent_read(_c, block);
                        break;
                    }
                    if (auto ready = co_await step.ready; !ready) {
                        r = net::detail::fail(ready);
                        break;
                    }
                }
                if (!r || *r == 0) {
                    _body.reset();
                    _let_go();
                    if (!r && r.error().code() != io::errc::closed && r.error().code() != io::errc::unexpected_eof) {
                        co_return unexpected(r.error());
                    }
                    co_return optional<string>();   // the end before the body's: as the end before a message's
                }
                const char* p = reinterpret_cast<const char*>(_block->data());
                const size_t k = std::min(*r, _body.missing());
                _body.append(p, k);
                if (k < *r) {
                    _buf.append(p + k, *r - k);   // the next message's first bytes
                }
            }
            co_return optional<string>(_body.finish());
        }

        auto RpcWsLink::read() noexcept -> async::task<expected<optional<string>, io::error>> {
            auto m = co_await _ws.async_receive();
            if (!m) {
                if (m.error().code() == io::errc::closed || m.error().code() == io::errc::unexpected_eof) {
                    co_return optional<string>();
                }
                co_return unexpected(m.error());
            }
            co_return optional<string>(m->text());
        }

        auto RpcWsLink::write(string text) noexcept -> async::task<expected<void, io::error>> {
            co_return co_await _ws.async_send(text);
        }

        auto RpcWsLink::close() noexcept -> expected<void, io::error> {
            async::detail::QuietWakes quiet;   // noexcept: where the workers cannot start, the task is queued for their next start (DESIGN 1130)
            async::go(_close(_ws));   // the close handshake by a task: this may run on a worker, which must not wait
            return {};
        }
    }
}

namespace sgcl::inline v1::net::jsonrpc {
    namespace detail {
        auto RpcWsLink::_close(http::websocket ws) noexcept -> async::task<> {
            (void)co_await ws.async_close();
        }
    }
}
