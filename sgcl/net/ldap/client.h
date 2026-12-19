//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/io/error.h>
#include <sgcl/net/ldap/error.h>   // IWYU pragma: export (API: the client's failures are io::errors of the ldap category)
#include <sgcl/net/ldap/types.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/tls.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/bind.h>   // held: an empty handle's logic_error

#include <chrono>
#include <cstdint>
#include <utility>

// The client of LDAP (RFC 4511, RFC 4513): binds, searches with filters of
// RFC 4515 and paged results (RFC 2696), the updates, compare, extended
// operations with StartTLS and Who am I? (RFC 4532)
namespace sgcl::inline v1::encoding {
    class asn1;
}

namespace sgcl::inline v1::net::ldap {
    class client;

    namespace detail {
        using encoding::asn1;   // a BER element (sgcl/encoding/asn1.h, the library's sources include it)


        struct LdapClientState;   // src/net/ldap/client_state.h (the library's alone)
    }

    // A session with an LDAP server (RFC 4511): connect makes it (TLS from
    // the first byte for ldaps://, StartTLS by the options), bind
    // authenticates, then search, add, modify, remove, rename, compare and
    // extended operations. A handle of one word: a copy is the same session;
    // several operations may be in flight at once, each waiting for its own
    // messages (they are told apart by their message ids).
    //
    //     auto c = net::ldap::client::connect("ldaps://directory.example.com");
    //     c->bind("cn=admin,dc=example,dc=com", "secret");
    //     auto r = c->search("dc=example,dc=com", "(mail=*@example.com)", {"cn", "mail"});
    //     c->unbind();
    //
    // A referral (result 10) is the error, result_of(e).referrals its URLs:
    // reported, never followed; a search's references to other servers are
    // its result's referrals.
    class client {
    public:
        struct options {
            ldap::security security = ldap::security::automatic;
            net::tls::config tls;                            // ldaps:// and StartTLS; the server's name the URL's host when none is set
            duration timeout = std::chrono::seconds(30);     // the connection and TLS, then each operation's wait; zero: none
            async::stop_token stop;                          // the connect cancelled
        };

        // No session: operator bool is false, == compares; every other
        // operation on it throws std::logic_error (DESIGN 777, 782)
        client() noexcept = default;

        // A session with the server of the URL: ldap://host[:389],
        // ldaps://host[:636], or "host[:port]"; its user and password, when
        // it has them, a simple bind's DN and password
        // `connect(...)` on this thread, `co_await async_connect(...)` in a task
        static expected<client, io::error> connect(const string& url) {
            return async_connect(url, options()).wait();
        }

        static async::task<expected<client, io::error>> async_connect(string url) noexcept {
            return _co_connect(std::move(url), net::connection(), options());
        }

        static expected<client, io::error> connect(const string& url, const options& o) {
            return async_connect(url, o).wait();
        }

        static async::task<expected<client, io::error>> async_connect(string url, options o) noexcept {
            return _co_connect(std::move(url), net::connection(), std::move(o));
        }

        // The same over a connection there is (a unix socket, a tunnel)
        static expected<client, io::error> connect(const net::connection& transport, const options& o) {
            return async_connect(transport, o).wait();
        }

        static async::task<expected<client, io::error>> async_connect(net::connection transport, options o) {
            return _co_connect(string(), io::detail::checked(transport), std::move(o));   // an empty transport: the logic_error at the call, before the task (DESIGN 782)
        }

        // A simple bind (RFC 4513 §5.1): the DN and its password; both empty
        // an anonymous bind. errc::invalid_credentials for a refusal. The
        // password is copied into a crypto::secret_text on entry (the view
        // is read once, here) and zeroed once the bind request is encoded;
        // the request is encoded in wiping storage and zeroed once written,
        // before the answer is waited for (DESIGN 1017)
        // `bind(...)` on this thread, `co_await async_bind(...)` in a task
        expected<void, io::error> bind(const string& dn, string_view password) const {
            return async_bind(dn, crypto::secret_text(password)).wait();
        }

        SGCL_API async::task<expected<void, io::error>> async_bind(string dn, crypto::secret_text password) const;

        // A SASL bind of PLAIN (RFC 4616): the user, its password, and the
        // identity to act as (empty: the user's own); the password as bind's
        // `bind_plain(...)` on this thread, `co_await async_bind_plain(...)` in a task
        expected<void, io::error> bind_plain(const string& user, string_view password, const string& authz = {}) const {
            return async_bind_plain(user, crypto::secret_text(password), authz).wait();
        }

        SGCL_API async::task<expected<void, io::error>> async_bind_plain(string user, crypto::secret_text password, string authz = {}) const;

