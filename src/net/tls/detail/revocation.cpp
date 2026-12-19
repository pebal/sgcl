//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/tls/detail/revocation.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/crypto/x509_revocation.h>
#include <sgcl/io/error.h>
#include <sgcl/net/error.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/url.h>
#include <sgcl/time/datetime.h>
#include <src/net/http/detail/parser.h>
#include <src/net/http/detail/wire.h>
#include <src/net/tls/detail/revocation.h>
#include <src/net/http/detail/wire_state.h>
#include <src/net/tls/detail/revocation_state.h>
#include <src/net/detail/url_text.h>
#include <src/net/tls/detail/types.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::net::tls::detail {
    const tracked_ptr<RevocationCacheState>& process_revocation_cache() {
        static const root_ptr<RevocationCacheState>* cache = new root_ptr<RevocationCacheState>(make_tracked<RevocationCacheState>(1024));
        return cache->ptr();
    }

    async::task<expected<vector<byte>, io::error>> http_fetch(string address, vector<byte> post, time_point deadline, size_t limit) noexcept {
        auto u = net::url::parse(address);
        if (!u) {
            co_return unexpected(u.error());
        }
        if (u->scheme() != "http") {
            co_return unexpected(net::detail::net_error(net::errc::unsupported_scheme, "revocation", net::detail::url_in_message(*u)));
        }
        const auto left = deadline - sgcl::clock::now();
        if (left <= time_point::duration::zero()) {
            co_return unexpected(io::error(std::make_error_code(std::errc::timed_out), "revocation", net::detail::url_in_message(*u)));
        }
        // rules-lint: ok a responder's host from a certificate's URL; the waits end at the online checks' deadline (config::revocation_timeout, 5 s, at most the handshake's;
        // src/net/tls_state.h)
        std::string host(u->hostname().as_string_view());
        // rules-lint: ok a target from a certificate's URL; the waits end at the online checks' deadline (config::revocation_timeout, 5 s, at most the handshake's;
        // src/net/tls_state.h)
        std::string target = host.find(':') != std::string::npos ? "[" + host + "]" : host;
        target += ":" + std::to_string(u->effective_port());
        auto c = co_await net::tcp::async_connect(string(target), duration(left));
        if (!c) {
            co_return unexpected(c.error());
        }
        c->set_deadline(deadline);
        // rules-lint: ok a request head with a certificate's URL; the waits end at the online checks' deadline (config::revocation_timeout, 5 s, at most the handshake's;
        // src/net/tls_state.h)
        std::string head = std::string(post.empty() ? "GET " : "POST ") + std::string(u->request_target().as_string_view()) + " HTTP/1.1\r\nHost: " + std::string(u->host().as_string_view())
                         + "\r\nUser-Agent: sgcl\r\nAccept: */*\r\nConnection: close\r\n";
        if (!post.empty()) {
            head += "Content-Type: application/ocsp-request\r\nContent-Length: " + std::to_string(post.size()) + "\r\n";
        }
        head += "\r\n";
        string request(head);
        if (auto w = co_await c->async_write(request); !w) {
            (void)c->close();
            co_return unexpected(w.error());
        }
        if (!post.empty()) {
            if (auto w = co_await c->async_write(post.as_slice()); !w) {
                (void)c->close();
                co_return unexpected(w.error());
            }
        }
        tracked_ptr<net::http::detail::Wire> wire = make_tracked<net::http::detail::Wire>(*c);
        auto got = co_await wire->read_head(16384);
        if (!got || !*got) {
            (void)c->close();
            co_return unexpected(got ? io::error(io::errc::unexpected_eof, "revocation", net::detail::url_in_message(*u)) : got.error());
        }
        net::http::detail::StatusLine line;
        net::http::headers h;
        net::http::detail::BodyFraming framing;
        if (net::http::detail::parse_response_head(**got, line, h) != 0 || !net::http::detail::response_framing(h, line.status, false, framing)) {
            (void)c->close();
            co_return unexpected(net::detail::net_error(net::errc::malformed_response, "revocation", net::detail::url_in_message(*u)));
        }
        if (line.status != 200) {
            (void)c->close();
            co_return unexpected(net::detail::net_error(net::errc::http_status, "revocation", string(std::string(address.as_string_view()) + " answered " + std::to_string(line.status))));
        }
        net::http::detail::Body body(wire, framing, limit, true);
        auto all = co_await body.read_everything();
        (void)c->close();
        co_return all;
    }

    async::task<optional<crypto::x509::revocation_status>> co_ocsp_online(crypto::x509::certificate c, crypto::x509::certificate issuer, tracked_ptr<RevocationCacheState> cache,
                                                                                    time_point deadline) noexcept {
        const int64_t now = time::now().unix_seconds();
        const string key = ocsp_cache_key(c, issuer);
        if (auto hit = cache->find(key, now)) {
            co_return hit->status;
        }
        for (const auto& server : c.ocsp_servers()) {
            if (sgcl::clock::now() >= deadline) {
                break;
            }
            auto req = crypto::x509::ocsp_request::make(c, issuer);
            if (!req) {
                co_return nullopt;
            }
            // GET when its URL is short enough to be cached on the way (RFC
            // 5019 §5), else POST
            string get = req->url(server);
            vector<byte> post;
            if (get.size() > 255) {
                post = vector<byte>(req->raw().data(), req->raw().data() + req->raw().size());
            }
            auto body = co_await http_fetch(post.empty() ? get : server, post, deadline, MaxOcspFetch);
            if (!body) {
                continue;
            }
            auto resp = crypto::x509::ocsp_response::parse(body->as_slice());
            if (!resp) {
                continue;
            }
            auto single = resp->verify(c, issuer);
            if (!single || single->status == crypto::x509::revocation_status::unknown) {
                continue;
            }
            RevocationCacheState::Entry e;
            e.key = key;
            e.status = single->status;
            e.expires = single->next_update ? single->next_update->unix_seconds() : now + 3600;
            cache->put(e);
            co_return single->status;
        }
        co_return nullopt;
    }

    async::task<optional<crypto::x509::revocation_status>> co_crl_online(crypto::x509::certificate c, crypto::x509::certificate issuer, tracked_ptr<RevocationCacheState> cache,
                                                                                   time_point deadline) noexcept {
        const int64_t now = time::now().unix_seconds();
        for (const auto& point : c.crl_distribution_points()) {
            if (sgcl::clock::now() >= deadline) {
                break;
            }
            const string key = "crl:" + point;
            optional<crypto::x509::revocation_list> crl;
            if (auto hit = cache->find(key, now)) {
                crl = hit->crl;
            } else {
                auto body = co_await http_fetch(point, vector<byte>(), deadline, MaxCrlFetch);
                if (!body) {
                    continue;
                }
                auto parsed = crypto::x509::revocation_list::parse(body->as_slice());
                if (!parsed) {
                    // a CRL served as PEM
                    const char* p = reinterpret_cast<const char*>(body->data());
                    parsed = crypto::x509::revocation_list::from_pem(string(std::string(p, body->size())));
                }
                if (!parsed) {
                    continue;
                }
                crl = *parsed;
                RevocationCacheState::Entry e;
                e.key = key;
                e.crl = crl;
                auto next = crl->next_update();
                e.expires = next ? next->unix_seconds() : now + 3600;
                cache->put(e);
            }
            auto s = crl->status_of(c, issuer);
            if (s) {
                co_return *s;
            }
        }
        co_return nullopt;
    }

    optional<crypto::x509::revocation_status> crl_offline(const crypto::x509::certificate& c, const crypto::x509::certificate& issuer,
                                                                 const vector<crypto::x509::revocation_list>& crls) noexcept {
        for (const auto& base : crls) {
            if (base.is_delta()) {
                continue;
            }
            for (const auto& delta : crls) {
                if (delta.is_delta()) {
                    if (auto s = base.status_of(c, issuer, delta)) {
                        return *s;
                    }
                }
            }
            if (auto s = base.status_of(c, issuer)) {
                return *s;
            }
        }
        return nullopt;
    }

    async::task<RevocationOutcome> co_check_revocation(RevocationCheck in) noexcept {
        using crypto::x509::revocation_status;
        RevocationOutcome out;
        if (in.mode == RevocationMode::off) {
            co_return out;
        }
        if (in.chain.size() < 2) {
            out.status = revocation_status::good;   // a root alone: nothing to revoke
            co_return out;
        }
        const bool online = in.mode == RevocationMode::soft_fail || in.mode == RevocationMode::hard_fail;
        for (size_t i = 0; i + 1 < in.chain.size(); ++i) {
            const auto& c = in.chain[i];
            const auto& issuer = in.chain[i + 1];
            optional<revocation_status> status;
            RevocationSource source = RevocationSource::none;
            if (i == 0) {
                bool stapled = false;
                // a staple verified before, for this leaf of this issuer and
                // not past its nextUpdate: kept in the cache by its bytes, so a
                // server's staple costs its signatures once, not every
                // handshake (the same answer, signed once by its responder)
                string staple_key;
                if (!in.staple.empty()) {
                    crypto::sha256 h;
                    h.update(in.staple.as_slice());
                    h.update(c.raw());
                    h.update(issuer.raw());
                    staple_key = string("staple:" + hex_of(h.value()));
                    if (auto hit = in.cache->find(staple_key, time::now().unix_seconds())) {
                        stapled = true;
                        if (hit->status != revocation_status::unknown) {
                            status = hit->status;
                            source = RevocationSource::staple;
                        }
                    }
                }
                if (!in.staple.empty() && !stapled) {
                    auto resp = crypto::x509::ocsp_response::parse(in.staple.as_slice());
                    if (!resp) {
                        co_return revocation_failure(AlertDescription::bad_certificate_status_response, crypto::x509::reason::revocation_unknown,
                                                     "the stapled OCSP response does not parse: " + std::string(resp.error().message().as_string_view()));
                    }
                    auto single = resp->verify(c, issuer);
                    if (!single) {
                        co_return revocation_failure(AlertDescription::bad_certificate_status_response, crypto::x509::reason::revocation_unknown,
                                                     "the stapled OCSP response does not verify: " + std::string(single.error().message().as_string_view()));
                    }
                    stapled = true;
                    if (single->status != revocation_status::unknown) {
                        status = single->status;
                        source = RevocationSource::staple;
                    }
                    RevocationCacheState::Entry e;
                    e.key = staple_key;
                    e.status = single->status;
                    // until its nextUpdate and the skew verify allows, or the
                    // age verify takes for a response without one
                    e.expires = (single->next_update ? single->next_update->unix_seconds() : single->this_update.unix_seconds() + 7 * 86400) + 300;
                    in.cache->put(e);
                }
                if (c.must_staple() && !stapled) {
                    co_return revocation_failure(AlertDescription::bad_certificate_status_response, crypto::x509::reason::revocation_unknown,
                                                 "the certificate " + describe_certificate(c) + " requires an OCSP staple (Must-Staple, RFC 7633) and none came");
                }
            }
            if (!status && !in.crls.empty()) {
                if ((status = crl_offline(c, issuer, in.crls))) {
                    source = RevocationSource::crl;
                }
            }
            if (!status && online) {
                if ((status = co_await co_ocsp_online(c, issuer, in.cache, in.deadline))) {
                    source = RevocationSource::ocsp;
                } else if (in.fetch_crls && (status = co_await co_crl_online(c, issuer, in.cache, in.deadline))) {
                    source = RevocationSource::crl;
                }
            }
            if (status == revocation_status::revoked) {
                co_return revocation_failure(AlertDescription::certificate_revoked, crypto::x509::reason::revoked, "the certificate " + describe_certificate(c) + " is revoked");
            }
            if (!status && in.mode == RevocationMode::hard_fail) {
                co_return revocation_failure(AlertDescription::certificate_unknown, crypto::x509::reason::revocation_unknown,
                                             "the revocation status of the certificate " + describe_certificate(c) + " could not be established");
            }
            if (i == 0) {
                out.status = status ? *status : revocation_status::unknown;
                out.source = source;
            }
        }
        co_return out;
    }

    async::task<optional<FetchedStaple>> co_fetch_staple(crypto::x509::certificate leaf, crypto::x509::certificate issuer, time_point deadline) noexcept {
        for (const auto& server : leaf.ocsp_servers()) {
            auto req = crypto::x509::ocsp_request::make(leaf, issuer);
            if (!req) {
                co_return nullopt;
            }
            string get = req->url(server);
            vector<byte> post;
            if (get.size() > 255) {
                post = vector<byte>(req->raw().data(), req->raw().data() + req->raw().size());
            }
            auto body = co_await http_fetch(post.empty() ? get : server, post, deadline, MaxOcspFetch);
            if (!body) {
                continue;
            }
            auto resp = crypto::x509::ocsp_response::parse(body->as_slice());
            if (!resp) {
                continue;
            }
            auto single = resp->verify(leaf, issuer);
            if (!single) {
                continue;
            }
            FetchedStaple f;
            f.der = std::move(*body);
            f.this_update = single->this_update.unix_seconds();
            f.next_update = single->next_update ? single->next_update->unix_seconds() : 0;
            co_return f;
        }
        co_return nullopt;
    }
}
