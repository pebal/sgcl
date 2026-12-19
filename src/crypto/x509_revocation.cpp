//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/x509_revocation.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/sha1.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/crypto/x509_revocation.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/pem.h>
#include <sgcl/time/datetime.h>
#include <src/crypto/detail/x509_cert_state.h>
#include <src/crypto/detail/x509_verify.h>
#include <src/crypto/x509_revocation_state.h>
#include <src/crypto/detail/revocation_access.h>
#include <src/crypto/x509_state.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <utility>

namespace sgcl::inline v1::crypto::x509 {
    expected<ocsp_request, error> ocsp_request::make(const certificate& cert, const certificate& issuer, const ocsp_request_options& o) {
        const auto& c = detail::PoolAccess::data(cert);
        const auto& i = detail::PoolAccess::data(issuer);
        if (!detail::same_slice(cert.raw_issuer(), issuer.raw_subject())) {
            return unexpected<error>(detail::reject(reason::unknown_authority, "the issuer given, " + detail::describe(i) + ", is not the issuer of " + detail::describe(c)));
        }
        if (c.serial.size() > detail::max_ocsp_serial) {
            return unexpected<error>(error(errc::unsupported, string("sgcl::crypto::x509: a serial number of " + std::to_string(c.serial.size()) + " bytes, longer than the 64 an OCSP request is made for")));
        }
        const unsigned char* kp;
        size_t kn;
        if (!detail::key_bits(issuer.raw_subject_public_key_info(), kp, kn)) {
            return unexpected<error>(error(errc::malformed, string("sgcl::crypto::x509: the issuer's public key cannot be read")));
        }
        const unsigned char* op;
        size_t on;
        detail::hash_oid(o.hash, op, on);
        auto d = make_tracked<detail::OcspRequestData>();
        d->hash = o.hash;
        d->name_hash = digest(o.hash, issuer.raw_subject());
        d->key_hash = digest(o.hash, span<const byte>(reinterpret_cast<const byte*>(kp), kn));
        d->serial = c.serial;
        if (o.nonce) {
            d->nonce = random::bytes(16);
        }
        auto raw = detail::write_ocsp_request(d->hash, d->name_hash, d->key_hash, d->serial, d->nonce);
        if (!raw) {   // not with the serial bounded above: every hash and the nonce fit
            return unexpected<error>(error(errc::unsupported, string("sgcl::crypto::x509: an OCSP request too large to write")));
        }
        d->raw = std::move(*raw);
        return ocsp_request(std::move(d));
    }

    expected<ocsp_request, error> ocsp_request::parse(span<const byte> der) noexcept {
        if (der.size() > detail::max_ocsp_size) {
            return unexpected<error>(detail::ocsp_fail(0, "an OCSP request larger than 1 MiB"));
        }
        auto d = make_tracked<detail::OcspRequestData>();
        // parsed from the caller's bytes, copied after: a fuzzer's exact buffer shows an overread
        if (auto r = detail::parse_ocsp_request(*d, der); !r) {
            return unexpected<error>(r.error());
        }
        d->raw = vector<byte>(der.data(), der.data() + der.size());
        return ocsp_request(std::move(d));
    }

    auto ocsp_request::url(string_view responder) const -> string {
        std::string u(responder);
        if (u.empty() || u.back() != '/') {
            u += '/';
        }
        for (char ch : encoding::base64::standard.encode(raw()).as_string_view()) {
            switch (ch) {
                case '+': u += "%2B"; break;
                case '/': u += "%2F"; break;
                case '=': u += "%3D"; break;
                default: u += ch; break;
            }
        }
        return string(u);
    }

    expected<ocsp_response, error> ocsp_response::parse(span<const byte> der) noexcept {
        if (der.size() > detail::max_ocsp_size) {
            return unexpected<error>(detail::ocsp_fail(0, "an OCSP response larger than 1 MiB"));
        }
        auto d = make_tracked<detail::OcspData>();
        // parsed from the caller's bytes, copied after: a fuzzer's exact buffer shows an overread
        if (auto r = detail::parse_ocsp_response(*d, der); !r) {
            return unexpected<error>(r.error());
        }
        d->raw = vector<byte>(der.data(), der.data() + der.size());
        return ocsp_response(std::move(d));
    }

