//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/tls.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN), and the declarations of the
// library's TLS that the public header does not need (DESIGN 571 addenda)
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/hpke.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/p384.h>
#include <sgcl/crypto/p521.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/crypto/x509_revocation.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/socket.h>
#include <src/net/tls/detail/ech.h>
#include <src/net/tls/detail/handshake.h>
#include <src/net/tls/detail/revocation.h>
#include <src/net/tls/detail/schedule.h>
#include <src/net/tls/detail/server_handshake.h>

#include <sgcl/net/tls.h>
#include <src/crypto/detail/key_gate.h>
#include <sgcl/crypto/ed448.h>
#include <sgcl/crypto/pkcs11.h>
#include <src/net/connection_state.h>
#include <src/net/tls/detail/impl.h>
#include <src/net/detail/place_table.h>
#include <sgcl/core/map.h>
#include <algorithm>
#include <memory>
#include <mutex>
#include <vector>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::net::tls {
    namespace detail {
        // The private key of an identity, in unmanaged memory: one of the
        // kinds CertificateVerify signs with, never copied
        struct IdentityKey {
            optional<crypto::ed25519::private_key> ed25519;
            optional<crypto::ed448::private_key> ed448;
            optional<crypto::p256::private_key> p256;
            optional<crypto::p384::private_key> p384;
            optional<crypto::p521::private_key> p521;
            optional<crypto::rsa::private_key> rsa;
        };


        // The response checked against the identity's leaf: successful, a
        // status of the leaf; verified under the issuer when the chain has
        // it. Its DER, thisUpdate and nextUpdate
        SGCL_API expected<FetchedStaple, io::error> check_staple(const IdentityState& st, span<const byte> der) noexcept;


        // The key of a private key's DER under its PEM label: PKCS #8
        // ("PRIVATE KEY") of each kind, SEC 1 ("EC PRIVATE KEY"), PKCS #1
        // ("RSA PRIVATE KEY"); the DER is the caller's secret_bytes, read
        // in place
        SGCL_API bool read_key(IdentityKey& k, std::string_view label, span<const byte> der) noexcept;

        // Whether the key is the leaf's: a signature of the key verified
        // under the certificate's public key
        SGCL_API bool key_matches(const IdentityKey& k, const crypto::x509::certificate& leaf) noexcept;
    }

    namespace detail {

        // The ECHConfigList of the keys' configs (those of `retry` alone when asked)
        SGCL_API std::vector<byte> ech_list_of(const vector<tls::ech_key>& keys, bool retry_only) noexcept;
    }

    namespace detail {
        // The lines of the key log written whole, one at a time across the
        // connections of the process (a file shared by several configs)
        SGCL_API extern constinit std::mutex key_log_lock;

        SGCL_API KeyLog key_log_sink(const config& c);

        // The client's settings of a config: the shares of the first group
        // (and of X25519 beside the hybrid, as Go and the browsers send
        // them), compatibility mode on (§D.4), no record_size_limit
        SGCL_API ClientSettings client_settings(const config& c) noexcept;

        inline io::error config_error(const char* what) noexcept {
            return io::error(std::make_error_code(std::errc::invalid_argument), "tls", string(what));
        }

        // The identities of a config as the machines sign with them: their
        // chains as DER, their keys in place (`keep` holds the states the
        // keys live in)
        SGCL_API void identities_of(const vector<tls::identity>& ids, vector<ServerIdentity>& out, vector<tracked_ptr<const void>>& keep) noexcept;

        // The check of the peer's chain the config asks for after a
        // handshake (none for revocation_mode::off, for a chain not
        // verified — insecure_skip_verify — and for a resumed session,
        // whose certificates were checked when it was made)
        // The fields of a config the check reads, apart: a server keeps them
        // for each handshake without a copy of the whole config
        struct RevocationConfig {
            tls::revocation_mode revocation = revocation_mode::off;
            duration revocation_timeout = 5 * second;
            vector<crypto::x509::revocation_list> crls;
            bool fetch_crls = true;
            optional<tls::revocation_cache> revocation_cache;
        };

        SGCL_API RevocationConfig revocation_config(const config& c) noexcept;

        template<class C>
        RevocationCheck revocation_check(const C& c, const crypto::x509::chain& verified, const std::vector<byte>& staple, time_point deadline) {
            RevocationCheck in;
            in.chain = verified;
            in.staple = vector<byte>(staple.data(), staple.data() + staple.size());
            in.mode = RevocationMode(uint8_t(c.revocation));
            in.crls = c.crls;
            in.fetch_crls = c.fetch_crls;
            in.cache = c.revocation_cache ? RevocationCacheAccess::state(*c.revocation_cache) : process_revocation_cache();
            in.deadline = std::min(deadline, sgcl::clock::now() + c.revocation_timeout);   // duration's sum saturates: max() leaves the handshake's
            return in;
        }

        // What the check found, applied: the status kept for state_of, or
        // the connection ended with the check's alert and its error a
        // certificate failure ("tls: certificate is revoked")
        SGCL_API expected<void, io::error> apply_revocation(TlsImpl& impl, const RevocationOutcome& o) noexcept;

        SGCL_API bool client_checks_revocation(const config& c, const TlsImpl& impl) noexcept;

        // Everything a client's handshake over this transport needs: the
        // settings with the identities and the session to offer (taken from
        // the cache, of the server's name, the transport's port and the
        // ALPN list), what keeps the keys, the cache and its key
        struct ClientSetup {
            ClientSettings settings;
            vector<tracked_ptr<const void>> keep;
            tracked_ptr<SessionCacheState> cache;
            string key;
        };

        // What a config trusts its server under, a part of the key of its
        // sessions (session_key): whether it verifies the chain, its roots
        // (the system's, or the SHA-256 of the pool's certificates' own
        // digests in their order of bytes: two pools of the same
        // certificates are one trust whatever order they were added in)
        // and the client's identities (the digest of each leaf, in order:
        // a session the server resumes carries the client's chain of the
        // handshake that made it), and the revocation mode (a resumed
        // session is not checked again: one of a config that does not
        // check is not resumed by one that does). Copies of a config share
        // their cache; a session made under one of them is resumed only
        // under one of the same trust (net-tls 1 of the audit)
        // A pool of roots as a part of a key: "system" for none, else the
        // SHA-256 of its certificates' own digests in their order of bytes
        // (two pools of the same certificates are one trust whatever order
        // they were added in)
        SGCL_API void append_roots(std::string& t, const optional<crypto::x509::certificate_pool>& roots) noexcept;

        SGCL_API std::string trust_of(const config& c) noexcept;

        SGCL_API ClientSetup client_setup(const config& c, const net::connection& transport) noexcept;

        SGCL_INLINE_HOT bool valid(tls::version v) noexcept {
            return v == version::tls12 || v == version::tls13;
        }

        SGCL_API optional<io::error> check_client(const config& c) noexcept;

        // An ech_required error with the server's retry_configs, when it
        // sent some (net::tls::ech_retry_configs reads them back)
        SGCL_API io::error ech_rejection(const io::error& e, const std::vector<byte>& retry);

        // config::ech_from_dns: the ECHConfigList of the server name's HTTPS
        // records (RFC 9460, RFC 9848), looked up when the config asks for it,
        // has no list of its own and offers TLS 1.3, for a name that is no
        // address. The list is the first ServiceMode record's, in their
        // order, whose "ech" holds a config the module can use and whose
        // mandatory keys are all keys dns reads into fields (1..7); a lookup
        // that fails or finds none gives none, and the handshake goes on
        // without ECH, as without a record (RFC 9849 §6.1)
        SGCL_INLINE_HOT bool wants_dns_ech(const config& c) noexcept {
            return c.ech_from_dns && c.ech_config_list.empty() && !c.server_name.empty() && client_settings(c).tls13
                && !net::detail::IpText::parse(net::detail::IpText::view(c.server_name));
        }

        SGCL_API vector<byte> ech_of_records(const expected<vector<net::dns::svcb>, io::error>& found) noexcept;

        // The name asked (RFC 9460 §9.1): the server name for port 443,
        // "_port._https.name" for another; absolute, so that no search
        // domain makes it another host's
        SGCL_API string ech_query_name(const string& server_name, uint16_t port) noexcept;

        // The lookup, given up at half the time left to the handshake's
        // deadline: a DNS server that does not answer costs ECH, never the
        // connection
        SGCL_API async::task<vector<byte>> co_ech_from_dns(string server_name, uint16_t port, net::dns::options o, time_point deadline) noexcept;



        // The config with the address's host for a server name when it has none
        SGCL_INLINE_HOT expected<config, io::error> for_address(const string& address, const config& c) noexcept {
            config out = c;
            if (out.server_name.empty()) {
                auto t = net::detail::parse_target(address, "dial tls");
                if (!t) {
                    return unexpected(t.error());
                }
                out.server_name = t->host;
            }
            return out;
        }

    }

    namespace detail {
        // A server's settings: the identities (their chains as DER, their
        // keys signing in place: `keep` holds the states the keys live in,
        // and the ticket keys'), the server's preferences, the client
        // certificate asked for, the tickets, no record_size_limit answered
        struct ServerSetup {
            ServerSettings settings;
            vector<tracked_ptr<const void>> keep;
            RevocationConfig revocation;             // the config's fields of revocation, for a client's chain
            vector<tls::identity> stapled;           // the identities whose OCSP responses the server fetches (ocsp_stapling)
            tracked_ptr<const IdentitySelector> select;          // config::identity_for, when set
        };

        // The OCSP response of an identity's leaf fetched and kept (a task
        // of its own, never the handshake's): the responders of the leaf's
        // AIA, the response verified under the issuer the chain holds; one
        // that fails tried again a minute later, the old staple kept until
        // its nextUpdate
        SGCL_API async::task<void> co_refresh_staple(tls::identity id) noexcept;

        // A fetch started for each identity whose staple is due (none yet,
        // or past halfway through its validity) and is not being fetched;
        // an identity without its issuer in the chain, or without an OCSP
        // responder, staples only what the program sets
        SGCL_API void refresh_staples(const vector<tls::identity>& ids) noexcept;

        // The revocation of a client's chain, when the server's config asks
        // for it and the client sent one that verified
        SGCL_API bool server_checks_revocation(const RevocationConfig& c, const TlsImpl& impl) noexcept;

        // config::identity_for as the connection's choice: the identity it
        // gives as the machine signs with it; `claim` decides with the
        // handshake who has the identity's use when the handshake's deadline
        // passes first (DESIGN 1244)
        SGCL_API async::task<expected<SelectedIdentities, io::error>> co_select(identity_function f, function<void(const string&)> on_error, HelloInfo info,
                                                                                tracked_ptr<SelectionClaim> claim) noexcept;

        // A handshake's use of an identity config::identity_for gave
        // (DESIGN 1145): false for one its manager retired with no use
        // left, which is closed (the choice is asked for again)
        SGCL_API bool begin_identity_use(const IdentityState& st) noexcept;

        // The end of that use: the identity closed where its manager
        // retired it, never handed it out, and this use was the last
        SGCL_API void end_identity_use(const IdentityState& st) noexcept;

        // acme::manager's marks (DESIGN 1145): an identity it gave the
        // program, never closed by it; one it replaced, closed now where no
        // handshake uses it and it was never handed out, else by the end of
        // the last handshake using it. Nothing for an empty identity
        SGCL_API void hand_out_identity(const tls::identity& id) noexcept;
        SGCL_API void retire_identity(const tls::identity& id) noexcept;

        SGCL_API ServerSetup server_setup(const config& c) noexcept;


        SGCL_API async::task<expected<net::connection, io::error>> co_server(net::connection transport, ServerSetup setup, time_point deadline,
                                                                             tracked_ptr<HandshakePlace> place = {}) noexcept;

        // A listener whose accept gives connections after their handshake:
        // an accept loop over the listener inside, each connection's
        // handshake in a task of its own within handshake_timeout (a slow
        // client holds no other up), the ready ones through a channel; a
        // handshake that fails is dropped (its connection closed, counted).
        // close() ends the handshakes in progress too (their transports
        // closed), so that nothing of the listener outlives it waiting on a
        // client
        class TlsListenerImpl;   // src/net/tls_state.h (the library's alone)

    }
}

