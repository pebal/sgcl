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
#include <sgcl/net/dkim.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/smtp/authentication_results.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/time/datetime.h>

#include <cstddef>
#include <cstdint>
#include <string_view>

// Authenticated Received Chain (RFC 8617): what each intermediary that
// forwards a message — a mailing list, a forwarder, a gateway — found of
// its authentication, sealed so that the next receiver can trust it
// though the forwarding broke SPF and DKIM. A set per hop: the
// ARC-Authentication-Results of that hop, an ARC-Message-Signature over
// the message as it left (DKIM's signature with an instance in place of
// the identity), and an ARC-Seal over the sets so far; made with a DKIM
// signer's key, verified against the keys DKIM publishes
namespace sgcl::inline v1::net::arc {
    // A chain's validation status (cv=, RFC 8617 §4.4) and
    // Authentication-Results' arc=
    enum class status : uint8_t {
        none,   // no chain: the message has no ARC set
        pass,   // every seal and the newest message signature verified
        fail    // a set is missing, malformed or does not verify, or a sealer said fail
    };

    // "none", "pass", "fail"
    SGCL_API string to_string(status s) noexcept;

    // One ARC set of a chain, as a verification read it
    struct hop {
        size_t instance = 0;                                  // i=, 1 for the first forwarder
        string domain;                                        // the seal's d=
        string selector;                                      // the seal's s=
        string algorithm;                                     // the seal's a=
        arc::status seal = arc::status::none;                 // the cv= the sealer wrote
        bool signature_valid = false;                         // its ARC-Message-Signature verified
        optional<smtp::authentication_results> results;       // its ARC-Authentication-Results; none when they do not parse
    };

    // A chain's verdict (§5.2): its status, the oldest hop whose message
    // signature still verifies (0 when every one does), why it did not
    // pass, and its hops, the oldest first
    struct result {
        arc::status status = arc::status::none;
        size_t oldest_pass = 0;
        string reason;
        vector<hop> chain;
    };

    // How a chain is verified: the resolver of the keys (the module's
    // own; servers empty: /etc/resolv.conf's), the time x= of a message
    // signature is compared against (none: now), and the time the whole
    // verification may take, its key lookups together (zero: no limit). A
    // chain is up to 50 sets, each naming the keys of its seal and its
    // message signature: a name server that never answers would otherwise
    // hold one verification for the resolver's timeout a hundred times
    struct verify_options {
        net::dns::options dns;
        optional<time::datetime> at;
        duration timeout = 20 * second;
    };

    // How a set is made: the canonicalizations of the message signature
    // (the seal is always relaxed), the fields it signs (empty: DKIM's
    // default list and DKIM-Signature; From always; the ARC fields never:
    // a later hop's would change what an older signature selects), each signed once
    // more than the message has it (oversign), t= (none: now)
    struct seal_options {
        dkim::canonicalization header = dkim::canonicalization::relaxed;
        dkim::canonicalization body = dkim::canonicalization::relaxed;
        vector<string> headers;
        bool oversign = true;
        optional<time::datetime> time;
    };

    namespace detail {
        using namespace sgcl::net::detail;

        SGCL_API async::task<arc::result> arc_verify(string message, verify_options o);

        SGCL_API expected<string, io::error> arc_seal(std::string_view message, const dkim::signer& sg, const smtp::authentication_results& results, arc::status chain, const seal_options& o);
    }

    // The ARC chain of a message verified (RFC 8617 §5.2): its sets
    // gathered (exactly one ARC-Authentication-Results, -Message-Signature
    // and -Seal for each instance 1..N, N at most 50); the newest seal's
    // cv=fail ends it; cv=none for the first and pass for the rest; the
    // newest message signature verified (From among the fields it signs);
    // every seal verified, the newest first, over the sets up to its own;
    // then the older message signatures for oldest_pass. Each key is asked
    // once, the body hashed once per canonicalization and l=, and nothing
    // asked past the options' timeout. A message without sets is status
    // none. A verification never fails: what went wrong is the status and
    // the reason
    // `verify(...)` on this thread, `co_await async_verify(...)` in a task
    [[nodiscard]] inline result verify(const string& message, const verify_options& o = {}) {
        return detail::arc_verify(message, o).wait();
    }

    SGCL_API async::task<result> async_verify(string message, verify_options o = {}) noexcept;

    // The message with a new ARC set put first: ARC-Seal,
    // ARC-Message-Signature and ARC-Authentication-Results of the next
    // instance, signed with the signer's key under its d= and s=. results
    // is what this hop found (its Authentication-Results); chain the
    // status the message's chain was verified with as it came (arc::verify,
    // smtp::sender_verdict::arc), the seal's cv= — none for a message
    // without sets whatever it says. errc::malformed_message for a message
    // without a head or From, a chain already of 50 sets or with a set
    // incomplete, chain none over sets there are
    SGCL_API expected<string, io::error> seal(string_view message, const dkim::signer& s, const smtp::authentication_results& results, status chain, const seal_options& o = {});
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::arc::hop) == 80);
    static_assert(alignof(sgcl::net::arc::hop) == 8);
    static_assert(sizeof(sgcl::net::arc::result) == 48);
    static_assert(alignof(sgcl::net::arc::result) == 8);
    static_assert(sizeof(sgcl::net::arc::verify_options) == 104);
    static_assert(alignof(sgcl::net::arc::verify_options) == 8);
    static_assert(sizeof(sgcl::net::arc::seal_options) == 64);
    static_assert(alignof(sgcl::net::arc::seal_options) == 8);
}
#endif
// ABI layout end
