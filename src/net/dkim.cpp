//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/dkim.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/detail/key_pem.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/crypto/pkcs11.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/error.h>
#include <src/crypto/detail/key_gate.h>

#include <sgcl/net/dkim.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/rsa.h>
#include <src/net/detail/mail_auth.h>
#include <src/net/detail/dns_resolver.h>
#include <src/net/dkim_state.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/io/detail/bind.h>
#include <src/core/detail/text_simd.h>
#include <memory>
#include <stdexcept>
#include <vector>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net::dkim {
    namespace {
        // Whether the domain and the selector are names; the error of
        // from_pem and from_key when they are not
        bool names_valid(std::string_view domain, std::string_view selector) noexcept {
            return net::detail::mail_valid_domain(domain, false) && net::detail::mail_valid_domain(selector, false);
        }

        io::error names_error(std::string_view domain, std::string_view selector) noexcept {
            return net::detail::net_error(net::errc::invalid_address, "dkim", string::concat(selector, "._domainkey.", domain));
        }

        // A state of the names, its key still to be set
        tracked_ptr<detail::SignerState> state_of(std::string_view domain, std::string_view selector) {
            auto s = make_tracked<detail::SignerState>();
            s->domain = string(net::detail::mail_domain(domain));
            s->selector = string(net::detail::mail_lowered(selector));
            s->key = std::make_unique<detail::DkimKey>();
            return s;
        }
    }

    expected<signer, io::error> signer::_from_key(std::string_view domain, std::string_view selector, const crypto::rsa::private_key& key) {
        if (!names_valid(domain, selector)) {
            return unexpected(names_error(domain, selector));
        }
        auto s = state_of(domain, selector);
        s->key->rsa.emplace(key.clone());
        return signer(std::move(s));
    }

    expected<signer, io::error> signer::_from_key(std::string_view domain, std::string_view selector, const crypto::ed25519::private_key& key) {
        if (!names_valid(domain, selector)) {
            return unexpected(names_error(domain, selector));
        }
        auto s = state_of(domain, selector);
        s->key->ed.emplace(key.clone());
        s->alg = algorithm::ed25519_sha256;
        return signer(std::move(s));
    }

    expected<signer, io::error> signer::_from_key(std::string_view domain, std::string_view selector, const crypto::pkcs11::private_key& key) {
        if (!names_valid(domain, selector)) {
            return unexpected(names_error(domain, selector));
        }
        if (key.kind() != crypto::x509::key_kind::rsa && key.kind() != crypto::x509::key_kind::ed25519) {
            return unexpected(io::error(crypto::make_error_code(crypto::errc::unsupported), "dkim", string("a key on the token of neither RSA nor Ed25519")));
        }
        auto s = state_of(domain, selector);
        s->token.emplace(key);
        if (key.kind() == crypto::x509::key_kind::ed25519) {
            s->alg = algorithm::ed25519_sha256;
        }
        return signer(std::move(s));
    }

    expected<signer, io::error> signer::from_pem(string_view domain, string_view selector, span<const byte> key_pem) noexcept {
        if (!names_valid(domain, selector)) {
            return unexpected(names_error(domain, selector));
        }
        auto block = crypto::detail::read_key_pem(key_pem);
        if (!block) {
            return unexpected(io::error(block.error().code(), "dkim", block.error().message()));
        }
        auto s = state_of(domain, selector);
        if (block->label == "RSA PRIVATE KEY") {
            auto k = crypto::rsa::private_key::from_pkcs1_der(block->der);
            if (!k) {
                return unexpected(io::error(k.error().code(), "dkim", k.error().message()));
            }
            s->key->rsa.emplace(std::move(*k));
        } else if (block->label == "PRIVATE KEY") {
            if (auto r = crypto::rsa::private_key::from_pkcs8_der(block->der)) {
                s->key->rsa.emplace(std::move(*r));
            } else if (auto e = crypto::ed25519::private_key::from_pkcs8_der(block->der)) {
                s->key->ed.emplace(std::move(*e));
                s->alg = algorithm::ed25519_sha256;
            } else {
                return unexpected(io::error(crypto::make_error_code(crypto::errc::unsupported), "dkim", string("a private key of neither RSA nor Ed25519")));
            }
        } else {
            return unexpected(io::error(crypto::make_error_code(crypto::errc::unsupported), "dkim", string("a private key of neither RSA nor Ed25519")));
        }
        return signer(std::move(s));
    }

    signer signer::generate(string_view domain, string_view selector, dkim::algorithm a) {
        if (!net::detail::mail_valid_domain(domain, false) || !net::detail::mail_valid_domain(selector, false)) {
            expected<signer, io::error> bad = unexpected(net::detail::net_error(net::errc::invalid_address, "dkim", string::concat(selector, "._domainkey.", domain)));
            return bad.value();
        }
        auto s = make_tracked<detail::SignerState>();
        s->domain = string(net::detail::mail_domain(domain));
        s->selector = string(net::detail::mail_lowered(selector));
        s->alg = a;
        s->key = std::make_unique<detail::DkimKey>();
        if (a == algorithm::rsa_sha256) {
            s->key->rsa.emplace(crypto::rsa::private_key::generate(2048));
        } else {
            s->key->ed.emplace(crypto::ed25519::private_key::generate());
        }
        return signer(std::move(s));
    }

    signer signer::generate(const fields& f, dkim::algorithm a) {
        if (!f.key_pem.empty()) {
            throw std::invalid_argument("sgcl::net::dkim::signer::generate: a key given; generate makes one, from_pem reads one");
        }
        return generate(f.domain, f.selector, a);
    }

    auto signer::domain() const -> string {
        return detail::SignerAccess::state(*this).domain;
    }

    auto signer::selector() const -> string {
        return detail::SignerAccess::state(*this).selector;
    }

    auto signer::algorithm() const -> dkim::algorithm {
        return detail::SignerAccess::state(*this).alg;
    }

    auto signer::record_name() const -> string {
        const detail::SignerState& st = detail::SignerAccess::state(*this);
        return string::concat(st.selector, "._domainkey.", st.domain);
    }

    auto signer::record() const -> string {
        const auto& b64 = encoding::base64::standard;
        const detail::SignerState& st = detail::SignerAccess::state(*this);
        const crypto::detail::KeyUse<const detail::SignerState> use(st);
        if (!use) {
            throw std::logic_error("sgcl::net::dkim::signer::record: the signer is closed");
        }
        if (st.token) {
            const auto& pub = st.token->public_key();
            if (pub.kind() == crypto::x509::key_kind::rsa) {
                // rules-lint: ok K6: the public key's DER
                return string::concat("v=DKIM1; k=rsa; p=", b64.encode(pub.rsa().to_pkix_der()));
            }
            const auto& bytes = pub.ed25519().bytes();
            // rules-lint: ok K6: the public key
            return string::concat("v=DKIM1; k=ed25519; p=", b64.encode(span<const byte>(bytes.data(), bytes.size())));
        }
        if (st.key->rsa) {
            auto der = st.key->rsa->public_key().to_pkix_der();
            return string::concat("v=DKIM1; k=rsa; p=", b64.encode(der));
        }
        auto pk = st.key->ed->public_key();
        const auto& bytes = pk.bytes();
        // rules-lint: ok K6: the public key
        return string::concat("v=DKIM1; k=ed25519; p=", b64.encode(span<const byte>(bytes.data(), bytes.size())));
    }

    auto signer::private_key_pem() const -> crypto::secret_text {
        const detail::SignerState& st = detail::SignerAccess::state(*this);
        const crypto::detail::KeyUse<const detail::SignerState> use(st);
        if (!use) {
            throw std::logic_error("sgcl::net::dkim::signer::private_key_pem: the signer is closed");
        }
        if (st.token) {
            throw std::logic_error("sgcl::net::dkim::signer::private_key_pem: the key is on a token, which does not export it");
        }
        return st.key->rsa ? st.key->rsa->to_pem() : st.key->ed->to_pem();
    }

    void signer::close() noexcept {
        if (_s) {
            crypto::detail::close_keys(*sgcl::detail::nonnull(_s));
        }
    }

    namespace detail {
        const SignerState& SignerAccess::state(const signer& sg) {
            return *io::detail::held(sg._s, "net::dkim::signer");
        }
    }

    namespace detail {
        array<byte, 32> dkim_body_hash(std::string_view body, canonicalization c, uint64_t limit, uint64_t& total) {
            DkimBody b;
            b.relaxed = c == canonicalization::relaxed;
            b.limit = limit;
            b.body(body);
            total = b.total;
            return b.h.value();
        }

        void dkim_relaxed_field(std::string& out, const MailHeaderField& f) {
            for (char c : f.name) {
                out += mail_lower(c);
            }
            out += ':';
            std::string_view v = f.raw.substr(f.raw.find(':') + 1);
            bool space = false, any = false;
            for (char c : v) {
                if (c == '\r' || c == '\n') {
                    continue;
                }
                if (mail_wsp(c)) {
                    space = true;
                    continue;
                }
                if (space && any) {
                    out += ' ';
                }
                space = false;
                any = true;
                out += c;
            }
            out += "\r\n";
        }

        void dkim_field(std::string& out, const MailHeaderField& f, canonicalization c) {
            if (c == canonicalization::relaxed) {
                dkim_relaxed_field(out, f);
            } else {
                out.append(f.raw.data(), f.raw.size());
                if (f.raw.size() < 2 || f.raw.substr(f.raw.size() - 2) != "\r\n") {
                    out += "\r\n";
                }
            }
        }

        void dkim_selected(std::string& out, const vector<MailHeaderField>& fields, const vector<std::string_view>& names, canonicalization c) {
            constexpr size_t none = SIZE_MAX;
            size_t bytes = 0;
            for (auto& f : fields) {
                bytes += f.name.size();
            }
            std::string lowered;
            lowered.reserve(bytes);                              // never grown: the index's views stay valid
            sgcl::detail::KeyIndex index;                        // a name in lower case: its slot
            std::vector<size_t> above(fields.size(), none);      // the field above of the same name
            std::vector<size_t> lowest;                          // a slot's lowest field not yet taken
            for (size_t i = 0; i < fields.size(); ++i) {
                size_t at = lowered.size();
                for (char ch : fields[i].name) {
                    lowered += mail_lower(ch);
                }
                auto slot = index.insert(std::string_view(lowered).substr(at), lowest.size());
                if (slot.inserted) {
                    lowest.push_back(i);
                } else {
                    above[i] = lowest[slot.value];
                    lowest[slot.value] = i;
                }
            }
            std::string name;
            for (auto n : names) {
                name.clear();
                for (char ch : n) {
                    name += mail_lower(ch);
                }
                const size_t* slot = index.find(name);
                if (!slot || lowest[*slot] == none) {
                    continue;
                }
                size_t i = lowest[*slot];
                dkim_field(out, fields[i], c);
                lowest[*slot] = above[i];
            }
        }

        std::string dkim_without_b(std::string_view raw) {
            size_t colon = raw.find(':');
            size_t end = raw.size();
            if (end >= 2 && raw.substr(end - 2) == "\r\n") {
                end -= 2;
            }
            size_t at = colon + 1;
            while (at <= end) {
                size_t semi = raw.find(';', at);
                if (semi == std::string_view::npos || semi > end) {
                    semi = end;
                }
                std::string_view spec = raw.substr(at, semi - at);
                size_t eq = spec.find('=');
                if (eq != std::string_view::npos && mail_trim(spec.substr(0, eq)) == "b") {
                    std::string out(raw.substr(0, at + eq + 1));
                    out.append(raw.substr(semi));
                    return out;
                }
                at = semi + 1;
            }
            return std::string(raw);
        }

        array<byte, 32> dkim_head_hash(const vector<MailHeaderField>& fields, const vector<std::string_view>& names, std::string_view own_raw, canonicalization c) {
            std::string data;
            dkim_selected(data, fields, names, c);
            std::string own = dkim_without_b(own_raw);
            MailHeaderField f{std::string_view(own).substr(0, own.find(':')), own};
            while (!f.name.empty() && mail_wsp(f.name.back())) {
                f.name.remove_suffix(1);
            }
            dkim_field(data, f, c);
            data.resize(data.size() - 2);
            crypto::sha256 h;
            h.update(span<const byte>(reinterpret_cast<const byte*>(data.data()), data.size()));
            return h.value();
        }

        bool dkim_number(std::string_view s, uint64_t& out) noexcept {
            if (s.empty() || s.size() > 19) {
                return false;
            }
            uint64_t n = 0;
            for (char c : s) {
                if (c < '0' || c > '9') {
                    return false;
                }
                n = n * 10 + uint64_t(c - '0');
            }
            out = n;
            return true;
        }

        vector<std::string_view> dkim_names(std::string_view h) {
            vector<std::string_view> out;
            size_t at = 0;
            while (at <= h.size()) {
                size_t c = h.find(':', at);
                std::string_view n = mail_trim(h.substr(at, c == std::string_view::npos ? std::string_view::npos : c - at));
                out.push_back(n);
                if (c == std::string_view::npos) {
                    break;
                }
                at = c + 1;
            }
            return out;
        }

        optional<vector<byte>> dkim_base64(std::string_view v) {
            auto d = encoding::base64::standard.decode(string(mail_no_space(v)));
            if (!d) {
                return nullopt;
            }
            return std::move(*d);
        }

        bool dkim_parse_signature(std::string_view raw, int64_t now, DkimSignature& sig, dkim::result& r) {
            vector<MailTag> tags;
            if (!mail_tag_list(raw.substr(raw.find(':') + 1), tags)) {
                return dkim_fail(r, status::permerror, "signature syntax error");
            }
            auto tag = [&](std::string_view n) { return mail_tag(tags, n); };
            if (auto a = tag("a")) {
                r.algorithm = string(a->value);
            }
            if (auto d = tag("d")) {
                r.domain = string(mail_domain(d->value));
            }
            if (auto s = tag("s")) {
                r.selector = string(mail_lowered(s->value));
            }
            if (auto b = tag("b")) {
                r.signature = string(mail_no_space(b->value));
            }
            auto v = tag("v");
            if (!v || v->value != "1") {
                return dkim_fail(r, status::permerror, "incompatible version");
            }
            for (auto n : {"a", "b", "bh", "d", "h", "s"}) {
                if (!tag(n)) {
                    return dkim_fail(r, status::permerror, "signature missing required tag");
                }
            }
            std::string a = mail_lowered(tag("a")->value);
            if (a == "rsa-sha256") {
                sig.alg = algorithm::rsa_sha256;
            } else if (a == "ed25519-sha256") {
                sig.alg = algorithm::ed25519_sha256;
            } else if (a == "rsa-sha1") {
                return dkim_fail(r, status::permerror, "rsa-sha1 is not accepted (RFC 8301)");
            } else {
                return dkim_fail(r, status::permerror, "unsupported algorithm");
            }
            auto b = dkim_base64(tag("b")->value);
            auto bh = dkim_base64(tag("bh")->value);
            if (!b || !bh || b->empty()) {
                return dkim_fail(r, status::permerror, "signature syntax error");
            }
            sig.b = std::move(*b);
            sig.bh = std::move(*bh);
            sig.domain = mail_domain(tag("d")->value);
            sig.selector = mail_lowered(tag("s")->value);
            if (!mail_valid_domain(sig.domain, false) || !mail_valid_domain(sig.selector, false)) {
                return dkim_fail(r, status::permerror, "signature syntax error");
            }
            sig.names = dkim_names(tag("h")->value);
            bool from = false;
            for (auto n : sig.names) {
                if (n.empty()) {
                    return dkim_fail(r, status::permerror, "signature syntax error");
                }
                from |= mail_iequal(n, "from");
            }
            if (!from) {
                return dkim_fail(r, status::permerror, "From field not signed");
            }
            if (auto c = tag("c")) {
                std::string cv = mail_lowered(c->value);
                size_t slash = cv.find('/');
                std::string h = cv.substr(0, slash);
                std::string bd = slash == std::string::npos ? std::string("simple") : cv.substr(slash + 1);
                auto canon = [](const std::string& s, canonicalization& out) {
                    if (s == "simple") {
                        out = canonicalization::simple;
                    } else if (s == "relaxed") {
                        out = canonicalization::relaxed;
                    } else {
                        return false;
                    }
                    return true;
                };
                if (!canon(h, sig.head) || !canon(bd, sig.body)) {
                    return dkim_fail(r, status::permerror, "unsupported canonicalization");
                }
            }
            if (auto i = tag("i")) {
                std::string id(mail_trim(i->value));
                size_t at = id.rfind('@');
                if (at == std::string::npos || !mail_under(mail_domain(std::string_view(id).substr(at + 1)), sig.domain)) {
                    return dkim_fail(r, status::permerror, "domain mismatch");
                }
                sig.identity = id;
            } else {
                sig.identity = "@" + sig.domain;
            }
            r.identity = string(sig.identity);
            if (auto l = tag("l")) {
                if (!dkim_number(l->value, sig.length)) {
                    return dkim_fail(r, status::permerror, "signature syntax error");
                }
            }
            if (auto q = tag("q")) {
                bool dns_txt = false;
                for (auto m : dkim_names(q->value)) {
                    dns_txt |= mail_iequal(m, "dns/txt");
                }
                if (!dns_txt) {
                    return dkim_fail(r, status::permerror, "unsupported query method");
                }
            }
            uint64_t t = 0, x = 0;
            bool has_t = false;
            if (auto tt = tag("t")) {
                if (!dkim_number(tt->value, t)) {
                    return dkim_fail(r, status::permerror, "signature syntax error");
                }
                has_t = true;
            }
            if (auto xx = tag("x")) {
                if (!dkim_number(xx->value, x)) {
                    return dkim_fail(r, status::permerror, "signature syntax error");
                }
                if (has_t && x < t) {
                    return dkim_fail(r, status::permerror, "signature syntax error");
                }
                if (now > 0 && uint64_t(now) > x) {
                    return dkim_fail(r, status::permerror, "signature expired");
                }
            }
            return true;
        }

        dkim::status dkim_parse_key(std::string_view text, const DkimSignature& sig, DkimPublic& key, const char*& why) {
            vector<MailTag> tags;
            if (!mail_tag_list(text, tags)) {
                why = "key syntax error";
                return status::permerror;
            }
            if (auto v = mail_tag(tags, "v"); v && (v != &tags[0] || v->value != "DKIM1")) {
                why = "key syntax error";
                return status::permerror;
            }
            auto p = mail_tag(tags, "p");
            if (!p) {
                why = "key syntax error";
                return status::permerror;
            }
            if (auto h = mail_tag(tags, "h")) {
                bool ok = false;
                for (auto n : dkim_names(h->value)) {
                    ok |= mail_iequal(n, "sha256");
                }
                if (!ok) {
                    why = "inappropriate hash algorithm";
                    return status::permerror;
                }
            }
            if (auto s = mail_tag(tags, "s")) {
                bool ok = false;
                for (auto n : dkim_names(s->value)) {
                    ok |= n == "*" || mail_iequal(n, "email");
                }
                if (!ok) {
                    why = "inappropriate service type";
                    return status::permerror;
                }
            }
            if (auto t = mail_tag(tags, "t")) {
                for (auto f : dkim_names(t->value)) {
                    key.testing |= mail_iequal(f, "y");
                    key.strict |= mail_iequal(f, "s");
                }
            }
            std::string k = "rsa";
            if (auto kt = mail_tag(tags, "k")) {
                k = mail_lowered(kt->value);
            }
            bool want_rsa = sig.alg == algorithm::rsa_sha256;
            if ((want_rsa && k != "rsa") || (!want_rsa && k != "ed25519")) {
                why = "inappropriate key algorithm";
                return status::permerror;
            }
            std::string bytes64 = mail_no_space(p->value);
            if (bytes64.empty()) {
                why = "key revoked";
                return status::permerror;
            }
            auto der = dkim_base64(bytes64);
            if (!der) {
                why = "key syntax error";
                return status::permerror;
            }
            if (want_rsa) {
                auto r = crypto::rsa::public_key::from_pkix_der(*der);
                if (!r) {
                    r = crypto::rsa::public_key::from_pkcs1_der(*der);
                }
                if (!r) {
                    why = "key syntax error";
                    return status::permerror;
                }
                if (r->bits() < 1024) {
                    why = "key too small (RFC 8301)";
                    return status::permerror;
                }
                key.rsa.emplace(std::move(*r));
            } else {
                auto e = crypto::ed25519::public_key::from_bytes(*der);
                if (!e) {
                    why = "key syntax error";
                    return status::permerror;
                }
                key.ed.emplace(std::move(*e));
            }
            return status::pass;
        }

        DkimText::DkimText(std::string_view m) {
            if (mail_has_bare_lf(m)) {
                copy = mail_crlf(m);
                view = copy;
            } else {
                view = m;
            }
        }

        // rules-lint: ok short: a domain
        async::task<DkimKeyLookup> dkim_fetch_key(std::string selector, std::string domain, dkim::algorithm alg, net::dns::options o,
                                                         time_point deadline) {
            // rules-lint: ok a key from DNS, at most one TXT answer; the waits are lookups the resolver bounds (dns::options::timeout an attempt, resolv.conf's or 5
            // s, attempts rounds; sgcl/net/dns.h)
            DkimKeyLookup out;
            string name = string::concat(string(selector), "._domainkey.", string(domain), ".");
            auto txt = co_await DnsAccess::mail_txt(name, o, deadline);
            if (!txt) {
                auto c = txt.error().code();
                if (c == net::errc::host_not_found || c == net::errc::no_data) {
                    out.status = status::permerror;
                    out.why = "no key for signature";
                } else {
                    out.status = status::temperror;
                    out.why = "key unavailable";
                }
                co_return out;
            }
            DkimSignature sig;
            sig.alg = alg;
            dkim::status got = status::none;
            for (auto& t : *txt) {
                DkimPublic k;
                const char* w = nullptr;
                dkim::status st = dkim_parse_key(t.as_string_view(), sig, k, w);
                if (st == status::pass) {
                    out.key = std::move(k);
                    out.status = status::pass;
                    co_return out;
                }
                if (got == status::none) {
                    out.why = w;
                    got = st;
                }
            }
            out.status = status::permerror;
            co_return out;
        }

        async::task<dkim::result> dkim_verify_one(MailSplit split, size_t index, int64_t now, net::dns::options o, time_point deadline) {
            dkim::result r;
            // rules-lint: ok the program's message's signature header, held for the call it awaits
            DkimSignature sig;
            const MailHeaderField& own = split.fields[index];
            if (!dkim_parse_signature(own.raw, now, sig, r)) {
                co_return r;
            }
            // the key (§6.1.2), within the verification's time (verify_options::timeout)
            if (deadline != time_point() && sgcl::clock::now() >= deadline) {
                r.status = status::temperror;
                r.reason = string("the verification took longer than its timeout");
                co_return r;
            }
            auto found = co_await dkim_fetch_key(sig.selector, sig.domain, sig.alg, o, deadline);
            if (found.status == status::temperror && deadline != time_point() && sgcl::clock::now() >= deadline) {
                found.why = "the verification took longer than its timeout";
            }
            if (found.status != status::pass) {
                r.status = found.status;
                r.reason = string(found.why);
                co_return r;
            }
            DkimPublic key = std::move(found.key);
            r.testing = key.testing;
            if (key.strict) {
                size_t at = sig.identity.rfind('@');
                if (mail_domain(std::string_view(sig.identity).substr(at + 1)) != sig.domain) {
                    r.status = status::permerror;
                    r.reason = string("domain mismatch");
                    co_return r;
                }
            }
            // the body (§6.1.3)
            uint64_t total = 0;
            auto bh = dkim_body_hash(split.body, sig.body, sig.length, total);
            if (sig.length != UINT64_MAX && sig.length > total) {
                r.status = status::permerror;
                r.reason = string("body length tag exceeds the body");
                co_return r;
            }
            r.body_partially_signed = sig.length < total;   // l= short of the canonical body (UINT64_MAX: no l=)
            if (sig.bh.size() != bh.size() || !crypto::detail::equal_bytes(reinterpret_cast<const unsigned char*>(bh.data()), reinterpret_cast<const unsigned char*>(sig.bh.data()), bh.size())) {
                r.status = status::fail;
                r.reason = string("body hash did not verify");
                co_return r;
            }
            // the head
            auto hh = dkim_head_hash(split.fields, sig.names, own.raw, sig.head);
            span<const byte> digest(hh.data(), hh.size());
            bool ok = key.rsa ? key.rsa->verify_digest(crypto::hash_id::sha256, digest, sig.b) : key.ed->verify(digest, sig.b);
            if (!ok) {
                r.status = status::fail;
                r.reason = string("signature did not verify");
                co_return r;
            }
            r.status = status::pass;
            co_return r;
        }

        async::task<vector<dkim::result>> dkim_verify(string message, verify_options o) {
            // rules-lint: ok the program's message, copied at the call, held for the call it awaits
            DkimText text(message.as_string_view());
            MailSplit split = mail_split(text.view);
            vector<dkim::result> out;
            int64_t now = dkim_unix(o.at);
            // one deadline over every key lookup, as arc's (zero: none)
            const time_point deadline = o.timeout > duration::zero() ? sgcl::clock::now() + o.timeout : time_point();
            for (size_t i = 0; i < split.fields.size() && out.size() < o.max_signatures; ++i) {
                if (mail_iequal(split.fields[i].name, "DKIM-Signature")) {
                    out.push_back(co_await dkim_verify_one(split, i, now, o.dns, deadline));
                }
            }
            co_return out;
        }

        void dkim_fold(std::string& field, size_t& col, std::string_view piece) {
            if (col + piece.size() + 1 > 76) {
                field += "\r\n\t";
                col = 8;
            } else if (col > 0) {
                field += ' ';
                ++col;
            }
            field += piece;
            col += piece.size();
        }

        auto SignerAccess::sign_digest(const signer& sg, const array<byte, 32>& hh, const char* op) -> expected<std::string, io::error> {
            const SignerState& st = state(sg);
            const auto& b64 = encoding::base64::standard;
            span<const byte> digest(hh.data(), hh.size());
            const crypto::detail::KeyUse<const SignerState> use(st);
            if (!use) {
                return unexpected(closed_error(op, string("the signer is closed")));
            }
            if (st.token) {
                // rsa-sha256: PKCS #1 v1.5 over the digest; ed25519-sha256:
                // Ed25519 over the digest as its message (RFC 8463 §3)
                auto s = st.token->kind() == crypto::x509::key_kind::rsa ? st.token->sign_digest(crypto::hash_id::sha256, digest) : st.token->sign(digest);
                if (!s) {
                    return unexpected(io::error(s.error().code(), op, s.error().message()));
                }
                // rules-lint: ok K6: the signature, public in the header
                return std::string(b64.encode(*s).as_string_view());
            }
            if (st.key->rsa) {
                auto s = st.key->rsa->sign_digest(crypto::hash_id::sha256, digest);
                return std::string(b64.encode(s).as_string_view());
            }
            auto s = st.key->ed->sign(digest);
            // rules-lint: ok K6: the signature, public in the header
            return std::string(b64.encode(span<const byte>(s.data(), s.size())).as_string_view());
        }

        auto SignerAccess::sign(std::string_view message, const signer& sg, const sign_options& o) -> expected<string, io::error> {
            const SignerState& st = state(sg);
            DkimText text(message);
            MailSplit split = mail_split(text.view);
            bool has_from = false;
            for (auto& f : split.fields) {
                has_from |= mail_iequal(f.name, "from");
            }
            if (split.malformed || split.fields.empty() || !has_from) {
                return unexpected(net_error(net::errc::malformed_message, "dkim sign", string(split.fields.empty() ? "no head" : !has_from ? "no From field" : "a line of the head without a colon")));
            }
            if (!o.identity.empty()) {
                std::string_view id = o.identity.as_string_view();
                size_t at = id.rfind('@');
                if (at == std::string_view::npos || !mail_under(mail_domain(id.substr(at + 1)), st.domain.as_string_view())) {
                    return unexpected(net_error(net::errc::invalid_address, "dkim sign", o.identity));
                }
            }
            uint64_t total = 0;
            uint64_t limit = o.body_length ? *o.body_length : UINT64_MAX;
            auto bh = dkim_body_hash(split.body, o.body, limit, total);
            if (o.body_length && *o.body_length > total) {
                return unexpected(net_error(net::errc::malformed_message, "dkim sign", string("l= past the body's canonical length")));
            }
            // h=: each name as many times as the message has it, once more oversigned
            vector<std::string_view> wanted;
            if (o.headers.empty()) {
                for (auto n : DkimDefaultHeaders) {
                    wanted.push_back(n);
                }
            } else {
                wanted.push_back("from");
                for (auto& n : o.headers) {
                    if (!mail_iequal(n.as_string_view(), "from")) {
                        wanted.push_back(n.as_string_view());
                    }
                }
            }
            vector<std::string> names;
            for (auto n : wanted) {
                size_t count = 0;
                for (auto& f : split.fields) {
                    count += mail_iequal(f.name, n);
                }
                if (count == 0 && o.headers.empty()) {
                    continue;
                }
                if (count == 0 || o.oversign) {
                    ++count;
                }
                for (size_t i = 0; i < count; ++i) {
                    names.push_back(mail_lowered(n));
                }
            }
            const auto& b64 = encoding::base64::standard;
            int64_t t = dkim_unix(o.time);
            std::string field = "DKIM-Signature:";
            size_t col = field.size();
            auto put = [&](std::string piece) { dkim_fold(field, col, piece); };
            put("v=1;");
            put(st.alg == algorithm::rsa_sha256 ? "a=rsa-sha256;" : "a=ed25519-sha256;");
            put(std::string("c=") + (o.header == canonicalization::relaxed ? "relaxed" : "simple") + "/" + (o.body == canonicalization::relaxed ? "relaxed" : "simple") + ";");
            put("d=" + std::string(st.domain.as_string_view()) + ";");
            put("s=" + std::string(st.selector.as_string_view()) + ";");
            put("t=" + std::to_string(t) + ";");
            if (o.expiration > duration::zero()) {
                put("x=" + std::to_string(t + o.expiration.milliseconds() / 1000) + ";");
            }
            if (!o.identity.empty()) {
                put("i=" + std::string(o.identity.as_string_view()) + ";");
            }
            if (o.body_length) {
                put("l=" + std::to_string(*o.body_length) + ";");
            }
            for (size_t i = 0; i < names.size(); ++i) {
                std::string piece = (i == 0 ? "h=" : "") + names[i] + (i + 1 < names.size() ? ":" : ";");
                if (i == 0) {
                    put(piece);
                    continue;
                }
                if (col + piece.size() > 76) {
                    field += "\r\n\t";
                    col = 8;
                }
                field += piece;
                col += piece.size();
            }
            put("bh=" + std::string(b64.encode(span<const byte>(bh.data(), bh.size())).as_string_view()) + ";");
            put("b=");
            vector<std::string_view> hn;
            for (auto& n : names) {
                hn.push_back(n);
            }
            auto hh = dkim_head_hash(split.fields, hn, field + "\r\n", o.header);
            auto signed_b = sign_digest(sg, hh, "dkim sign");
            if (!signed_b) {
                return unexpected(signed_b.error());
            }
            const std::string& sig = *signed_b;
            size_t at = 0;
            while (at < sig.size()) {
                size_t room = col < 76 ? 76 - col : 0;
                if (room < 8) {
                    field += "\r\n\t ";
                    col = 9;
                    room = 76 - col;
                }
                size_t n = std::min(room, sig.size() - at);
                field.append(sig, at, n);
                col += n;
                at += n;
            }
            field += "\r\n";
            field.append(text.view.data(), text.view.size());
            return string(field);
        }
    }
}

