//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/grpc/server.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/grpc/detail/frame.h>
#include <sgcl/net/grpc/error.h>
#include <sgcl/net/grpc/health.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/server.h>
#include <src/net/grpc/detail/reflection.h>

#include <sgcl/net/grpc/server.h>
#include <mutex>

#include <chrono>
#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::net::grpc {
    namespace detail {

        // A method of the server: the run of its call, the handler's kind
        // and types inside
        struct ServerMethod {
            function<async::task<>(tracked_ptr<ServerCall>)> run;
        };

        SGCL_INLINE_HOT const char* content_type_of(Mode m) noexcept {
            switch (m) {
                case Mode::native: return "application/grpc";
                case Mode::web: return "application/grpc-web+proto";
                case Mode::web_text: return "application/grpc-web-text+proto";
            }
            return "application/grpc";
        }

        // The head, once: 200, the content type, the codings, the handler's metadata
        SGCL_API void head(ServerCall& c);

        // Bytes of the body as the mode writes them (-text: base64)
        SGCL_INLINE_HOT void put(ServerCall& c, const vector<byte>& bytes) {
            if (c.mode == Mode::web_text) {
                c.w.write(web_text(bytes));
            } else {
                c.w.write(bytes);
            }
        }

        // The error of a read of the request's body that failed: the stop's
        // (the deadline, the client's reset), else the stream's
        SGCL_API error read_error(const ServerCall& c, const io::error& e);

        // A message of the request begun and its next bytes not coming: past
        // message_idle_timeout the HTTP/2 stream is reset, which ends the read
        // that waits for them (HTTP/1.1's body has the server's
        // body_idle_timeout). A prefix and nothing after it would otherwise
        // hold the call, its buffer and a stream of the connection for as
        // long as the client likes. One watcher a call, started at its first
        // read inside a message, looking every half of the timeout; it ends
        // with the body (body_done) or the call's stop. Between messages
        // nothing is timed: a stream may be quiet (a bidi call's client)
        // The clock's time in nanoseconds, as read_since keeps it
        SGCL_INLINE_HOT int64_t stall_clock() noexcept {
            return std::chrono::duration_cast<std::chrono::nanoseconds>(sgcl::clock::now().time_since_epoch()).count();
        }

        SGCL_API async::task<> watch_stall(tracked_ptr<ServerCall> c, duration idle) noexcept;

        // Before a read of the body: whether it waits inside a message, the
        // watcher started at the first that does, over HTTP/2 (HTTP/1.1's
        // body has the server's body_idle_timeout; a stream is what is reset)
        SGCL_API void before_read(const tracked_ptr<ServerCall>& c);

        // After a read of the body: no read waits now (a message finished
        // by it, then a handler slow to take it, is no stall)
        SGCL_INLINE_HOT void after_read(ServerCall& c) noexcept {
            c.partial.store(false);
        }

        // The one request of a call whose client does not stream
        SGCL_API async::task<expected<vector<byte>, error>> read_only_request(tracked_ptr<ServerCall> c) noexcept;

        // A call taken from its HTTP request: the mode by the content type,
        // the method found, the deadline and the codings read, the checks
        // run, the handler started; the http handler stays until the
        // status is written, or until the stop (the deadline: its status
        // written for the handler; the client gone: nothing to write)
        SGCL_API async::task<> serve_call(tracked_ptr<ServerState> s, http::request req, http::response_writer w) noexcept;

        // A service's health on the server (Check, Watch)
        SGCL_API async::task<expected<HealthCheckResponse, error>> health_check(tracked_ptr<ServerState> s, HealthCheckRequest r);

        SGCL_API async::task<expected<void, error>> health_watch(tracked_ptr<ServerState> s, context ctx, HealthCheckRequest r, async::channel<HealthCheckResponse> out);

        // Server reflection: one answer per request of the stream
        SGCL_API ReflectionResponse reflect(ServerState& s, const ReflectionRequest& q);
    }
}

namespace sgcl::inline v1::net::grpc {
    namespace detail {
        struct ServerState {
            std::mutex m;
            size_t max_receive = 4 * 1024 * 1024;
            size_t max_send = 0;
            duration message_idle_timeout = std::chrono::seconds(60);
            bool web = true;
            uint32_t max_concurrent_streams = 0;
            function<void(const string&)> on_error;   // a handler's or a check's exception told (DESIGN 1244)
            map<string, tracked_ptr<ServerMethod>> methods;
            using Checks = vector<function<async::task<expected<void, error>>(context)>>;
            tracked_ptr<Checks> checks;                  // replaced whole by use(): a call takes the word, not a copy
            vector<pair<string, vector<byte>>> files;   // the descriptors added, for reflection
            map<string, health_status> health;
            tracked_ptr<async::detail::ChannelState<void>> health_changed = make_tracked<async::detail::ChannelState<void>>();
            http::server http;                          // the server of serve()

            tracked_ptr<ServerMethod> find(const string& path) {
                std::lock_guard lock(m);
                auto it = methods.find(path);
                if (it == methods.end()) {
                    return tracked_ptr<ServerMethod>();
                }
                return it->second;
            }
        };
    }
}
