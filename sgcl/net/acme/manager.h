//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/net/acme/client.h>
#include <sgcl/net/acme/key.h>
#include <sgcl/net/acme/types.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/tls.h>
#include <sgcl/async/event.h>
#include <sgcl/core/function.h>

#include <cstdint>
#include <memory>

// Certificates obtained and renewed by themselves for a TLS server, Go's
// golang.org/x/crypto/acme/autocert: a manager of the names a server
// answers to (or a policy that decides), its tls_config() given to the
// server. The first handshake for a name obtains its certificate (one order
// however many handshakes wait for it), by tls-alpn-01 on the same port
// (the server answers the CA's acme-tls/1 hello with the challenge's
// certificate), by http-01 through http_handler() on port 80, or by dns-01
// through the program's own publisher of TXT records (a wildcard's only
// way); the key and the chain go into the cache directory (the key 0600)
// and are read from it on the next start; each certificate is renewed
// before it expires, when the CA's renewal information (RFC 9773) suggests,
// else at two thirds of its lifetime, in the background, the old one served
// until the new one is there.
namespace sgcl::inline v1::net::acme {
    // Let's Encrypt's directories, production and staging (whose
    // certificates browsers do not trust, under rate limits far higher)
    inline constexpr char lets_encrypt_url[] = "https://acme-v02.api.letsencrypt.org/directory";
    inline constexpr char lets_encrypt_staging_url[] = "https://acme-staging-v02.api.letsencrypt.org/directory";

    namespace detail {
        struct ManagerState;
        struct ManagerAccess;   // src/net/acme/manager_state.h
    }

    class manager {
    public:
        // Where certificates come from and how
        struct options {
            string directory_url = string(lets_encrypt_url);
            string cache;                                       // a directory for the account key, the keys and the chains; empty: memory alone
            vector<string> contact;                             // the account's ("mailto:admin@example.com")
            bool accept_terms = false;                          // the CA's terms of service agreed to (Let's Encrypt requires it)
            optional<acme::external_account> external_account;  // for a CA that requires an external account binding
            optional<account_key> key;                          // the account's key; none: the cache's, else a new P-256 key
            function<bool(const string&)> host_policy;          // whether a name not among the manager's names may have a certificate; empty: none may
            vector<string> challenges = {string("tls-alpn-01"), string("http-01")};   // the types solved, in order of preference
            function<async::task<expected<void, io::error>>(const string&, const string&)> dns_publish;   // dns-01: the TXT record (name, value) set
            function<async::task<expected<void, io::error>>(const string&, const string&)> dns_cleanup;   // dns-01: the record removed afterwards; empty: left
            duration renew_before = duration::zero();           // renewal this long before expiry; zero: ARI where the CA has it, else at 2/3 of the lifetime; a point at or before the moment the certificate was kept (a span of at least the lifetime among them): at 2/3
            key_algorithm certificate_key = key_algorithm::es256;   // the kind of the certificates' keys
            string default_name;                                // the name of a hello without SNI (a client of an IP address); empty: refused
            acme::client::options client;                       // the ACME client's: its HTTP client, timeouts
        };

        // A manager of the names: exact names, and wildcards
        // ("*.example.com", served to the names one label under it, obtained
        // by dns-01), from Let's Encrypt
        SGCL_API explicit manager(const vector<string>& names);

        SGCL_API manager(const vector<string>& names, const options& o);

        // A manager of what options::host_policy allows
        SGCL_API explicit manager(const options& o);

        // A server's TLS config: the identity of each hello's name from the
        // manager (identity_for), ALPN h2, http/1.1 and acme-tls/1 (what
        // tls-alpn-01 is validated with)
        SGCL_API tls::config tls_config() const;

        // A handler for port 80 that answers http-01's requests and redirects
        // every other GET or HEAD to https (400 for another method): Go's
        // HTTPHandler(nil). `server.route("/", m.http_handler())`
        SGCL_API function<void(http::request, http::response_writer)> http_handler() const;

        // The identity of a name: from memory, the cache, or the CA
        // (errc::host_not_allowed for a name neither the names nor the
        // policy allow); what the TLS config's handshakes get
        // `certificate(...)` on this thread, `co_await async_certificate(...)` in a task
        SGCL_API expected<tls::identity, io::error> certificate(const string& name) const;

        SGCL_API async::task<expected<tls::identity, io::error>> async_certificate(string name) const noexcept;

        // The ACME client of the account (registered on first use), for what
        // the manager does not do itself: a revocation, an order of its own
        SGCL_API expected<acme::client, io::error> client() const;

        SGCL_API async::task<expected<acme::client, io::error>> async_client() const noexcept;

        // The renewals stopped: the certificates already obtained are still
        // served, none is obtained or renewed any more
        SGCL_API void close() const;

    private:
        friend struct detail::ManagerAccess;

        tracked_ptr<detail::ManagerState> _s;
    };

    namespace detail {
        // How far a cached certificate's notBefore may be ahead of this
        // clock, in seconds, and the certificate still be taken: a CA's
        // clock ahead of ours (it backdates by a minute or an hour, not
        // always) makes a certificate just issued not valid yet here, and
        // without the allowance a restart right after its issuance would
        // order the same certificate again; one further ahead is not a
        // clock's difference and is obtained again
        inline constexpr int64_t CacheClockSkew = 5 * 60;