namespace sgcl::inline v1::net::dkim {
    string to_string(status s) noexcept {
        switch (s) {
            case status::none: return string("none");
            case status::pass: return string("pass");
            case status::fail: return string("fail");
            case status::policy: return string("policy");
            case status::neutral: return string("neutral");
            case status::temperror: return string("temperror");
            case status::permerror: return string("permerror");
        }
        return string("none");
    }

    namespace detail {
        char* DkimBody::room(size_t n) {
            if (used + n > buf.size()) {
                flush();
                if (n > buf.size()) {
                    buf.resize(std::max(n, size_t(65536)));
                }
            }
            return buf.data() + used;
        }

        void DkimBody::take(size_t n) {
            total += n;
            uint64_t left = limit - hashed;
            size_t keep = left < n ? size_t(left) : n;
            if (at_stops.size() < stops.size()) [[unlikely]] {
                stop_within(keep);
            }
            used += keep;
            hashed += keep;
        }

        void DkimBody::stop_within(size_t& keep) {
            while (at_stops.size() < stops.size() && stops[at_stops.size()] - hashed <= keep) {
                const size_t part = size_t(stops[at_stops.size()] - hashed);
                h.update(span<const byte>(reinterpret_cast<const byte*>(buf.data()), used + part));
                crypto::sha256 at = h;
                at_stops.push_back(at.value());
                move_bytes(buf.data(), buf.data() + used + part, keep - part);
                used = 0;
                hashed += part;
                keep -= part;
            }
        }