        // A SASL bind of EXTERNAL (RFC 4422 Appendix A): the identity TLS's
        // client certificate (or the transport) gives, or the one asked
        // `bind_external(...)` on this thread, `co_await async_bind_external(...)` in a task
        expected<void, io::error> bind_external(const string& authz = {}) const {
            return async_bind_external(authz).wait();
        }

        SGCL_API async::task<expected<void, io::error>> async_bind_external(string authz = {}) const;

        // Who am I? (RFC 4532): the authorization identity of the session
        // ("dn:cn=admin,dc=example,dc=com", "u:alice"; "" when anonymous)
        // `who_am_i()` on this thread, `co_await async_who_am_i()` in a task
        expected<string, io::error> who_am_i() const {
            return async_who_am_i().wait();
        }

        async::task<expected<string, io::error>> async_who_am_i() const {
            return _co_who_am_i(_state());
        }

        // StartTLS (RFC 4511 §4.14): the session goes on over TLS. No other
        // operation may be in flight; connect does it by itself with
        // security::starttls and automatic
        // `start_tls()` on this thread, `co_await async_start_tls()` in a task
        expected<void, io::error> start_tls(const net::tls::config& c = {}) const {
            return async_start_tls(c).wait();
        }

        async::task<expected<void, io::error>> async_start_tls(net::tls::config c = {}) const {
            return _co_start_tls(_state(), std::move(c));
        }

        // A search (RFC 4511 §4.5): every entry of the base and scope the
        // filter matches, and the references met; with page_size, pages
        // requested (RFC 2696) until the last. errc::invalid_filter for a
        // filter that breaks RFC 4515, before anything is sent
        // `search(...)` on this thread, `co_await async_search(...)` in a task
        expected<search_result, io::error> search(const search_request& r) const {
            return async_search(r).wait();
        }

        async::task<expected<search_result, io::error>> async_search(search_request r) const {
            return _co_search(_state(), std::move(r));
        }

        // The same of the subtree of the base, in one line
        expected<search_result, io::error> search(const string& base, const string& filter, const vector<string>& attributes = {}) const {
            return async_search(base, filter, attributes).wait();
        }

        SGCL_API async::task<expected<search_result, io::error>> async_search(string base, string filter, vector<string> attributes = {}) const;

        // AddRequest (RFC 4511 §4.7): the entry made
        // `add(...)` on this thread, `co_await async_add(...)` in a task
        expected<void, io::error> add(const entry& e) const {
            return async_add(e).wait();
        }

        SGCL_API async::task<expected<void, io::error>> async_add(entry e) const;

        // ModifyRequest (RFC 4511 §4.6): the changes made to the entry at
        // once, all or none
        // `modify(...)` on this thread, `co_await async_modify(...)` in a task
        expected<void, io::error> modify(const string& dn, const vector<modification>& changes) const {
            return async_modify(dn, changes).wait();
        }

        SGCL_API async::task<expected<void, io::error>> async_modify(string dn, vector<modification> changes) const;

        // DelRequest (RFC 4511 §4.8): the entry removed; a leaf only
        // `remove(...)` on this thread, `co_await async_remove(...)` in a task
        expected<void, io::error> remove(const string& dn) const {
            return async_remove(dn).wait();
        }

        SGCL_API async::task<expected<void, io::error>> async_remove(string dn) const;

        // ModifyDNRequest (RFC 4511 §4.9): the entry renamed to the new RDN,
        // the old RDN's values dropped or kept, moved under a new superior
        // when one is given
        // `rename(...)` on this thread, `co_await async_rename(...)` in a task
        expected<void, io::error> rename(const string& dn, const string& new_rdn, bool delete_old_rdn = true, const string& new_superior = {}) const {
            return async_rename(dn, new_rdn, delete_old_rdn, new_superior).wait();
        }

        SGCL_API async::task<expected<void, io::error>> async_rename(string dn, string new_rdn, bool delete_old_rdn = true, string new_superior = {}) const;

        // CompareRequest (RFC 4511 §4.10): whether the entry's attribute has
        // the value
        // `compare(...)` on this thread, `co_await async_compare(...)` in a task
        expected<bool, io::error> compare(const string& dn, const string& attribute, const string& value) const {
            return async_compare(dn, attribute, value).wait();
        }

        async::task<expected<bool, io::error>> async_compare(string dn, string attribute, string value) const {
            return _co_compare(_state(), std::move(dn), std::move(attribute), std::move(value));
        }