namespace sgcl::inline v1::net::tls {
    namespace detail {
        struct IdentityState {
            crypto::x509::chain certificates;           // the leaf first
            // plain: the private key, a secret its holder zeroes (RULES 3.17) (DESIGN 886)
            mutable std::unique_ptr<IdentityKey> key;  // unmanaged, zeroed by the keys' own destructors; empty for a token's key; read under a use of gate (null after close())
            // plain: the leaf's OCSP response, one response (DESIGN 886)
            StapleHolder staple;                        // the leaf's OCSP response a server staples
            // rules-lint: ok no secret: a PKCS #11 token's key handle; the key stays on the token, which signs there; close()
            // marks the gate closed, so no use reaches it after
            optional<crypto::pkcs11::private_key> token;   // a key on a PKCS #11 token, which signs there (a handle: no secret here)
            // The uses of the key (and of the token's), published per thread:
            // every use is one synchronous signature of a handshake, or a
            // read of the key by the library (saml, acme); identity::close()
            // ends the identity's work (DESIGN 1101)
            mutable crypto::detail::ThreadGate gate;
            // The handshakes that chose the identity through
            // config::identity_for and have not ended (co_select takes
            // their use; TlsImpl gives it back at the handshake's end, done
            // or failed; for a choice that passed identity_for_timeout, the
            // choice gives it back as it ends, or the handshake when the
            // answer came as the bound passed (DESIGN 1244): once either
            // way), with two marks of acme::manager (DESIGN 1145):
            // Retired, the manager replaced the identity; Handed, the
            // manager gave it to the program (certificate()), whose close()
            // it then is. A retired identity never handed out is closed
            // when the count is 0: at its retirement, or at the end of the
            // last of those handshakes
            mutable std::atomic<uint64_t> handshakes = 0;
            static constexpr uint64_t Retired = uint64_t(1) << 63;
            static constexpr uint64_t Handed = uint64_t(1) << 62;
            static constexpr uint64_t Count = Handed - 1;