        void DkimBody::flush() {
            if (used) {
                h.update(span<const byte>(reinterpret_cast<const byte*>(buf.data()), used));
                used = 0;
            }
        }

        // The first byte of a line (its trailing WSP gone) that the relaxed
        // form changes: a HTAB, or a SP with WSP after it; the size when
        // none. Most lines have none and go over whole
        size_t dkim_first_wsp_change(const char* p, size_t n) noexcept {
            size_t i = 0;
#if defined(SGCL_TEXT_SIMD)
            namespace text_simd = sgcl::detail::text_simd;
            for (; i + 17 <= n; i += 16) {
                const auto a = text_simd::Bytes16::load(p + i), b = text_simd::Bytes16::load(p + i + 1);
                if (uint64_t m = (a.eq('\t') | (a.eq(' ') & (b.eq(' ') | b.eq('\t')))).mask()) {
                    return i + text_simd::first_lane(m);
                }
            }
#endif
            for (; i < n; ++i) {
                if (p[i] == '\t' || (p[i] == ' ' && i + 1 < n && mail_wsp(p[i + 1]))) {
                    return i;
                }
            }
            return n;
        }

        void DkimBody::line(std::string_view l) {
            if (relaxed) {
                // WSP at the line's end dropped, runs of WSP made one SP
                size_t end = l.size();
                while (end > 0 && mail_wsp(l[end - 1])) {
                    --end;
                }
                l = l.substr(0, end);
            }
            if (l.empty()) {
                ++empty_lines;
                return;
            }
            char* out = room(2 * empty_lines + l.size() + 2);
            size_t n = 0;
            for (; empty_lines; --empty_lines) {
                out[n++] = '\r';
                out[n++] = '\n';
            }
            if (!relaxed) {
                copy_bytes(out + n, l.data(), l.size());
                n += l.size();
            } else {
                // the bytes up to the first change whole; from it, branchless:
                // a WSP written as SP, a WSP after a WSP not counted (the
                // byte before the change is no WSP)
                const size_t same = dkim_first_wsp_change(l.data(), l.size());
                copy_bytes(out + n, l.data(), same);
                n += same;
                l.remove_prefix(same);
                bool prev = false;
                for (char c : l) {
                    bool w = mail_wsp(c);
                    out[n] = w ? ' ' : c;
                    n += size_t(!(w & prev));
                    prev = w;
                }
            }
            out[n++] = '\r';
            out[n++] = '\n';
            take(n);
        }