    auto ocsp_response::check_signature_from(const certificate& signer) const noexcept -> expected<void, error> {
        if (_d->status != ocsp_response_status::successful) {
            return unexpected<error>(detail::reject(reason::revocation_unknown, "an OCSP response that is not successful has no signature"));
        }
        const auto& s = detail::PoolAccess::data(signer);
        return detail::check_signed(_d->sig_algorithm, _d->sig_algorithm_oid, raw_tbs(), _d->signature.as_slice(), _d->signature_whole, s.key, "the OCSP response",
                                    detail::describe(s), s.key_error);
    }

    auto ocsp_response::verify(const certificate& cert, const certificate& issuer, const ocsp_verify_options& o) const noexcept -> expected<ocsp_single_response, error> {
        if (auto s = detail::RevocationAccess::ocsp_signed(*this, issuer, o); !s) {
            return unexpected<error>(s.error());
        }
        return detail::RevocationAccess::ocsp_single(*this, cert, issuer, o);
    }

    auto detail::RevocationAccess::ocsp_signed(const ocsp_response& r, const certificate& issuer, const ocsp_verify_options& o) noexcept -> expected<void, error> {
        using detail::reject;
        const auto& d = *r._d;
        const auto& i = detail::PoolAccess::data(issuer);
        if (d.status != ocsp_response_status::successful) {
            return unexpected<error>(reject(reason::revocation_unknown, std::string("the OCSP responder answered ") + ocsp_response::_status_text(d.status)));
        }
        if (d.unhandled_critical) {
            return unexpected<error>(reject(reason::unhandled_critical_extension, "the OCSP response has a critical extension not handled here"));
        }
        const int64_t now = o.time ? o.time->unix_seconds() : time::now().unix_seconds();
        // the signer: the issuer, or a certificate of the response it
        // certified, by the responderID
        const detail::CertData* signer = nullptr;
        if (r._names(i)) {
            signer = &i;
        } else {
            optional<error> why;
            for (const auto& cand : d.certificates) {
                const auto& rc = detail::PoolAccess::data(cand);
                if (!r._names(rc)) {
                    continue;
                }
                if (auto e = ocsp_response::_delegated(rc, i, now); !e) {
                    if (!why) {
                        why = e.error();
                    }
                    continue;
                }
                signer = &rc;
                break;
            }
            if (!signer) {
                if (why) {
                    return unexpected<error>(*why);
                }
                return unexpected<error>(reject(reason::unknown_authority, "the OCSP response is signed by a responder that neither is " + detail::describe(i) + " nor holds a certificate of it"));
            }
        }
        if (auto s = detail::check_signed(d.sig_algorithm, d.sig_algorithm_oid, r.raw_tbs(), d.signature.as_slice(), d.signature_whole, signer->key, "the OCSP response",
                                          detail::describe(*signer), signer->key_error); !s) {
            return unexpected<error>(s.error());
        }
        return {};
    }

    auto detail::RevocationAccess::ocsp_single(const ocsp_response& r, const certificate& cert, const certificate& issuer, const ocsp_verify_options& o) noexcept
        -> expected<ocsp_single_response, error> {
        using detail::reject;
        const auto& d = *r._d;
        const auto& c = detail::PoolAccess::data(cert);
        const auto& i = detail::PoolAccess::data(issuer);
        const int64_t now = o.time ? o.time->unix_seconds() : time::now().unix_seconds();
        const int64_t skew = o.skew.milliseconds() / 1000;
        const ocsp_single_response* found = nullptr;
        for (const auto& s : d.responses) {
            if (detail::cert_id_matches(s.hash, s.issuer_name_hash, s.issuer_key_hash, s.serial_number, c, i)) {
                found = &s;
                break;
            }
        }
        if (!found) {
            return unexpected<error>(reject(reason::revocation_unknown, "the OCSP response holds no status of " + detail::describe(c)));
        }
        const int64_t this_update = found->this_update.unix_seconds();
        if (this_update > now + skew) {
            return unexpected<error>(reject(reason::not_yet_valid, "the OCSP response of " + detail::describe(c) + " is not current yet (thisUpdate ahead)"));
        }
        const int64_t until = found->next_update ? found->next_update->unix_seconds() : this_update + o.max_age.milliseconds() / 1000;
        if (until + skew < now) {
            return unexpected<error>(reject(reason::expired, "the OCSP response of " + detail::describe(c) + " is no longer current (past its nextUpdate)"));
        }
        if (!o.nonce.empty() && d.nonce != o.nonce) {
            return unexpected<error>(reject(reason::revocation_unknown, "the OCSP response does not carry the request's nonce"));
        }
        return *found;
    }

