//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/io/error.h>
#include <sgcl/net/acme/key.h>
#include <sgcl/net/acme/types.h>
#include <sgcl/net/http/client.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/net/tls.h>

#include <chrono>
#include <string_view>
#include <utility>

// The protocol of RFC 8555 from the client's side, Go's
// golang.org/x/crypto/acme: the directory, the replay nonces (a badNonce
// answered by a retry with the nonce of the error), every request a JWS of
// the account's key (kid once the account is known, the JWK before it);
// accounts (new, existing, updated, deactivated, their key rolled over,
// External Account Binding); orders of DNS names, wildcards and IP addresses
// (RFC 8738); authorizations and their challenges (http-01, dns-01,
// tls-alpn-01 of RFC 8737, with the values and the certificate each needs);
// finalization with a CSR; polling with the CA's Retry-After; the chain and
// its alternates; revocation by the account or by the certificate's key; the
// renewal information of RFC 9773. A problem document is an io::error of the
// acme category, its code the problem's type, its detail (and its
// subproblems') the error's text; a rate limit or a 503 whose Retry-After is
// within options::max_retry_after is waited for and the request sent again.
namespace sgcl::inline v1::net::acme {
    class client;

    namespace detail {
        // The settings of a client and what it learns: the directory (asked
        // for once), the account's URL, the nonces the responses gave and no
        // request used yet; the key, which a rollover replaces
        struct ClientState;   // src/net/acme/client_state.h (the library's alone)

        SGCL_API async::task<expected<acme::directory, io::error>> co_directory(tracked_ptr<ClientState> s) noexcept;


        // newAccount (§7.3): the account of the key, made when there is none
        // (unless only_return_existing); its URL becomes the kid
        SGCL_API async::task<expected<account, io::error>> co_register(tracked_ptr<ClientState> s, account_options o) noexcept;

        SGCL_API async::task<expected<account, io::error>> co_account_post(tracked_ptr<ClientState> s, string payload, const char* op) noexcept;

        // keyChange (§7.3.5): the inner JWS of the new key (its JWK, the URL,
        // the account and the old key's JWK), inside the outer of the old
        SGCL_API async::task<expected<void, io::error>> co_change_key(tracked_ptr<ClientState> s, account_key next) noexcept;

        SGCL_API async::task<expected<order, io::error>> co_new_order(tracked_ptr<ClientState> s, vector<string> names, order_options o) noexcept;

        SGCL_API async::task<expected<order, io::error>> co_get_order(tracked_ptr<ClientState> s, string url) noexcept;

        SGCL_API async::task<expected<authorization, io::error>> co_get_authorization(tracked_ptr<ClientState> s, string url, duration* retry_after = nullptr) noexcept;

        SGCL_API async::task<expected<challenge, io::error>> co_challenge_post(tracked_ptr<ClientState> s, string url, string payload, const char* op) noexcept;

        // An authorization polled until it is no longer pending (§7.5.1):
        // valid, or errc::authorization_invalid with the failed challenge's
        // problem, or the status it ended in (deactivated, expired, revoked)
        SGCL_API async::task<expected<authorization, io::error>> co_wait_authorization(tracked_ptr<ClientState> s, string url) noexcept;

        // An order polled until it is no longer pending or processing
        // (§7.4): ready or valid; invalid is errc::order_invalid with the
        // order's problem
        SGCL_API async::task<expected<order, io::error>> co_wait_order(tracked_ptr<ClientState> s, string url) noexcept;

        // finalize (§7.4): the CSR sent, the order polled until valid
        SGCL_API async::task<expected<order, io::error>> co_finalize(tracked_ptr<ClientState> s, order o, crypto::x509::certificate_request csr) noexcept;

        // The chain of a certificate URL (§7.4.2), its alternates by Link
        SGCL_API async::task<expected<certificate_chain, io::error>> co_certificate(tracked_ptr<ClientState> s, string url) noexcept;

        // revokeCert (§7.6): by the account, or by the certificate's key
        // (its JWK in the header)
        SGCL_API async::task<expected<void, io::error>> co_revoke(tracked_ptr<ClientState> s, crypto::x509::certificate cert, revocation_reason reason,
                                                                tracked_ptr<const KeyState> certificate_key) noexcept;

