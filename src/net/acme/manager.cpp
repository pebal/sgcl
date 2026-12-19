//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/acme/manager.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/blocking.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/event.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/p384.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/io/error.h>
#include <sgcl/io/file.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/path.h>
#include <sgcl/net/acme/client.h>
#include <sgcl/net/acme/error.h>
#include <sgcl/net/acme/key.h>
#include <sgcl/net/acme/types.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/tls.h>
#include <sgcl/time/datetime.h>

#include <sgcl/net/acme/manager.h>
#include <sgcl/async/select.h>
#include <src/net/acme/client_state.h>
#include <sgcl/crypto/read_secret.h>
#include <src/net/tls_state.h>   // tls::detail::IdentityKey
#include <src/net/acme/manager_state.h>
#include <src/net/http/detail/client_use.h>
#include <src/net/detail/url_text.h>
#include <mutex>
#include <string>
#include <string_view>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <utility>

namespace sgcl::inline v1::net::acme {
    namespace detail {
        string normalized(const string& name) {
            std::string out(name.as_string_view());
            if (!out.empty() && out.back() == '.') {
                out.pop_back();
            }
            for (char& c : out) {
                if (c >= 'A' && c <= 'Z') {
                    c = char(c - 'A' + 'a');
                }
            }
            return string(out);
        }

        optional<string> certificate_name(ManagerState& s, const string& host) {
            string n = normalized(host);
            if (n.empty()) {
                return nullopt;
            }
            for (auto& x : s.names) {
                if (x == n) {
                    return n;
                }
            }
            std::string_view v = n.as_string_view();
            size_t dot = v.find('.');
            if (dot != std::string_view::npos) {
                string wildcard = string::concat("*", v.substr(dot));
                for (auto& x : s.names) {
                    if (x == wildcard) {
                        return wildcard;
                    }
                }
            }
            if (s.o.host_policy && s.o.host_policy(n)) {
                return n;
            }
            return nullopt;
        }

        string cache_file(const ManagerState& s, const string& name) {
            std::string f(name.as_string_view());
            for (char& c : f) {
                if (c == '*') {
                    c = '_';
                } else if (c == '/' || c == ':') {
                    c = '_';
                }
            }
            return io::path::join(s.o.cache, string(f));
        }

        // rules-lint: ok fixed: one secret_bytes object, its block the zeroing form (3.6 b)
        async::task<expected<void, io::error>> write_private(string path, std::unique_ptr<const crypto::secret_bytes> key, string rest) noexcept {
            co_return co_await async::spawn_blocking([path, key = std::move(key), rest]() -> expected<void, io::error> {
                crypto::secret_bytes all(key->size() + rest.size());
                auto out = all.as_span();
                auto k = key->as_span();
                if (k.size()) {
                    sgcl::detail::copy_bytes(out.data(), k.data(), k.size());
                }
                if (rest.size()) {
                    sgcl::detail::copy_bytes(out.data() + k.size(), rest.data(), rest.size());
                }
                // io's atomic write: a temporary of a random name beside the
                // file made exclusively (O_EXCL, no link followed: a link
                // planted at a known name, as "<path>.tmp" was, never takes
                // the key), at 0600, then renamed over it
                return io::write_file(path, all.as_span(), io::write_options{.mode = io::permissions(0600), .atomic = true});
            });
        }

        async::task<expected<std::unique_ptr<crypto::secret_bytes>, io::error>> read_private(string path) noexcept {
            co_return co_await async::spawn_blocking([path]() -> expected<std::unique_ptr<crypto::secret_bytes>, io::error> {
                auto r = crypto::read_secret(path);
                if (!r) {
                    return unexpected(r.error());
                }
                return std::make_unique<crypto::secret_bytes>(std::move(*r));
            });
        }

        expected<tls::identity, io::error> identity_of_file(const crypto::secret_bytes& file) {
            auto b = file.as_span();
            std::string_view v(reinterpret_cast<const char*>(b.data()), b.size());
            size_t at = v.find("-----BEGIN CERTIFICATE-----");
            if (at == std::string_view::npos) {
                return unexpected(acme_error(errc::malformed, "acme cache", string("a cached certificate without its chain")));
            }
            return tls::identity::from_pem(string(v.substr(at)), b);
        }

