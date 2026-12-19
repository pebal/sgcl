//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// webhook.h: Standard Webhooks 1.0.0 (the spec's "Signature scheme",
// "Webhook headers", "Verifying signatures")
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/error.h>
#include <sgcl/encoding/json.h>
#include <sgcl/io/error.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/server.h>
#include <sgcl/net/http/status.h>
#include <sgcl/net/http/webhook.h>
#include <sgcl/net/http/problem.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/hmac.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/uuid.h>
#include <sgcl/time/datetime.h>
#include <src/net/detail/secret_base64.h>
#include <src/net/http/detail/wire.h>
#include <src/net/http/request_state.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::http::webhook {
    namespace detail {
        inline constexpr size_t SignaturesMax = 16;
        inline constexpr size_t SignatureEntryMax = 1024;
        inline constexpr size_t SignatureFieldMax = 16384;

        // What a verifier keeps of its options: the keys of the secrets,
        // decoded once (the secrets themselves are not kept: the state holds
        // one form of each, DESIGN 769), the public keys, the tolerance and
        // the instant
        struct VerifierState {
            // rules-lint: ok whole-life use (DESIGN 759 point 3): the verifier checks every delivery with the secrets until it goes;
            // each secret_bytes zeroes itself then
            // plain: the secrets' bytes, zeroed by their holder (RULES 3.17), the program's few (DESIGN 886)
            std::vector<crypto::secret_bytes> keys;   // the secrets' bytes, decoded once, in storage zeroed when it goes
            vector<crypto::ed25519::public_key> public_keys;
            duration tolerance;
            optional<time::datetime> at;
        };

        // The key of a secret: the base64 after "whsec_" (or of the whole
        // text), else the text's own bytes; read from the secret where it
        // lies, decoded into storage zeroed when it goes
        crypto::secret_bytes secret_bytes(const crypto::secret_text& secret) {
            std::string_view s = secret.as_string_view();
            if (s.starts_with("whsec_")) {
                s.remove_prefix(6);
            }
            // through the constant-time coder (DESIGN 1582): the secret's characters index no table
            crypto::secret_bytes out;
            if (net::detail::decode_base64_secret(s, out) && out.size() != 0) {
                return out;
            }
            return secret.bytes().clone();
        }

        SGCL_INLINE_HOT span<const byte> bytes_of(std::string_view s) noexcept {
            return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
        }

        // HMAC-SHA256 of "id.timestamp.body", the parts fed in turn (no copy
        // of the body)
        array<byte, 32> mac(span<const byte> key, std::string_view id, std::string_view ts, span<const byte> body) noexcept {
            crypto::hmac<crypto::sha256> h(key);
            h.update(bytes_of(id));
            h.update(bytes_of("."));
            h.update(bytes_of(ts));
            h.update(bytes_of("."));
            h.update(body);
            return h.digest();
        }

        // The signed text for Ed25519: one copy, the signature's input
        vector<byte> signed_text(std::string_view id, std::string_view ts, span<const byte> body) {
            vector<byte> out;
            out.reserve(id.size() + ts.size() + 2 + body.size());
            out.insert(out.end(), bytes_of(id).begin(), bytes_of(id).end());
            out.push_back(byte('.'));
            out.insert(out.end(), bytes_of(ts).begin(), bytes_of(ts).end());
            out.push_back(byte('.'));
            out.insert(out.end(), body.begin(), body.end());
            return out;
        }

        string timestamp_text(time::datetime at) {
            return string(std::to_string(at.unix_seconds()));
        }

        void check_id(const string& id) {
            if (id.empty() || id.as_string_view().find('.') != std::string_view::npos) {
                throw invalid_argument("http::webhook::sign: an id is not empty and has no \".\"");
            }
        }

        http::headers made(const string& id, const string& ts, const string& signature) {
            http::headers h;
            h.set("webhook-id", id);
            h.set("webhook-timestamp", ts);
            h.set("webhook-signature", signature);
            return h;
        }

        expected<void, crypto::error> verify_with(const http::headers& h, span<const byte> body, const std::vector<crypto::secret_bytes>& secrets,
                                                  const vector<crypto::ed25519::public_key>& keys, duration tolerance, const optional<time::datetime>& at) {
            using net::http::detail::HeadersAccess;
            auto id = HeadersAccess::find(h, "webhook-id");
            auto ts = HeadersAccess::find(h, "webhook-timestamp");
            auto sig = HeadersAccess::find(h, "webhook-signature");
            if (!id || !ts || !sig) {
                return unexpected(crypto::error(crypto::errc::verification, string("a webhook-id, webhook-timestamp or webhook-signature field is missing")));
            }
            // an id of a "." is none sign() makes: the signed content
            // (id.timestamp.body) would read two ways
            if (id->empty() || id->find('.') != std::string_view::npos) {
                return unexpected(crypto::error(crypto::errc::verification, string("webhook-id is empty or holds a \".\"")));
            }
            // the timestamp: an integer of digits only (a sign, a space or a
            // fraction is no timestamp), at most 18 of them
            const std::string_view t = net::http::detail::trim_ows(*ts);
            if (t.empty() || t.size() > 18) {
                return unexpected(crypto::error(crypto::errc::verification, string("webhook-timestamp is no integer")));
            }
            int64_t seconds = 0;
            for (char c : t) {
                if (c < '0' || c > '9') {
                    return unexpected(crypto::error(crypto::errc::verification, string("webhook-timestamp is no integer")));
                }
                seconds = seconds * 10 + (c - '0');
            }
            if (sig->size() > SignatureFieldMax) {
                return unexpected(crypto::error(crypto::errc::verification, string("webhook-signature is too long")));
            }
            // the signatures first (an expired webhook with a forged
            // signature says "verification", not "expired"): the MACs made
            // once per secret, compared with each v1 entry
            vector<array<byte, 32>> macs;
            macs.reserve(secrets.size());
            for (auto& k : secrets) {
                macs.push_back(mac(k.as_span(), *id, t, body));
            }
            vector<byte> text;   // the Ed25519 input, made at the first v1a entry
            bool good = false;
            std::string_view list = *sig;
            size_t seen = 0;
            while (!list.empty() && seen < SignaturesMax && !good) {
                const size_t sp = list.find(' ');
                const std::string_view entry = list.substr(0, sp);
                list = sp == std::string_view::npos ? std::string_view() : list.substr(sp + 1);
                if (entry.empty()) {
                    continue;
                }
                ++seen;
                if (entry.size() > SignatureEntryMax) {
                    continue;
                }
                const size_t comma = entry.find(',');
                if (comma == std::string_view::npos) {
                    continue;
                }
                const std::string_view version = entry.substr(0, comma);
                const std::string_view value = entry.substr(comma + 1);
                byte raw[SignatureEntryMax];
                auto n = encoding::base64::standard.decode_to(span<byte>(raw, sizeof raw), std::string_view(value.data(), value.size()));
                if (!n) {
                    continue;
                }
                if (version == "v1" && *n == 32) {
                    for (auto& m : macs) {
                        // every MAC compared whole, whatever an earlier one gave
                        good |= crypto::constant_time::equal(span<const byte>(raw, 32), m.as_span());
                    }
                } else if (version == "v1a" && *n == 64 && !keys.empty()) {
                    if (text.empty()) {
                        text = signed_text(*id, t, body);
                    }
                    for (auto& k : keys) {
                        good = good || k.verify(text.as_slice(), span<const byte>(raw, 64));
                    }
                }
            }
            if (!good) {
                return unexpected(crypto::error(crypto::errc::verification, string("no signature of webhook-signature verifies")));
            }
            const int64_t now = (at ? *at : time::now()).unix_seconds();
            const int64_t tol = std::max<int64_t>(tolerance.nanoseconds() / 1000000000, 0);
            if (seconds < now - tol) {
                return unexpected(crypto::error(crypto::errc::expired, string("webhook-timestamp is past the tolerance")));
            }
            if (seconds > now + tol) {
                return unexpected(crypto::error(crypto::errc::not_yet_valid, string("webhook-timestamp is ahead of the tolerance")));
            }
            return {};
        }

        async::task<> run_verified(tracked_ptr<VerifierState> s, net::http::detail::Step next, request r, response_writer w) {
            auto& req = net::http::detail::RequestAccess::impl(r);
            vector<byte> body;
            if (req->body) {
                auto got = co_await r.async_bytes();
                if (!got) {
                    const http::problem p = http::problem::from(got.error());
                    w.problem(p.status, p);
                    co_return;
                }
                body = std::move(*got);
                req->body = make_tracked<net::http::detail::Body>(body.as_slice(), false);
            }
            auto ok = verify_with(req->fields, body.as_slice(), s->keys, s->public_keys, s->tolerance, s->at);
            if (!ok) {
                http::problem p;
                p.detail = ok.error().message();
                w.problem(status::unauthorized, p);
                co_return;
            }
            if (auto t = next(r, w)) {
                co_await *t;
            }
        }

        // The frame holds the secret_text, zeroed when the frame goes; the
        // secret is read by sign() alone
        async::task<expected<http::response, io::error>> send_webhook(client c, string url, crypto::secret_text secret, encoding::json payload) {
            const string body = payload.to_string();
            const string id = string::concat("msg_", encoding::uuid::v7().to_string());
            const http::headers h = sign(secret, id, time::now(), bytes_of(body.as_string_view()));
            request req(string("POST"), url);
            for (auto [name, value] : h) {
                req.set_header(name, value);
            }
            req.set_header(string("Content-Type"), string("application/json"));
            req.set_body(body);
            co_return co_await c.async_send(req);
        }
    }

    crypto::secret_text make_secret() {
        // the random bytes and the text made of them lie in secret_bytes:
        // the bytes zeroed as the call returns, the text handed over to the
        // secret_text without a copy; nothing of the secret lands in a string
        crypto::secret_bytes raw = crypto::random::secret(32);
        crypto::secret_bytes text(6 + net::detail::base64_secret_size(32));
        std::memcpy(text.as_span().data(), "whsec_", 6);
        (void)net::detail::encode_base64_secret(reinterpret_cast<char*>(text.as_span().data()) + 6, span<const byte>(raw));   // the constant-time coder (DESIGN 1582)
        return crypto::secret_text(std::move(text));
    }

    http::headers sign(const crypto::secret_text& secret, const string& id, time::datetime at, span<const byte> body) {
        detail::check_id(id);
        const string ts = detail::timestamp_text(at);
        const crypto::secret_bytes key = detail::secret_bytes(secret);
        const auto m = detail::mac(key.as_span(), id.as_string_view(), ts.as_string_view(), body);
        // rules-lint: ok K6: the signature, sent in a header
        return detail::made(id, ts, string::concat("v1,", encoding::base64::standard.encode(m.as_span())));
    }

    http::headers sign(const crypto::ed25519::private_key& key, const string& id, time::datetime at, span<const byte> body) {
        detail::check_id(id);
        const string ts = detail::timestamp_text(at);
        const vector<byte> text = detail::signed_text(id.as_string_view(), ts.as_string_view(), body);
        const auto s = key.sign(text.as_slice());
        // rules-lint: ok K6: the signature, sent in a header
        return detail::made(id, ts, string::concat("v1a,", encoding::base64::standard.encode(s.as_span())));
    }

    expected<void, crypto::error> verify(const http::headers& h, span<const byte> body, const verify_options& o) {
        std::vector<crypto::secret_bytes> keys;
        keys.reserve(o.secrets.size());
        for (auto& s : o.secrets) {
            keys.push_back(detail::secret_bytes(s));
        }
        return detail::verify_with(h, body, keys, o.keys, o.tolerance, o.at);
    }

    verifier::verifier(const verify_options& o)
    : _s(make_tracked<detail::VerifierState>()) {
        for (auto& s : o.secrets) {
            _s->keys.push_back(detail::secret_bytes(s));
        }
        _s->public_keys = o.keys;
        _s->tolerance = o.tolerance;
        _s->at = o.at;
    }

    auto verifier::_wrap(net::http::detail::Step next) const -> net::http::detail::Step {
        return [s = _s, next = std::move(next)](request& r, response_writer& w) -> optional<async::task<>> {
            return detail::run_verified(s, next, r, w);
        };
    }

    expected<http::response, io::error> send(const client& c, const string& url, const crypto::secret_text& secret, const encoding::json& payload) {
        return detail::send_webhook(c, url, secret.clone(), payload).wait();   // the coroutine's own copy, zeroed with its frame
    }

    async::task<expected<http::response, io::error>> async_send(client c, string url, crypto::secret_text secret, encoding::json payload) noexcept {
        return detail::send_webhook(std::move(c), std::move(url), std::move(secret), std::move(payload));
    }
}