        // The ARI identifier of a certificate (RFC 9773 §4.1): the key
        // identifier of its authorityKeyIdentifier and its serial number's
        // DER content, each base64url, joined by a dot
        SGCL_API expected<string, io::error> renewal_id_of(const crypto::x509::certificate& cert) noexcept;

        SGCL_API async::task<expected<renewal_info, io::error>> co_renewal_info(tracked_ptr<ClientState> s, crypto::x509::certificate cert) noexcept;

        // The certificate of tls-alpn-01 (RFC 8737 §3): self-signed, for the
        // name alone (an IP address's as its iPAddress, RFC 8738 §6), the
        // acmeIdentifier extension critical with the SHA-256 of the key
        // authorization, on a new P-256 key
        SGCL_API expected<tls::identity, io::error> alpn_identity(const string& key_authorization, const string& name);
    }

    // An ACME client of one CA and one account key: a handle of one word,
    // its copies the same client (the directory, the account's URL, the
    // nonces), safe from many threads and tasks at once
    class client {
    public:
        // How the client talks to the CA
        struct options {
            net::http::client http;                             // the requests' HTTP client: its TLS roots, proxy, timeouts
            string user_agent;                                  // put before "sgcl-acme/1.0" in User-Agent (RFC 8555 §6.1)
            string account_url;                                 // the account's URL (kid) when known; empty: looked up by the key
            int bad_nonce_retries = 5;                          // a request sent again on badNonce, at most
            duration max_retry_after = std::chrono::seconds(60);   // a rate limit's or a 503's Retry-After waited for at most; longer: the error
            duration poll_interval = std::chrono::seconds(1);   // between two polls when the CA gives no Retry-After
            duration poll_timeout = std::chrono::minutes(3);    // a wait past it: ETIMEDOUT
        };

        // A client of the CA whose directory is at the URL, signing with the
        // key; nothing is sent until the first call
        client(const string& directory_url, const account_key& key)
        : client(directory_url, key, options()) {
        }

        SGCL_API client(const string& directory_url, const account_key& key, const options& o);

        // The key requests are signed with (a new one after change_key)
        SGCL_API account_key key() const noexcept;

        // The account's URL, its kid; empty before the account is known
        SGCL_API string account_url() const noexcept;

        SGCL_API string directory_url() const noexcept;

        // The client's work ended, for every copy: the copy of the HTTP
        // client's credentials zeroed and the pool's spaces answered with
        // them dropped, the nonces dropped; the HTTP client is the program's
        // (options::http, its default one counted so): its idle connections
        // closed, a request in flight going on to its end. A request after
        // it answers io::errc::closed; a second close() does nothing more
        SGCL_API void close() const noexcept;

        // The directory (§7.1.1), asked for once
        // `directory()` on this thread, `co_await async_directory()` in a task
        SGCL_API expected<acme::directory, io::error> directory() const;

        SGCL_API async::task<expected<acme::directory, io::error>> async_directory() const noexcept;

        // A new account of the key (§7.3), or the one it has (the CA answers
        // with the existing account): its URL becomes the client's kid
        expected<acme::account, io::error> register_account(const account_options& o = {}) const {
            return async_register_account(o).wait();
        }

        async::task<expected<acme::account, io::error>> async_register_account(account_options o = {}) const noexcept {
            return detail::co_register(_s, std::move(o));
        }

        // The account as the CA has it now (a POST-as-GET of its URL, the URL
        // looked up by the key first when unknown)
        expected<acme::account, io::error> account() const {
            return async_account().wait();
        }

        async::task<expected<acme::account, io::error>> async_account() const noexcept {
            return detail::co_account_post(_s, string(), "acme account");
        }

        // The account's contact replaced (§7.3.2)
        expected<acme::account, io::error> update_account(const vector<string>& contact) const {
            return async_update_account(contact).wait();
        }

        SGCL_API async::task<expected<acme::account, io::error>> async_update_account(vector<string> contact) const noexcept;

