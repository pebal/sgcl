//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/http/middleware.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/event.h>
#include <sgcl/async/select.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/server.h>
#include <sgcl/net/http/status.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/ip_set.h>
#include <sgcl/slog/logger.h>

#include <sgcl/net/http/middleware.h>
#include <sgcl/net/http/test.h>
#include <src/net/http/detail/server_state.h>
#include <src/net/detail/deadline.h>
#include <src/net/http/request_state.h>
#include <src/net/http/response_writer_state.h>
#include <src/net/tls/detail/impl_state.h>
#include <src/net/http/middleware_state.h>
#include <cstdio>
#include <exception>
#include <mutex>
#include <string>

#include <cstdint>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net::http {
    namespace detail {
        string join_list(const vector<string>& items, bool lower) {
            std::string out;
            for (auto& s : items) {
                if (!out.empty()) {
                    out += ", ";
                }
                for (char c : s.as_string_view()) {
                    out += lower ? ascii_lower(c) : c;
                }
            }
            return string(std::string_view(out));
        }

        bool headers_allowed(const CorsState& s, std::string_view asked) {
            while (!asked.empty()) {
                const size_t comma = asked.find(',');
                std::string_view name = trim_ows(asked.substr(0, comma));
                asked = comma == std::string_view::npos ? std::string_view() : asked.substr(comma + 1);
                if (name.empty()) {
                    continue;
                }
                if (iequal(name, "accept") || iequal(name, "accept-language") || iequal(name, "content-language")) {
                    continue;
                }
                bool found = false;
                for (auto& h : s.headers) {
                    found = found || iequal(h.as_string_view(), name);
                }
                if (!found) {
                    return false;
                }
            }
            return true;
        }

        bool cors_before(const CorsState& s, const RequestImpl& req, WriterImpl& w) {
            const bool echo = !(s.any && !s.credentials && !s.allow_origin && s.origins.size() == 1);
            auto origin = HeadersAccess::find(req.fields, "origin");
            const bool preflight = origin && req.method.as_string_view() == "OPTIONS" && HeadersAccess::count(req.fields, "access-control-request-method");
            if (preflight) {
                w.fields.add("Vary", "Origin, Access-Control-Request-Method, Access-Control-Request-Headers");
                w.status = status::no_content;
                w.touched = true;
                if (!s.allowed(*origin)) {
                    return false;
                }
                const std::string_view method = trim_ows(*HeadersAccess::find(req.fields, "access-control-request-method"));
                if (!s.method_allowed(method)) {
                    return false;
                }
                auto asked = HeadersAccess::find(req.fields, "access-control-request-headers");
                if (asked && !s.headers.empty() && !headers_allowed(s, *asked)) {
                    return false;
                }
                w.fields.set("Access-Control-Allow-Origin", echo ? string(*origin) : string("*"));
                if (s.credentials) {
                    w.fields.set("Access-Control-Allow-Credentials", "true");
                }
                w.fields.set("Access-Control-Allow-Methods", s.methods_joined);
                if (asked && !trim_ows(*asked).empty()) {
                    w.fields.set("Access-Control-Allow-Headers", s.headers.empty() ? string(trim_ows(*asked)) : s.headers_joined);
                }
                if (!s.max_age.empty()) {
                    w.fields.set("Access-Control-Max-Age", s.max_age);
                }
                return false;
            }
            if (echo) {
                add_vary(w.fields, "Origin");   // the answer depends on the Origin: a cache keys by it (once)
            }
            if (origin && s.allowed(*origin)) {
                w.fields.set("Access-Control-Allow-Origin", echo ? string(*origin) : string("*"));
                if (s.credentials) {
                    w.fields.set("Access-Control-Allow-Credentials", "true");
                }
                if (!s.exposed_joined.empty()) {
                    w.fields.set("Access-Control-Expose-Headers", s.exposed_joined);
                }
            }
            return true;
        }

        void recovered(const RecoveryState& s, const request& r, response_writer& w, std::string_view what) {
            auto& req = *RequestAccess::impl(r);
            auto& wi = *WriterAccess::impl(w);
            const slog::logger log = s.log ? *s.log : slog::default_logger();
            log.error("handler threw", "method", req.method.as_string_view(), "path", req.dispatch_path.as_string_view(), "error", what);
            wi.close_after = true;
            if (wi.head_sent || wi.hijacked) {
                WriterAccess::abort(w);
                return;
            }
            wi.fields = http::headers();
            wi.trailers = http::headers();
            if (s.answer) {
                s.answer(r, w, string(what));
            } else {
                w.error(status::internal_server_error);
            }
        }

        async::task<> recover_task(tracked_ptr<RecoveryState> s, async::task<> t, request r, response_writer w) {
            // rules-lint: ok empty across its only suspension
            std::string what;
            bool threw = false;
            try {
                co_await t;
            } catch (const std::exception& e) {
                what = e.what();
                threw = true;
            } catch (...) {
                what = "an exception not of std::exception";
                threw = true;
            }
            if (threw) {
                recovered(*s, r, w, what);
            }
        }
    }

    cors::cors(const options& o)
    : _s(make_tracked<detail::CorsState>()) {
        _s->origins = o.origins;
        for (auto& x : o.origins) {
            _s->any = _s->any || x == "*";
        }
        if (o.credentials && _s->any && !o.allow_origin) {
            throw invalid_argument("http::cors: credentials need the origins named, or allow_origin, not \"*\"");
        }
        _s->allow_origin = o.allow_origin;
        _s->methods = o.methods;
        _s->methods_joined = detail::join_list(o.methods, false);
        for (auto& h : o.headers) {
            _s->headers.push_back(detail::join_list(vector<string>{h}, true));
        }
        _s->headers_joined = detail::join_list(o.headers, false);
        _s->exposed_joined = detail::join_list(o.exposed_headers, false);
        _s->credentials = o.credentials;
        if (o.max_age > duration::zero()) {
            _s->max_age = string(std::to_string(o.max_age.nanoseconds() / 1000000000));
        }
    }

    auto cors::_wrap(detail::Step next) const -> detail::Step {
        return [s = _s, next = std::move(next)](request& r, response_writer& w) -> optional<async::task<>> {
            if (!detail::cors_before(*s, *detail::RequestAccess::impl(r), *detail::WriterAccess::impl(w))) {
                return nullopt;
            }
            return next(r, w);
        };
    }

    recovery::recovery(const options& o)
    : _s(make_tracked<detail::RecoveryState>()) {
        _s->log = o.log;
        _s->answer = o.answer;
    }

    auto recovery::_wrap(detail::Step next) const -> detail::Step {
        return [s = _s, next = std::move(next)](request& r, response_writer& w) -> optional<async::task<>> {
            try {
                auto t = next(r, w);
                if (!t) {
                    return nullopt;
                }
                return detail::recover_task(s, std::move(*t), r, w);
            } catch (const std::exception& e) {
                detail::recovered(*s, r, w, e.what());
            } catch (...) {
                detail::recovered(*s, r, w, "an exception not of std::exception");
            }
            return nullopt;
        };
    }

    request_log::request_log(const slog::logger& log) noexcept
    : _s(make_tracked<detail::RequestLogState>(log)) {
    }

    auto request_log::_wrap(detail::Step next) const -> detail::Step {
        return [s = _s, next = std::move(next)](request& r, response_writer& w) -> optional<async::task<>> {
            auto& wi = *detail::WriterAccess::impl(w);
            detail::add_after_end(wi, [s, req = detail::RequestAccess::impl(r), start = sgcl::clock::now()](const detail::WriterImpl& done, uint64_t bytes) {
                // a hijacked exchange (a WebSocket's accept, hijack()) writes
                // no record, as the server's access_log writes none: what the
                // program wrote over the connection it took is not the
                // writer's status or bytes
                if (done.hijacked) {
                    return;
                }
                const std::string_view proto = req->h2 ? "HTTP/2.0" : req->minor == 0 ? "HTTP/1.0" : "HTTP/1.1";
                detail::log_record(s->log, *req, done, bytes, req->dispatch_path.as_string_view(), proto, start);
            });
            return next(r, w);
        };
    }

    auto body_limit::_wrap(detail::Step next) const -> detail::Step {
        return [max = _max, next = std::move(next)](request& r, response_writer& w) -> optional<async::task<>> {
            auto& req = *detail::RequestAccess::impl(r);
            // past the limit by its length; with a limit of 0, any body
            // but an empty one of a length (a chunked one is refused
            // whole: it cannot be known empty before it is read)
            if ((req.content_length && *req.content_length > max) || (max == 0 && req.body && !req.content_length)) {
                detail::WriterAccess::impl(w)->close_after = true;   // the body is not read: the connection cannot go on
                w.error(status::content_too_large);
                return nullopt;
            }
            if (req.body) {
                req.body->lower_limit(max);
            }
            return next(r, w);
        };
    }

    rate_limit::rate_limit(double per_second, size_t burst, const options& o)
    : _s(make_tracked<detail::RateLimitState>()) {
        if (burst == 0 || per_second != per_second || per_second < 0) {
            throw invalid_argument("http::rate_limit: a burst of 1 or more and a rate of 0 or more");
        }
        _s->per_second = per_second;
        _s->burst = burst;
        _s->header = o.header;
        _s->key = o.key;
        _s->idle_ns = o.idle.nanoseconds() > 0 ? o.idle.nanoseconds() : 1;
        _s->max_keys = o.max_keys ? o.max_keys : 1;
    }

    size_t rate_limit::keys() const {
        std::lock_guard<std::mutex> g(_s->lock);
        return _s->buckets.size();
    }

    auto rate_limit::_wrap(detail::Step next) const -> detail::Step {
        return [st = _s, next = std::move(next)](request& r, response_writer& w) -> optional<async::task<>> {
            const int64_t now = sgcl::clock::now().time_since_epoch().count();
            auto b = st->bucket(st->key_of(r), now);
            if (b->limiter.allow()) {
                return next(r, w);
            }
            // Retry-After: when one token will be there, rounded up to a second
            auto res = b->limiter.reserve();
            int64_t wait = 1;
            if (res.ok()) {
                wait = net::detail::deadline_after(res.delay().nanoseconds(), int64_t(999999999)) / 1000000000;   // saturated, as every such sum in net
                if (wait < 1) {
                    wait = 1;
                }
                res.cancel();
            }
            w.set_header("Retry-After", string(std::to_string(wait)));
            w.error(status::too_many_requests);
            return nullopt;
        };
    }

    namespace detail {
        bool request_over_tls(const RequestImpl& in) noexcept {
            return in.conn && dynamic_cast<const net::tls::detail::TlsImpl*>(&net::detail::ConnectionAccess::impl(in.conn)) != nullptr;
        }
    }

    security_headers::security_headers(const options& o)
    : _s(make_tracked<detail::SecurityHeadersState>()) {
        auto put = [this](const char* name, const string& value) {
            if (!value.empty()) {
                _s->always.push_back(pair<string, string>(string(name), value));
            }
        };
        put("Content-Security-Policy", o.content_security_policy);
        put("X-Frame-Options", o.frame_options);
        if (o.content_type_nosniff) {
            put("X-Content-Type-Options", "nosniff");
        }
        put("Referrer-Policy", o.referrer_policy);
        put("Cross-Origin-Opener-Policy", o.cross_origin_opener_policy);
        put("Cross-Origin-Embedder-Policy", o.cross_origin_embedder_policy);
        put("Cross-Origin-Resource-Policy", o.cross_origin_resource_policy);
        put("Permissions-Policy", o.permissions_policy);
        if (o.hsts_max_age > duration::zero()) {
            std::string h = "max-age=" + std::to_string(o.hsts_max_age.nanoseconds() / 1000000000);
            if (o.hsts_include_subdomains) {
                h += "; includeSubDomains";
            }
            if (o.hsts_preload) {
                h += "; preload";
            }
            _s->hsts = string(std::string_view(h));
        }
    }

    auto security_headers::_wrap(detail::Step next) const -> detail::Step {
        return [s = _s, next = std::move(next)](request& r, response_writer& w) -> optional<async::task<>> {
            auto& h = w.headers();
            for (auto& [name, value] : s->always) {
                h.set(name, value);
            }
            if (!s->hsts.empty() && detail::request_over_tls(*detail::RequestAccess::impl(r))) {
                h.set("Strict-Transport-Security", s->hsts);
            }
            return next(r, w);
        };
    }

    namespace detail {
        async::task<> run_signalled(Step next, request r, response_writer w, async::event done) {
            struct Signal {
                async::event e;
                ~Signal() {
                    async::detail::QuietWakes quiet;   // a destructor's wake (rule 5 of async; DESIGN 1130)
                    e.set();
                }
            } signal{done};
            if (auto t = next(r, w)) {
                co_await *t;
            }
        }

        async::task<> timeout_serve(tracked_ptr<TimeoutState> st, request r, response_writer w, Step next) {
            response_recorder rec;
            WriterAccess::impl(rec.writer())->request = RequestAccess::impl(r);   // its Accept and nonce for w.problem and w.html
            async::stop_source stop;
            async::stop_token outer = r.stop();
            r.set_stop(stop.token());
            async::event done;
            auto run = async::spawn(run_signalled(std::move(next), r, rec.writer(), done));
            bool late = false;
            bool gone = false;
            if (outer.stop_possible()) {
                co_await async::select(done.on_set([] {}), outer.on_stop([&gone] { gone = true; }),
                                       async::timeout(sgcl::clock::now() + st->limit, [&late] { late = true; }));
            } else {
                co_await async::select(done.on_set([] {}), async::timeout(sgcl::clock::now() + st->limit, [&late] { late = true; }));
            }
            if (late || gone) {
                stop.request_stop();
                if (late && !w.header_sent()) {
                    w.error(status::service_unavailable, st->message);
                }
                co_return;   // the handler goes on to its end by itself (a task dropped runs on)
            }
            co_await run;    // done: what it threw comes out here
            w.set_status(rec.status());
            http::headers fields = rec.headers();
            for (auto f : fields) {
                w.headers().erase(f.first);
            }
            for (auto f : fields) {
                w.headers().add(f.first, f.second);
            }
            w.write(rec.body());
            for (auto t : rec.trailers()) {
                w.trailers().add(t.first, t.second);
            }
        }
    }

    timeout::timeout(duration limit, const string& message)
    : _s(make_tracked<detail::TimeoutState>()) {
        _s->limit = limit;
        _s->message = message;
    }

    auto timeout::_wrap(detail::Step next) const -> detail::Step {
        return [s = _s, next = std::move(next)](request& r, response_writer& w) -> optional<async::task<>> {
            return detail::timeout_serve(s, r, w, next);
        };
    }

    namespace detail {
        optional<net::endpoint> forwarded_address(std::string_view v) noexcept {
            while (!v.empty() && (v.front() == ' ' || v.front() == '\t')) {
                v.remove_prefix(1);
            }
            while (!v.empty() && (v.back() == ' ' || v.back() == '\t')) {
                v.remove_suffix(1);
            }
            if (v.size() >= 2 && v.front() == '"' && v.back() == '"') {
                v = v.substr(1, v.size() - 2);
            }
            if (v.empty()) {
                return nullopt;
            }
            if (v.front() == '[') {
                if (auto e = net::endpoint::parse(string(v))) {
                    return *e;
                }
                if (v.back() == ']') {
                    if (auto a = net::ip_address::parse(string(v.substr(1, v.size() - 2)))) {
                        return net::endpoint(*a, 0);
                    }
                }
                return nullopt;
            }
            if (auto a = net::ip_address::parse(string(v))) {
                return net::endpoint(a->unmap(), 0);
            }
            if (auto e = net::endpoint::parse(string(v)); e && e->address().is_v4()) {
                return *e;
            }
            return nullopt;
        }

        vector<string> forwarded_for(const headers& h) {
            vector<string> out;
            for (auto& f : HeadersAccess::fields(h)) {
                if (!iequal(f.first.as_string_view(), "forwarded")) {
                    continue;
                }
                std::string_view v = f.second.as_string_view();
                size_t i = 0;
                while (i <= v.size()) {
                    // one pair: up to ; , or the end, a quoted-string's own ; and , kept
                    size_t j = i;
                    bool quoted = false;
                    while (j < v.size() && (quoted || (v[j] != ';' && v[j] != ','))) {
                        if (v[j] == '"' && (j == 0 || v[j - 1] != '\\')) {
                            quoted = !quoted;
                        }
                        ++j;
                    }
                    std::string_view pair = trim_ows(v.substr(i, j - i));
                    if (pair.size() > 4 && iequal(pair.substr(0, 4), "for=")) {
                        out.push_back(string(pair.substr(4)));
                    }
                    i = j + 1;
                }
            }
            return out;
        }

        vector<string> list_values(const headers& h, std::string_view name) {
            vector<string> out;
            for (auto& f : HeadersAccess::fields(h)) {
                if (!iequal(f.first.as_string_view(), name)) {
                    continue;
                }
                std::string_view v = f.second.as_string_view();
                size_t i = 0;
                while (i <= v.size()) {
                    size_t j = v.find(',', i);
                    if (j == std::string_view::npos) {
                        j = v.size();
                    }
                    std::string_view x = trim_ows(v.substr(i, j - i));
                    if (!x.empty()) {
                        out.push_back(string(x));
                    }
                    i = j + 1;
                }
            }
            return out;
        }

        optional<net::endpoint> real_client(const RealIpState& s, const RequestImpl& in) {
            if (!in.remote.is_valid() || !s.trusted.contains(in.remote.address())) {
                return nullopt;
            }
            // one field, the one the settings name: never another because
            // this one is missing, which the client would choose by sending
            // it (a proxy that appends to X-Forwarded-For passes a client's
            // own Forwarded through untouched)
            vector<string> chain;
            if (!s.header.empty()) {
                chain = list_values(in.fields, s.header.as_string_view());
            } else if (s.forwarded) {
                chain = forwarded_for(in.fields);
            } else if (s.x_forwarded_for) {
                chain = list_values(in.fields, "x-forwarded-for");
            }
            if (chain.empty()) {
                return nullopt;
            }
            optional<net::endpoint> last;
            for (size_t k = chain.size(); k-- > 0;) {
                auto e = forwarded_address(chain[k].as_string_view());
                if (!e) {
                    return last;   // "unknown" or a name: the trail ends at the last address known
                }
                last = *e;
                if (!s.trusted.contains(e->address())) {
                    return e;
                }
            }
            return last;
        }
    }

    real_ip::real_ip(const net::ip_set& trusted)
    : _s(make_tracked<detail::RealIpState>()) {
        _s->trusted = trusted;
    }

    real_ip::real_ip(const options& o)
    : _s(make_tracked<detail::RealIpState>()) {
        _s->trusted = o.trusted;
        _s->forwarded = o.forwarded;
        _s->x_forwarded_for = o.x_forwarded_for;
        _s->header = o.header;
    }

    auto real_ip::_wrap(detail::Step next) const -> detail::Step {
        return [s = _s, next = std::move(next)](request& r, response_writer& w) -> optional<async::task<>> {
            auto& in = *detail::RequestAccess::impl(r);
            if (auto e = detail::real_client(*s, in)) {
                in.remote = *e;
            }
            return next(r, w);
        };
    }
}