            // The key destroyed, its bytes zeroed by the keys' own
            // destructors: by close() or the last use after it
            void wipe() const noexcept {
                key.reset();
            }
        };
    }
}
namespace sgcl::inline v1::net::tls {
    namespace detail {
        struct EchKeyState {
            EchConfig config;   // plain: the ECH configuration, the program's (DESIGN 886)
            mutable std::unique_ptr<crypto::hpke::private_key> key;   // read under a use of gate (null after close())
            bool retry = true;
            // The uses of the key, published per thread: every use is one
            // hello's HPKE context set up, synchronously, or an export;
            // ech_key::close() ends the key's work (DESIGN 1101)
            mutable crypto::detail::ThreadGate gate;

            // The key destroyed, zeroed by its own destructor: by close()
            // or the last use after it
            void wipe() const noexcept {
                key.reset();
            }
        };
    }
}
namespace sgcl::inline v1::net::tls {
    namespace detail {
        struct TicketKeyState {
            std::unique_ptr<TicketKeys> keys;
        };
    }
}
namespace sgcl::inline v1::net::tls {
    namespace detail {
        class TlsListenerImpl final : public net::detail::ListenerImpl {
        public:
            // The caps of config::max_handshakes and
            // max_handshakes_per_address (zero: none)
            SGCL_INLINE_HOT TlsListenerImpl(const net::listener& inner, ServerSetup setup, duration timeout, uint32_t max_handshakes, uint32_t max_per_address) noexcept
            : _inner(inner)
            , _setup(std::move(setup))
            , _timeout(timeout)
            , _ready(16)
            , _max(max_handshakes)
            , _max_per_address(max_per_address) {
            }

