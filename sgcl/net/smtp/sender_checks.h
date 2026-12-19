//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/settings.h>
#include <sgcl/net/smtp/authentication_results.h>
#include <sgcl/net/smtp/envelope.h>
#include <sgcl/net/arc.h>
#include <sgcl/net/dkim.h>
#include <sgcl/net/dmarc.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/spf.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>

// What a receiver of mail checks of a message's origin — SPF of its
// envelope, DKIM of its signatures, DMARC of its From, ARC of the hops
// that forwarded it — and how it tells
// the readers downstream: the Authentication-Results field (RFC 8601)
namespace sgcl::inline v1::net::smtp {
    // What the checks of one message found: SPF of its envelope, DKIM of
    // each signature, DMARC of its From, ARC of its chain; nullopt for a
    // check not made
    struct sender_verdict {
        optional<spf::result> spf;
        optional<vector<dkim::result>> dkim;
        optional<dmarc::result> dmarc;
        optional<arc::result> arc;

        // The results as an Authentication-Results field of the receiver
        // authserv_id: spf with smtp.mailfrom, dkim with header.d, header.i,
        // header.s, header.a and header.b (b='s first eight characters),
        // dmarc with header.from, arc (for a message with a chain) with
        // header.oldest-pass when an older hop's signature no longer
        // verifies; a reason for each result that is not pass
        SGCL_API authentication_results results(const string& authserv_id) const;
    };

    // Which checks a receiver makes, how it asks DNS, and what it does
    // with what they find: the A-R field added (fields of the same
    // authserv-id that came with the message taken out, RFC 8601 §5), a
    // message whose DMARC fails under p=reject refused (550 5.7.1)
    struct sender_checks {
        bool spf = true;
        bool dkim = true;
        bool dmarc = true;
        bool arc = true;            // the ARC chain (RFC 8617), when the message has one
        net::dns::options dns;
        string authserv_id;         // the receiver's name in the field; empty: the server's hostname
        bool add_header = true;
        bool reject = false;
    };

    namespace detail {

        SGCL_API async::task<smtp::sender_verdict> check_sender(string message, smtp::envelope e, smtp::sender_checks o);
    }

    // The checks of a message as a receiver makes them, on the envelope
    // its server got (the client's address, MAIL FROM, HELO) and the
    // message's bytes: SPF, DKIM, DMARC as the options say; nullopt for a
    // check not made. A check never fails: what went wrong is its status
    // `check_sender(...)` on this thread, `co_await async_check_sender(...)` in a task
    inline sender_verdict check_sender(const string& message, const envelope& e, const sender_checks& o = {}) {
        return detail::check_sender(message, e, o).wait();
    }

    SGCL_API async::task<sender_verdict> async_check_sender(string message, envelope e, sender_checks o = {}) noexcept;
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::smtp::sender_verdict) == 288);
    static_assert(alignof(sgcl::net::smtp::sender_verdict) == 8);
    static_assert(sizeof(sgcl::net::smtp::sender_checks) == 96);
    static_assert(alignof(sgcl::net::smtp::sender_checks) == 8);
}
#endif
// ABI layout end