        // The account's client and its registration's options, made from the
        // manager's options read under its lock, where close() zeroes their
        // secrets (the client's credentials, the external account's MAC
        // key; RULES 3.17); nothing once the manager is closed. A plain
        // function: no lock in a coroutine's frame
        SGCL_NOINLINE optional<pair<acme::client, account_options>> account_client_of(ManagerState& s, const account_key& key) {
            std::lock_guard<std::mutex> g(s.lock);
            if (s.closed.load()) {
                return nullopt;
            }
            account_options a;
            a.contact = s.o.contact;
            a.terms_agreed = s.o.accept_terms;
            a.external_account = s.o.external_account;
            return pair<acme::client, account_options>(acme::client(s.o.directory_url, key, s.o.client), std::move(a));
        }

        // The account's key the manager made or read from its cache, kept
        // where close() closes it (RULES 3.17), as soon as it is made: the
        // key it replaces, an attempt's before (a registration that failed,
        // a cache that could not be written), closed when it is another key
        // (by the handle's state, not ==, which compares the JWK and takes a
        // key read again from the cache's file for the same); the key
        // closed at once when close() ran before, and false then. A plain
        // function: no lock in a coroutine's frame
        SGCL_NOINLINE bool keep_own_key(ManagerState& s, const account_key& key) noexcept {
            std::lock_guard<std::mutex> g(s.lock);
            if (s.own_key && sgcl::detail::HandleWord::word(*s.own_key) != sgcl::detail::HandleWord::word(key)) {
                s.own_key->close();
            }
            s.own_key = key;
            if (s.closed.load()) {
                s.own_key->close();
                return false;
            }
            return true;
        }

        // The key's PEM, or none when the key was closed meanwhile (a close()
        // of the manager on another thread): a plain function, the throw of
        // a closed key's to_pem() caught here, never in the coroutine
        SGCL_NOINLINE optional<crypto::secret_text> to_pem_open(const account_key& key) noexcept {
            try {
                return key.to_pem();
            } catch (const std::logic_error&) {
                return nullopt;
            }
        }

        // The account registered: the external account's MAC key served its
        // one binding, zeroed now (RULES 3.17)
        SGCL_NOINLINE void account_registered(ManagerState& s) noexcept {
            std::lock_guard<std::mutex> g(s.lock);
            if (s.o.external_account) {
                s.o.external_account->hmac_key.clear();
            }
        }

