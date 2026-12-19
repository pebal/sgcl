//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// live_reload.h: the watches, the event stream, the script put into pages
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/live_reload.h>
#include <sgcl/net/http/events.h>
#include <sgcl/core/detail/thread.h>   // dies_in_sweep
#include <sgcl/async/select.h>
#include <sgcl/async/timer.h>
#include <sgcl/async/watch.h>
#include <sgcl/io/watch.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/server.h>
#include <sgcl/net/http/status.h>
#include <src/io/watch_snapshot.h>   // io::detail::watch_unlisted, watch_note_wake
#include <src/net/http/live_reload_hooks.h>
#include <sgcl/slog/logger.h>
#include <src/net/http/detail/server_state.h>
#include <src/net/http/request_state.h>
#include <src/net/http/response_writer_state.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net::http {
    namespace detail {
        inline constexpr size_t LiveReloadPageMax = size_t(4) << 20;
        inline constexpr int LiveReloadStreamsMax = 64;

        // What changed last: the page (1) or only stylesheets (2)
        enum : int { ChangePage = 1, ChangeCss = 2 };

        struct LiveReloadState {
            ~LiveReloadState() {
                async::detail::QuietWakes quiet;   // a destructor's wake (rule 5 of async; DESIGN 1130)
                stop.request_stop();   // the watches end with the last copy of the middleware
            }

            string endpoint;
            duration coalesce;
            async::watch<int> changes{0};
            std::atomic<int> streams = 0;
            std::atomic<bool> warned = false;
            std::atomic<bool> closed = false;   // close(): the watches and the streams ended, the requests passed on
            async::stop_source stop;
        };

        // How long a change woken by a kqueue note alone (macOS, DESIGN
        // 1051) waits past its window for FSEvents' records, which name the
        // paths: the daemon on time delivers them `coalesce` after the
        // change (its latency, the same interval), so they decide the
        // change as before; one behind (seconds to minutes under load,
        // DESIGN 995) is waited for no longer than this, and the change is
        // the page's
        inline constexpr int64_t LiveReloadNoteWait = 1000;   // milliseconds

        constinit std::atomic<int64_t> live_reload_note_wait_ms{LiveReloadNoteWait};

        // A watch's events, the ones within `coalesce` of the first taken
        // together, sent as one change: a page's, or a stylesheet's when
        // every path was a .css file. A wake by a note alone
        // (io::detail::watch_note_wake: no path) decides nothing: with no
        // path by the window's end, the records are waited for up to
        // LiveReloadNoteWait more, then a window again from the first of
        // them; none by then is a page's change. Holds the cell of changes,
        // never the state: the state's end stops it
        async::task<> watch_changes(async::channel<io::watch_event> events, async::watch<int> changes, duration coalesce) {
            for (;;) {
                optional<io::watch_event> first = co_await events.receive();
                if (!first) {
                    co_return;
                }
                bool decided = false;   // a path came (or a loss): the change is told by them
                bool css_only = true;
                auto take = [&](const io::watch_event& e) {
                    if (io::detail::watch_note_wake(e)) {
                        return;
                    }
                    decided = true;
                    css_only = css_only && e.path.as_string_view().ends_with(".css");
                };
                take(*first);
                bool open = true;
                auto received = [&](optional<io::watch_event> e) {
                    if (!e) {
                        open = false;
                    } else {
                        take(*e);
                    }
                };
                // the window: what comes within `coalesce` of the first
                auto quiet = async::after(coalesce);
                for (bool more = true; more && open;) {
                    co_await async::select(events.on_receive(received), quiet.on_set([&] { more = false; }));
                }
                if (!decided && open) {
                    // the note alone so far: the daemon's records waited for
                    auto late = async::after(std::chrono::milliseconds(live_reload_note_wait_ms.load(std::memory_order_relaxed)));
                    for (bool more = true; more && open && !decided;) {
                        co_await async::select(events.on_receive(received), late.on_set([&] { more = false; }));
                    }
                    if (decided && open) {
                        // the rest of the daemon's batch, a window from its first
                        auto rest = async::after(coalesce);
                        for (bool more = true; more && open;) {
                            co_await async::select(events.on_receive(received), rest.on_set([&] { more = false; }));
                        }
                    }
                }
                changes.send(decided && css_only ? ChangeCss : ChangePage);
                if (!open) {
                    co_return;
                }
            }
        }

        // The script put into a page: the endpoint's events reload it, or
        // load its stylesheets again
        std::string reload_script(std::string_view endpoint, std::string_view nonce) {
            std::string s = "<script";
            if (!nonce.empty()) {
                s += " nonce=\"";
                s += nonce;
                s += '"';
            }
            s += ">(()=>{const e=new EventSource(\"";
            for (char c : endpoint) {
                // the program's path in a JS string: what could end it escaped
                if (c == '"' || c == '\\' || c == '<' || c == '\n' || c == '\r') {
                    static constexpr char hex[] = "0123456789abcdef";
                    s += "\\u00";
                    s += hex[(unsigned char)c >> 4];
                    s += hex[(unsigned char)c & 15];
                } else {
                    s += c;
                }
            }
            s += "\");e.addEventListener(\"reload\",()=>location.reload());"
                 "e.addEventListener(\"css\",()=>{for(const l of document.querySelectorAll('link[rel=\"stylesheet\"]')){"
                 "const u=new URL(l.href);u.searchParams.set(\"v\",Date.now());l.href=u.href}})})();</script>";
            return s;
        }

        // The index of the last "</body" in any case, npos for none
        size_t last_body_close(std::string_view page) noexcept {
            for (size_t at = page.size(); at > 0;) {
                at = page.rfind('<', at - 1);
                if (at == std::string_view::npos) {
                    break;
                }
                if (at + 6 <= page.size() && page[at + 1] == '/' && iequal(page.substr(at + 2, 4), "body") &&
                    (at + 6 == page.size() || page[at + 6] == '>' || page[at + 6] == ' ' || page[at + 6] == '\t' || page[at + 6] == '\n')) {
                    return at;
                }
            }
            return std::string_view::npos;
        }

        // The script put into a whole HTML response at its head
        void inject(WriterImpl& w, std::string_view endpoint) {
            if (!w.finishing || w.hijacked || w.head_request || WriterImpl::bodiless(w.status) || w.status == status::partial_content) {
                return;
            }
            const std::string_view type = HeadersAccess::find(w.fields, "content-type").value_or(std::string_view());
            if (!iequal(trim_ows(type.substr(0, type.find(';'))), "text/html") || HeadersAccess::count(w.fields, "content-encoding")) {
                return;
            }
            const uint64_t size = uint64_t(w.body.size()) + (w.has_file ? w.file_n : 0);
            if (size > LiveReloadPageMax) {
                return;
            }
            w.take_file();
            std::string page;
            w.body.copy_to(page);
            const std::string script = reload_script(endpoint, w.request ? w.request->nonce.as_string_view() : std::string_view());
            const size_t at = last_body_close(page);
            page.insert(at == std::string::npos ? page.size() : at, script);
            w.body.release();
            w.body.append(page);
            w.fields.erase("Content-Length");
            w.fields.erase("ETag");
        }

        async::task<> live_stream(tracked_ptr<LiveReloadState> s, request r, response_writer w) {
            struct Leave {
                LiveReloadState* s;
                ~Leave() {
                    if (!sgcl::detail::dies_in_sweep(s)) {   // the sweep of an abandoned frame: the state may die with it (DESIGN 675)
                        s->streams.fetch_sub(1, std::memory_order_relaxed);
                    }
                }
            } leave{s.get()};
            event_stream es(w);
            auto rx = s->changes.subscribe();
            rx.load();   // what changed before this stream: not its to send
            if (!co_await es.async_comment("live reload")) {
                co_return;
            }
            async::stop_token stop = r.stop();
            for (;;) {
                bool changed = false;
                bool stopped = false;
                co_await async::select(rx.on_changed([&](bool c) { changed = c; }), async::after(std::chrono::seconds(15)).on_set([] {}),
                                       stop.on_stop([&] { stopped = true; }));
                if (stopped || rx.closed()) {
                    co_return;
                }
                if (!changed) {
                    if (!co_await es.async_comment("")) {   // the browser gone: the write fails
                        co_return;
                    }
                    continue;
                }
                event e;
                e.type = *rx.load() == ChangeCss ? string("css") : string("reload");
                e.data = string("1");
                if (!co_await es.async_send(e)) {
                    co_return;
                }
            }
        }
    }

    live_reload::live_reload(const live_reload_options& o)
    : _s(make_tracked<detail::LiveReloadState>()) {
        _s->endpoint = o.endpoint;
        _s->coalesce = o.coalesce;
        // A start that fails (async::go's throw: the workers' start refused,
        // for any directory) ends at that throw what the earlier ones
        // started, as close() does: their watches' stop requested (their
        // tasks, started and the holders of their sources, end at their
        // next run) and the changes closed; never left to the state's
        // collection (RULES 3.13; DESIGN 1070 F6)
        try {
            for (auto& dir : o.watch) {
                // without the watch's listing: any event, an overflow too, is a reload
                auto events = io::detail::watch_unlisted(dir, io::watch_options{.recursive = true, .coalesce = o.coalesce}, _s->stop.token());
                if (!events) {
                    continue;   // a directory not there (yet): left out
                }
                async::go(detail::watch_changes(*events, _s->changes, o.coalesce));
            }
        } catch (...) {
            _s->closed.store(true, std::memory_order_release);
            try {
                _s->stop.request_stop();   // recorded; a wake that cannot start the workers waits for their next start
            } catch (...) {
            }
            try {
                _s->changes.close();
            } catch (...) {
            }
            throw;
        }
    }

    uint64_t live_reload::changes() const noexcept {
        return _s->changes.version();
    }

    void live_reload::close() const {
        if (_s->closed.exchange(true)) {
            return;
        }
        // Both ends whatever the first throws (a wake that cannot start the
        // workers: the stop and the close are recorded before their wakes,
        // and a woken task runs at the workers' next start), the first
        // error rethrown once both are done (DESIGN 1082 D)
        std::exception_ptr first;
        try {
            _s->stop.request_stop();   // the watches' tasks end, their descriptors given back (RULES 3.13)
        } catch (...) {
            first = std::current_exception();
        }
        try {
            _s->changes.close();       // the open event streams end
        } catch (...) {
            if (!first) {
                first = std::current_exception();
            }
        }
        if (first) {
            std::rethrow_exception(first);
        }
    }

    auto live_reload::_wrap(detail::Step next) const -> detail::Step {
        return [s = _s, next = std::move(next)](request& r, response_writer& w) -> optional<async::task<>> {
            if (s->closed.load(std::memory_order_acquire)) [[unlikely]] {
                return next(r, w);
            }
            auto& req = *detail::RequestAccess::impl(r);
            if (!s->warned.load(std::memory_order_relaxed) && req.conn) {
                const auto local = req.conn.local_endpoint();
                if (!local.address().is_loopback() && !s->warned.exchange(true)) {
                    slog::warn("http::live_reload serves a request over an address that is not the loopback's: a development tool",
                               "address", local.to_string());
                }
            }
            if (req.method.as_string_view() == "GET" && req.url_of() && req.url_of()->path() == s->endpoint) {
                if (s->streams.fetch_add(1, std::memory_order_relaxed) >= detail::LiveReloadStreamsMax) {
                    s->streams.fetch_sub(1, std::memory_order_relaxed);
                    w.error(status::service_unavailable);
                    return nullopt;
                }
                return detail::live_stream(s, r, w);
            }
            detail::add_before_head(*detail::WriterAccess::impl(w), [s](detail::WriterImpl& x) {
                detail::inject(x, s->endpoint.as_string_view());
            });
            return next(r, w);
        };
    }
}
