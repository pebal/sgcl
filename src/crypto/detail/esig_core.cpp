//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What the three advanced signatures share (esig_core.h)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/esig.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/crypto/tsp.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/crypto/x509_revocation.h>
#include <sgcl/time/datetime.h>
#include <src/crypto/detail/esig_core.h>
#include <src/crypto/detail/tsp_verify.h>
#include <src/crypto/detail/revocation_access.h>

#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::crypto::detail::esig {
    namespace {
        constexpr const char* Commitments[] = {"", "1.2.840.113549.1.9.16.6.1", "1.2.840.113549.1.9.16.6.2", "1.2.840.113549.1.9.16.6.3",
                                               "1.2.840.113549.1.9.16.6.4", "1.2.840.113549.1.9.16.6.5", "1.2.840.113549.1.9.16.6.6"};

        bool same(span<const byte> a, span<const byte> b) noexcept {
            return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size()) == 0);
        }

        error fail(x509::reason why, std::string_view who, const std::string& what) {
            return error(why, string(std::string(who) + what));
        }

        const char* level_name(level l) noexcept {
            switch (l) {
                case level::b_b: return "B-B";
                case level::b_t: return "B-T";
                case level::b_lt: return "B-LT";
                default: return "B-LTA";
            }
        }

    }

    const char* commitment_oid(commitment c) noexcept {
        return Commitments[int(c)];
    }

    commitment commitment_of(std::string_view oid) noexcept {
        for (int i = 1; i < 7; ++i) {
            if (oid == Commitments[i]) {
                return commitment(i);
            }
        }
        return commitment::none;
    }

    async::task<expected<tsp::token, error>> stamp(const sign_options& o, hash_id h, vector<byte> digest) {
        // a hash tsp::request takes (it throws for others): o.hash, or a
        // SignerInfo's digest read from the input (SHA-1 there), is an error
        // of the extension, never an exception (the review of c1-g13's E1)
        if (!stamp_hash(h)) {
            co_return unexpected(error(errc::unsupported, string("a time-stamp of a hash other than SHA-256, SHA-384, SHA-512 (SHA-1 refused as insecure)")));
        }
        auto req = tsp::request::of_digest(h, digest);
        co_return co_await o.timestamps(req);
    }

    async::task<expected<validation_data, error>> gather(const sign_options& o, vector<x509::chain> chains) {
        validation_data out;
        for (const auto& c : o.validation.certificates) {
            out.certificates.push_back(c);
        }
        for (const auto& r : o.validation.ocsp) {
            out.ocsp.push_back(r);
        }
        for (const auto& r : o.validation.crls) {
            out.crls.push_back(r);
        }
        if (o.revocation) {
            for (const auto& chain : chains) {
                auto got = co_await o.revocation(chain);
                if (!got) {
                    co_return unexpected(got.error());
                }
                for (const auto& c : got->certificates) {
                    out.certificates.push_back(c);
                }
                for (const auto& r : got->ocsp) {
                    bool seen = false;
                    for (const auto& have : out.ocsp) {
                        seen = seen || same(have.raw(), r.raw());
                    }
                    if (!seen) {
                        out.ocsp.push_back(r);
                    }
                }
                for (const auto& r : got->crls) {
                    bool seen = false;
                    for (const auto& have : out.crls) {
                        seen = seen || same(have.raw(), r.raw());
                    }
                    if (!seen) {
                        out.crls.push_back(r);
                    }
                }
            }
        }
        make_unique(out.certificates);
        co_return out;
    }

    expected<void, error> check_revocation(const x509::chain& chain, const validation_data& data, time::datetime t, std::string_view who) {
        RevocationCheck r(data);
        return r.check(chain, t, who);
    }

    auto RevocationCheck::_of(const x509::certificate& cert, const x509::certificate& issuer) -> const std::vector<Shown>& {
        namespace xd = x509::detail;
        const auto c = cert.raw(), i = issuer.raw();
        std::string key = std::to_string(c.size()) + ":";
        key.append(reinterpret_cast<const char*>(c.data()), c.size());
        key.append(reinterpret_cast<const char*>(i.data()), i.size());
        auto [it, fresh_pair] = _pairs.try_emplace(std::move(key));
        if (!fresh_pair) {
            return it->second;
        }
        std::vector<Shown>& out = it->second;
        // what the issuer signed, each response and list checked once for it
        auto& by = _issuers[std::string(reinterpret_cast<const char*>(i.data()), i.size())];
        if (by.ocsp.size() != _data.ocsp.size() || by.crls.size() != _data.crls.size()) {
            by.ocsp.assign(_data.ocsp.size(), 0);
            by.crls.assign(_data.crls.size(), 0);
        }
        for (size_t k = 0; k < _data.ocsp.size(); ++k) {
            const auto& r = _data.ocsp[k];
            x509::ocsp_verify_options vo;
            vo.time = r.produced_at();
            if (by.ocsp[k] == 0) {
                by.ocsp[k] = xd::RevocationAccess::ocsp_signed(r, issuer, vo) ? 1 : -1;
            }
            if (by.ocsp[k] < 0) {
                continue;
            }
            auto single = xd::RevocationAccess::ocsp_single(r, cert, issuer, vo);
            if (!single) {
                continue;
            }
            Shown s;
            s.ocsp = true;
            s.status = single->status;
            s.this_update = single->this_update.unix_micro();
            s.has_next = bool(single->next_update);
            s.next_update = single->next_update ? single->next_update->unix_micro() : 0;
            s.has_revocation = bool(single->revocation_time);
            s.revocation_time = single->revocation_time ? single->revocation_time->unix_micro() : 0;
            out.push_back(s);
        }
        const auto ci = cert.raw_issuer();
        for (size_t k = 0; k < _data.crls.size(); ++k) {
            const auto& crl = _data.crls[k];
            // a delta, or a list of another issuer, says nothing of the
            // certificate (status_of: revocation_unknown, before the signature)
            const auto li = crl.raw_issuer();
            if (crl.is_delta() || li.size() != ci.size() || (ci.size() != 0 && std::memcmp(li.data(), ci.data(), ci.size()) != 0)) {
                continue;
            }
            if (by.crls[k] == 0) {
                by.crls[k] = crl.check_signature_from(issuer) ? 1 : -1;
            }
            if (by.crls[k] < 0) {
                continue;
            }
            auto st = xd::RevocationAccess::crl_status(crl, cert, crl.this_update().unix_seconds());
            if (!st) {
                continue;
            }
            Shown s;
            s.status = *st;
            s.this_update = crl.this_update().unix_micro();
            s.has_next = bool(crl.next_update());
            s.next_update = crl.next_update() ? crl.next_update()->unix_micro() : 0;
            if (*st == x509::revocation_status::revoked) {
                auto entry = crl.lookup(cert);
                s.has_revocation = bool(entry);
                s.revocation_time = entry ? entry->revocation_time.unix_micro() : 0;
            }
            out.push_back(s);
        }
        return out;
    }

    expected<void, error> RevocationCheck::check(const x509::chain& chain, time::datetime t, std::string_view who) {
        const int64_t at = t.unix_micro();
        for (size_t i = 0; i + 1 < chain.size(); ++i) {
            const auto& cert = chain[i];
            auto revoked = [&] {
                return unexpected(fail(x509::reason::revoked, who,
                                       "the certificate \"" + std::string(cert.subject().to_string().as_string_view()) + "\" was revoked before the signature's time"));
            };
            bool shown = false;
            // as the data has them: the OCSP responses first, then the CRLs;
            // current at or after t (fresh), the first that shows a status decides
            for (const auto& s : _of(cert, chain[i + 1])) {
                if (shown) {
                    break;
                }
                if (!(s.this_update >= at || (s.has_next && s.next_update >= at))) {
                    continue;
                }
                if (s.ocsp) {
                    if (s.status == x509::revocation_status::revoked && s.has_revocation && s.revocation_time <= at) {
                        return revoked();
                    }
                    shown = s.status != x509::revocation_status::unknown;
                } else {
                    if (s.status == x509::revocation_status::revoked && (!s.has_revocation || s.revocation_time <= at)) {
                        return revoked();
                    }
                    shown = true;
                }
            }
            if (!shown) {
                return unexpected(fail(x509::reason::revocation_unknown, who,
                                       "no revocation data current at the signature's time for the certificate \"" + std::string(cert.subject().to_string().as_string_view()) +
                                           "\""));
            }
        }
        return {};
    }

    TsaCheck::TsaCheck(const verify_options& o, const x509::chain& extra) {
        _v.chain = o.timestamps;
        if (!_v.chain.roots) {
            _v.chain.roots = o.chain.roots;
        }
        auto pool = x509::certificate_pool();
        for (const auto& c : o.timestamps.intermediates.certificates()) {
            pool.add(c);
        }
        for (const auto& c : extra) {
            pool.add(c);
        }
        _v.chain.intermediates = pool;
        _v.certificates = extra;
        for (const auto& c : extra) {
            _signers.add(c);
        }
    }

    expected<tsp::verified, error> TsaCheck::check(const tsp::token& t, hash_id h, span<const byte> digest, time::datetime at) {
        if (!stamp_hash(t.hash()) || !stamp_hash(h)) {
            return unexpected(error(errc::verification, string("a time-stamp of a message imprint other than SHA-256, SHA-384, SHA-512 (SHA-1 refused as insecure)")));
        }
        _v.chain.time = at;
        return tsp::detail::verify_token_digest(t, h, digest, _v, true, &_signers);
    }

    Hasher::Hasher(hash_id h) noexcept
    : _h(h) {
    }

    void Hasher::update(span<const byte> data) noexcept {
        switch (_h) {
            case hash_id::sha384: _s384.update(data); break;
            case hash_id::sha512: _s512.update(data); break;
            default: _s256.update(data); break;
        }
    }

    void Hasher::update(std::string_view data) noexcept {
        update(span<const byte>(reinterpret_cast<const byte*>(data.data()), data.size()));
    }

    vector<byte> Hasher::digest() const {
        switch (_h) {
            case hash_id::sha384: {
                const auto d = _s384.digest();
                return vector<byte>(d.data(), d.data() + d.size());
            }
            case hash_id::sha512: {
                const auto d = _s512.digest();
                return vector<byte>(d.data(), d.data() + d.size());
            }
            default: {
                const auto d = _s256.digest();
                return vector<byte>(d.data(), d.data() + d.size());
            }
        }
    }

    x509::verify_options signer_options(const verify_options& o, const x509::chain& extra, time::datetime t) {
        x509::verify_options v = o.chain;
        auto pool = x509::certificate_pool();
        for (const auto& c : o.chain.intermediates.certificates()) {
            pool.add(c);
        }
        for (const auto& c : extra) {
            pool.add(c);
        }
        v.intermediates = pool;
        v.time = t;
        if (v.key_usages.empty()) {
            v.key_usages.push_back(x509::ext_key_usage::any);
        }
        return v;
    }

    expected<void, error> require(const verify_options& o, level reached, const std::string& why, std::string_view who) {
        if (int(reached) >= int(o.require)) {
            return {};
        }
        std::string m = std::string(who) + "the signature is of level " + level_name(reached) + ", below the " + level_name(o.require) + " required";
        if (!why.empty()) {
            m += ": ";
            m += why;
        }
        return unexpected(error(errc::verification, string(m)));
    }

    time::datetime now_of(const verify_options& o) noexcept {
        return o.at ? *o.at : time::now();
    }

    bool BytesSet::insert(span<const byte> b) {
        return _s.insert(std::string_view(reinterpret_cast<const char*>(b.data()), b.size())).second;
    }

    bool BytesSet::contains(span<const byte> b) const noexcept {
        return _s.contains(std::string_view(reinterpret_cast<const char*>(b.data()), b.size()));
    }

    void make_unique(x509::chain& c) {
        BytesSet seen;
        size_t kept = 0;
        for (size_t i = 0; i < c.size(); ++i) {
            if (seen.insert(c[i].raw())) {
                if (kept != i) {
                    c[kept] = c[i];
                }
                ++kept;
            }
        }
        while (c.size() > kept) {
            c.pop_back();
        }
    }

    void append_unique(x509::chain& to, const x509::chain& from) {
        for (const auto& c : from) {
            to.push_back(c);
        }
        make_unique(to);
    }
}