        async::task<expected<acme::client, io::error>> co_manager_client(tracked_ptr<ManagerState> s) noexcept {
            for (;;) {
                optional<async::event> wait;
                {
                    std::lock_guard<std::mutex> g(s->lock);
                    if (s->acme) {
                        co_return *s->acme;
                    }
                    if (s->acme_pending) {
                        wait = s->acme_pending;
                    } else {
                        s->acme_pending = async::event();
                        s->acme_error.reset();
                    }
                }
                if (wait) {
                    co_await *wait;
                    std::lock_guard<std::mutex> g(s->lock);
                    if (s->acme) {
                        co_return *s->acme;
                    }
                    if (s->acme_error) {
                        co_return unexpected(*s->acme_error);
                    }
                    continue;
                }
                auto made = co_await [](tracked_ptr<ManagerState> s) -> async::task<expected<acme::client, io::error>> {
                    optional<account_key> key = s->o.key;
                    if (!key && !s->o.cache.empty()) {
                        string path = io::path::join(s->o.cache, string("acme_account+key"));
                        auto file = co_await read_private(path);
                        if (file) {
                            auto k = account_key::from_pem(span<const byte>(**file));
                            if (!k) {
                                co_return unexpected(k.error());
                            }
                            key = *k;
                            if (!keep_own_key(*s, *key)) {
                                co_return unexpected(io::error(io::errc::closed, "acme manager", net::detail::url_in_message(string(s->o.directory_url))));
                            }
                        } else if (!file.error().is_not_found()) {
                            co_return unexpected(file.error());
                        }
                    }
                    if (!key) {
                        // the manager's own key, kept at once (close() closes
                        // it), closed on every way out of the cache's roads
                        key = account_key();
                        if (!keep_own_key(*s, *key)) {
                            co_return unexpected(io::error(io::errc::closed, "acme manager", net::detail::url_in_message(string(s->o.directory_url))));
                        }
                        if (!s->o.cache.empty()) {
                            string dir = s->o.cache;
                            auto m = co_await async::spawn_blocking([dir] { return io::mkdir_all(dir, io::permissions(0700)); });
                            if (!m) {
                                key->close();
                                co_return unexpected(m.error());
                            }
                            auto text = to_pem_open(*key);
                            if (!text) {
                                co_return unexpected(io::error(io::errc::closed, "acme manager", net::detail::url_in_message(string(s->o.directory_url))));
                            }
                            // rules-lint: ok fixed: one secret_bytes object, its block the zeroing form (3.6 b)
                            auto pem = std::make_unique<const crypto::secret_bytes>(std::move(*text).into_bytes());
                            text.reset();
                            auto w = co_await write_private(io::path::join(s->o.cache, string("acme_account+key")), std::move(pem), string());
                            if (!w) {
                                key->close();
                                co_return unexpected(w.error());
                            }
                        }
                    }
                    auto account = account_client_of(*s, *key);
                    if (!account) {
                        co_return unexpected(io::error(io::errc::closed, "acme manager", net::detail::url_in_message(string(s->o.directory_url))));
                    }
                    acme::client c = account->first;
                    auto acct = co_await c.async_register_account(std::move(account->second));
                    account.reset();   // the registration's copy of the MAC key zeroed now, not with the frame
                    if (!acct) {
                        // the client dropped, never kept where close() finds
                        // it (a failed registration, a close() that broke it
                        // off): its HTTP credentials zeroed now, with the
                        // pool's spaces answered with them (RULES 3.17)
                        close_http_settings(*sgcl::detail::HandleWord::word(c));
                        if (!s->o.key) {
                            // the manager's own key served this attempt alone:
                            // the next makes a new one or reads the cache's
                            // file into a handle of its own
                            key->close();
                        }
                        co_return unexpected(acct.error());
                    }
                    account_registered(*s);
                    co_return c;
                }(s);
                std::lock_guard<std::mutex> g(s->lock);
                if (made) {
                    s->acme = *made;
                    if (s->closed.load()) {
                        // a close() that ran before the client was kept did
                        // not see it: its HTTP credentials zeroed here
                        close_http_settings(*sgcl::detail::HandleWord::word(*s->acme));
                    }
                } else {
                    s->acme_error = made.error();
                }
                auto ev = *s->acme_pending;
                s->acme_pending.reset();
                ev.set();
                if (!made) {
                    co_return unexpected(made.error());
                }
                co_return *made;
            }
        }