    const char* ocsp_response::_status_text(ocsp_response_status s) noexcept {
        switch (s) {
            case ocsp_response_status::successful: return "successful";
            case ocsp_response_status::malformed_request: return "malformedRequest";
            case ocsp_response_status::internal_error: return "internalError";
            case ocsp_response_status::try_later: return "tryLater";
            case ocsp_response_status::sig_required: return "sigRequired";
            case ocsp_response_status::unauthorized: return "unauthorized";
        }
        return "an unknown status";
    }

    bool ocsp_response::_names(const detail::CertData& c) const noexcept {
        const auto& d = *_d;
        if (!d.responder_name.empty()) {
            return detail::same_bytes(d.responder_name, c.bytes_at(c.subject_at), c.subject_size);
        }
        const unsigned char* kp;
        size_t kn;
        if (!detail::key_bits(c.range(c.spki_at, c.spki_size), kp, kn)) {
            return false;
        }
        auto h = sha1::of(span<const byte>(reinterpret_cast<const byte*>(kp), kn));
        return detail::same_bytes(d.responder_key_hash, reinterpret_cast<const unsigned char*>(h.data()), h.size());
    }

    auto ocsp_response::_delegated(const detail::CertData& r, const detail::CertData& issuer, int64_t now) noexcept -> expected<void, error> {
        using detail::reject;
        // the signature of the responder's certificate, once per process
        // (detail::ResponderMemo)
        const auto key = detail::ResponderMemo::key(r, issuer);
        if (!detail::ResponderMemo::known(key)) {
            if (auto s = detail::check_signature(r, issuer); !s) {
                return unexpected<error>(reject(reason::unknown_authority, "the OCSP responder " + detail::describe(r) + " is not certified by " + detail::describe(issuer)));
            }
            detail::ResponderMemo::add(key);
        }
        bool signing = false;
        for (auto u : r.ext_key_usages) {
            signing |= u == ext_key_usage::ocsp_signing;
        }
        if (!signing) {
            return unexpected<error>(reject(reason::incompatible_usage, "the OCSP responder " + detail::describe(r) + " lacks id-kp-OCSPSigning"));
        }
        if (auto t = detail::check_time(r, now); !t) {
            return t;
        }
        return detail::check_critical(r);
    }

    expected<revocation_list, error> revocation_list::parse(span<const byte> der) noexcept {
        auto d = make_tracked<detail::CrlData>();
        // parsed from the caller's bytes, copied after: a fuzzer's exact buffer shows an overread
        if (auto r = detail::parse_crl(*d, der); !r) {
            return unexpected<error>(r.error());
        }
        d->raw = vector<byte>(der.data(), der.data() + der.size());
        return revocation_list(std::move(d));
    }

    expected<revocation_list, error> revocation_list::from_pem(string_view text) noexcept {
        optional<encoding::pem> found;
        detail::walk_pem(text, [&](expected<encoding::pem, encoding::error>& block) noexcept {
            if (!block || block->type() != "X509 CRL") {
                return false;
            }
            found = std::move(*block);
            return true;
        });
        if (!found) {
            return unexpected<error>(error(errc::malformed, string("sgcl::crypto::x509: no X509 CRL block in the PEM text")));
        }
        return parse(found->bytes().as_slice());
    }

    auto revocation_list::operator[](size_t index) const -> revoked_certificate {
        if (index >= _d->entries.size()) {
            throw out_of_range("sgcl::crypto::x509::revocation_list: an index past the end");
        }
        return _entry(_d->entries[index]);
    }

    auto revocation_list::lookup(span<const byte> serial) const noexcept -> optional<revoked_certificate> {
        const auto* e = _find(reinterpret_cast<const unsigned char*>(serial.data()), serial.size());
        if (!e) {
            return nullopt;
        }
        return _entry(*e);
    }

    auto revocation_list::check_signature_from(const certificate& issuer) const noexcept -> expected<void, error> {
        using detail::reject;
        const auto& i = detail::PoolAccess::data(issuer);
        if (!detail::same_slice(raw_issuer(), issuer.raw_subject())) {
            return unexpected<error>(reject(reason::unknown_authority, "the CRL of \"" + std::string(_d->issuer.to_string().as_string_view()) + "\" is not issued by " + detail::describe(i)));
        }
        if (i.has_key_usage && (i.key_usage_bits & uint16_t(key_usage::crl_sign)) == 0) {
            return unexpected<error>(reject(reason::missing_cert_sign, "the key usage of " + detail::describe(i) + " lacks cRLSign"));
        }
        if (!_d->authority_key_id.empty() && !i.subject_key_id.empty() && _d->authority_key_id != i.subject_key_id) {
            return unexpected<error>(reject(reason::unknown_authority, "the CRL names another key of its issuer than " + detail::describe(i) + "'s"));
        }
        return detail::check_signed(_d->sig_algorithm, _d->sig_algorithm_oid, raw_tbs(), _d->signature.as_slice(), _d->signature_whole, i.key, "the CRL", detail::describe(i),
                                    i.key_error);
    }