        // The account deactivated (§7.3.6): nothing it signs is taken again
        expected<acme::account, io::error> deactivate_account() const {
            return async_deactivate_account().wait();
        }

        async::task<expected<acme::account, io::error>> async_deactivate_account() const noexcept {
            return detail::co_account_post(_s, string("{\"status\":\"deactivated\"}"), "acme deactivate-account");
        }

        // The account's key rolled over to `next` (§7.3.5); the client signs
        // with it from then on
        expected<void, io::error> change_key(const account_key& next) const {
            return async_change_key(next).wait();
        }

        async::task<expected<void, io::error>> async_change_key(account_key next) const noexcept {
            return detail::co_change_key(_s, std::move(next));
        }

        // A new order of the names (§7.4): DNS names, wildcards
        // ("*.example.com"), IP addresses (RFC 8738); a name in Unicode
        // goes in A-labels
        expected<acme::order, io::error> new_order(const vector<string>& names, const order_options& o = {}) const {
            return async_new_order(names, o).wait();
        }

        async::task<expected<acme::order, io::error>> async_new_order(vector<string> names, order_options o = {}) const noexcept {
            return detail::co_new_order(_s, std::move(names), std::move(o));
        }

        // The order of a URL as it is now
        expected<acme::order, io::error> order(const string& url) const {
            return async_order(url).wait();
        }

        async::task<expected<acme::order, io::error>> async_order(string url) const noexcept {
            return detail::co_get_order(_s, std::move(url));
        }

        // The order polled until it is ready or valid (errc::order_invalid
        // for one that ends invalid; ETIMEDOUT past options::poll_timeout)
        expected<acme::order, io::error> wait_order(const string& url) const {
            return async_wait_order(url).wait();
        }

        async::task<expected<acme::order, io::error>> async_wait_order(string url) const noexcept {
            return detail::co_wait_order(_s, std::move(url));
        }

        expected<acme::authorization, io::error> authorization(const string& url) const {
            return async_authorization(url).wait();
        }

        async::task<expected<acme::authorization, io::error>> async_authorization(string url) const noexcept {
            return detail::co_get_authorization(_s, std::move(url));
        }

        // The authorization polled until it is no longer pending: valid, or
        // errc::authorization_invalid with its challenges' problems
        expected<acme::authorization, io::error> wait_authorization(const string& url) const {
            return async_wait_authorization(url).wait();
        }

        async::task<expected<acme::authorization, io::error>> async_wait_authorization(string url) const noexcept {
            return detail::co_wait_authorization(_s, std::move(url));
        }

        // The authorization deactivated (§7.5.2)
        expected<acme::authorization, io::error> deactivate_authorization(const string& url) const {
            return async_deactivate_authorization(url).wait();
        }

        async::task<expected<acme::authorization, io::error>> async_deactivate_authorization(string url) const noexcept {
            return _co_deactivate_authorization(_s, std::move(url));
        }

        expected<acme::challenge, io::error> challenge(const string& url) const {
            return async_challenge(url).wait();
        }

        async::task<expected<acme::challenge, io::error>> async_challenge(string url) const noexcept {
            return detail::co_challenge_post(_s, std::move(url), string(), "acme challenge");
        }

        // The challenge answered (§7.5.1): the CA is told to validate it now
        // (the record published, the response served)
        expected<acme::challenge, io::error> accept(const acme::challenge& c) const {
            return async_accept(c).wait();
        }

        async::task<expected<acme::challenge, io::error>> async_accept(acme::challenge c) const noexcept {
            return detail::co_challenge_post(_s, c.url, string("{}"), "acme accept");
        }

        // The order finalized with the CSR (§7.4) and polled until valid:
        // its certificate URL set
        expected<acme::order, io::error> finalize(const acme::order& o, const crypto::x509::certificate_request& csr) const {
            return async_finalize(o, csr).wait();
        }

        async::task<expected<acme::order, io::error>> async_finalize(acme::order o, crypto::x509::certificate_request csr) const noexcept {
            return detail::co_finalize(_s, std::move(o), std::move(csr));
        }