        async::task<expected<tls::identity, io::error>> co_obtain(tracked_ptr<ManagerState> s, string name, string replaces) noexcept {
            auto c = co_await co_manager_client(s);
            if (!c) {
                co_return unexpected(c.error());
            }
            const char* op = "acme obtain";
            optional<io::error> last;
            vector<string> types = s->o.challenges;
            const bool wildcard = name.as_string_view().substr(0, 2) == "*.";
            if (wildcard) {
                types = {string("dns-01")};
            }
            for (size_t attempt = 0; attempt < types.size(); ++attempt) {
                order_options oo;
                oo.replaces = replaces;
                auto o = co_await c->async_new_order({name}, oo);
                if (!o && !replaces.empty() && (o.error().code() == errc::already_replaced || o.error().code() == errc::unsupported)) {
                    oo.replaces = string();   // a CA that will not take the replacement: an order of its own
                    o = co_await c->async_new_order({name}, oo);
                }
                if (!o) {
                    co_return unexpected(o.error());
                }
                bool failed = false;
                for (auto& url : o->authorizations) {
                    auto az = co_await c->async_authorization(url);
                    if (!az) {
                        co_return unexpected(az.error());
                    }
                    if (az->status == status::valid) {
                        continue;
                    }
                    // the first type of the preference, from this attempt on, the CA offers
                    optional<acme::challenge> chosen;
                    for (size_t t = attempt; t < types.size() && !chosen; ++t) {
                        for (auto& ch : az->challenges) {
                            if (ch.type == types[t] && (ch.type != "dns-01" || s->o.dns_publish)) {
                                chosen = ch;
                                attempt = t;
                                break;
                            }
                        }
                    }
                    if (!chosen) {
                        // none offered or left by the parse (each of a bad token), or none of the types
                        const char* why = az->challenges.empty() ? ": no challenge of a usable token, or none offered" : ": no challenge of the types the manager solves";
                        co_return unexpected(acme_error(errc::no_challenge, op, string::concat(az->identifier.value, why)));
                    }
                    string ka = c->key_authorization(chosen->token);
                    string sni = az->identifier.value;
                    string record = client::dns01_name(az->identifier.value);
                    if (chosen->type == "http-01") {
                        std::lock_guard<std::mutex> g(s->lock);
                        s->http_tokens[chosen->token] = ka;
                    } else if (chosen->type == "tls-alpn-01") {
                        if (az->identifier.type == "ip") {
                            sni = reverse_name(net::ip_address::parse(az->identifier.value).value());
                        }
                        auto id = c->tls_alpn01_identity(chosen->token, az->identifier.value);
                        if (!id) {
                            co_return unexpected(id.error());
                        }
                        std::lock_guard<std::mutex> g(s->lock);
                        s->alpn_identities[sni] = *id;
                    } else {
                        auto p = co_await s->o.dns_publish(record, c->dns01_value(chosen->token));
                        if (!p) {
                            co_return unexpected(p.error());
                        }
                    }
                    auto accepted = co_await c->async_accept(*chosen);
                    expected<acme::authorization, io::error> done = accepted ? co_await c->async_wait_authorization(url) : unexpected(accepted.error());
                    // the challenge's traces removed, whatever happened
                    if (chosen->type == "http-01") {
                        std::lock_guard<std::mutex> g(s->lock);
                        s->http_tokens.erase(chosen->token);
                    } else if (chosen->type == "tls-alpn-01") {
                        std::lock_guard<std::mutex> g(s->lock);
                        s->alpn_identities.erase(sni);
                    } else if (s->o.dns_cleanup) {
                        (void)co_await s->o.dns_cleanup(record, c->dns01_value(chosen->token));
                    }
                    if (!done) {
                        last = done.error();
                        if (done.error().code() != errc::authorization_invalid) {
                            co_return unexpected(done.error());
                        }
                        failed = true;
                        break;
                    }
                }
                if (failed) {
                    continue;   // the next type of the preference, in a new order
                }
                auto ready = co_await c->async_wait_order(o->url);
                if (!ready) {
                    co_return unexpected(ready.error());
                }
                // a new key and its CSR
                // rules-lint: ok fixed: the key the manager made, its type's size
                std::unique_ptr<tls::detail::IdentityKey> k = std::make_unique<tls::detail::IdentityKey>();
                crypto::x509::certificate_request_template t;
                if (auto ip = net::ip_address::parse(name)) {
                    crypto::x509::ip_address a;
                    auto b = ip->bytes();
                    size_t from = ip->is_v4() ? 12 : 0;
                    a.size = uint8_t(16 - from);
                    for (size_t i = from; i < 16; ++i) {
                        a.bytes[i - from] = byte(b[i]);
                    }
                    t.ip_addresses.push_back(a);
                } else {
                    t.dns_names.push_back(name);
                    t.common_name = name;
                }
                optional<crypto::x509::certificate_request> csr;
                crypto::secret_bytes key_pem;
                switch (s->o.certificate_key) {
                    case key_algorithm::es384: {
                        auto key = crypto::p384::private_key::generate();
                        csr = crypto::x509::create_certificate_request(t, key).value();   // a key of the module's: no failure
                        key_pem = key.to_pem().into_bytes();
                        break;
                    }
                    case key_algorithm::eddsa: {
                        auto key = crypto::ed25519::private_key::generate();
                        csr = crypto::x509::create_certificate_request(t, key).value();   // a key of the module's: no failure
                        key_pem = key.to_pem().into_bytes();
                        break;
                    }
                    case key_algorithm::rs256: {
                        auto key = crypto::rsa::private_key::generate(2048);
                        csr = crypto::x509::create_certificate_request(t, key).value();   // a key of the module's: no failure
                        key_pem = key.to_pem().into_bytes();
                        break;
                    }
                    default: {
                        auto key = crypto::p256::private_key::generate();
                        csr = crypto::x509::create_certificate_request(t, key).value();   // a key of the module's: no failure
                        key_pem = key.to_pem().into_bytes();
                        break;
                    }
                }
                auto fin = co_await c->async_finalize(*ready, *csr);
                if (!fin) {
                    co_return unexpected(fin.error());
                }
                auto chain = co_await c->async_certificate(fin->certificate);
                if (!chain) {
                    co_return unexpected(chain.error());
                }
                auto id = tls::identity::from_pem(chain->pem, span<const byte>(key_pem));
                if (!id) {
                    co_return unexpected(id.error());
                }
                if (!s->o.cache.empty()) {
                    string dir = s->o.cache;
                    auto m = co_await async::spawn_blocking([dir] { return io::mkdir_all(dir, io::permissions(0700)); });
                    if (m) {
                        // rules-lint: ok fixed: one secret_bytes object, its block the zeroing form (3.6 b)
                        auto key = std::make_unique<const crypto::secret_bytes>(std::move(key_pem));
                        (void)co_await write_private(cache_file(*s, name), std::move(key), chain->pem);   // a cache that cannot be written leaves the certificate in memory
                    }
                }
                co_return *id;
            }
            co_return unexpected(last ? *last : acme_error(errc::no_challenge, op, string::concat(name, ": no challenge of the types the manager solves")));
        }