        // ExtendedRequest (RFC 4511 §4.12): the operation of the OID with its
        // value; the response's name (an OID, often "") and value. Its
        // intermediate responses (§4.13) are counted, not kept: past 100 000
        // of them or 256 MiB of their messages it answers errc::limit_exceeded
        // at once and abandons the operation, the session going on
        // `extended(...)` on this thread, `co_await async_extended(...)` in a task
        expected<pair<string, vector<byte>>, io::error> extended(const string& oid, const slice<const byte>& value = {}) const {
            return async_extended(oid, vector<byte>(value.begin(), value.end())).wait();
        }

        async::task<expected<pair<string, vector<byte>>, io::error>> async_extended(string oid, vector<byte> value = {}) const {
            return _co_extended(_state(), std::move(oid), std::move(value), "extended");
        }

        // UnbindRequest (RFC 4511 §4.3), then the connection closed
        // `unbind()` on this thread, `co_await async_unbind()` in a task
        expected<void, io::error> unbind() const {
            return async_unbind().wait();
        }

        async::task<expected<void, io::error>> async_unbind() const {
            return _co_unbind(_state());
        }

        // The connection closed without UnbindRequest
        SGCL_API expected<void, io::error> close() const;

        // Whether the session runs over TLS (ldaps://, or after StartTLS)
        SGCL_API bool is_tls() const;

        explicit operator bool() const noexcept {
            return bool(_s);
        }

        friend bool operator==(const client& a, const client& b) noexcept {
            return a._s == b._s;
        }

    private:
        explicit client(tracked_ptr<detail::LdapClientState> s) noexcept
        : _s(std::move(s)) {
        }

        // The state, or std::logic_error for an empty handle (DESIGN 777, 782)
        const tracked_ptr<detail::LdapClientState>& _state() const {
            return io::detail::held(_s, "net::ldap::client");
        }

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT client(sgcl::detail::FromWord, const tracked_ptr<detail::LdapClientState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::LdapClientState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::LdapClientState>& _handle_word() const noexcept {
            return _s;
        }

        SGCL_API static async::task<expected<client, io::error>> _co_connect(string url, net::connection transport, options o) noexcept;

        SGCL_API static async::task<void> _link_stop(async::stop_token from, async::stop_source to) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_fail(io::error e) noexcept;

        // a BindRequest encoded in wiping storage (it may carry a password),
        // handed to the exchange, which zeroes it once written
        SGCL_API static async::task<expected<void, io::error>> _co_bind(tracked_ptr<detail::LdapClientState> s, crypto::secret_bytes request, const char* op) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_simple(tracked_ptr<detail::LdapClientState> s, detail::asn1 request, uint32_t response, const char* op) noexcept;

        SGCL_API static async::task<expected<bool, io::error>> _co_compare(tracked_ptr<detail::LdapClientState> s, string dn, string attribute, string value) noexcept;

        SGCL_API static async::task<expected<pair<string, vector<byte>>, io::error>> _co_extended(tracked_ptr<detail::LdapClientState> s, string oid, vector<byte> value, const char* op,
                                                                                         bool handover = false) noexcept;

        SGCL_API static async::task<expected<string, io::error>> _co_who_am_i(tracked_ptr<detail::LdapClientState> s) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_start_tls(tracked_ptr<detail::LdapClientState> s, net::tls::config c) noexcept;

        SGCL_API static async::task<expected<search_result, io::error>> _co_search(tracked_ptr<detail::LdapClientState> s, search_request q) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_unbind(tracked_ptr<detail::LdapClientState> s) noexcept;

        tracked_ptr<detail::LdapClientState> _s;
    };

    // A value escaped for a DN's attribute value (RFC 4514 §2.4): '"', '+',
    // ',', ';', '<', '>' and '\' as \c (and '=', which §3 allows escaped),
    // a '#' or a space at the start and a space at the end as \c, NUL as
    // \00; so that a user's text stays one value of one RDN ("x,ou=admins"
    // is "x\,ou\=admins"). A value with nothing to escape is returned as it
    // is, the same object
    SGCL_API string dn_escape(const string& value);

    // A value escaped for a filter's text (RFC 4515 §3): "*", "(", ")", "\"
    // and NUL as \XX, so that a user's text matches as itself
    // ("a*b" is "a\2ab"); a value with nothing to escape is returned as it
    // is, the same object
    SGCL_API string filter_escape(const string& value);
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::ldap::client) == 8);
    static_assert(alignof(sgcl::net::ldap::client) == 8);
    static_assert(sizeof(sgcl::net::ldap::client::options) == 576);
    static_assert(alignof(sgcl::net::ldap::client::options) == 8);
}
#endif
// ABI layout end
