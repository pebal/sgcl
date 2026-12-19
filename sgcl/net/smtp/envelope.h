//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/settings.h>
#include <sgcl/io/error.h>
#include <sgcl/net/dkim.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/mta_sts.h>
#include <sgcl/net/tls.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/tls_rpt/report.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>

#include <cstdint>

// What the client and the server of SMTP share: a reply, an envelope, what
// a send gives, the settings of a client
namespace sgcl::inline v1::net::smtp {
    // A reply of an SMTP server (RFC 5321 §4.2): the code, the enhanced
    // status code of RFC 3463 when the server gives one ("5.1.1"), and the
    // text of its lines (each without the code and the enhanced code),
    // joined by "\n". A reply of code 0 stands for none: a handler's or
    // a callback's "go on".
    struct reply {
        int code = 0;
        string enhanced;
        string text;

        // "550 5.1.1 No such user", lines after the first joined by "; "
        SGCL_API string to_string() const;

        bool positive() const noexcept {
            return code >= 200 && code < 400;
        }

        friend bool operator==(const reply&, const reply&) noexcept = default;
    };

    // The envelope of a message (RFC 5321 §2.3.1): the reverse path, the
    // recipients and the parameters of MAIL and RCPT. A client sends it
    // (from, to and the DSN fields of RFC 3461); a server fills all of it
    // for its handler, with what it learned of the session. One type on
    // both sides, so that what a server received a client can pass on.
    struct envelope {
        string from;              // MAIL FROM's address; "" for the null path <> (a bounce)
        vector<string> to;        // RCPT TO's addresses, in their order
        string ret;               // DSN: "FULL" or "HDRS"; "" for none
        string envid;             // DSN: the envelope's id; "" for none
        vector<string> notify;    // DSN: per recipient of to ("SUCCESS,FAILURE,DELAY", "NEVER"); one value for all of them
        vector<string> orcpt;     // DSN: per recipient of to, the original recipient ("rfc822;bob@example.org")
        // what a server fills
        uint64_t size = 0;        // MAIL's SIZE (RFC 1870); 0 when none was declared
        string body;              // MAIL's BODY: "7BIT", "8BITMIME", "BINARYMIME", or ""
        bool smtputf8 = false;    // MAIL's SMTPUTF8 (RFC 6531)
        endpoint client;          // the client's address
        string helo;              // the name of its EHLO or HELO
        bool tls = false;         // whether the session runs over TLS
        string user;              // the user AUTH authenticated; "" for none
    };

    // A recipient the server refused, with its reply
    struct rejection {
        string recipient;
        smtp::reply reply;
    };

    // What a message's sending gives: the server's reply to its end
    // ("250 2.0.0 Ok: queued as 4ZCq1x"), and the recipients it refused
    // while it took the others
    struct receipt {
        smtp::reply reply;
        vector<rejection> rejected;
    };

    // How a client talks to its server. The credentials come from here or
    // from the URL's user and password; XOAUTH2 takes oauth_token in place
    // of the password. TLS: smtps:// is TLS from the first byte (RFC 8314),
    // smtp:// upgrades by STARTTLS when the server offers it (RFC 3207),
    // and refuses to go on in clear text when require_tls is set; AUTH is
    // never sent in clear text unless allow_insecure_auth says so. With
    // dkim set, each message gets a DKIM-Signature of that signer before
    // DATA. deliver applies each domain's MTA-STS policy (RFC 8461) unless
    // mta_sts is false, the policies kept in mta_sts_cache (none: the
    // process's), and records every session with an exchanger into
    // tls_report when one is set (RFC 8460). The waits are those of RFC
    // 5321 §4.5.3.2 (5 minutes for the greeting, MAIL and RCPT, 2 for
    // DATA, 3 for each block of data, 10 for the end of it) unless timeout
    // gives one for all of them.
    struct options {
        string username;
        crypto::secret_text password;          // read for AUTH, zeroed by the session once AUTH is over (success or failure) and at quit()/close()
        crypto::secret_text oauth_token;       // XOAUTH2 (RFC 7628's bearer token), with username; the same
        string auth;                           // the mechanism to use ("SCRAM-SHA-256", "PLAIN", "LOGIN", "XOAUTH2"); empty: the best one offered (SCRAM-SHA-256, SCRAM-SHA-1, their -PLUS over TLS, PLAIN, LOGIN)
        string hostname;                       // the name EHLO gives; empty: this host's name, or its address as a literal
        tls::config tls;                       // the roots, the client certificate, the session cache; the server's name from the URL
        bool starttls = true;                  // upgrade a plain connection when the server offers STARTTLS
        bool require_tls = false;              // fail (smtp_tls_required) rather than go on in clear text
        bool allow_insecure_auth = false;      // AUTH over a connection without TLS
        duration connect_timeout = 30 * second;
        duration timeout = duration::zero();   // every wait for the server; zero: RFC 5321's own
        uint16_t port = 0;                     // deliver's port of the exchangers; zero: 25
        net::dns::options dns;                 // deliver's resolver of MX records
        optional<dkim::signer> dkim;           // every message signed with it before it is sent (RFC 6376)
        dkim::sign_options dkim_options;       // how
        bool mta_sts = true;                   // deliver: each domain's MTA-STS policy applied (enforce: a matching host over verified TLS, or none)
        optional<mta_sts::cache> mta_sts_cache;   // deliver: where the policies are kept; none: the process's
        optional<tls_rpt::recorder> tls_report;   // deliver: each exchanger session's TLS outcome recorded (TLS-RPT)
        async::stop_token stop;
        bool null_sender = false;              // a message with neither Sender nor From sent from the null path <> (a bounce, a DSN); false: refused
        // deliver: DANE for SMTP (RFC 7672): an exchanger whose TLSA records
        // DNSSEC secures (its MX secure too) gets STARTTLS required and its
        // chain checked against them (DANE-EE, DANE-TA), before MTA-STS; a
        // secure TLSA RRset of no usable record makes STARTTLS required,
        // unauthenticated. A domain without DNSSEC or without TLSA goes as
        // without DANE; a bogus MX or TLSA, or one the validator could not
        // check (its own DS/DNSKEY questions failed: indeterminate), defers
        // the delivery (a temporary failure), as Postfix's dane mode does
        bool dane = true;
    };

    // The reply an error carries, for an error of the codes that come from
    // a reply (smtp_reply, smtp_auth_failed); nullopt for any other error
    SGCL_API optional<reply> reply_of(const io::error& e) noexcept;
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::smtp::reply) == 24);
    static_assert(alignof(sgcl::net::smtp::reply) == 8);
    static_assert(sizeof(sgcl::net::smtp::envelope) == 176);
    static_assert(alignof(sgcl::net::smtp::envelope) == 8);
    static_assert(sizeof(sgcl::net::smtp::rejection) == 32);
    static_assert(alignof(sgcl::net::smtp::rejection) == 8);
    static_assert(sizeof(sgcl::net::smtp::receipt) == 48);
    static_assert(alignof(sgcl::net::smtp::receipt) == 8);
    static_assert(sizeof(sgcl::net::smtp::options) == 1024);
    static_assert(alignof(sgcl::net::smtp::options) == 8);
}
#endif
// ABI layout end