        int64_t random_point(int64_t start, int64_t end) noexcept {
            if (end <= start) {
                return start;
            }
            auto r = crypto::random::bytes(8);
            uint64_t v = 0;
            for (auto b : r) {
                v = v << 8 | uint64_t(b);
            }
            return start + int64_t(v % uint64_t(end - start));
        }

        void keep_identity(tracked_ptr<ManagerState> s, const string& name, const tls::identity& id, bool hand_out) {
            const auto& leaf = id.certificates()[0];
            optional<tls::identity> replaced;
            {
                std::lock_guard<std::mutex> g(s->lock);
                auto& e = s->certs[name];
                if (hand_out) {
                    tls::detail::hand_out_identity(id);   // under the lock: marked before a replacement can retire it
                }
                if (e.identity && &tls::detail::IdentityAccess::state(*e.identity) != &tls::detail::IdentityAccess::state(id)) {
                    replaced = e.identity;
                }
                e.identity = id;
                e.not_before = leaf.not_before().unix_seconds();
                e.not_after = leaf.not_after().unix_seconds();
                e.kept = time::now().unix_seconds();
                e.error.reset();
                e.backoff = duration::zero();
                ++e.generation;
            }
            if (replaced) {
                // closed now where no handshake that chose it is under way,
                // else by the end of the last of them; never one the
                // program was given (DESIGN 1145)
                tls::detail::retire_identity(*replaced);
            }
            schedule_renewal(s, name);
        }