    auto revocation_list::status_of(const certificate& cert, const certificate& issuer, optional<time::datetime> time) const noexcept -> expected<revocation_status, error> {
        if (is_delta()) {
            return unexpected<error>(detail::reject(reason::revocation_unknown, "a delta CRL says nothing alone: status_of(cert, issuer, delta) of its complete list"));
        }
        const int64_t now = time ? time->unix_seconds() : time::now().unix_seconds();
        if (!detail::same_slice(cert.raw_issuer(), raw_issuer())) {
            return unexpected<error>(detail::reject(reason::revocation_unknown, "the CRL is of another issuer than that of " + detail::describe(detail::PoolAccess::data(cert))));
        }
        if (auto s = check_signature_from(issuer); !s) {
            return unexpected<error>(s.error());
        }
        return detail::RevocationAccess::crl_status(*this, cert, now);
    }

    auto detail::RevocationAccess::crl_status(const revocation_list& l, const certificate& cert, int64_t now) noexcept -> expected<revocation_status, error> {
        if (l.is_delta()) {
            return unexpected<error>(detail::reject(reason::revocation_unknown, "a delta CRL says nothing alone: status_of(cert, issuer, delta) of its complete list"));
        }
        if (!detail::same_slice(cert.raw_issuer(), l.raw_issuer())) {
            return unexpected<error>(detail::reject(reason::revocation_unknown, "the CRL is of another issuer than that of " + detail::describe(detail::PoolAccess::data(cert))));
        }
        if (auto r = crl_scope(l, cert, now); !r) {
            return unexpected<error>(r.error());
        }
        const auto& c = detail::PoolAccess::data(cert);
        const auto* e = l._find(reinterpret_cast<const unsigned char*>(c.serial.data()), c.serial.size());
        if (e && e->unhandled_critical) {
            return unexpected<error>(detail::reject(reason::unhandled_critical_extension, "the CRL's entry of " + detail::describe(c) + " has a critical extension not handled here"));
        }
        if (e && e->reason != uint8_t(revocation_reason::remove_from_crl)) {
            return revocation_status::revoked;
        }
        if (l._d->only_some_reasons) {
            return unexpected<error>(detail::reject(reason::revocation_unknown, "the CRL covers only some reasons, and does not list " + detail::describe(c)));
        }
        return revocation_status::good;
    }

    auto revocation_list::_entry(const detail::CrlEntry& e) const noexcept -> revoked_certificate {
        revoked_certificate r;
        r.serial_number = _d->range(e.serial_at, e.serial_size);
        r.revocation_time = detail::utc(e.revoked);
        r.reason = revocation_reason(e.reason);
        if (e.invalidity != std::numeric_limits<int64_t>::min()) {
            r.invalidity_date = detail::utc(e.invalidity);
        }
        return r;
    }

    auto revocation_list::_find(const unsigned char* serial, size_t n) const noexcept -> const detail::CrlEntry* {
        const unsigned char* base = _d->bytes_at(0);
        for (const auto& e : _d->entries) {
            if (e.serial_size == n && std::memcmp(base + e.serial_at, serial, n) == 0) {
                return &e;
            }
        }
        return nullptr;
    }

    auto revocation_list::_applies(const certificate& cert, const certificate& issuer, int64_t now) const noexcept -> expected<void, error> {
        if (!detail::same_slice(cert.raw_issuer(), raw_issuer())) {
            return unexpected<error>(detail::reject(reason::revocation_unknown, "the CRL is of another issuer than that of " + detail::describe(detail::PoolAccess::data(cert))));
        }
        if (auto s = check_signature_from(issuer); !s) {
            return s;
        }
        return detail::RevocationAccess::crl_scope(*this, cert, now);
    }

