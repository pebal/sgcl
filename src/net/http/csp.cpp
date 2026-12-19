//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// csp.h, request::csp_nonce and response_writer::html
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/io/file.h>
#include <sgcl/net/http/csp.h>
#include <sgcl/net/error.h>
#include <sgcl/crypto/random.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/server.h>
#include <sgcl/net/http/status.h>
#include <sgcl/slog/logger.h>
#include <sgcl/txt/html_stencil.h>
#include <sgcl/txt/stencil.h>
#include <sgcl/txt/stencil_set.h>
#include <src/net/http/request_state.h>
#include <src/net/http/response_writer_state.h>
#include <src/net/detail/secret_base64.h>
#include <sgcl/crypto/secure_zero.h>

#include <atomic>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net::http {
    namespace detail {
        struct CspState {
            vector<string> pieces;     // the policy split at each {nonce}: the nonce goes between two pieces
            string header;             // Content-Security-Policy or its Report-Only
            std::atomic<bool> warned = false;   // a CSP already on a response reported once
        };

        // 16 random bytes as base64: 24 characters, two of them '='; a
        // response's nonce is known to its page alone, so its bytes index no
        // table (the constant-time coder, DESIGN 1582) and the frame's copies
        // are zeroed
        string make_nonce() {
            byte raw[16];
            crypto::random::fill(span<byte>(raw, 16));
            char text[net::detail::base64_secret_size(16)];
            (void)net::detail::encode_base64_secret(text, span<const byte>(raw, 16));
            string out(std::string_view(text, sizeof text));
            crypto::detail::secure_zero(raw, sizeof raw);
            crypto::detail::secure_zero(text, sizeof text);
            return out;
        }
    }

    csp::csp(const csp_options& o)
    : _s(make_tracked<detail::CspState>()) {
        std::string policy(o.policy.as_string_view());
        if (!o.report_to.empty()) {
            policy += "; report-to ";
            policy += o.report_to.as_string_view();
        }
        std::string_view rest = policy;
        for (;;) {
            const size_t at = rest.find("{nonce}");
            _s->pieces.push_back(string(rest.substr(0, at)));
            if (at == std::string_view::npos) {
                break;
            }
            rest.remove_prefix(at + 7);
        }
        _s->header = o.report_only ? string("Content-Security-Policy-Report-Only") : string("Content-Security-Policy");
    }

    auto csp::_wrap(detail::Step next) const -> detail::Step {
        return [s = _s, next = std::move(next)](request& r, response_writer& w) -> optional<async::task<>> {
            auto& req = detail::RequestAccess::impl(r);
            auto& wi = *detail::WriterAccess::impl(w);
            if (!wi.request) {
                wi.request = req;   // a recorder's writer (timeout's, a test's): w.html finds the nonce through it
            }
            req->nonce = detail::make_nonce();
            if (detail::HeadersAccess::count(wi.fields, s->header.as_string_view()) && !s->warned.exchange(true, std::memory_order_relaxed)) {
                slog::warn("http::csp: a Content-Security-Policy was set before this middleware (security_headers?); a browser enforces both");
            }
            std::string value;
            const auto& pieces = s->pieces;
            value.reserve(pieces.size() * 24 + 128);
            for (size_t i = 0; i < pieces.size(); ++i) {
                if (i) {
                    value += req->nonce.as_string_view();
                }
                value += pieces[i].as_string_view();
            }
            wi.fields.set(s->header, string(std::string_view(value)));
            return next(r, w);
        };
    }

    string request::csp_nonce() const noexcept {
        return _impl->nonce;
    }

    namespace detail {
        // The render's options: the request's nonce, html_render_options'
        // limits
        static txt::html_render_options render_options(const WriterImpl& w) {
            txt::html_render_options o;
            if (w.request) {
                o.nonce = w.request->nonce;
            }
            return o;
        }

        // A render that failed as the module's error: the stencil's reason,
        // and its place when it has one (a file of a set, or a byte past the
        // first; a limit of the render has none). Made on the failure path
        // only
        static io::error render_error(const txt::stencil_error& e) {
            std::string why(e.message().as_string_view());
            if (!e.file().empty() || e.offset() != 0) {
                why += " (";
                if (!e.file().empty()) {
                    why.append(e.file().as_string_view());
                    why += ':';
                }
                why += std::to_string(e.line()) + ':' + std::to_string(e.column()) + ')';
            }
            return net::detail::net_error(net::errc::render_failed, "render html", string(why));
        }

        // The page as the response, on a writer that takes writes (html asked
        // held_error first): the render's error, or what the write returned
        static expected<void, io::error> answer_page(response_writer& w, WriterImpl& wi, expected<string, txt::stencil_error> page, int code) {
            if (!page) {
                w.error(status::internal_server_error);
                return unexpected(render_error(page.error()));
            }
            w.set_status(code);
            if (!wi.ended && !wi.head_sent) {
                wi.file = io::file();
                wi.has_file = false;
                wi.body.release();
                wi.fields.erase("Content-Length");
                wi.fields.set("Content-Type", "text/html; charset=utf-8");
            }
            if (auto n = w.write(*page); !n) {
                return unexpected(n.error());
            }
            return {};
        }
    }

    auto response_writer::html(const txt::html_stencil& t, const txt::value& data, int code) -> expected<void, io::error> {
        _check_status(code);   // a mistake of the program throws whatever the writer's state
        if (auto held = detail::WriterAccess::held_error(*this); !held) {
            return held;   // a writer that takes no more writes: what write would refuse with, nothing rendered
        }
        return detail::answer_page(*this, *_impl, t.render(data, detail::render_options(*_impl)), code);
    }

    auto response_writer::html(const txt::html_stencil_set& s, string_view name, const txt::value& data, int code) -> expected<void, io::error> {
        _check_status(code);   // a mistake of the program throws whatever the writer's state
        if (auto held = detail::WriterAccess::held_error(*this); !held) {
            return held;   // a writer that takes no more writes: what write would refuse with, nothing rendered
        }
        return detail::answer_page(*this, *_impl, s.render(name, data, detail::render_options(*_impl)), code);
    }
}