            // The accept loop, started by listen() once the object is made
            SGCL_INLINE_HOT static void start(const tracked_ptr<TlsListenerImpl>& self) {
                async::go(_loop(self));
            }

            expected<net::connection, io::error> _block_accept() override {
                auto c = _ready.receive().wait();
                if (!c) {
                    return unexpected(net::detail::closed_error("accept", describe()));
                }
                return *c;
            }

            async::task<expected<net::connection, io::error>> _co_accept() noexcept override {
                auto c = co_await _ready.receive();
                if (!c) {
                    co_return unexpected(net::detail::closed_error("accept", describe()));
                }
                co_return *c;
            }

            expected<void, io::error> close() noexcept override {
                auto r = _inner.close();
                {
                    // an accept waiting woken quietly: where the workers
                    // cannot start, its wake would end the program through
                    // the noexcept; the task is queued for their next start
                    // (DESIGN 1130)
                    async::detail::QuietWakes quiet;
                    _ready.close();
                }
                // the handshakes in progress: their transports closed, so
                // that each read or write of theirs fails at once and the
                // task ends (a client that stalls would hold one to
                // handshake_timeout); a handshake that starts after this is
                // closed as it starts (_handshake)
                // Every place is given back here, under the lock, with the
                // entries: a handshake that ends after it finds its entry gone
                // and gives back nothing (_release)
                vector<net::connection> running;
                {
                    std::lock_guard<std::mutex> g(_lock);
                    _closed = true;
                    for (auto& e : _running) {
                        running.push_back(e.second);
                    }
                    _running.clear();
                    _addresses.rows.clear();
                }
                for (auto& c : running) {
                    (void)c.close();
                }
                // the connections ready and not taken: what the closed
                // channel still holds, taken without a wait
                while (auto c = _ready.try_receive()) {
                    (void)c->close();
                }
                return r;
            }