    auto detail::RevocationAccess::crl_scope(const revocation_list& l, const certificate& cert, int64_t now) noexcept -> expected<void, error> {
        using detail::reject;
        const auto& d = *l._d;
        const auto& c = detail::PoolAccess::data(cert);
        if (d.unhandled_critical) {
            return unexpected<error>(reject(reason::unhandled_critical_extension, "the CRL has a critical extension not handled here"));
        }
        if (d.this_update > now) {
            return unexpected<error>(reject(reason::not_yet_valid, "the CRL is not current yet (thisUpdate ahead)"));
        }
        if (d.has_next_update && d.next_update < now) {
            return unexpected<error>(reject(reason::expired, "the CRL is no longer current (past its nextUpdate)"));
        }
        if (d.indirect) {
            return unexpected<error>(reject(reason::revocation_unknown, "an indirect CRL is not taken here"));
        }
        const bool ca = c.basic_constraints_valid && c.is_ca;
        if ((d.only_user && ca) || (d.only_ca && !ca) || d.only_attribute) {
            return unexpected<error>(reject(reason::revocation_unknown, "the CRL's scope does not cover " + detail::describe(c)));
        }
        // a list of one partition (RFC 5280 §6.3.3 (b)(2)(i)) speaks of a
        // certificate only when a name of its point is one of the
        // certificate's points: a URI they share. A point named
        // otherwise (relative to the issuer, a directoryName), or a
        // certificate that names no point, cannot be matched: unknown,
        // never good
        if (d.idp_has_point) {
            bool shared = false;
            for (const auto& u : d.idp_uris) {
                for (const auto& p : c.crl_distribution_points) {
                    shared |= u == p;
                }
            }
            if (!shared) {
                return unexpected<error>(reject(reason::revocation_unknown, d.idp_uris.empty() ? "the CRL is of a distribution point not named by a URI, which " + detail::describe(c) + " cannot be matched against"
                                                                   : c.crl_distribution_points.empty() ? "the CRL is of one distribution point, and " + detail::describe(c) + " names none"
                                                                                                        : "the CRL is of a distribution point other than those of " + detail::describe(c)));
            }
        }
        return {};
    }
}

namespace sgcl::inline v1::crypto::x509 {
    auto ocsp_request::raw() const noexcept -> slice<const byte> {
        return _d->raw.as_slice();
    }

    auto ocsp_request::hash() const noexcept -> hash_id {
        return _d->hash;
    }

    auto ocsp_request::issuer_name_hash() const noexcept -> const vector<byte>& {
        return _d->name_hash;
    }

    auto ocsp_request::issuer_key_hash() const noexcept -> const vector<byte>& {
        return _d->key_hash;
    }

    auto ocsp_request::serial_number() const noexcept -> const vector<byte>& {
        return _d->serial;
    }

    auto ocsp_request::nonce() const noexcept -> const vector<byte>& {
        return _d->nonce;
    }

    bool ocsp_request::matches(const certificate& cert, const certificate& issuer) const noexcept {
        return detail::cert_id_matches(_d->hash, _d->name_hash, _d->key_hash, _d->serial, detail::PoolAccess::data(cert), detail::PoolAccess::data(issuer));
    }

    auto ocsp_response::status() const noexcept -> ocsp_response_status {
        return _d->status;
    }

    auto ocsp_response::raw() const noexcept -> slice<const byte> {
        return _d->raw.as_slice();
    }

    auto ocsp_response::raw_tbs() const noexcept -> slice<const byte> {
        // rules-lint: ok E5: tbs_at and tbs_size lie within the bytes raw copies (0 and 0 for a response without them)
        return _d->raw.as_slice().subslice(_d->tbs_at, _d->tbs_size);
    }

    auto ocsp_response::responder_name() const noexcept -> const vector<byte>& {
        return _d->responder_name;
    }

    auto ocsp_response::responder_key_hash() const noexcept -> const vector<byte>& {
        return _d->responder_key_hash;
    }

    auto ocsp_response::produced_at() const noexcept -> time::datetime {
        return detail::utc(_d->produced_at);
    }

    auto ocsp_response::responses() const noexcept -> const vector<ocsp_single_response>& {
        return _d->responses;
    }

    auto ocsp_response::certificates() const noexcept -> const vector<certificate>& {
        return _d->certificates;
    }

    auto ocsp_response::extensions() const noexcept -> const vector<extension>& {
        return _d->extensions;
    }

    auto ocsp_response::nonce() const noexcept -> const vector<byte>& {
        return _d->nonce;
    }

    auto ocsp_response::signature_algorithm() const noexcept -> x509::signature_algorithm {
        return _d->sig_algorithm;
    }

