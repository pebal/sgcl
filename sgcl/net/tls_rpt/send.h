//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/io/error.h>
#include <sgcl/net/smtp/envelope.h>
#include <sgcl/net/tls_rpt/report.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/http/client.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/string.h>

// A report sent where its domain asks (RFC 8460 §5): every rua of the
// domain's record, an https: one by a POST of the gzip, a mailto: one as
// mail signed with DKIM
namespace sgcl::inline v1::net::tls_rpt {
    // How a report is sent: the resolver of the record, the HTTP client of
    // the https: destinations (its TLS roots, proxy, timeouts), the SMTP
    // settings of the mailto: ones (delivered by MX as smtp::deliver
    // delivers; dkim must name the sender's signer, §5.3)
    struct send_options {
        net::dns::options dns;
        net::http::client http;
        smtp::options smtp;
    };

    namespace detail {
        SGCL_API async::task<expected<void, io::error>> rpt_send_one(report r, string from, string uri, send_options o);

        SGCL_API async::task<expected<void, io::error>> rpt_send(report r, string from, send_options o);
    }

    // The report to every destination of its domain's record
    // ("_smtp._tls.<domain>", the domain of its policies): a POST of
    // application/tlsrpt+gzip to an https: one, mail from `from` (a
    // multipart/report, report::to_email) to a mailto: one, delivered by
    // its MX and signed with o.smtp.dkim. Every destination is tried; the
    // error of the first that refused: what lookup gives for the record
    // (net::errc::no_data for none), EINVAL for a report of no single
    // domain or a mailto: without a DKIM signer, http_status for a status
    // other than 2xx (a redirect among them: none is followed), the refusal
    // of the mail (smtp_reply),
    // unsupported_scheme for a URI of another scheme. Options whose
    // smtp.dkim holds an empty signer: std::invalid_argument at the call
    // ("sgcl::net::tls_rpt::send: an empty dkim signer"), an async form's
    // before its task is made
    // `send(...)` on this thread, `co_await async_send(...)` in a task
    SGCL_API expected<void, io::error> send(const report& r, const string& from, const send_options& o = {});

    SGCL_API async::task<expected<void, io::error>> async_send(report r, string from, send_options o = {});
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::tls_rpt::send_options) == 1960);
    static_assert(alignof(sgcl::net::tls_rpt::send_options) == 8);
}
#endif
// ABI layout end