        // One certificate the manager holds (by a name, or a wildcard's
        // "*.example.com"): its identity, its times, the order under way
        // for it and what the last attempt left
        struct ManagedCert {
            optional<tls::identity> identity;
            int64_t not_before = 0, not_after = 0;      // seconds since 1970
            int64_t kept = 0;                           // when keep_identity stored the identity, seconds since 1970: renew_before's point applies only after it
            optional<async::event> pending;             // an order under way: set when it ends
            optional<io::error> error;                  // the last attempt's failure
            time_point retry_at;                        // no new attempt before (a failure's backoff)
            duration backoff = duration::zero();
            uint64_t generation = 0;                    // the renewal loop that owns it
        };

        struct ManagerState;   // src/net/acme/manager_state.h (the library's alone)

        // A name as the manager keys it: lower case, no trailing dot
        SGCL_API string normalized(const string& name);

        // The certificate a name is served from: itself among the names, the
        // wildcard among them one label above it, itself when the policy
        // allows it; nullopt for a name nothing allows
        SGCL_API optional<string> certificate_name(ManagerState& s, const string& host);

        // The cache's file of a certificate: the name, "*" as "_" (Go keeps
        // the star)
        SGCL_API string cache_file(const ManagerState& s, const string& name);

        // The file written whole or not at all, at 0600: io's atomic write
        // (a temporary beside, made exclusively, renamed over it), on the
        // blocking pool. The key in plain memory of one owner, moved into
        // the job (never a secret_bytes inside the managed job itself)
        SGCL_API async::task<expected<void, io::error>> write_private(string path, std::unique_ptr<const crypto::secret_bytes> key, string rest) noexcept;

        // A file's bytes read into a secret_bytes on the blocking pool, in
        // plain memory of one owner
        SGCL_API async::task<expected<std::unique_ptr<crypto::secret_bytes>, io::error>> read_private(string path) noexcept;

        // The identity of a file of the cache: the key's PEM (read where it
        // lies) and the chain after it
        SGCL_API expected<tls::identity, io::error> identity_of_file(const crypto::secret_bytes& file);

        // The account's client: its key from the options, the cache, or made
        // (and kept in the cache), the account registered; once, the others
        // waiting for it
        SGCL_API async::task<expected<acme::client, io::error>> co_manager_client(tracked_ptr<ManagerState> s) noexcept;

        // The certificate of a name obtained: an order, each authorization
        // by the first type of the preference the CA offers, solved and
        // answered (on failure the next type, in a new order), a CSR of a
        // new key, the chain; `replaces` the ARI id of the certificate it
        // renews
        SGCL_API async::task<expected<tls::identity, io::error>> co_obtain(tracked_ptr<ManagerState> s, string name, string replaces) noexcept;

        // The point in [start, end) a renewal goes at (RFC 9773 §4.2: a
        // random one, the load of a CA's clients spread)
        SGCL_API int64_t random_point(int64_t start, int64_t end) noexcept;

        SGCL_API void schedule_renewal(tracked_ptr<ManagerState> s, string name);

        // The identity of a certificate's name stored and its renewal
        // started (the lock not held). The identity it replaces is retired
        // (DESIGN 1145): closed once no handshake that chose it is under
        // way, unless the program was given it; `hand_out` marks the new
        // one as given (certificate()), before anything can replace it
        SGCL_API void keep_identity(tracked_ptr<ManagerState> s, const string& name, const tls::identity& id, bool hand_out = false);

        // The identity of a certificate name: in memory and not expired, the
        // cache's, else obtained; one attempt at a time per name, the other
        // callers waiting for it; a failure's backoff (a minute, doubling
        // to a day) before the next attempt. `hand_out`: the identity goes
        // to the program (certificate()), marked so under the lock (DESIGN
        // 1145)
        SGCL_API async::task<expected<tls::identity, io::error>> co_identity(tracked_ptr<ManagerState> s, string name, bool hand_out = false) noexcept;

        // Waits until the stop or the time; true when the time came
        SGCL_API async::task<bool> pause_until(tracked_ptr<ManagerState> s, int64_t unix_seconds) noexcept;

        // The renewal of one certificate, a loop of its own for as long as
        // its generation is the certificate's: the time chosen (renew_before;
        // the CA's window, asked again at its Retry-After; two thirds of the
        // lifetime), the wait, the new certificate (replacing the old one by
        // ARI); a failure tried again after a backoff, the old certificate
        // served meanwhile
        SGCL_API async::task<> co_renew(tracked_ptr<ManagerState> s, string name, uint64_t generation) noexcept;

        SGCL_API void schedule_renewal(tracked_ptr<ManagerState> s, string name);

        SGCL_API async::task<expected<tls::identity, io::error>> co_hello(tracked_ptr<ManagerState> s, tls::client_hello h) noexcept;

        SGCL_API vector<string> normalized_names(const vector<string>& names);
    }

    inline manager::manager(const vector<string>& names)
    : manager(names, options()) {
    }



    inline manager::manager(const options& o)
    : manager(vector<string>(), o) {
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::acme::manager) == 8);
    static_assert(alignof(sgcl::net::acme::manager) == 8);
    static_assert(sizeof(sgcl::net::acme::manager::options) == 1224);
    static_assert(alignof(sgcl::net::acme::manager::options) == 8);
}
#endif
// ABI layout end