        async::task<expected<tls::identity, io::error>> co_identity(tracked_ptr<ManagerState> s, string name, bool hand_out) noexcept {
            for (;;) {
                optional<async::event> wait;
                {
                    std::lock_guard<std::mutex> g(s->lock);
                    auto& e = s->certs[name];
                    const int64_t now = time::now().unix_seconds();
                    // in memory: one the cache gave (its notBefore within
                    // CacheClockSkew), or the CA's just issued, served though
                    // its notBefore be ahead of this clock (another order
                    // would bring the same)
                    if (e.identity && now < e.not_after) {
                        if (hand_out) {
                            tls::detail::hand_out_identity(*e.identity);   // the program's from now on (DESIGN 1145)
                        }
                        co_return *e.identity;
                    }
                    if (e.pending) {
                        wait = e.pending;
                    } else if (e.error && sgcl::clock::now() < e.retry_at) {
                        co_return unexpected(*e.error);
                    } else if (s->closed.load()) {
                        co_return unexpected(io::error(io::errc::closed, "acme obtain", name));
                    } else {
                        e.pending = async::event();
                    }
                }
                if (wait) {
                    co_await *wait;
                    std::lock_guard<std::mutex> g(s->lock);
                    auto& e = s->certs[name];
                    if (e.identity && time::now().unix_seconds() < e.not_after) {
                        if (hand_out) {
                            tls::detail::hand_out_identity(*e.identity);
                        }
                        co_return *e.identity;
                    }
                    if (e.error) {
                        co_return unexpected(*e.error);
                    }
                    continue;
                }
                // this caller's attempt: the cache first
                optional<tls::identity> got;
                if (!s->o.cache.empty()) {
                    auto file = co_await read_private(cache_file(*s, name));
                    if (file) {
                        auto id = identity_of_file(**file);
                        // taken while it is valid: one past two thirds of its
                        // life is served while its renewal runs in the
                        // background (keep_identity schedules it, at once), so
                        // a CA down or limiting does not fail the handshakes
                        // a valid certificate can answer (net-mail-cloud 13);
                        // one not valid yet, its notBefore past the clocks'
                        // allowance (CacheClockSkew), is obtained again as an
                        // expired one
                        if (id) {
                            const auto& leaf = id->certificates()[0];
                            const int64_t now = time::now().unix_seconds();
                            if (leaf.not_before().unix_seconds() <= now + CacheClockSkew && now < leaf.not_after().unix_seconds()) {
                                got = *id;
                            }
                        }
                    }
                }
                expected<tls::identity, io::error> r = got ? expected<tls::identity, io::error>(*got) : co_await co_obtain(s, name, string());
                if (r) {
                    keep_identity(s, name, *r, hand_out);
                }
                std::lock_guard<std::mutex> g(s->lock);
                auto& e = s->certs[name];
                if (!r) {
                    e.error = r.error();
                    e.backoff = e.backoff == duration::zero() ? duration(60 * second) : (e.backoff * 2 > duration(24 * hour) ? duration(24 * hour) : e.backoff * 2);
                    e.retry_at = sgcl::clock::now() + e.backoff;
                }
                auto ev = *e.pending;
                e.pending.reset();
                ev.set();
                co_return r;
            }
        }

        async::task<bool> pause_until(tracked_ptr<ManagerState> s, int64_t unix_seconds) noexcept {
            int64_t now = time::now().unix_seconds();
            if (unix_seconds <= now) {
                co_return !s->closed.load();
            }
            bool stopped = false;
            auto token = s->stop.token();
            co_await async::select(token.on_stop([&] { stopped = true; }), async::timeout(duration((unix_seconds - now) * second), [] {}));
            co_return !stopped && !s->closed.load();
        }