        // The chain of a certificate URL (§7.4.2), with the URLs of its
        // alternate chains
        expected<certificate_chain, io::error> certificate(const string& url) const {
            return async_certificate(url).wait();
        }

        async::task<expected<certificate_chain, io::error>> async_certificate(string url) const noexcept {
            return detail::co_certificate(_s, std::move(url));
        }

        // The certificate revoked (§7.6): by the account (1), or by the
        // certificate's own key, the identity's (2)
        expected<void, io::error> revoke(const crypto::x509::certificate& cert, revocation_reason reason = revocation_reason::unspecified) const {
            return async_revoke(cert, reason).wait();
        }

        expected<void, io::error> revoke(const tls::identity& id, revocation_reason reason = revocation_reason::unspecified) const {
            return async_revoke(id, reason).wait();
        }

        async::task<expected<void, io::error>> async_revoke(crypto::x509::certificate cert, revocation_reason reason = revocation_reason::unspecified) const noexcept {
            return detail::co_revoke(_s, std::move(cert), reason, {});
        }

        async::task<expected<void, io::error>> async_revoke(tls::identity id, revocation_reason reason = revocation_reason::unspecified) const noexcept {
            return _co_revoke_by_key(_s, std::move(id), reason);
        }

        // When the CA suggests the certificate be renewed (RFC 9773);
        // errc::unsupported for a CA without renewalInfo
        expected<acme::renewal_info, io::error> renewal_info(const crypto::x509::certificate& cert) const {
            return async_renewal_info(cert).wait();
        }

        async::task<expected<acme::renewal_info, io::error>> async_renewal_info(crypto::x509::certificate cert) const noexcept {
            return detail::co_renewal_info(_s, std::move(cert));
        }

        // The ARI identifier of a certificate (RFC 9773 §4.1), what
        // order_options::replaces takes; errc::malformed for a certificate
        // without an authorityKeyIdentifier
        static expected<string, io::error> renewal_id(const crypto::x509::certificate& cert) noexcept {
            return detail::renewal_id_of(cert);
        }

        // --- the challenges ---------------------------------------------------

        // The key authorization of a token (§8.1): what http-01 serves
        SGCL_INLINE_HOT string key_authorization(string_view token) const {
            return key().key_authorization(token);
        }

        // The path http-01 serves the key authorization at (§8.3)
        SGCL_INLINE_HOT static string http01_path(string_view token) {
            return string::concat("/.well-known/acme-challenge/", token);
        }

        // The TXT record of dns-01 (§8.4): its name for a domain (a
        // wildcard's without "*."), and its value for a token
        SGCL_INLINE_HOT static string dns01_name(string_view domain) {
            if (domain.size() > 2 && domain.substr(0, 2) == "*.") {
                domain.remove_prefix(2);
            }
            return string::concat("_acme-challenge.", domain);
        }

        SGCL_API string dns01_value(string_view token) const;

        // The identity tls-alpn-01 serves for the name (RFC 8737 §3) to a
        // client offering "acme-tls/1" alone: the token read, the name kept
        // in the certificate's template
        expected<tls::identity, io::error> tls_alpn01_identity(string_view token, const string& name) const {
            return detail::alpn_identity(key_authorization(token), name);
        }

    private:
        friend struct sgcl::detail::HandleWord;

        tracked_ptr<detail::ClientState> _s;

        SGCL_INLINE_HOT client(sgcl::detail::FromWord, const tracked_ptr<detail::ClientState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::ClientState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::ClientState>& _handle_word() const noexcept {
            return _s;
        }

        SGCL_API static async::task<expected<acme::authorization, io::error>> _co_deactivate_authorization(tracked_ptr<detail::ClientState> s, string url) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_revoke_by_key(tracked_ptr<detail::ClientState> s, tls::identity id, revocation_reason reason) noexcept;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::acme::client) == 8);
    static_assert(alignof(sgcl::net::acme::client) == 8);
    static_assert(sizeof(sgcl::net::acme::client::options) == 912);
    static_assert(alignof(sgcl::net::acme::client::options) == 8);
}
#endif
// ABI layout end