            // The places held now (the tests'): the handshakes in progress
            // and the connections done and not yet in accept's queue
            size_t running() const noexcept {
                std::lock_guard<std::mutex> g(_lock);
                return _running.size();
            }

            // The addresses holding places now, and the places of one (the tests')
            size_t addresses() const noexcept {
                std::lock_guard<std::mutex> g(_lock);
                return _addresses.size();
            }

            size_t places_of(const ip_address& a) const noexcept {
                std::lock_guard<std::mutex> g(_lock);
                auto at = _addresses.rows.find(a);
                return at == _addresses.rows.end() ? 0 : at->second;
            }

            bool is_closed() const noexcept override {
                return _inner.is_closed();
            }

            endpoint local_endpoint() const noexcept override {
                return _inner.local_endpoint();
            }

            string path() const noexcept override {
                return _inner.path();
            }

            string describe() const noexcept override {
                return string("tls ") + _inner.local_endpoint().to_string();
            }

            // The handshakes that failed (timed out, refused, broken) and the
            // connections refused past max_handshakes or the address's share
            SGCL_INLINE_HOT uint64_t failed() const noexcept {
                return _failed.load(std::memory_order_relaxed);
            }

            // The handshakes done (the tests'): counted before the connection
            // is handed to accept's queue
            SGCL_INLINE_HOT uint64_t done() const noexcept {
                return _done.load(std::memory_order_relaxed);
            }

        private:
            static async::task<void> _loop(tracked_ptr<TlsListenerImpl> self) noexcept {
                for (;;) {
                    auto c = co_await self->_inner.async_accept();
                    if (!c) {
                        if (self->_inner.is_closed()) {
                            self->_ready.close();
                            co_return;
                        }
                        if (async::detail::runtime_exiting()) {
                            co_return;   // the end of the program (async/scheduler.h: runtime_exit): an accept tried again would end the same way at once
                        }
                        continue;   // a connection that failed on its way in
                    }
                    uint64_t id = 0;
                    ip_address peer;   // the address whose place it holds; none (is_valid() false) when it holds none
                    if (!self->_admit(*c, id, peer)) {
                        (void)c->close();   // closed or past a cap: nothing read, nothing sent
                        continue;
                    }
                    async::go(_handshake(self, *c, id, peer));
                }
            }