        async::task<> co_renew(tracked_ptr<ManagerState> s, string name, uint64_t generation) noexcept {
            duration backoff = 60 * second;
            for (;;) {
                optional<tls::identity> id;
                int64_t kept = 0;
                {
                    std::lock_guard<std::mutex> g(s->lock);
                    auto& e = s->certs[name];
                    if (e.generation != generation || !e.identity) {
                        co_return;
                    }
                    id = e.identity;
                    kept = e.kept;
                }
                const auto& leaf = id->certificates()[0];
                const int64_t nb = leaf.not_before().unix_seconds(), na = leaf.not_after().unix_seconds();
                int64_t when = nb + (na - nb) * 2 / 3;
                int64_t ask_again = 0;
                string replaces;
                if (s->o.renew_before > duration::zero()) {
                    // the program's own point, where it lies after the
                    // moment the certificate was kept (whole seconds); one
                    // at or before it would be due at once, and so would
                    // every new certificate after it: a span of at least
                    // the lifetime (duration::max() included), one whose
                    // point the CA's backdating of notBefore puts before
                    // the certificate came, a cached certificate past its
                    // point. The point is then the two thirds above, never
                    // the CA's window (the option says the program chose
                    // its own). The lifetime is compared as well, for a
                    // notBefore after the kept moment (a CA's clock ahead)
                    const int64_t before = whole_seconds(s->o.renew_before);
                    if (before < na - nb && na - before > kept) {
                        when = na - before;
                    }
                } else if (auto c = co_await co_manager_client(s)) {
                    auto info = co_await c->async_renewal_info(leaf);
                    if (info) {
                        when = random_point(info->start.unix_seconds(), info->end.unix_seconds());
                        if (info->retry_after > duration::zero()) {
                            ask_again = time::now().unix_seconds() + whole_seconds(info->retry_after);
                        }
                        if (auto rid = client::renewal_id(leaf)) {
                            replaces = *rid;
                        }
                    }
                }
                if (ask_again && ask_again < when) {
                    if (!co_await pause_until(s, ask_again)) {
                        co_return;
                    }
                    continue;   // the window asked for again
                }
                if (!co_await pause_until(s, when)) {
                    co_return;
                }
                {
                    std::lock_guard<std::mutex> g(s->lock);
                    if (s->certs[name].generation != generation) {
                        co_return;
                    }
                }
                auto r = co_await co_obtain(s, name, replaces);
                if (r) {
                    keep_identity(s, name, *r);   // a new generation: this loop ends
                    co_return;
                }
                {
                    std::lock_guard<std::mutex> g(s->lock);
                    s->certs[name].error = r.error();
                }
                if (!co_await pause_until(s, time::now().unix_seconds() + whole_seconds(backoff))) {
                    co_return;
                }
                backoff = backoff * 2 > duration(24 * hour) ? duration(24 * hour) : backoff * 2;
            }
        }

        void schedule_renewal(tracked_ptr<ManagerState> s, string name) {
            uint64_t generation;
            {
                std::lock_guard<std::mutex> g(s->lock);
                generation = s->certs[name].generation;
            }
            if (s->closed.load()) {
                return;
            }
            async::go(co_renew(s, std::move(name), generation));
        }

        async::task<expected<tls::identity, io::error>> co_hello(tracked_ptr<ManagerState> s, tls::client_hello h) noexcept {
            // the CA's hello of tls-alpn-01: acme-tls/1 alone
            if (h.alpn.size() == 1 && h.alpn[0] == "acme-tls/1") {
                std::lock_guard<std::mutex> g(s->lock);
                auto it = s->alpn_identities.find(normalized(h.server_name));
                if (it == s->alpn_identities.end()) {
                    co_return unexpected(acme_error(errc::tls, "acme tls-alpn-01", string::concat("no challenge for ", h.server_name)));
                }
                co_return *it->second;
            }
            string host = h.server_name.empty() ? s->o.default_name : h.server_name;
            if (host.empty()) {
                co_return unexpected(acme_error(errc::host_not_allowed, "acme", string("a hello without a server name")));
            }
            auto name = certificate_name(*s, host);
            if (!name) {
                co_return unexpected(acme_error(errc::host_not_allowed, "acme", host));
            }
            co_return co_await co_identity(s, *name);
        }

        vector<string> normalized_names(const vector<string>& names) {
            vector<string> out;
            for (auto& n : names) {
                out.push_back(normalized(n));
            }
            return out;
        }
    }

    manager::manager(const vector<string>& names, const options& o)
    : _s(make_tracked<detail::ManagerState>()) {
        _s->o = o;
        _s->names = detail::normalized_names(names);
    }