    auto ocsp_response::signature_algorithm_oid() const noexcept -> const string& {
        return _d->sig_algorithm_oid;
    }

    auto ocsp_response::signature() const noexcept -> const vector<byte>& {
        return _d->signature;
    }

    auto revocation_list::raw() const noexcept -> slice<const byte> {
        return _d->raw.as_slice();
    }

    auto revocation_list::raw_tbs() const noexcept -> slice<const byte> {
        return _d->range(_d->tbs_at, _d->tbs_size);
    }

    auto revocation_list::raw_issuer() const noexcept -> slice<const byte> {
        return _d->range(_d->issuer_at, _d->issuer_size);
    }

    int revocation_list::version() const noexcept {
        return _d->version;
    }

    auto revocation_list::issuer() const noexcept -> const name& {
        return _d->issuer;
    }

    auto revocation_list::this_update() const noexcept -> time::datetime {
        return detail::utc(_d->this_update);
    }

    auto revocation_list::next_update() const noexcept -> optional<time::datetime> {
        if (!_d->has_next_update) {
            return nullopt;
        }
        return detail::utc(_d->next_update);
    }

    auto revocation_list::signature_algorithm() const noexcept -> x509::signature_algorithm {
        return _d->sig_algorithm;
    }

    auto revocation_list::signature_algorithm_oid() const noexcept -> const string& {
        return _d->sig_algorithm_oid;
    }

    auto revocation_list::signature() const noexcept -> const vector<byte>& {
        return _d->signature;
    }

    auto revocation_list::extensions() const noexcept -> const vector<extension>& {
        return _d->extensions;
    }

    auto revocation_list::number() const noexcept -> const vector<byte>& {
        return _d->number;
    }

    bool revocation_list::is_delta() const noexcept {
        return !_d->base_number.empty();
    }

    auto revocation_list::base_number() const noexcept -> const vector<byte>& {
        return _d->base_number;
    }

    auto revocation_list::authority_key_id() const noexcept -> const vector<byte>& {
        return _d->authority_key_id;
    }

    auto revocation_list::distribution_point() const noexcept -> const vector<string>& {
        return _d->idp_uris;
    }

    bool revocation_list::only_user_certificates() const noexcept {
        return _d->only_user;
    }

    bool revocation_list::only_ca_certificates() const noexcept {
        return _d->only_ca;
    }

    bool revocation_list::indirect() const noexcept {
        return _d->indirect;
    }

    size_t revocation_list::size() const noexcept {
        return _d->entries.size();
    }

    bool revocation_list::empty() const noexcept {
        return _d->entries.empty();
    }
}

namespace sgcl::inline v1::crypto::x509 {
    // by hand: the mover keeps it (a parameter's type spelled like a member)
    expected<revocation_status, error> revocation_list::status_of(const certificate& cert, const certificate& issuer, const revocation_list& delta,
                                                                optional<time::datetime> time) const noexcept {
        using detail::reject;
        if (is_delta() || !delta.is_delta()) {
            return unexpected<error>(reject(reason::revocation_unknown, "status_of(cert, issuer, delta) takes a complete CRL and a delta CRL"));
        }
        if (_d->number.empty() || detail::compare_unsigned(delta._d->base_number, _d->number) > 0) {
            return unexpected<error>(reject(reason::revocation_unknown, "the delta CRL is of a later complete list than this one"));
        }
        if (!detail::same_slice(delta.raw_issuer(), raw_issuer()) || delta._d->only_user != _d->only_user || delta._d->only_ca != _d->only_ca ||
            delta._d->idp_has_point != _d->idp_has_point || delta._d->idp_uris != _d->idp_uris) {
            return unexpected<error>(reject(reason::revocation_unknown, "the delta CRL is of another issuer or scope than the list"));
        }
        const int64_t now = time ? time->unix_seconds() : time::now().unix_seconds();
        if (auto r = delta._applies(cert, issuer, now); !r) {
            return unexpected<error>(r.error());
        }
        const auto& c = detail::PoolAccess::data(cert);
        if (const auto* e = delta._find(reinterpret_cast<const unsigned char*>(c.serial.data()), c.serial.size())) {
            if (e->unhandled_critical) {
                return unexpected<error>(reject(reason::unhandled_critical_extension, "the delta CRL's entry of " + detail::describe(c) + " has a critical extension not handled here"));
            }
            return e->reason == uint8_t(revocation_reason::remove_from_crl) ? revocation_status::good : revocation_status::revoked;
        }
        return status_of(cert, issuer, time);
    }
}