        void DkimBody::body(std::string_view b) {
            buf.resize(65536);
            // the lines end at CRLF: the LFs of 64 bytes at a time in one
            // mask, an LF with a CR before it in the line ends one
            namespace text_simd = sgcl::detail::text_simd;
            const char* const end = b.data() + b.size();
            const char* start = b.data();
            auto lfs = text_simd::block_scanner(start, end, text_simd::small_set('\n'));
            for (;;) {
                const char* q = lfs.next();
                if (q == end) {
                    if (start != end) {
                        line(std::string_view(start, size_t(end - start)));
                    }
                    break;
                }
                if (q != start && q[-1] == '\r') {
                    line(std::string_view(start, size_t(q - 1 - start)));
                    start = q + 1;
                }
            }
            if (!relaxed && total == 0) {
                char* out = room(2);   // an empty body is one CRLF in simple (§3.4.3)
                out[0] = '\r';
                out[1] = '\n';
                take(2);
            }
            flush();
            // a stop at the very end that no line reached (l=0 of a
            // relaxed body of empty lines): the whole hash; one past the
            // end is never reached (that l= exceeds the body)
            while (at_stops.size() < stops.size() && stops[at_stops.size()] == hashed) {
                at_stops.push_back(h.value());
            }
        }

        bool dkim_fail(dkim::result& r, dkim::status s, const char* why) {
            r.status = s;
            r.reason = string(why);
            return false;
        }
    }
}

namespace sgcl::inline v1::net::dkim {
    expected<string, io::error> signer::sign(string_view message) const {
        // rules-lint: ok K6: the signature's header, public
        return detail::SignerAccess::sign(message, *this, sign_options());
    }

    expected<string, io::error> signer::sign(string_view message, const sign_options& o) const {
        // rules-lint: ok K6: the signature's header, public
        return detail::SignerAccess::sign(message, *this, o);
    }

    vector<result> verify(const string& message, const verify_options& o) {
        return detail::dkim_verify(message, o).wait();
    }

    async::task<vector<result>> async_verify(string message, verify_options o) noexcept {
        return detail::dkim_verify(std::move(message), std::move(o));
    }
}