    tls::config manager::tls_config() const {
        tls::config c;
        c.alpn = {string("h2"), string("http/1.1"), string("acme-tls/1")};
        tracked_ptr<detail::ManagerState> s = _s;
        c.identity_for = [s](const tls::client_hello& h) {
            return detail::co_hello(s, h);
        };
        // The first handshake for a name waits for its order (DESIGN 1244,
        // round 1): an order waits three times, each within the client's
        // poll_timeout (the authorization, the order ready, the order valid
        // after its finalize), and a name takes one order a challenge type
        // of options::challenges (at least one: a wildcard's dns-01 when the
        // list is empty): 3 × the types × poll_timeout, 6 × and 18 min with
        // the defaults (tls-alpn-01, then http-01). The requests between the
        // waits are not counted (the client's http timeout bounds them where
        // the program sets it); a handshake past the bound fails while the
        // order goes on and serves the next handshake
        const int64_t orders = std::max<int64_t>(1, int64_t(s->o.challenges.size()));
        c.identity_for_timeout = 3 * orders * s->o.client.poll_timeout;
        return c;
    }

    auto manager::http_handler() const -> function<void(http::request, http::response_writer)> {
        tracked_ptr<detail::ManagerState> s = _s;
        return [s](http::request req, http::response_writer w) {
            std::string_view path = req.url().path().as_string_view();
            constexpr std::string_view prefix = "/.well-known/acme-challenge/";
            if (path.substr(0, prefix.size()) == prefix) {
                string token(path.substr(prefix.size()));
                string ka;
                {
                    std::lock_guard<std::mutex> g(s->lock);
                    auto it = s->http_tokens.find(token);
                    if (it != s->http_tokens.end()) {
                        ka = it->second;
                    }
                }
                if (ka.empty()) {
                    w.error(404);
                    return;
                }
                w.set_header(string("Content-Type"), string("text/plain"));
                w.write(ka);
                return;
            }
            if (req.method() != "GET" && req.method() != "HEAD") {
                w.error(400, string("Use HTTPS"));
                return;
            }
            // to https on the default port, the path and the query kept
            auto u = req.url();
            string q = u.query();
            string h = u.hostname();
            if (h.as_string_view().find(':') != std::string_view::npos) {
                h = string::concat("[", h, "]");
            }
            string target = string::concat("https://", h, u.path(), q.empty() ? string() : string::concat("?", q));
            w.redirect(target, 302);
        };
    }

    async::task<expected<tls::identity, io::error>> manager::async_certificate(string name) const noexcept {
        tracked_ptr<detail::ManagerState> s = _s;
        return [](tracked_ptr<detail::ManagerState> s, string name) -> async::task<expected<tls::identity, io::error>> {
            auto n = detail::certificate_name(*s, name);
            if (!n) {
                co_return unexpected(detail::acme_error(errc::host_not_allowed, "acme", name));
            }
            co_return co_await detail::co_identity(s, *n, true);   // the program's: never closed by the manager (DESIGN 1145)
        }(s, std::move(name));
    }

    void manager::close() const {
        _s->closed.store(true);
        _s->stop.request_stop();
        // the options' secrets zeroed under the lock the account's making
        // reads them under (RULES 3.17): the client's credentials, with the
        // pool's spaces answered with them, and the external account's MAC
        // key; and the HTTP credentials of the ACME client made from them
        std::lock_guard<std::mutex> g(_s->lock);
        if (_s->o.client.http.credentials) {
            http::detail::drop_spaces_of(*http::detail::ClientAccess::pool(_s->o.client.http), *_s->o.client.http.credentials);
        }
        _s->o.client.http.credentials.reset();
        if (_s->o.external_account) {
            _s->o.external_account->hmac_key.clear();
        }
        if (_s->acme) {
            detail::close_http_settings(*sgcl::detail::HandleWord::word(*_s->acme));
        }
        // the account's key the manager made or read itself; one of the
        // options stays the program's
        if (_s->own_key) {
            _s->own_key->close();
        }
    }
}

namespace sgcl::inline v1::net::acme {
    expected<tls::identity, io::error> manager::certificate(const string& name) const {
        return async_certificate(name).wait();
    }

    expected<acme::client, io::error> manager::client() const {
        return async_client().wait();
    }

    async::task<expected<acme::client, io::error>> manager::async_client() const noexcept {
        return detail::co_manager_client(_s);
    }
}