            // The places of a connection just accepted, taken before its
            // handshake starts (config::max_handshakes first, then its
            // address's max_handshakes_per_address: one the total refuses
            // never touches the table): its entry made, false when the
            // listener is closed or a cap is reached (counted among the
            // failed)
            bool _admit(const net::connection& c, uint64_t& id, ip_address& peer) {
                ip_address a;
                if (_max_per_address) {
                    a = c.remote_endpoint().address().unmap();   // a client counts once, whether on a dual-stack listener or an IPv4 one
                }
                std::lock_guard<std::mutex> g(_lock);
                if (_closed) {
                    return false;
                }
                if (_max && _running.size() >= _max) {
                    _failed.fetch_add(1, std::memory_order_relaxed);
                    return false;
                }
                if (_max_per_address && (a.is_v4() || a.is_v6())) {   // a connection without an IP address (a unix socket's) counts in none
                    if (!_addresses.enter(a, _max_per_address)) {
                        _failed.fetch_add(1, std::memory_order_relaxed);
                        return false;
                    }
                    peer = a;
                }
                id = ++_next;
                _running.try_emplace(id, c);
                return true;
            }

            // The places of a connection given back, once: by whoever
            // removes its entry (close() takes them all)
            void _release(uint64_t id, const ip_address& peer) noexcept {
                std::lock_guard<std::mutex> g(_lock);
                if (_running.erase(id) && peer.is_valid()) {
                    _addresses.leave(peer);
                }
            }

            // The handshake's share of its places left: the places given
            // back when nothing else holds them
            static void _give_back(TlsListenerImpl& self, const tracked_ptr<HandshakePlace>& place, uint64_t id, const ip_address& peer) noexcept {
                if (place) {
                    place->leave();
                } else {
                    self._release(id, peer);
                }
            }

            // A place is held to the connection's hand-over to accept's
            // queue (or its drop): a program that does not accept fills
            // the places, and the loop refuses the next connections, rather
            // than keep done connections waiting on the queue without a
            // bound
            // With identity_for, the places are shared with the choice of
            // identities (HandshakePlace): one that passes its bound runs on
            // and keeps them until it ends, so the choices running at once
            // stay within max_handshakes and the address's share (DESIGN
            // 1244, round 1); without it, given back at the end as before
            static async::task<void> _handshake(tracked_ptr<TlsListenerImpl> self, net::connection c, uint64_t id, ip_address peer) noexcept {
                tracked_ptr<HandshakePlace> place;
                if (self->_setup.select) {
                    place = make_tracked<HandshakePlace>();
                    place->release = [self, id, peer]() noexcept {
                        self->_release(id, peer);
                    };
                }
                auto r = co_await co_server(c, self->_setup, sgcl::clock::now() + self->_timeout, place);
                if (!r) {
                    _give_back(*self, place, id, peer);
                    self->_failed.fetch_add(1, std::memory_order_relaxed);
                    co_return;   // dropped: co_server closed the transport
                }
                self->_done.fetch_add(1, std::memory_order_relaxed);
                const bool queued = co_await self->_ready.send(*r);
                _give_back(*self, place, id, peer);
                if (!queued) {
                    (void)r->close();   // the listener closed meanwhile
                }
            }

            net::listener _inner;
            ServerSetup _setup;   // plain: the listener's settings, the program's configuration (DESIGN 886)
            duration _timeout;
            async::channel<net::connection> _ready;
            std::atomic<uint64_t> _failed = 0;
            std::atomic<uint64_t> _done = 0;
            // the transports of the handshakes in progress, by a number of
            // their own (close() ends them); under _lock
            mutable std::mutex _lock;
            map<uint64_t, net::connection> _running;
            // the places of each peer address (max_handshakes_per_address),
            // under _lock; at most _max rows (a refused connection makes none)
            net::detail::PlaceTable<ip_address> _addresses;   // plain: a row lives while its address holds a place, freed with the last, never left to the sweep (PlaceTable)
            uint64_t _next = 0;
            uint32_t _max = 0;               // config::max_handshakes; zero: none
            uint32_t _max_per_address = 0;   // config::max_handshakes_per_address; zero: none
            bool _closed = false;
        };
    }
}
