//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/sigv4.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>
#include <sgcl/net/error.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/url.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>

#include <sgcl/net/sigv4.h>
#include <src/core/detail/counted_memory.h>
#include <src/core/detail/string_builder.h>
#include <src/net/http/request_state.h>
#include <src/net/sigv4_state.h>
#include <src/net/detail/secret_base64.h>
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net::sigv4 {
    auto credentials::from_environment() -> optional<credentials> {
        const char* a = std::getenv("AWS_ACCESS_KEY_ID");
        const char* s = std::getenv("AWS_SECRET_ACCESS_KEY");
        if (!a || !s || !*a || !*s) {
            return nullopt;
        }
        credentials c;
        c.access_key = string(a);
        c.secret_key = crypto::secret_text(std::string_view(s));
        if (const char* t = std::getenv("AWS_SESSION_TOKEN")) {
            c.session_token = crypto::secret_text(std::string_view(t));
        }
        return c;
    }

    namespace detail {
        void uri_encode(std::string& out, std::string_view s, bool keep_slash) noexcept {
            static constexpr char Upper[] = "0123456789ABCDEF";
            for (unsigned char c : s) {
                if (unreserved(c) || (keep_slash && c == '/')) {
                    out += char(c);
                } else {
                    out += '%';
                    out += Upper[c >> 4];
                    out += Upper[c & 15];
                }
            }
        }

        std::string uri_encoded(std::string_view s, bool keep_slash) noexcept {
            std::string out;
            out.reserve(s.size() + s.size() / 4);
            uri_encode(out, s, keep_slash);
            return out;
        }

        std::string percent_decoded(std::string_view s) noexcept {
            std::string out;
            out.reserve(s.size());
            for (size_t i = 0; i < s.size(); ++i) {
                if (s[i] == '%' && i + 2 < s.size() && hex_value(s[i + 1]) >= 0 && hex_value(s[i + 2]) >= 0) {
                    out += char(hex_value(s[i + 1]) * 16 + hex_value(s[i + 2]));
                    i += 2;
                } else {
                    out += s[i];
                }
            }
            return out;
        }

        std::string canonical_uri(std::string_view path, std::string_view service) noexcept {
            if (path.empty()) {
                return "/";
            }
            if (service == "s3") {
                return uri_encoded(percent_decoded(path), true);
            }
            return uri_encoded(path, true);
        }

        std::string canonical_query(std::string_view query, std::string_view skip) noexcept {
            vector<pair<std::string, std::string>> pairs;
            size_t at = 0;
            while (at < query.size()) {
                size_t amp = query.find('&', at);
                std::string_view item = query.substr(at, amp == std::string_view::npos ? std::string_view::npos : amp - at);
                at = amp == std::string_view::npos ? query.size() : amp + 1;
                if (item.empty()) {
                    continue;
                }
                size_t eq = item.find('=');
                std::string name = percent_decoded(item.substr(0, eq));
                std::string value = eq == std::string_view::npos ? std::string() : percent_decoded(item.substr(eq + 1));
                if (!skip.empty() && name == skip) {
                    continue;
                }
                pairs.push_back({uri_encoded(name, false), uri_encoded(value, false)});
            }
            std::sort(pairs.begin(), pairs.end(), [](const auto& a, const auto& b) { return a.first != b.first ? a.first < b.first : a.second < b.second; });
            std::string out;
            for (size_t i = 0; i < pairs.size(); ++i) {
                if (i) {
                    out += '&';
                }
                out += pairs[i].first;
                out += '=';
                out += pairs[i].second;
            }
            return out;
        }

        std::string header_value(std::string_view v) noexcept {
            std::string out;
            bool space = false;
            for (char c : v) {
                bool w = c == ' ' || c == '\t' || c == '\r' || c == '\n';
                if (w) {
                    space = !out.empty();
                    continue;
                }
                if (space) {
                    out += ' ';
                    space = false;
                }
                out += c;
            }
            return out;
        }

        std::string lowered(std::string_view s) noexcept {
            std::string out(s);
            for (char& c : out) {
                c = char(c + (unsigned(c - 'A') < 26u) * 32);
            }
            return out;
        }

        std::string amz_time(int64_t t) noexcept {
            int64_t days = t >= 0 ? t / 86400 : (t - 86399) / 86400;
            int64_t secs = t - days * 86400;
            int64_t z = days + 719468;
            int64_t era = (z >= 0 ? z : z - 146096) / 146097;
            int64_t doe = z - era * 146097;
            int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
            int64_t y = yoe + era * 400;
            int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
            int64_t mp = (5 * doy + 2) / 153;
            int64_t d = doy - (153 * mp + 2) / 5 + 1;
            int64_t m = mp < 10 ? mp + 3 : mp - 9;
            y += m <= 2;
            char buf[32];
            std::snprintf(buf, sizeof buf, "%04d%02d%02dT%02d%02d%02dZ", int(y), int(m), int(d), int(secs / 3600), int(secs / 60 % 60), int(secs % 60));
            return buf;
        }

        optional<int64_t> amz_parse(std::string_view s) noexcept {
            if (s.size() != 16 || s[8] != 'T' || s[15] != 'Z') {
                return nullopt;
            }
            auto num = [&](size_t at, size_t n, int64_t& out) {
                out = 0;
                for (size_t i = at; i < at + n; ++i) {
                    if (s[i] < '0' || s[i] > '9') {
                        return false;
                    }
                    out = out * 10 + (s[i] - '0');
                }
                return true;
            };
            int64_t y, m, d, hh, mm, ss;
            if (!num(0, 4, y) || !num(4, 2, m) || !num(6, 2, d) || !num(9, 2, hh) || !num(11, 2, mm) || !num(13, 2, ss)) {
                return nullopt;
            }
            if (m < 1 || m > 12 || d < 1 || d > 31 || hh > 23 || mm > 59 || ss > 60) {
                return nullopt;
            }
            y -= m <= 2;
            int64_t era = (y >= 0 ? y : y - 399) / 400;
            int64_t yoe = y - era * 400;
            int64_t doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
            int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
            int64_t days = era * 146097 + doe - 719468;
            return days * 86400 + hh * 3600 + mm * 60 + ss;
        }

        namespace {
            // One step of the key chain: HMAC-SHA256 of data under key, as a
            // secret (the MAC's own array zeroed once copied in; 32 bytes, a
            // fixed width)
            crypto::secret<32> hmac_secret(span<const byte> key, std::string_view data) noexcept {
                auto mac = hmac(key, data);
                auto s = crypto::detail::SecretAccess::make<32>();
                std::memcpy(crypto::detail::SecretAccess::data(s), mac.data(), 32);
                crypto::detail::secure_zero(mac.data(), mac.size());
                return s;
            }
        }

        namespace {
            // The chain's first step: HMAC-SHA256 of the day under "AWS4" +
            // secret, which lies in a secret_bytes of this call alone (zeroed
            // when it goes, before the next step); the secret is read here,
            // through as_string_view(), and lands in no string
            crypto::secret<32> hmac_aws4(const crypto::secret_text& secret, std::string_view day) noexcept {
                const std::string_view text = secret.as_string_view();
                crypto::secret_bytes k0(4 + text.size());
                byte* p = k0.as_span().data();
                std::memcpy(p, "AWS4", 4);
                sgcl::detail::copy_bytes(p + 4, text.data(), text.size());
                return hmac_secret(span<const byte>(k0), day);
            }
        }

        // Every key of the chain is a secret<32>, zeroed as its scope ends;
        // "AWS4" + secret is zeroed as soon as the first step has read it
        crypto::secret<32> signing_key(const crypto::secret_text& secret, std::string_view day, std::string_view region, std::string_view service) noexcept {
            auto k1 = hmac_aws4(secret, day);
            auto k2 = hmac_secret(k1.bytes(), region);
            auto k3 = hmac_secret(k2.bytes(), service);
            return hmac_secret(k3.bytes(), "aws4_request");
        }

        std::string string_to_sign(std::string_view amz_date, std::string_view scope, std::string_view canonical) noexcept {
            std::string s = "AWS4-HMAC-SHA256\n";
            s += amz_date;
            s += '\n';
            s += scope;
            s += '\n';
            s += sha256_hex(canonical);
            return s;
        }

        optional<std::string> body_hash(const http::detail::RequestImpl& r) noexcept {
            using K = http::detail::RequestImpl::BodyKind;
            switch (r.body_kind) {
                case K::none: return sha256_hex(std::string_view());
                case K::text: return sha256_hex(r.text.as_string_view());
                case K::bytes: return sha256_hex(std::string_view(reinterpret_cast<const char*>(r.bytes.data()), r.bytes.size()));
                case K::held: return sha256_hex(std::string_view(reinterpret_cast<const char*>(r.held.data()), r.held.size()));
                default: return nullopt;
            }
        }
    }

    namespace detail {
        namespace {
            // A field's value as the canonical request writes it (header_value:
            // the white space at its ends dropped, each run inside one space),
            // counted and then written in place: the form a secret field's
            // value takes, straight into wiping storage (DESIGN 1347)
            size_t canonical_value_size(std::string_view v) noexcept {
                size_t n = 0;
                bool space = false;
                for (char c : v) {
                    if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                        space = n != 0;
                        continue;
                    }
                    n += space ? 2 : 1;
                    space = false;
                }
                return n;
            }

            byte* put_canonical_value(byte* at, std::string_view v) noexcept {
                bool space = false;
                bool any = false;
                for (char c : v) {
                    if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                        space = any;
                        continue;
                    }
                    if (space) {
                        *at++ = byte(' ');
                        space = false;
                    }
                    *at++ = byte(c);
                    any = true;
                }
                return at;
            }

            byte* put_text(byte* at, std::string_view v) noexcept {
                sgcl::detail::copy_bytes(at, v.data(), v.size());
                return at + v.size();
            }

            // A field sign signs: its name lower case, and its value, plain
            // (several fields of a name joined by ","), or the index of a
            // secret field's record, read in place (DESIGN 1347: never copied)
            inline constexpr size_t NoSecret = ~size_t(0);

            struct SignedField {
                std::string name;
                std::string value;
                size_t secret = NoSecret;
            };
        }
    }

    void sign(net::http::request& r, const credentials& c, const options& o) noexcept {
        auto& impl = *http::detail::RequestAccess::impl(r);
        if (!impl.url) {
            return;
        }
        const net::url& u = *impl.url;
        const int64_t now = detail::now_of(o.time);
        const std::string amz = detail::amz_time(now);
        const std::string day = amz.substr(0, 8);
        const bool s3 = o.service.as_string_view() == "s3";
        // the payload's hash
        std::string payload;
        string given = r.header("X-Amz-Content-Sha256");
        if (!given.empty()) {
            payload = std::string(given.as_string_view());
        } else if (o.unsigned_payload) {
            // rules-lint: ok no secret: payload is the body's SHA-256 in hex or UNSIGNED-PAYLOAD; the secret key goes only to
            // signing_key (credentials::secret_key, a secret_text, into a secret<32>)
            payload = std::string(unsigned_payload_hash);
        } else if (auto h = detail::body_hash(impl)) {
            payload = *h;
        } else {
            payload = std::string(unsigned_payload_hash);
        }
        r.set_header("X-Amz-Date", string(amz));
        if (s3 || !given.empty()) {
            r.set_header("X-Amz-Content-Sha256", string(payload));
        }
        if (!c.session_token.empty()) {
            // a secret field (DESIGN 1347): the token copied into the
            // request's own secret, never a field, signed from its record
            r.set_secret_header(string("X-Amz-Security-Token"), c.session_token);
        }
        r.headers().erase("Authorization");
        // the fields signed: their names lower case, sorted, values joined by
        // ","; a secret field signed from its record, a plain field of its
        // name left out as the wire leaves it out
        vector<detail::SignedField> fields;
        bool has_host = false;
        bool secret = false;
        for (auto f : r.headers()) {
            std::string n = detail::lowered(f.first.as_string_view());
            if (detail::unsignable(n) || http::detail::secret_field_of(impl.secret_fields, n)) {
                continue;
            }
            has_host |= n == "host";
            std::string v = detail::header_value(f.second.as_string_view());
            bool found = false;
            for (auto& x : fields) {
                if (x.name == n) {
                    x.value += ',';
                    x.value += v;
                    found = true;
                }
            }
            if (!found) {
                fields.push_back({n, v, detail::NoSecret});
            }
        }
        for (size_t i = 0; i < impl.secret_fields.size(); ++i) {
            std::string n = detail::lowered(impl.secret_fields[i].name.as_string_view());
            if (detail::unsignable(n)) {
                continue;
            }
            fields.push_back({n, std::string(), i});
            secret = true;
        }
        if (!has_host) {
            fields.push_back({std::string("host"), std::string(u.host().as_string_view()), detail::NoSecret});
        }
        std::sort(fields.begin(), fields.end(), [](const auto& a, const auto& b) { return a.name < b.name; });
        std::string scope = day + "/" + std::string(o.region.as_string_view()) + "/" + std::string(o.service.as_string_view()) + "/aws4_request";
        const std::string uri = detail::canonical_uri(u.path().as_string_view(), o.service.as_string_view());
        const std::string query = detail::canonical_query(u.query().as_string_view());
        auto key = detail::signing_key(c.secret_key, day, o.region.as_string_view(), o.service.as_string_view());
        std::string signed_headers;   // the canonical request's list of names: canonical_request's own without a secret
        std::string sig;
        if (!secret) {
            vector<std::string> names;
            for (auto& f : fields) {
                names.push_back(f.name);
            }
            auto value = [&](const std::string& n) -> const std::string& {
                for (auto& f : fields) {
                    if (f.name == n) {
                        return f.value;
                    }
                }
                return fields[0].value;
            };
            auto canon = detail::canonical_request(impl.method.as_string_view(), uri, query, names, value, payload);
            sig = detail::sign_string(key, detail::string_to_sign(amz, scope, canon.request));
            signed_headers = std::move(canon.signed_headers);
        } else {
            // a secret among the signed values: the canonical request written
            // once into wiping storage of its exact size, the values
            // canonicalized straight into it, hashed and zeroed (DESIGN 1347)
            for (auto& f : fields) {
                if (!signed_headers.empty()) {
                    signed_headers += ';';
                }
                signed_headers += f.name;
            }
            const std::string_view method = impl.method.as_string_view();
            size_t n = method.size() + 1 + uri.size() + 1 + query.size() + 1 + 1 + signed_headers.size() + 1 + payload.size();
            for (auto& f : fields) {
                n += f.name.size() + 1 + (f.secret != detail::NoSecret ? detail::canonical_value_size(impl.secret_fields[f.secret].value.as_string_view()) : f.value.size()) + 1;
            }
            crypto::secret_bytes canon(n);
            byte* at = canon.as_span().data();
            at = detail::put_text(at, method);
            *at++ = byte('\n');
            at = detail::put_text(at, uri);
            *at++ = byte('\n');
            at = detail::put_text(at, query);
            *at++ = byte('\n');
            for (auto& f : fields) {
                at = detail::put_text(at, f.name);
                *at++ = byte(':');
                at = f.secret != detail::NoSecret ? detail::put_canonical_value(at, impl.secret_fields[f.secret].value.as_string_view()) : detail::put_text(at, f.value);
                *at++ = byte('\n');
            }
            *at++ = byte('\n');
            at = detail::put_text(at, signed_headers);
            *at++ = byte('\n');
            at = detail::put_text(at, payload);
            assert(at == canon.as_span().data() + n);
            // rules-lint: ok K6: the string to sign (hashes and the scope), public
            sig = detail::sign_string(key, detail::string_to_sign(amz, scope, std::string_view(reinterpret_cast<const char*>(canon.as_span().data()), n)));
        }
        std::string auth = "AWS4-HMAC-SHA256 Credential=" + std::string(c.access_key.as_string_view()) + "/" + scope + ", SignedHeaders=" + signed_headers + ", Signature=" + sig;
        r.set_header("Authorization", string(auth));
    }

    namespace detail {
        // X-Amz-Expires is 1 to 604800 seconds; another is a mistake of the
        // program knowable before the call (RULES §4 "Errors", module
        // review D6: it was clamped without a word)
        void check_expires(duration expires, const char* who) {
            if (expires < second || expires > 168 * hour) {
                throw invalid_argument(std::string(who) + ": expires outside 1 s .. 7 days");
            }
        }
    }

    namespace detail {
        namespace {
            // The token's form in a query (uri_encode's), counted, written in
            // place and compared with a plain value without a text of it
            size_t uri_encoded_size(std::string_view s) noexcept {
                size_t n = 0;
                for (unsigned char c : s) {
                    n += unreserved(c) ? 1 : 3;
                }
                return n;
            }

            template<class Put>
            void uri_encode_each(std::string_view s, Put&& put) noexcept {
                static constexpr char Upper[] = "0123456789ABCDEF";
                for (unsigned char c : s) {
                    if (unreserved(c)) {
                        put(char(c));
                    } else {
                        put('%');
                        put(Upper[c >> 4]);
                        put(Upper[c & 15]);
                    }
                }
            }

            // Whether `plain` sorts before the encoded form of `s`, as
            // canonical_query's sort compares two encoded values (bytes as
            // unsigned char, as std::string's <)
            bool before_encoded(std::string_view plain, std::string_view s) noexcept {
                size_t i = 0;
                int order = 0;
                uri_encode_each(s, [&](char e) {
                    if (order != 0) {
                        return;
                    }
                    if (i == plain.size()) {
                        order = -1;   // plain is a prefix: shorter first
                        return;
                    }
                    const unsigned char a = static_cast<unsigned char>(plain[i++]);
                    const unsigned char b = static_cast<unsigned char>(e);
                    order = a < b ? -1 : a > b ? 1 : 0;
                });
                return order == 0 ? false : order < 0;
            }
        }
    }

    string presign(string_view method, const string& url, const credentials& c, duration expires, const options& o) {
        detail::check_expires(expires, "sigv4::presign");
        auto u = net::url::parse(url);
        if (!u) {
            return url;
        }
        const int64_t now = detail::now_of(o.time);
        const std::string amz = detail::amz_time(now);
        const std::string day = amz.substr(0, 8);
        const int64_t secs = expires.milliseconds() / 1000;   // 1 .. 604800, checked on entry
        std::string scope = day + "/" + std::string(o.region.as_string_view()) + "/" + std::string(o.service.as_string_view()) + "/aws4_request";
        std::string query(u->query().as_string_view());
        auto add = [&](std::string_view n, std::string_view v) {
            if (!query.empty()) {
                query += '&';
            }
            query += n;
            query += '=';
            detail::uri_encode(query, v, false);
        };
        add("X-Amz-Algorithm", "AWS4-HMAC-SHA256");
        add("X-Amz-Credential", std::string(c.access_key.as_string_view()) + "/" + scope);
        add("X-Amz-Date", amz);
        add("X-Amz-Expires", std::to_string(secs));
        vector<std::string> names;
        names.push_back("host");
        std::string host(u->host().as_string_view());
        auto key = detail::signing_key(c.secret_key, day, o.region.as_string_view(), o.service.as_string_view());
        const std::string uri = detail::canonical_uri(u->path().as_string_view(), o.service.as_string_view());
        if (c.session_token.empty()) {
            add("X-Amz-SignedHeaders", "host");
            auto value = [&](const std::string&) -> const std::string& { return host; };
            auto canon = detail::canonical_request(method, uri, detail::canonical_query(query), names, value, unsigned_payload_hash);
            std::string sig = detail::sign_string(key, detail::string_to_sign(amz, scope, canon.request));
            add("X-Amz-Signature", sig);
            std::string out = std::string(u->scheme().as_string_view()) + "://" + std::string(u->host().as_string_view()) + std::string(u->path().as_string_view()) + "?" + query;
            return string(out);
        }
        // With a session token (DESIGN 1347): the URL is the program's (the
        // token in its query, as the protocol sends it), but nothing on the
        // way to it keeps the token in a grown and freed block. Every text
        // without the token is made as above; the canonical query of the
        // rest, the token's pair put in its sorted place, goes into the
        // canonical request in wiping storage of its exact size, and the URL
        // is built once at its size, the token escaped straight into it
        const std::string_view token = c.session_token.as_string_view();
        constexpr std::string_view TokenName = "X-Amz-Security-Token";
        const std::string tail = "&X-Amz-SignedHeaders=host";
        const std::string rest = detail::canonical_query(query + tail);   // no token in it
        // the token's place among the sorted pairs: before the first pair
        // whose name sorts after its name, or of its name whose value sorts
        // after the token's (canonical_query's order)
        size_t place = rest.size();
        for (size_t at = 0; at < rest.size();) {
            const size_t amp = std::min(rest.find('&', at), rest.size());
            const std::string_view pair(rest.data() + at, amp - at);
            const size_t eq = std::min(pair.find('='), pair.size());
            const std::string_view name = pair.substr(0, eq);
            const std::string_view value = eq < pair.size() ? pair.substr(eq + 1) : std::string_view();
            if (name > TokenName || (name == TokenName && !detail::before_encoded(value, token))) {
                place = at;
                break;
            }
            at = amp + 1;
        }
        const size_t encoded = detail::uri_encoded_size(token);
        const size_t pair_size = TokenName.size() + 1 + encoded;
        const std::string head_line = "host:" + host + "\n\nhost\n";
        const size_t n = method.size() + 1 + uri.size() + 1 + rest.size() + (rest.empty() ? 0 : 1) + pair_size + 1 + head_line.size() + unsigned_payload_hash.size();
        std::string sig;
        {
            crypto::secret_bytes canon(n);
            byte* at = canon.as_span().data();
            auto put = [&at](std::string_view v) {
                sgcl::detail::copy_bytes(at, v.data(), v.size());
                at += v.size();
            };
            put(method);
            put("\n");
            put(uri);
            put("\n");
            put(std::string_view(rest).substr(0, place));
            if (place == rest.size() && !rest.empty()) {
                put("&");
            }
            put(TokenName);
            put("=");
            detail::uri_encode_each(token, [&at](char e) { *at++ = byte(e); });
            if (place < rest.size()) {
                put("&");
                put(std::string_view(rest).substr(place));
            }
            put("\n");
            put(head_line);
            put(unsigned_payload_hash);
            assert(at == canon.as_span().data() + n);
            // rules-lint: ok K6: the string to sign (hashes and the scope), public
            sig = detail::sign_string(key, detail::string_to_sign(amz, scope, std::string_view(reinterpret_cast<const char*>(canon.as_span().data()), n)));
        }
        const std::string_view scheme = u->scheme().as_string_view();
        const std::string_view whole_host = u->host().as_string_view();
        const std::string_view path = u->path().as_string_view();
        constexpr std::string_view SignatureName = "&X-Amz-Signature=";
        sgcl::detail::StringBuilder b;
        b.reserve(scheme.size() + 3 + whole_host.size() + path.size() + 1 + query.size() + 1 + pair_size + tail.size() + SignatureName.size() + sig.size());
        b.append(scheme);
        b.append("://");
        b.append(whole_host);
        b.append(path);
        b.append('?');
        b.append(std::string_view(query));
        b.append('&');
        b.append(TokenName);
        b.append('=');
        detail::uri_encode_each(token, [&b](char e) { b.append(e); });
        b.append(std::string_view(tail));
        b.append(SignatureName);
        b.append(std::string_view(sig));
        return b.finish();
    }

    namespace detail {
        bool credential_parts(std::string_view cred, AuthParts& a) noexcept {
            // AK may hold no "/"; the scope's four parts follow it
            size_t s1 = cred.find('/');
            if (s1 == std::string_view::npos) {
                return false;
            }
            a.access_key = std::string(cred.substr(0, s1));
            std::string_view rest = cred.substr(s1 + 1);
            std::string_view parts[4];
            for (int i = 0; i < 4; ++i) {
                size_t sl = rest.find('/');
                if ((i < 3) != (sl != std::string_view::npos)) {
                    return false;
                }
                parts[i] = rest.substr(0, sl);
                rest = sl == std::string_view::npos ? std::string_view() : rest.substr(sl + 1);
            }
            if (parts[3] != "aws4_request" || parts[0].size() != 8 || a.access_key.empty()) {
                return false;
            }
            a.day = std::string(parts[0]);
            a.region = std::string(parts[1]);
            a.service = std::string(parts[2]);
            return true;
        }

        bool authorization_parts(std::string_view h, AuthParts& a) noexcept {
            constexpr std::string_view prefix = "AWS4-HMAC-SHA256";
            if (h.substr(0, prefix.size()) != prefix || h.size() == prefix.size() || (h[prefix.size()] != ' ')) {
                return false;
            }
            h.remove_prefix(prefix.size());
            bool cred = false, sh = false, sig = false;
            size_t at = 0;
            while (at < h.size()) {
                size_t comma = h.find(',', at);
                std::string_view item = h.substr(at, comma == std::string_view::npos ? std::string_view::npos : comma - at);
                at = comma == std::string_view::npos ? h.size() : comma + 1;
                while (!item.empty() && item.front() == ' ') {
                    item.remove_prefix(1);
                }
                while (!item.empty() && item.back() == ' ') {
                    item.remove_suffix(1);
                }
                size_t eq = item.find('=');
                if (eq == std::string_view::npos) {
                    return false;
                }
                std::string_view n = item.substr(0, eq), v = item.substr(eq + 1);
                if (n == "Credential") {
                    cred = credential_parts(v, a);
                } else if (n == "SignedHeaders") {
                    a.signed_headers = std::string(v);
                    sh = !v.empty();
                } else if (n == "Signature") {
                    a.signature = std::string(v);
                    sig = v.size() == 64;
                }
            }
            return cred && sh && sig;
        }

        vector<std::string> split_names(std::string_view s) noexcept {
            vector<std::string> out;
            size_t at = 0;
            while (at <= s.size()) {
                size_t semi = s.find(';', at);
                std::string_view n = s.substr(at, semi == std::string_view::npos ? std::string_view::npos : semi - at);
                out.push_back(std::string(n));
                if (semi == std::string_view::npos) {
                    break;
                }
                at = semi + 1;
            }
            return out;
        }

        bool equal_hex(std::string_view a, std::string_view b) noexcept {
            if (a.size() != b.size()) {
                return false;
            }
            unsigned diff = 0;
            for (size_t i = 0; i < a.size(); ++i) {
                diff |= unsigned(char(a[i] | 0x20) ^ char(b[i] | 0x20));
            }
            return diff == 0;
        }

        expected<verified, io::error> verify(const net::http::request& r, const function<optional<crypto::secret_text>(const string&)>& lookup, const options& o, duration max_skew) {
            auto& impl = *http::detail::RequestAccess::impl(r);
            // the target as it came: its path and its query
            std::string target;
            if (!impl.target.empty()) {
                target = std::string(impl.target.as_string_view());
            } else {
                target = std::string(r.url().request_target().as_string_view());
            }
            size_t q = target.find('?');
            std::string_view path = std::string_view(target).substr(0, q);
            std::string_view query = q == std::string::npos ? std::string_view() : std::string_view(target).substr(q + 1);
            AuthParts a;
            bool presigned = false;
            std::string amz;
            int64_t expires = 0;
            std::string payload;
            string auth = r.header("Authorization");
            if (!auth.empty()) {
                if (!authorization_parts(auth.as_string_view(), a)) {
                    return unexpected(rejected("malformed Authorization"));
                }
                amz = std::string(r.header("X-Amz-Date").as_string_view());
                payload = std::string(r.header("X-Amz-Content-Sha256").as_string_view());
                if (payload.empty()) {
                    if (a.service == "s3") {
                        return unexpected(rejected("missing X-Amz-Content-Sha256"));
                    }
                    // another service signs the body's hash without the field
                    // (net-mail-cloud 9): the one the program read (hex, any
                    // case), else that of the body the request holds (one
                    // made here, as sign hashed it; a server's without a body:
                    // the empty body's); a stream's, or the body a server's
                    // request came with, is not known: a received request
                    // holds a Body when its head announced one (HTTP/1.1's
                    // Content-Length or Transfer-Encoding, an HTTP/2 stream
                    // not ended by its HEADERS), none of a declared length 0
                    const bool came_with_body = impl.body_kind == http::detail::RequestImpl::BodyKind::none && impl.body &&
                                                impl.content_length.value_or(1) != 0;
                    if (!o.payload_hash.empty()) {
                        // rules-lint: ok no secret: payload is the body's hash in hex; the secret the lookup answers goes only to signing_key
                        // (a secret_text into a secret<32>)
                        payload = lowered(o.payload_hash.as_string_view());
                    } else if (auto h = body_hash(impl); h && !came_with_body) {
                        payload = std::move(*h);
                    } else {
                        return unexpected(rejected("the body's hash unknown (options::payload_hash)"));
                    }
                }
            } else {
                // presigned: the parts in the query
                std::string alg, cred, date, exp, signed_headers, signature;
                size_t at = 0;
                while (at < query.size()) {
                    size_t amp = query.find('&', at);
                    std::string_view item = query.substr(at, amp == std::string_view::npos ? std::string_view::npos : amp - at);
                    at = amp == std::string_view::npos ? query.size() : amp + 1;
                    size_t eq = item.find('=');
                    // rules-lint: ok K6: the query's names and values, public
                    std::string n = percent_decoded(item.substr(0, eq));
                    // rules-lint: ok K6: the query's names and values, public
                    std::string v = eq == std::string_view::npos ? std::string() : percent_decoded(item.substr(eq + 1));
                    if (n == "X-Amz-Algorithm") {
                        // rules-lint: ok no secret: the presigned query's public parts (algorithm, credential, date, expiry, names,
                        // signature); the secret the lookup answers goes only to signing_key (secret_text into secret<32>)
                        alg = v;
                    } else if (n == "X-Amz-Credential") {
                        // rules-lint: ok no secret: the X-Amz-Credential value (access key and scope); the secret goes only to signing_key
                        cred = v;
                    } else if (n == "X-Amz-Date") {
                        // rules-lint: ok no secret: the X-Amz-Date value; the secret goes only to signing_key (secret_text into secret<32>)
                        date = v;
                    } else if (n == "X-Amz-Expires") {
                        // rules-lint: ok no secret: the X-Amz-Expires value; the secret goes only to signing_key (secret_text into secret<32>)
                        exp = v;
                    } else if (n == "X-Amz-SignedHeaders") {
                        // rules-lint: ok no secret: the signed headers' names; the secret goes only to signing_key (secret_text into secret<32>)
                        signed_headers = v;
                    } else if (n == "X-Amz-Signature") {
                        // rules-lint: ok no secret: the request's signature, sent in the clear; the secret goes only to signing_key (secret<32>)
                        signature = v;
                    }
                }
                if (alg.empty() && cred.empty() && signature.empty()) {
                    return unexpected(rejected("no signature"));
                }
                if (alg != "AWS4-HMAC-SHA256" || !credential_parts(cred, a) || signed_headers.empty() || signature.size() != 64) {
                    return unexpected(rejected("malformed presigned query"));
                }
                if (exp.empty() || exp.size() > 6 || !std::all_of(exp.begin(), exp.end(), [](char c) { return c >= '0' && c <= '9'; })) {
                    return unexpected(rejected("malformed X-Amz-Expires"));
                }
                expires = std::atoll(exp.c_str());
                if (expires < 1 || expires > 604800) {
                    return unexpected(rejected("X-Amz-Expires out of 1 s .. 7 days"));
                }
                a.signed_headers = signed_headers;
                a.signature = signature;
                // rules-lint: ok no secret: amz is the request's X-Amz-Date; the secret goes only to signing_key (secret_text into secret<32>)
                amz = date;
                presigned = true;
                payload = std::string(r.header("X-Amz-Content-Sha256").as_string_view());
                if (payload.empty()) {
                    payload = std::string(unsigned_payload_hash);
                }
            }
            // the hash of the body the program read, given, against the one
            // the request declares (a real hash, not UNSIGNED-PAYLOAD or a
            // stream's STREAMING-*): a request signed for one body carrying
            // another is refused, not verified by the declared hash alone
            if (!o.payload_hash.empty() && payload != unsigned_payload_hash && !std::string_view(payload).starts_with("STREAMING-")
                && lowered(payload) != lowered(o.payload_hash.as_string_view())) {
                return unexpected(rejected("the body's hash does not match"));
            }
            auto when = amz_parse(amz);
            if (!when || amz.substr(0, 8) != a.day) {
                return unexpected(rejected("malformed X-Amz-Date"));
            }
            const int64_t now = now_of(o.time);
            const int64_t skew = max_skew.milliseconds() / 1000;
            if (presigned) {
                if (now > *when + expires || *when > now + skew) {
                    return unexpected(net_error(net::errc::sigv4_rejected, "sigv4", string("request has expired")));
                }
            } else if (*when > now + skew || *when < now - skew) {
                return unexpected(net_error(net::errc::sigv4_rejected, "sigv4", string("request time too skewed")));
            }
            if (!o.region.empty() && a.region != o.region.as_string_view()) {
                return unexpected(rejected("credential of another region"));
            }
            if (!o.service.empty() && a.service != o.service.as_string_view()) {
                return unexpected(rejected("credential of another service"));
            }
            // an empty secret is no key: anyone could sign with it
            auto secret = lookup(string(a.access_key));
            if (!secret || secret->empty()) {
                return unexpected(net_error(net::errc::sigv4_rejected, "sigv4", string("unknown access key")));
            }
            // the canonical request of what came
            vector<std::string> names = split_names(a.signed_headers);
            bool host = false;
            for (auto& n : names) {
                if (n.empty() || n != lowered(n)) {
                    return unexpected(rejected("malformed SignedHeaders"));
                }
                host |= n == "host";
            }
            if (!host) {
                return unexpected(rejected("host not signed"));
            }
            if (!std::is_sorted(names.begin(), names.end())) {
                return unexpected(rejected("SignedHeaders not sorted"));
            }
            // every x-amz-* field of the request among the signed ones, as
            // AWS has it (AccessDenied, HeadersNotSigned): a field outside
            // the signature would change what the request does — a
            // presigned PUT made a copy by x-amz-copy-source, an SSE key or
            // a metadata directive added (net-mail-cloud 2). A presigned
            // request may carry X-Amz-Content-Sha256 unsigned, as AWS takes
            // it (its value is part of what the signature covers, so only
            // the payload signed verifies); X-Amz-Cf-Id is CloudFront's,
            // added on the way to an origin. A name lowered only when it
            // starts as x-amz- does
            for (auto f : r.headers()) {
                std::string_view raw = f.first.as_string_view();
                if (raw.size() < 6 || (raw[0] | 0x20) != 'x' || raw[1] != '-' || (raw[2] | 0x20) != 'a' || (raw[3] | 0x20) != 'm' ||
                    (raw[4] | 0x20) != 'z' || raw[5] != '-') {
                    continue;
                }
                std::string n = lowered(raw);
                if ((presigned && n == "x-amz-content-sha256") || n == "x-amz-cf-id") {
                    continue;
                }
                if (!std::binary_search(names.begin(), names.end(), n)) {
                    return unexpected(rejected("a field x-amz-* the signature does not cover (HeadersNotSigned)"));
                }
            }
            std::string host_value;
            auto value = [&](const std::string& n) -> std::string {
                if (n == "host") {
                    string h = r.header("Host");
                    if (h.empty()) {
                        // rules-lint: ok no secret: h is the request's Host; the secret goes only to signing_key (secret_text into secret<32>)
                        h = r.url().host();
                    }
                    return header_value(h.as_string_view());
                }
                std::string joined;
                for (auto& v : r.headers().get_all(n)) {
                    if (!joined.empty()) {
                        joined += ',';
                    }
                    // rules-lint: ok no secret: joined takes the request's own field values; the secret goes only to signing_key (secret<32>)
                    joined += header_value(v.as_string_view());
                }
                return joined;
            };
            std::string body_payload = payload;
            if (body_payload.empty()) {
                // rules-lint: ok no secret: the body's hash in hex; the secret goes only to signing_key (secret_text into secret<32>)
                body_payload = sha256_hex(std::string_view());
            }
            // rules-lint: ok K6: the canonical query, public
            auto canon = canonical_request(impl.method.as_string_view(), canonical_uri(path, a.service), canonical_query(query, presigned ? "X-Amz-Signature" : ""), names, value, body_payload);
            std::string scope = a.day + "/" + a.region + "/" + a.service + "/aws4_request";
            auto key = signing_key(*secret, a.day, a.region, a.service);
            std::string expect = sign_string(key, string_to_sign(amz, scope, canon.request));
            // rules-lint: ok K6: the signature, public
            if (!equal_hex(expect, a.signature)) {
                return unexpected(net_error(net::errc::sigv4_rejected, "sigv4", string("signature does not match")));
            }
            verified v;
            v.access_key = string(a.access_key);
            v.region = string(a.region);
            v.service = string(a.service);
            v.payload_hash = string(body_payload);
            v.time = time::datetime::from_unix(*when, time::zone::utc());
            v.presigned = presigned;
            v.signature = string(a.signature);
            v.scope = string(scope);
            v.amz_date = string(amz);
            return v;
        }
    }

    expected<verified, io::error> verify(const net::http::request& r, const function<optional<crypto::secret_text>(const string&)>& lookup, const options& o, duration max_skew) {
        return detail::verify(r, lookup, o, max_skew);
    }

    namespace detail {
        std::string chunk_string(std::string_view amz, std::string_view scope, std::string_view previous, std::string_view chunk_hash) noexcept {
            std::string s = "AWS4-HMAC-SHA256-PAYLOAD\n";
            s += amz;
            s += '\n';
            s += scope;
            s += '\n';
            s += previous;
            s += '\n';
            s += "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855\n";
            s += chunk_hash;
            return s;
        }

        std::string trailer_string(std::string_view amz, std::string_view scope, std::string_view previous, std::string_view fields) noexcept {
            std::string s = "AWS4-HMAC-SHA256-TRAILER\n";
            s += amz;
            s += '\n';
            s += scope;
            s += '\n';
            s += previous;
            s += '\n';
            s += sha256_hex(fields);
            return s;
        }

        // The buffer's free tail for a read of the source: the bytes taken
        // dropped first (moved down when some are left and the tail is
        // full), the buffer grown only when it is full of bytes not taken
        // (a line longer than it)
        // A slice of the state's managed buffer, which it holds (DESIGN 827)
        slice<byte> chunked_room(ChunkedReaderState& s) noexcept {
            if (s.at == s.end) {
                s.at = s.end = 0;
            } else if (s.end == s.buf.size()) {
                if (s.at > 0) {
                    move_bytes(s.buf.data(), s.buf.data() + s.at, s.end - s.at);
                    s.end -= s.at;
                    s.at = 0;
                } else {
                    s.buf.resize(s.buf.size() * 2);
                }
            }
            return s.buf.as_slice(s.end);
        }

        // What a read of the source into chunked_room gave: its bytes
        // counted into the buffer (nullopt); the end of the body, as the
        // error `ended` names; or the read's error
        optional<io::error> chunked_took(ChunkedReaderState& s, const expected<size_t, io::error>& n, const char* ended) noexcept {
            if (!n) {
                return n.error();
            }
            if (*n == 0) {
                return chunk_malformed(ended);
            }
            s.end += *n;
            return nullopt;
        }

        // The line at the buffer's front, taken past its CRLF when it is
        // whole: true; false when more bytes are needed, `searched` keeping
        // where the search left off (a line is scanned once, not once a
        // read; a CR at the end may pair with the next byte); an error for
        // a line past 8 KB (8192 bytes before its CRLF) however its bytes
        // come: a line found longer, or more than 8192 bytes and the CR
        // that may begin the CRLF gathered without one (before, a line was
        // refused only when more than 8192 bytes were gathered without a
        // CRLF: one of 8193 to 16 382 bytes read in one piece passed, and
        // one of 8192 given a byte at a time was refused; the answer
        // depended on the pieces). Plain functions, so that the coroutines
        // that read lines (chunked_read, chunked_trailers) await the source in
        // their own frame: a chunk's header and the CRLF after its data
        // cost no frame of their own, and a source that gives its bytes in
        // small pieces costs none a piece (before: a coroutine a line, 768
        // B, and one a read of the source, 512 B; DESIGN 756)
        // The line taken is a view into the buffer, valid until the source
        // is read again (chunked_room moves the bytes): no copy (DESIGN 1429)
        expected<bool, io::error> chunked_take_line(ChunkedReaderState& s, std::string_view& line, size_t& searched) {
            std::string_view have(reinterpret_cast<const char*>(s.buf.data()) + s.at, s.end - s.at);
            size_t eol = have.find("\r\n", searched);
            if (eol != std::string_view::npos) {
                if (eol > 8192) {
                    return unexpected(chunk_malformed("a line past 8 KB"));
                }
                line = have.substr(0, eol);
                s.at += eol + 2;
                searched = 0;
                return true;
            }
            if (have.size() > 8193) {
                return unexpected(chunk_malformed("a line past 8 KB"));
            }
            searched = have.empty() ? 0 : have.size() - 1;
            return false;
        }

        // The reader failed: every read after answers so
        unexpected<io::error> chunked_failed(ChunkedReaderState& s, io::error e) noexcept {
            s.failed = true;
            s.key.reset();   // the key's work is over: zeroed now, not in the sweep
            return unexpected(std::move(e));
        }

        expected<void, io::error> chunked_header(ChunkedReaderState& s, std::string_view line) noexcept {
            size_t semi = line.find(';');
            std::string_view size = line.substr(0, semi);
            if (size.empty() || size.size() > 16) {
                return unexpected(chunk_malformed("a malformed chunk size"));
            }
            uint64_t n = 0;
            for (char c : size) {
                int v = hex_value(c);
                if (v < 0) {
                    return unexpected(chunk_malformed("a malformed chunk size"));
                }
                n = n * 16 + uint64_t(v);
            }
            if (s.mode != ChunkMode::unsigned_trailer) {
                if (semi == std::string_view::npos || line.substr(semi + 1, 16) != "chunk-signature=" || line.size() != semi + 17 + 64) {
                    return unexpected(chunk_malformed("a malformed chunk header"));
                }
                s.signature = std::string(line.substr(semi + 17));
                s.hash = crypto::sha256();
            }
            s.left = n;
            return expected<void, io::error>();
        }

        expected<void, io::error> chunked_check(ChunkedReaderState& s) noexcept {
            if (s.mode == ChunkMode::unsigned_trailer) {
                return expected<void, io::error>();
            }
            std::string expect = sign_string(*s.key, chunk_string(s.amz, s.scope, s.previous, hex(s.hash.value())));
            // rules-lint: ok K6: the signature, public
            if (!equal_hex(expect, s.signature)) {
                return unexpected(chunk_error("a chunk's signature does not match"));
            }
            s.previous = s.signature;
            return expected<void, io::error>();
        }

        async::task<expected<void, io::error>> chunked_trailers(tracked_ptr<ChunkedReaderState> s) noexcept {
            vector<pair<string, string>> fields;
            // the fields' canonical text, up to 64 lines of 8 KB the peer
            // sends across the source's reads: counted (RULES 3.6 e; DESIGN
            // 1429)
            sgcl::detail::CountedString canonical;
            // rules-lint: ok short: a trailer's signature
            std::string trailer_signature;
            for (int lines = 0;; ++lines) {
                // the line where it lies in the buffer, made a view only once
                // the reads for it are over
                size_t line_at = 0;
                size_t line_size = 0;
                for (size_t searched = 0;;) {
                    std::string_view taken;
                    auto got = chunked_take_line(*s, taken, searched);
                    if (!got) {
                        co_return unexpected(got.error());
                    }
                    if (*got) {
                        line_at = size_t(taken.data() - reinterpret_cast<const char*>(s->buf.data()));
                        line_size = taken.size();
                        break;
                    }
                    auto n = co_await s->in.async_read(chunked_room(*s));
                    if (auto e = chunked_took(*s, n, "the body ended inside a line")) {
                        co_return unexpected(*e);
                    }
                }
                const std::string_view line(reinterpret_cast<const char*>(s->buf.data()) + line_at, line_size);
                if (line.empty()) {
                    break;
                }
                if (s->mode == ChunkMode::signed_chunks || lines >= 64) {
                    co_return unexpected(chunk_malformed(s->mode == ChunkMode::signed_chunks ? "data after the last chunk" : "more than 64 trailer fields"));
                }
                if (!trailer_signature.empty()) {
                    co_return unexpected(chunk_malformed("a trailer field after the trailer's signature"));
                }
                size_t colon = line.find(':');
                if (colon == std::string::npos || colon == 0) {
                    co_return unexpected(chunk_malformed("a malformed trailer field"));
                }
                std::string name = lowered(line.substr(0, colon));
                std::string value = header_value(line.substr(colon + 1));
                if (name == "x-amz-trailer-signature") {
                    if (s->mode != ChunkMode::signed_trailer || value.size() != 64) {
                        co_return unexpected(chunk_malformed("a malformed trailer signature"));
                    }
                    trailer_signature = value;
                    continue;
                }
                canonical += name;
                canonical += ':';
                canonical += value;
                canonical += '\n';
                fields.push_back({string(name), string(value)});
            }
            if (s->mode == ChunkMode::signed_trailer) {
                if (trailer_signature.empty()) {
                    co_return unexpected(chunk_error("the trailer is not signed"));
                }
                std::string expect = sign_string(*s->key, trailer_string(s->amz, s->scope, s->previous, canonical));
                // rules-lint: ok K6: the signature, public
                if (!equal_hex(expect, trailer_signature)) {
                    co_return unexpected(chunk_error("the trailer's signature does not match"));
                }
            }
            if (s->on_trailer) {
                for (auto& f : fields) {
                    s->on_trailer(f.first, f.second);
                }
            }
            co_return expected<void, io::error>();
        }

        // The line after `from` is in the buffer, or its error is: taking
        // it awaits nothing
        bool chunked_line_ready(const ChunkedReaderState& s, size_t from) noexcept {
            std::string_view rest(reinterpret_cast<const char*>(s.buf.data()) + from, s.end - from);
            return rest.size() > 8193 || rest.find("\r\n") != std::string_view::npos;
        }

        // What a read does after chunked_fill: give the bytes it holds, read
        // the source (the error `ended` names if the body ends there), or
        // read the trailers (the last chunk taken, nothing given)
        enum class ChunkedNext {
            give,
            read,
            trailers
        };

        struct ChunkedStep {
            ChunkedNext next;
            const char* ended = nullptr;
        };

        // A read's work between two reads of the source, a plain function
        // (the read's frame holds only what crosses an await): the bytes of
        // every chunk in the buffer copied into `out` from `given` on, up to
        // its size. A chunk's last bytes are given only after its CRLF and
        // signature: in a read that gave bytes, a chunk whose CRLF is not
        // here yet is the next read's; in one that gave none, its bytes wait
        // in `tail` while the source is read for the CRLF (`searched` where
        // the scan left off). An error after bytes were given is kept for
        // the next read and the bytes given now
        expected<ChunkedStep, io::error> chunked_fill(ChunkedReaderState& s, span<byte> out, size_t& given, size_t& searched, size_t& tail) {
            std::string_view line;   // the line taken, a view into the buffer, which no read moves within this call
            auto stop = [&](io::error e) -> expected<ChunkedStep, io::error> {
                s.failed = true;
                s.key.reset();   // the body's first error: the key's work is over
                if (given > 0) {
                    s.pending = std::move(e);
                    return ChunkedStep{ChunkedNext::give};
                }
                return unexpected(std::move(e));
            };
            for (;;) {
                if (tail > 0 || !s.in_chunk) {   // the CRLF after a chunk's data, or a chunk's header
                    auto got = chunked_take_line(s, line, searched);
                    if (!got) {
                        return stop(got.error());
                    }
                    if (!*got) {
                        if (given > 0) {
                            return ChunkedStep{ChunkedNext::give};   // the next header is the next read's
                        }
                        return ChunkedStep{ChunkedNext::read, "the body ended inside a line"};
                    }
                    if (tail > 0) {
                        if (!line.empty()) {
                            return stop(chunk_malformed("chunk data not followed by CRLF"));
                        }
                        if (auto c = chunked_check(s); !c) {
                            return stop(c.error());
                        }
                        given += tail;
                        tail = 0;
                        if (given == out.size()) {
                            return ChunkedStep{ChunkedNext::give};
                        }
                        continue;
                    }
                    if (auto h = chunked_header(s, line); !h) {
                        return stop(h.error());
                    }
                    if (s.left == 0) {
                        if (auto c = chunked_check(s); !c) {
                            return stop(c.error());
                        }
                        if (given > 0) {
                            s.last = true;   // the trailers at the next read
                            return ChunkedStep{ChunkedNext::give};
                        }
                        return ChunkedStep{ChunkedNext::trailers};
                    }
                    s.in_chunk = true;
                }
                if (s.at == s.end) {
                    if (given > 0) {
                        return ChunkedStep{ChunkedNext::give};
                    }
                    return ChunkedStep{ChunkedNext::read, "the body ended inside a chunk"};
                }
                size_t n = size_t(std::min<uint64_t>({uint64_t(out.size() - given), s.left, uint64_t(s.end - s.at)}));
                const bool ends = n == s.left;
                if (ends && given > 0 && !chunked_line_ready(s, s.at + n)) {
                    return ChunkedStep{ChunkedNext::give};   // the chunk's CRLF not here: the chunk is the next read's
                }
                copy_bytes(out.data() + given, s.buf.data() + s.at, n);
                if (s.mode != ChunkMode::unsigned_trailer) {
                    s.hash.update(span<const byte>(s.buf.data() + s.at, n));
                }
                s.at += n;
                s.left -= n;
                if (!ends) {
                    given += n;
                    if (given == out.size()) {
                        return ChunkedStep{ChunkedNext::give};
                    }
                    continue;
                }
                s.in_chunk = false;
                tail = n;
                searched = 0;
            }
        }

        // One read: the frame of this coroutine alone (the trailers' once,
        // at the end), however many chunks it covers. It gives the bytes of
        // every chunk already in the buffer, up to `out`'s size, and awaits
        // the source only while it has given nothing. A source that gives
        // its bytes in small pieces still ends a read where they end; one
        // that gives them whole costs a read of `out`'s size, not one a
        // chunk (before, a read ended at every chunk's end: a frame a
        // chunk, 2 KB for a chunk of one byte; DESIGN 756). B is the async
        // form's slice (the frame holds its owner) or the synchronous form's
        // span, lent by a caller that waits for the read's end (DESIGN 825
        // point 2, 833)
        template<class B>
        static async::task<expected<size_t, io::error>> chunked_read_into(tracked_ptr<ChunkedReaderState> s, B out) noexcept {
            if (s->pending) {
                io::error e = std::move(*s->pending);
                s->pending.reset();
                co_return unexpected(std::move(e));
            }
            if (s->failed) {
                co_return unexpected(chunk_malformed("the body has already failed"));
            }
            if (s->done || out.empty()) {
                co_return size_t(0);
            }
            const bool last = s->last;   // the trailers, after a read that gave the last chunk's bytes
            s->last = false;
            size_t given = 0;
            size_t searched = 0;
            size_t tail = 0;
            while (!last) {
                auto step = chunked_fill(*s, out, given, searched, tail);
                if (!step) {
                    co_return unexpected(step.error());
                }
                if (step->next == ChunkedNext::give) {
                    co_return given;
                }
                if (step->next == ChunkedNext::trailers) {
                    break;
                }
                auto n = co_await s->in.async_read(chunked_room(*s));
                if (auto e = chunked_took(*s, n, step->ended)) {
                    co_return chunked_failed(*s, *e);
                }
            }
            auto t = co_await chunked_trailers(s);
            if (!t) {
                co_return chunked_failed(*s, t.error());
            }
            s->done = true;
            s->key.reset();   // the last signature checked: the key goes
            co_return size_t(0);
        }

        async::task<expected<size_t, io::error>> chunked_read(tracked_ptr<ChunkedReaderState> s, slice<byte> out) noexcept {
            return chunked_read_into(std::move(s), std::move(out));
        }

        async::task<expected<size_t, io::error>> chunked_read_lent(tracked_ptr<ChunkedReaderState> s, span<byte> out) noexcept {
            return chunked_read_into(std::move(s), out);
        }

        void chunk_put(ChunkedWriterState& s, std::string_view d) noexcept {
            char size[24];
            std::snprintf(size, sizeof size, "%zx", d.size());
            s.out += size;
            if (s.mode != ChunkMode::unsigned_trailer) {
                std::string sig = sign_string(*s.key, chunk_string(s.amz, s.scope, s.previous, sha256_hex(d)));
                s.out += ";chunk-signature=";
                s.out += sig;
                s.previous = sig;
            }
            s.out += "\r\n";
            if (!d.empty()) {
                s.out += d;
                s.out += "\r\n";
            }
        }

        void chunk_end(ChunkedWriterState& s) {
            chunk_put(s, std::string_view());
            if (s.mode == ChunkMode::signed_chunks) {
                s.out += "\r\n";
                return;
            }
            std::string canonical;
            if (s.trailers) {
                for (auto& f : s.trailers()) {
                    std::string name = lowered(f.first.as_string_view());
                    std::string value = header_value(f.second.as_string_view());
                    s.out += name + ":" + value + "\r\n";
                    canonical += name + ":" + value + "\n";
                }
            }
            if (s.mode == ChunkMode::signed_trailer) {
                s.out += "x-amz-trailer-signature:";
                s.out += sign_string(*s.key, trailer_string(s.amz, s.scope, s.previous, canonical));
                s.out += "\r\n";
            }
            s.out += "\r\n";
        }

        // B as in chunked_read_into
        template<class B>
        static async::task<expected<size_t, io::error>> chunked_write_read_into(tracked_ptr<ChunkedWriterState> s, B dst) noexcept {
            if (s->failure) {
                co_return unexpected(*s->failure);
            }
            if (s->at == s->out.size()) {
                if (s->ended) {
                    co_return size_t(0);
                }
                s->out.clear();
                s->at = 0;
                s->data.resize(s->chunk);
                size_t got = 0;
                while (got < s->data.size()) {
                    auto n = co_await s->in.async_read(s->data.as_slice(got));   // the state's managed buffer
                    if (!n) {
                        // the source's first error ends the body: kept for every
                        // later read, and the key's work is over
                        s->failure = n.error();
                        s->key.reset();
                        co_return unexpected(n.error());
                    }
                    if (*n == 0) {
                        break;
                    }
                    got += *n;
                }
                if (got > 0) {
                    chunk_put(*s, std::string_view(reinterpret_cast<const char*>(s->data.data()), got));
                }
                if (got < s->chunk) {
                    chunk_end(*s);
                    s->ended = true;
                    s->key.reset();   // the final chunk is signed: the key goes
                }
            }
            size_t n = std::min(dst.size(), s->out.size() - s->at);
            copy_bytes(dst.data(), s->out.data() + s->at, n);
            s->at += n;
            co_return n;
        }

        async::task<expected<size_t, io::error>> chunked_write_read(tracked_ptr<ChunkedWriterState> s, slice<byte> dst) noexcept {
            return chunked_write_read_into(std::move(s), std::move(dst));
        }

        async::task<expected<size_t, io::error>> chunked_write_read_lent(tracked_ptr<ChunkedWriterState> s, span<byte> dst) noexcept {
            return chunked_write_read_into(std::move(s), dst);
        }
    }

    io::reader chunked_reader(const io::reader& body, const verified& seed, const crypto::secret_text& secret_key, const function<void(const string&, const string&)>& on_trailer) {
        (void)io::detail::kept(body, "net::sigv4::chunked_reader", "reader");   // an empty body refused before anything is made (DESIGN 782)
        tracked_ptr s = make_tracked<detail::ChunkedReaderState>();
        s->in = body;
        std::string_view p = seed.payload_hash.as_string_view();
        s->mode = p == streaming_unsigned_trailer_payload_hash ? detail::ChunkMode::unsigned_trailer
                  : p == streaming_trailer_payload_hash        ? detail::ChunkMode::signed_trailer
                                                               : detail::ChunkMode::signed_chunks;
        if (s->mode != detail::ChunkMode::unsigned_trailer) {
            std::string scope(seed.scope.as_string_view());
            std::string day = scope.substr(0, 8);
            s->key = detail::signing_key(secret_key, day, seed.region.as_string_view(), seed.service.as_string_view());
            s->amz = std::string(seed.amz_date.as_string_view());
            s->scope = scope;
            s->previous = std::string(seed.signature.as_string_view());
        }
        s->on_trailer = on_trailer;
        return io::reader(detail::ChunkedReader(s));
    }

    io::reader chunked_writer(const io::reader& body, string_view seed_signature, const credentials& c, const options& o, size_t chunk,
                                     const function<vector<pair<string, string>>()>& trailers) {
        (void)io::detail::kept(body, "net::sigv4::chunked_writer", "reader");   // an empty body refused before anything is made (DESIGN 782)
        tracked_ptr s = make_tracked<detail::ChunkedWriterState>();
        s->in = body;
        s->mode = seed_signature.empty() ? detail::ChunkMode::unsigned_trailer : trailers ? detail::ChunkMode::signed_trailer : detail::ChunkMode::signed_chunks;
        if (!seed_signature.empty()) {
            const int64_t now = detail::now_of(o.time);
            s->amz = detail::amz_time(now);
            std::string day = s->amz.substr(0, 8);
            s->scope = day + "/" + std::string(o.region.as_string_view()) + "/" + std::string(o.service.as_string_view()) + "/aws4_request";
            s->key = detail::signing_key(c.secret_key, day, o.region.as_string_view(), o.service.as_string_view());
            s->previous = std::string(seed_signature);
        }
        s->chunk = chunk ? chunk : 64 * 1024;
        s->trailers = trailers;
        return io::reader(detail::ChunkedWriter(s));
    }

    uint64_t chunked_length(uint64_t decoded_length, size_t chunk) noexcept {
        if (chunk == 0) {
            chunk = 64 * 1024;
        }
        auto one = [](uint64_t n) {
            uint64_t digits = 1;
            for (uint64_t v = n; v >= 16; v /= 16) {
                ++digits;
            }
            return digits + 17 + 64 + 2 + n + 2;
        };
        uint64_t full = decoded_length / chunk;
        uint64_t rest = decoded_length % chunk;
        uint64_t total = full * one(chunk) + one(0);
        if (rest) {
            total += one(rest);
        }
        return total;
    }

    uint64_t chunked_length(uint64_t decoded_length, size_t chunk, const vector<pair<string, string>>& trailers, bool signed_chunks) noexcept {
        if (chunk == 0) {
            chunk = 64 * 1024;
        }
        const uint64_t ext = signed_chunks ? 17 + 64 : 0;
        auto one = [&](uint64_t n) {
            uint64_t digits = 1;
            for (uint64_t v = n; v >= 16; v /= 16) {
                ++digits;
            }
            return digits + ext + 2 + n + 2;
        };
        uint64_t full = decoded_length / chunk;
        uint64_t rest = decoded_length % chunk;
        uint64_t total = full * one(chunk) + 1 + ext + 2;   // the last chunk's header
        if (rest) {
            total += one(rest);
        }
        for (auto& f : trailers) {
            total += f.first.size() + 1 + detail::header_value(f.second.as_string_view()).size() + 2;
        }
        if (signed_chunks) {
            total += 24 + 64 + 2;   // x-amz-trailer-signature:<64 hex>
        }
        return total + 2;
    }

    string signature_of(const net::http::request& r) noexcept {
        std::string_view a = r.header("Authorization").as_string_view();
        size_t at = a.find("Signature=");
        if (at == std::string_view::npos) {
            return string();
        }
        return string(a.substr(at + 10, 64));
    }
}

namespace sgcl::inline v1::net::sigv4 {
    namespace detail {
        // Through crypto's constant-time hex (DESIGN 1582): sign_string
        // writes here the HMAC a verification makes under the signing key for
        // a request the peer chose, so no nibble of it indexes a table
        std::string hex(const unsigned char* p, size_t n) noexcept {
            std::string out(2 * n, '0');
            net::detail::encode_hex_secret(out.data(), span<const byte>(reinterpret_cast<const byte*>(p), n));
            return out;
        }

        bool unsignable(std::string_view lower) noexcept {
            return lower == "authorization" || lower == "user-agent" || lower == "connection" || lower == "keep-alive" || lower == "proxy-connection" || lower == "te"
                || lower == "trailer" || lower == "transfer-encoding" || lower == "upgrade" || lower == "expect" || lower == "x-amzn-trace-id";
        }
    }

    crypto::secret<32> signing_key(const crypto::secret_text& secret_key, const time::datetime& day, string_view region, string_view service) noexcept {
        std::string d = detail::amz_time(day.unix_seconds()).substr(0, 8);
        return detail::signing_key(secret_key, d, region, service);
    }
}
