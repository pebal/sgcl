//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/tls_rpt/send.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/encoding/email.h>
#include <sgcl/io/error.h>
#include <sgcl/net/error.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/smtp/client.h>
#include <sgcl/net/tls_rpt/report.h>
#include <sgcl/net/url.h>

#include <sgcl/net/tls_rpt/send.h>
#include <src/net/detail/mail_auth.h>
#include <sgcl/io/detail/bind.h>
#include <cerrno>
#include <string>
#include <string_view>

#include <system_error>
#include <utility>

namespace sgcl::inline v1::net::tls_rpt {
    namespace detail {
        async::task<expected<void, io::error>> rpt_send_one(report r, string from, string uri, send_options o) {
            std::string_view u = uri.as_string_view();
            if (u.size() > 7 && net::detail::mail_iequal(u.substr(0, 7), "mailto:")) {
                if (!o.smtp.dkim) {
                    co_return unexpected(io::error(error_code(EINVAL, std::system_category()), "tls-rpt send", string("a report by mail must be DKIM-signed: smtp.dkim is not set")));
                }
                // the address up to a "?" of the URI's header fields, percent-decoded
                std::string_view to = u.substr(7);
                to = to.substr(0, to.find('?'));
                string address = string(net::detail::url_unescape(to));
                encoding::email m = r.to_email(from, address);
                auto got = co_await smtp::async_deliver(m, o.smtp);
                if (!got) {
                    co_return unexpected(got.error());
                }
                if (!got->rejected.empty()) {
                    co_return unexpected(net::detail::net_error(net::errc::smtp_reply, "tls-rpt send", got->rejected[0].reply.to_string()));
                }
                co_return expected<void, io::error>();
            }
            if (u.size() > 8 && net::detail::mail_iequal(u.substr(0, 8), "https://")) {
                // no redirect followed: the URI is the record's, chosen by the
                // domain reported on, and a 3xx to an address inside this
                // network must not turn the report into a request there (as
                // mta_sts fetches its policy)
                o.http.follow_redirects = false;
                net::http::request req("POST", uri);
                req.set_header("Content-Type", "application/tlsrpt+gzip");
                auto gz = r.to_gzip();
                req.set_body(string(std::string_view(reinterpret_cast<const char*>(gz.data()), gz.size())));
                auto res = co_await o.http.async_send(req);
                if (!res) {
                    co_return unexpected(res.error());
                }
                res->close();
                if (!res->ok()) {
                    co_return unexpected(net::detail::net_error(net::errc::http_status, "tls-rpt send", string::concat(uri, " ", string(std::string_view(std::to_string(res->status()))))));
                }
                co_return expected<void, io::error>();
            }
            co_return unexpected(net::detail::net_error(net::errc::unsupported_scheme, "tls-rpt send", uri));
        }

        async::task<expected<void, io::error>> rpt_send(report r, string from, send_options o) {
            string domain = r.domain();
            if (domain.empty()) {
                co_return unexpected(io::error(error_code(EINVAL, std::system_category()), "tls-rpt send", string("a report of no domain, or of more than one")));
            }
            auto rec = co_await async_lookup(domain, o.dns);
            if (!rec) {
                co_return unexpected(rec.error());
            }
            optional<io::error> first;
            for (auto& uri : rec->rua) {
                auto sent = co_await rpt_send_one(r, from, uri, o);
                if (!sent && !first) {
                    first = sent.error();
                }
            }
            if (first) {
                co_return unexpected(*first);
            }
            co_return expected<void, io::error>();
        }
    }
}

namespace sgcl::inline v1::net::tls_rpt {
    namespace {
        // Options whose smtp.dkim holds an empty signer: std::invalid_argument
        // at the call, before anything is asked (RULES 4 "Errors", DESIGN 782),
        // as smtp's own entries refuse it
        void dkim_signer_checked(const send_options& o) {
            if (o.smtp.dkim && !*o.smtp.dkim) [[unlikely]] {
                io::detail::refused_empty("net::tls_rpt::send", "dkim signer");
            }
        }
    }

    expected<void, io::error> send(const report& r, const string& from, const send_options& o) {
        dkim_signer_checked(o);
        return detail::rpt_send(r, from, o).wait();
    }

    async::task<expected<void, io::error>> async_send(report r, string from, send_options o) {
        dkim_signer_checked(o);
        return detail::rpt_send(std::move(r), std::move(from), std::move(o));
    }
}
