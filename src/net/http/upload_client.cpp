//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// uploads.h: the client of resumable uploads (tus 1.0; the IETF draft-14 at
// interop version 10, and 6 for a server of an older draft, tusd)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/retry.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response.h>
#include <sgcl/net/http/status.h>
#include <sgcl/net/http/uploads.h>
#include <sgcl/async/timer.h>
#include <sgcl/net/url.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::net::http {
    namespace detail {
        io::error upload_error(const char* what, const string& detail = string()) {
            return io::error(std::make_error_code(std::errc::protocol_error), string(what), detail);
        }

        optional<uint64_t> upload_offset_of(const response& res) {
            const string v = res.header("Upload-Offset");
            if (v.empty() || v.size() > 19) {
                return nullopt;
            }
            uint64_t n = 0;
            for (char c : v.as_string_view()) {
                if (c < '0' || c > '9') {
                    return nullopt;
                }
                n = n * 10 + uint64_t(c - '0');
            }
            return n;
        }

        // The body of a response read and dropped, so the connection goes back
        async::task<> drain(response res) {
            (void)co_await res.async_text();
        }

        string absolute(const string& base, const string& location) {
            auto b = net::url::parse(base);
            if (!b) {
                return location;
            }
            auto r = b->resolve(location);
            return r ? r->to_string() : location;
        }

        async::task<expected<string, io::error>> run_upload(client c, string url, io::reader body, uint64_t size, upload_client_options o) {
            bool tus = o.prefer_tus;
            string location;
            string version("10");
            // the IETF draft: interop version 10 (draft-14), then 6 (tusd
            // speaks 3 to 6 and answers 10 as tus); a server of tus alone
            // answers both with its Tus-Version
            for (const char* v : {"10", "6"}) {
                if (tus) {
                    break;
                }
                request q(string("POST"), url);
                q.set_header(string("Upload-Draft-Interop-Version"), string(v));
                q.set_header(string("Upload-Complete"), string("?0"));
                q.set_header(string("Upload-Length"), string(std::to_string(size)));
                q.set_body(string());
                auto res = co_await c.async_send(q);
                if (!res) {
                    co_return unexpected(res.error());
                }
                co_await drain(*res);
                if (res->status() == status::created && !res->header("Location").empty()) {
                    location = absolute(url, res->header("Location"));
                    version = string(v);
                    break;
                }
                const bool tus_answer = !res->header("Tus-Version").empty() || !res->header("Tus-Resumable").empty();
                if (!tus_answer) {
                    co_return unexpected(upload_error("upload create", string(std::to_string(res->status()))));
                }
                if (std::string_view(v) == "6") {
                    tus = true;   // a server of tus alone
                }
            }
            if (tus) {
                request q(string("POST"), url);
                q.set_header(string("Tus-Resumable"), string("1.0.0"));
                q.set_header(string("Upload-Length"), string(std::to_string(size)));
                q.set_body(string());
                auto res = co_await c.async_send(q);
                if (!res) {
                    co_return unexpected(res.error());
                }
                co_await drain(*res);
                if (res->status() != status::created || res->header("Location").empty()) {
                    co_return unexpected(upload_error("upload create", string(std::to_string(res->status()))));
                }
                location = absolute(url, res->header("Location"));
            }
            // the appends: a chunk read and kept until the server has it
            vector<byte> chunk;
            uint64_t chunk_at = 0;        // the chunk's first byte's offset
            uint64_t offset = 0;          // the server's
            uint64_t acked = 0;           // the most the server acknowledged: an offset it gives after never behind it
            bool sent_last = size == 0 && tus;   // tus: an empty upload is whole at its creation
            async::detail::RetryState retries(o.retry);
            const size_t step = o.chunk ? o.chunk : 1;
            while (!sent_last) {
                if (offset >= chunk_at + chunk.size() && offset < size) {
                    chunk_at = offset;
                    const size_t want = size_t(std::min<uint64_t>(step, size - offset));
                    chunk.resize(want);
                    size_t got = 0;
                    while (got < want) {
                        auto n = co_await body.async_read(chunk.as_slice(got, want - got));
                        if (!n) {
                            co_return unexpected(n.error());
                        }
                        if (*n == 0) {
                            co_return unexpected(upload_error("upload read", string("the reader ended before its size")));
                        }
                        got += *n;
                    }
                }
                const size_t from = size_t(offset - chunk_at);
                const size_t n = chunk.size() - from;
                const bool last = offset + n == size;
                request q(string("PATCH"), location);
                q.set_header(string("Upload-Offset"), string(std::to_string(offset)));
                if (tus) {
                    q.set_header(string("Tus-Resumable"), string("1.0.0"));
                    q.set_header(string("Content-Type"), string("application/offset+octet-stream"));
                } else {
                    q.set_header(string("Upload-Draft-Interop-Version"), version);
                    q.set_header(string("Upload-Complete"), string(last ? "?1" : "?0"));
                    q.set_header(string("Content-Type"), string("application/partial-upload"));
                }
                q.set_body(vector<byte>(chunk.begin() + from, chunk.end()));
                auto res = co_await c.async_send(q);
                bool ok = false;
                if (res) {
                    co_await drain(*res);
                    if (res->status() == status::no_content || res->status() == status::ok) {
                        // the server's offset within what was sent (tus
                        // 1.0, PATCH: the offset and the bytes received and
                        // stored; the IETF's the same): behind the offset
                        // it gave before or past the bytes sent is the
                        // error, at once; unmoved (nothing stored) is
                        // tried again within the retry policy, never in a
                        // loop of its own
                        const uint64_t sent = offset + n;
                        const uint64_t now = upload_offset_of(*res).value_or(sent);
                        if (now < offset || now > sent) {
                            co_return unexpected(upload_error("upload append", string("the server's offset is outside the bytes sent")));
                        }
                        ok = now > offset || n == 0;
                        offset = now;
                        acked = now;
                        if (last && offset == size) {
                            sent_last = true;
                        }
                    } else if (res->status() < 500 && res->status() != status::conflict && !(!tus && res->header("Upload-Complete") == "?0" && upload_offset_of(*res))) {
                        // a 4xx of the protocol with the server's offset
                        // (§11: Upload-Complete: ?0) resumes; any other ends
                        co_return unexpected(upload_error("upload append", string(std::to_string(res->status()))));
                    }
                }
                if (ok) {
                    retries = async::detail::RetryState(o.retry);
                    continue;
                }
                // a broken connection, a 5xx, a 409 or a 2xx that stored
                // nothing: the server's offset asked again after the
                // policy's wait; its attempts counted here (the state counts
                // none of its own: before FIX 2 a server answering 503 for
                // ever had the client ask for ever)
                optional<duration> wait = retries.next(o.retry);
                ++retries.n;
                if (!wait) {
                    co_return res ? unexpected(upload_error("upload append", string(std::to_string(res->status())))) : unexpected(res.error());
                }
                co_await async::sleep(*wait);
                request h(string("HEAD"), location);
                if (tus) {
                    h.set_header(string("Tus-Resumable"), string("1.0.0"));
                } else {
                    h.set_header(string("Upload-Draft-Interop-Version"), version);
                }
                auto head = co_await c.async_send(h);
                if (!head) {
                    continue;   // tried again after the next wait
                }
                co_await drain(*head);
                auto now = upload_offset_of(*head);
                if (!now) {
                    co_return unexpected(upload_error("upload offset", string(std::to_string(head->status()))));
                }
                if (*now < acked || *now < chunk_at || *now > chunk_at + chunk.size()) {
                    co_return unexpected(upload_error("upload offset", string("the server's offset is outside the bytes kept")));
                }
                offset = *now;
                if (offset == size && (tus || head->header("Upload-Complete") == "?1")) {
                    sent_last = true;
                }
            }
            co_return location;
        }
    }

    expected<string, io::error> upload(const client& c, const string& url, const io::reader& body, uint64_t size, const upload_client_options& o) {
        return detail::run_upload(c, url, body, size, o).wait();
    }

    async::task<expected<string, io::error>> async_upload(client c, string url, io::reader body, uint64_t size, upload_client_options o) noexcept {
        return detail::run_upload(std::move(c), std::move(url), std::move(body), size, std::move(o));
    }
}
