//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/tsp.h: RFC 3161 requests, tokens, responses and
// the responder, over the SignedData of detail/signed_data.h
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/tsp.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/crypto/x509_signing_key.h>
#include <sgcl/encoding/asn1.h>
#include <sgcl/time/datetime.h>
#include <src/crypto/detail/cms.h>
#include <src/crypto/detail/signed_data.h>
#include <src/crypto/detail/tsp_verify.h>
#include <src/crypto/detail/owned_bytes.h>
#include <sgcl/core/make_tracked.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::crypto::tsp::detail {
    using encoding::asn1;
    using oid = asn1::oid;

    struct RequestState {
        hash_id hash = hash_id::sha256;
        vector<byte> digest;
        vector<byte> nonce;
        string policy;
        bool certificate = false;
        bool extensions = false;
        int64_t version = 1;
    };

    struct TokenState {
        vector<byte> der;                    // the ContentInfo, the token's own copy
        time::datetime time;
        optional<duration> accuracy;
        string policy;
        vector<byte> serial;
        hash_id hash = hash_id::sha256;
        vector<byte> digest;
        vector<byte> nonce;
        bool ordering = false;
        x509::chain certificates;
    };

    struct ResponseState {
        tsp::status status = tsp::status::rejection;
        string text;
        tsp::failure failure = tsp::failure::none;
        optional<tsp::token> token;
    };

    // respond()'s work: the response, or the failure of the key's signature
    // (a token's error, errc::closed for a closed pkcs12 file's key), which
    // respond() returns and local_stamp's task answers
    expected<vector<byte>, error> respond_to(span<const byte> request_der, const x509::certificate& tsa, const x509::signing_key& key,
                                             const respond_options& o);

    namespace {
        constexpr std::string_view Who = "sgcl::crypto::tsp: ";
        const oid EkuOid{"2.5.29.37"};

        error fail(errc code, std::string_view what) {
            return crypto::detail::cms::fail(code, Who, what);
        }

        vector<byte> copy(span<const byte> b) {
            return vector<byte>(b.data(), b.data() + b.size());
        }

        bool same(span<const byte> a, span<const byte> b) noexcept {
            return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size()) == 0);
        }

        bool imprint_hash(hash_id h) noexcept {
            return h == hash_id::sha256 || h == hash_id::sha384 || h == hash_id::sha512;
        }

        // MessageImprint ::= SEQUENCE { hashAlgorithm, hashedMessage }
        expected<pair<hash_id, vector<byte>>, error> read_imprint(const asn1& mi) {
            if (!mi.is(asn1::type::sequence) || mi.size() != 2 || !mi[0].is(asn1::type::sequence) || mi[0].size() < 1 || !mi[1].is(asn1::type::octet_string)) {
                return unexpected(fail(errc::malformed, "a message imprint that does not read"));
            }
            auto o = mi[0][0].as_oid();
            auto h = o ? crypto::detail::cms::digest_of(*o) : nullopt;
            if (!h) {
                return unexpected(fail(errc::unsupported, "a message imprint of a hash the module does not have"));
            }
            return pair<hash_id, vector<byte>>(*h, copy(*mi[1].as_bytes()));
        }

        asn1 imprint(hash_id h, const vector<byte>& digest) {
            return asn1::sequence({asn1::sequence({asn1::object_identifier(crypto::detail::cms::oid_of(h)), asn1::null()}), asn1::octet_string(digest)});
        }

        // A positive INTEGER's content of n random bytes, its top bit clear
        // and the next set, so that it is minimal and of n bytes
        vector<byte> random_integer(size_t n) {
            auto r = random::bytes(n);
            r[0] = byte((uint8_t(r[0]) & 0x7F) | 0x40);
            return r;
        }

        asn1 integer_of(const vector<byte>& content) {
            return asn1::raw(asn1::tag_class::universal, 2, false, content);
        }

        expected<oid, error> oid_of_text(const string& text) {
            try {
                return oid(text);
            } catch (...) {
                return unexpected(fail(errc::malformed, "a policy that is not an OID"));
            }
        }

        // The TSTInfo of a token's content
        expected<void, error> read_tst_info(const slice<const byte>& content, TokenState& t) {
            auto e = asn1::parse(content);
            if (!e || !e->is(asn1::type::sequence) || e->size() < 5) {
                return unexpected(fail(errc::malformed, "a TSTInfo that does not read"));
            }
            const asn1 ti = *e;
            if (ti[0].as_int() != optional<int64_t>(1)) {
                return unexpected(fail(errc::malformed, "a TSTInfo of a version other than 1"));
            }
            auto policy = ti[1].as_oid();
            if (!policy) {
                return unexpected(fail(errc::malformed, "a TSTInfo's policy that does not read"));
            }
            t.policy = string(policy->to_string());
            auto mi = read_imprint(ti[2]);
            if (!mi) {
                return unexpected(mi.error());
            }
            t.hash = mi->first;
            t.digest = std::move(mi->second);
            if (!ti[3].is(asn1::type::integer)) {
                return unexpected(fail(errc::malformed, "a TSTInfo's serial number that does not read"));
            }
            t.serial = copy(ti[3].content());
            auto when = ti[4].is(asn1::type::generalized_time) ? ti[4].as_time() : nullopt;
            if (!when) {
                return unexpected(fail(errc::malformed, "a TSTInfo's genTime that does not read"));
            }
            t.time = *when;
            size_t at = 5;
            if (at < ti.size() && ti[at].is(asn1::type::sequence)) {
                // Accuracy ::= SEQUENCE { seconds INTEGER OPTIONAL, millis [0]
                // INTEGER (1..999) OPTIONAL, micros [1] INTEGER (1..999)
                // OPTIONAL } (RFC 3161 §2.4.2): each field at most once, in
                // that order, so that the sum is at most 2^40 s + 999 999 µs
                // and fits (a field repeated was summed: nine seconds of 2^40
                // overflowed the int64_t, the review's C2)
                const asn1 acc = ti[at++];
                const size_t fields = acc.size();
                size_t k = 0;
                int64_t micros = 0;
                if (k < fields && acc[k].is(asn1::type::integer)) {
                    auto v = acc[k++].as_int();
                    if (!v || *v < 0 || *v > (int64_t(1) << 40)) {
                        return unexpected(fail(errc::malformed, "an accuracy that does not read"));
                    }
                    micros = *v * 1000000;
                }
                for (int tag = 0; tag < 2; ++tag) {
                    if (k < fields && acc[k].is_context(uint32_t(tag))) {
                        auto v = acc[k++].as_int();
                        if (!v || *v < 1 || *v > 999) {
                            return unexpected(fail(errc::malformed, "an accuracy that does not read"));
                        }
                        micros += tag == 0 ? *v * 1000 : *v;
                    }
                }
                if (k != fields) {
                    return unexpected(fail(errc::malformed, "an accuracy of fields other than seconds, millis, micros, each once and in order"));
                }
                t.accuracy = duration(std::chrono::microseconds(micros));
            }
            if (at < ti.size() && ti[at].is(asn1::type::boolean)) {
                t.ordering = ti[at++].as_bool().value_or(false);
            }
            if (at < ti.size() && ti[at].is(asn1::type::integer)) {
                t.nonce = copy(ti[at++].content());
            }
            if (at < ti.size() && ti[at].is_context(0)) {
                ++at;   // the TSA's name: not used
            }
            if (at < ti.size() && ti[at].is_context(1)) {
                ++at;   // extensions: none is understood, none is critical to a reader of the token
            }
            if (at != ti.size()) {
                return unexpected(fail(errc::malformed, "a TSTInfo with fields past its last"));
            }
            return {};
        }

        expected<tsp::token, error> parse_token(span<const byte> der) {
            auto t = make_tracked<TokenState>();
            t->der = copy(der);
            auto p = crypto::detail::cms::parse_signed_data(t->der, Who);
            if (!p) {
                return unexpected(p.error());
            }
            if (p->content_type != crypto::detail::cms::ct_tst_info || !p->attached) {
                return unexpected(fail(errc::malformed, "a SignedData of another content than a TSTInfo"));
            }
            if (auto r = read_tst_info(p->content, *t); !r) {
                return unexpected(r.error());
            }
            t->certificates = p->certificates;
            return TspAccess::make(std::move(t));
        }

        // The TSA's certificate: extendedKeyUsage critical, timeStamping alone (§2.3)
        bool tsa_usage(const x509::certificate& c) noexcept {
            bool critical = false;
            for (const auto& e : c.extensions()) {
                if (e.oid.as_string_view() == "2.5.29.37") {
                    critical = e.critical;
                }
            }
            const auto& u = c.ext_key_usages();
            return critical && u.size() == 1 && u[0] == x509::ext_key_usage::time_stamping && c.unknown_ext_key_usages().empty();
        }

        // A TimeStampResp of a rejection
        vector<byte> rejection(tsp::failure f, const char* text) {
            static constexpr int Bit[] = {-1, 0, 2, 5, 14, 15, 16, 17, 25};
            const int bit = Bit[int(f)];
            uint8_t bytes[4] = {};
            bytes[bit / 8] = uint8_t(0x80 >> (bit % 8));
            const asn1 status = asn1::sequence({asn1::integer(2), asn1::sequence({asn1::utf8_string(string(text))}),
                                                asn1::bit_string(crypto::detail::owned_bytes(span<const byte>(reinterpret_cast<const byte*>(bytes), size_t(bit / 8 + 1))), size_t(bit + 1))});
            auto b = asn1::sequence({status}).bytes();
            return copy(b);
        }

        tsp::failure failure_of(const asn1::bits& b) noexcept {
            static constexpr pair<int, tsp::failure> Map[] = {{0, tsp::failure::bad_alg},
                                                              {2, tsp::failure::bad_request},
                                                              {5, tsp::failure::bad_data_format},
                                                              {14, tsp::failure::time_not_available},
                                                              {15, tsp::failure::unaccepted_policy},
                                                              {16, tsp::failure::unaccepted_extension},
                                                              {17, tsp::failure::add_info_not_available},
                                                              {25, tsp::failure::system_failure}};
            for (const auto& [bit, f] : Map) {
                if (size_t(bit) < b.length && b[size_t(bit)]) {
                    return f;
                }
            }
            return tsp::failure::none;
        }

        const char* failure_name(tsp::failure f) noexcept {
            switch (f) {
                case tsp::failure::bad_alg: return "badAlg";
                case tsp::failure::bad_request: return "badRequest";
                case tsp::failure::bad_data_format: return "badDataFormat";
                case tsp::failure::time_not_available: return "timeNotAvailable";
                case tsp::failure::unaccepted_policy: return "unacceptedPolicy";
                case tsp::failure::unaccepted_extension: return "unacceptedExtension";
                case tsp::failure::add_info_not_available: return "addInfoNotAvailable";
                case tsp::failure::system_failure: return "systemFailure";
                default: return "no failure named";
            }
        }

        async::task<expected<tsp::token, error>> local_stamp(tsp::request r, x509::certificate tsa, x509::signing_key key, respond_options o) {
            auto der = respond_to(r.to_der(), tsa, key, o);
            if (!der) {
                co_return unexpected(der.error());   // the key's failure as it is: the token's message (review 1000 O-3)
            }
            auto resp = response::parse(*der);
            if (!resp) {
                co_return unexpected(resp.error());
            }
            // the stamper's own token: its chain is the verifier's of the
            // signature it is put in to check
            if (resp->status() != tsp::status::granted && resp->status() != tsp::status::granted_with_mods) {
                co_return unexpected(fail(errc::verification, std::string("the TSA rejected the request: ") + failure_name(resp->failure()) + ": " +
                                                                  std::string(resp->status_text().as_string_view())));
            }
            co_return *resp->token();
        }
    }
}

namespace sgcl::inline v1::crypto::tsp {
    using namespace detail;

    // --- request --------------------------------------------------------------

    request::request(span<const byte> data, const request_options& o)
    : request(of_digest(o.hash, crypto::digest(imprint_hash(o.hash) ? o.hash : hash_id::sha256, data), o)) {
        if (!imprint_hash(o.hash)) {
            throw std::invalid_argument("sgcl::crypto::tsp::request: a hash that is not SHA-256, SHA-384 or SHA-512");
        }
    }

    request request::of_digest(hash_id hash, span<const byte> digest, const request_options& o) {
        if (!imprint_hash(hash)) {
            throw std::invalid_argument("sgcl::crypto::tsp::request: a hash that is not SHA-256, SHA-384 or SHA-512");
        }
        if (digest.size() != digest_size(hash)) {
            throw std::invalid_argument("sgcl::crypto::tsp::request: a digest of another length than its hash's");
        }
        if (!o.policy.empty()) {
            try {
                (void)asn1::oid(o.policy);
            } catch (...) {
                throw std::invalid_argument("sgcl::crypto::tsp::request: a policy that is not an OID");
            }
        }
        auto s = make_tracked<RequestState>();
        s->hash = hash;
        s->digest = copy(digest);
        s->policy = o.policy;
        s->certificate = o.certificate;
        if (o.nonce) {
            s->nonce = random_integer(8);
        }
        return TspAccess::make(std::move(s));
    }

    expected<request, error> request::parse(span<const byte> der) noexcept {
        return _parse(crypto::detail::owned_bytes(der));
    }

    expected<request, error> request::_parse(const slice<const byte>& der) noexcept {
        try {
            auto e = asn1::parse(der);
            if (!e || !e->is(asn1::type::sequence) || e->size() < 2) {
                return unexpected(fail(errc::malformed, "a TimeStampReq that does not read"));
            }
            const asn1 r = *e;
            auto s = make_tracked<RequestState>();
            auto v = r[0].as_int();
            if (!v) {
                return unexpected(fail(errc::malformed, "a TimeStampReq's version that does not read"));
            }
            s->version = *v;
            auto mi = read_imprint(r[1]);
            if (!mi) {
                return unexpected(mi.error());
            }
            s->hash = mi->first;
            s->digest = std::move(mi->second);
            size_t at = 2;
            if (at < r.size() && r[at].is(asn1::type::object_identifier)) {
                s->policy = string(r[at++].as_oid()->to_string());
            }
            if (at < r.size() && r[at].is(asn1::type::integer)) {
                s->nonce = copy(r[at++].content());
            }
            if (at < r.size() && r[at].is(asn1::type::boolean)) {
                s->certificate = r[at++].as_bool().value_or(false);
            }
            if (at < r.size() && r[at].is_context(0)) {
                s->extensions = true;
                ++at;
            }
            if (at != r.size()) {
                return unexpected(fail(errc::malformed, "a TimeStampReq with fields past its last"));
            }
            return TspAccess::make(std::move(s));
        } catch (const std::bad_alloc&) {
            throw;
        } catch (...) {
            return unexpected(fail(errc::malformed, "a TimeStampReq that does not read"));
        }
    }

    vector<byte> request::to_der() const {
        vector<asn1> parts{asn1::integer(1), imprint(_s->hash, _s->digest)};
        if (!_s->policy.empty()) {
            parts.push_back(asn1::object_identifier(asn1::oid(_s->policy)));
        }
        if (!_s->nonce.empty()) {
            parts.push_back(integer_of(_s->nonce));
        }
        if (_s->certificate) {
            parts.push_back(asn1::boolean(true));
        }
        return copy(asn1::sequence(parts).bytes());
    }

    hash_id request::hash() const noexcept {
        return _s->hash;
    }

    const vector<byte>& request::digest() const noexcept {
        return _s->digest;
    }

    const vector<byte>& request::nonce() const noexcept {
        return _s->nonce;
    }

    const string& request::policy() const noexcept {
        return _s->policy;
    }

    bool request::certificate_requested() const noexcept {
        return _s->certificate;
    }

    // --- token ----------------------------------------------------------------

    expected<token, error> token::parse(span<const byte> der) noexcept {
        try {
            return parse_token(der);
        } catch (const std::bad_alloc&) {
            throw;
        } catch (...) {
            return unexpected(fail(errc::malformed, "a time-stamp token that does not read"));
        }
    }

    time::datetime token::time() const noexcept {
        return _s->time;
    }

    optional<duration> token::accuracy() const noexcept {
        return _s->accuracy;
    }

    const string& token::policy() const noexcept {
        return _s->policy;
    }

    const vector<byte>& token::serial_number() const noexcept {
        return _s->serial;
    }

    hash_id token::hash() const noexcept {
        return _s->hash;
    }

    const vector<byte>& token::digest() const noexcept {
        return _s->digest;
    }

    const vector<byte>& token::nonce() const noexcept {
        return _s->nonce;
    }

    bool token::ordering() const noexcept {
        return _s->ordering;
    }

    const x509::chain& token::certificates() const noexcept {
        return _s->certificates;
    }

    slice<const byte> token::raw() const noexcept {
        return _s->der.as_slice();
    }

    expected<verified, error> token::verify(span<const byte> data, const verify_options& o) const {
        auto d = crypto::digest(_s->hash, data);
        return verify_digest(_s->hash, d, o);
    }

    expected<verified, error> token::verify_digest(hash_id hash, span<const byte> digest, const verify_options& o) const {
        return detail::verify_token_digest(*this, hash, digest, o, false);
    }

    expected<verified, error> detail::verify_token_digest(const token& t, hash_id hash, span<const byte> digest, const verify_options& o, bool pooled,
                                                          const crypto::detail::cms::SignerIndex* signers) {
        namespace cms = crypto::detail::cms;
        auto p = cms::parse_signed_data(t.raw(), Who);
        if (!p) {
            return unexpected(p.error());
        }
        if (p->signer_infos.size() != 1) {
            return unexpected(fail(errc::verification, "a token of other than one signer"));
        }
        auto c = signers ? cms::check_signer(p->signer_infos[0], *p, p->content, *signers, Who)
                         : cms::check_signer(p->signer_infos[0], *p, p->content, o.certificates, Who);
        if (!c) {
            return unexpected(c.error());
        }
        // the signing certificate attribute: v2, else v1, and once
        auto v2 = cms::attribute_values(c->signed_attributes, cms::attr_signing_certificate_v2);
        auto v1 = cms::attribute_values(c->signed_attributes, cms::attr_signing_certificate);
        if (v2.size() + v1.size() != 1 || (v2.size() == 1 ? v2[0] : v1[0]).size() != 1) {
            return unexpected(fail(errc::verification, "a token without one signing certificate attribute (RFC 3161 §2.4.2, RFC 5816)"));
        }
        if (auto r = cms::check_signing_certificate(v2.size() == 1 ? v2[0][0] : v1[0][0], v2.size() == 1, c->signer, Who); !r) {
            return unexpected(r.error());
        }
        if (!tsa_usage(c->signer)) {
            return unexpected(error(x509::reason::incompatible_usage,
                                    string("sgcl::crypto::tsp: the TSA's certificate has not a critical extendedKeyUsage of timeStamping alone (RFC 3161 §2.3)")));
        }
        x509::verify_options vo = o.chain;
        vo.key_usages.clear();
        vo.key_usages.push_back(x509::ext_key_usage::time_stamping);
        if (!vo.time) {
            vo.time = t.time();
        }
        if (pooled) {
            for (const auto& x : p->certificates) {
                vo.intermediates.add(x);   // the caller's pool: each certificate once
            }
        } else {
            auto pool = x509::certificate_pool();
            for (const auto& x : p->certificates) {
                pool.add(x);
            }
            for (const auto& x : o.certificates) {
                pool.add(x);
            }
            for (const auto& x : o.chain.intermediates.certificates()) {
                pool.add(x);
            }
            vo.intermediates = pool;
        }
        auto chain = c->signer.verify(vo);
        if (!chain) {
            return unexpected(chain.error());
        }
        if (hash != t.hash() || !same(digest, span<const byte>(t.digest().data(), t.digest().size()))) {
            return unexpected(fail(errc::verification, "the token stamps other data"));
        }
        return verified{t.time(), std::move(*chain)};
    }

    // --- response -------------------------------------------------------------

    expected<response, error> response::parse(span<const byte> der) noexcept {
        return _parse(crypto::detail::owned_bytes(der));
    }

    expected<response, error> response::_parse(const slice<const byte>& der) noexcept {
        try {
            auto e = asn1::parse(der, asn1::ber);
            if (!e || !e->is(asn1::type::sequence) || e->size() < 1 || e->size() > 2 || !(*e)[0].is(asn1::type::sequence) || (*e)[0].size() < 1) {
                return unexpected(fail(errc::malformed, "a TimeStampResp that does not read"));
            }
            const asn1 info = (*e)[0];
            auto st = info[0].as_int();
            if (!st || *st < 0 || *st > 5) {
                return unexpected(fail(errc::malformed, "a PKIStatus that does not read"));
            }
            auto s = make_tracked<ResponseState>();
            s->status = tsp::status(*st);
            std::string text;
            for (size_t i = 1; i < info.size(); ++i) {
                if (info[i].is(asn1::type::sequence)) {
                    for (const asn1 t : info[i]) {
                        if (auto u = t.as_string()) {
                            if (!text.empty()) {
                                text += "; ";
                            }
                            text += u->as_string_view();
                        }
                    }
                } else if (auto b = info[i].as_bits()) {
                    s->failure = failure_of(*b);
                }
            }
            s->text = string(text);
            if (e->size() == 2) {
                auto t = tsp::token::parse((*e)[1].bytes());
                if (!t) {
                    return unexpected(t.error());
                }
                s->token = std::move(*t);
            }
            return TspAccess::make(std::move(s));
        } catch (const std::bad_alloc&) {
            throw;
        } catch (...) {
            return unexpected(fail(errc::malformed, "a TimeStampResp that does not read"));
        }
    }

    tsp::status response::status() const noexcept {
        return _s->status;
    }

    const string& response::status_text() const noexcept {
        return _s->text;
    }

    tsp::failure response::failure() const noexcept {
        return _s->failure;
    }

    optional<tsp::token> response::token() const noexcept {
        return _s->token;
    }

    expected<tsp::token, error> response::verify(const request& r, const verify_options& o) const {
        if (_s->status != tsp::status::granted && _s->status != tsp::status::granted_with_mods) {
            return unexpected(fail(errc::verification, std::string("the TSA rejected the request: ") + failure_name(_s->failure) +
                                                           (_s->text.empty() ? std::string() : ": " + std::string(_s->text.as_string_view()))));
        }
        if (!_s->token) {
            return unexpected(fail(errc::verification, "a granted response without its token"));
        }
        const auto& t = *_s->token;
        if (!r.nonce().empty() && !same(span<const byte>(t.nonce().data(), t.nonce().size()), span<const byte>(r.nonce().data(), r.nonce().size()))) {
            return unexpected(fail(errc::verification, "the token's nonce is not the request's"));
        }
        if (!r.policy().empty() && t.policy() != r.policy()) {
            return unexpected(fail(errc::verification, "the token's policy is not the one the request named"));
        }
        auto v = t.verify_digest(r.hash(), r.digest(), o);
        if (!v) {
            return unexpected(v.error());
        }
        if (r.certificate_requested()) {
            bool carried = false;
            for (const auto& c : t.certificates()) {
                carried = carried || c == v->tsa[0];
            }
            if (!carried) {
                return unexpected(fail(errc::verification, "the token does not carry the TSA's certificate the request asked for"));
            }
        }
        return t;
    }

    // --- the responder --------------------------------------------------------

    expected<vector<byte>, error> respond(span<const byte> request_der, const x509::certificate& tsa, const x509::signing_key& key,
                                          const respond_options& o) {
        return detail::respond_to(request_der, tsa, key, o);
    }
}

namespace sgcl::inline v1::crypto::tsp::detail {
    expected<vector<byte>, error> respond_to(span<const byte> request_der, const x509::certificate& tsa, const x509::signing_key& key,
                                             const respond_options& o) {
        namespace cms = crypto::detail::cms;
        if (o.policy.empty()) {
            throw std::invalid_argument("sgcl::crypto::tsp::respond: no policy (RFC 3161 requires one)");
        }
        auto policy_oid = oid_of_text(o.policy);
        if (!policy_oid) {
            throw std::invalid_argument("sgcl::crypto::tsp::respond: a policy that is not an OID");
        }
        // a pkcs12 file's key held open against its close() for the whole
        // response, before anything reads it (DESIGN 1035 round 3)
        const x509::detail::SignerUse use(key);
        if (!use) {
            return unexpected(x509::detail::SignerUse::closed());
        }
        auto spki = key.public_key_der();
        if (!same(span<const byte>(spki.data(), spki.size()), tsa.raw_subject_public_key_info())) {
            throw std::invalid_argument("sgcl::crypto::tsp::respond: the TSA's certificate is not the key's");
        }
        if (key.kind() == x509::key_kind::ed448) {
            // RFC 8419 §3: Ed448's digests are SHAKE256 of 512 bits, which the module does not write
            throw std::invalid_argument("sgcl::crypto::tsp::respond: an Ed448 key does not sign a time-stamp token");
        }
        if (!tsa_usage(tsa)) {
            throw std::invalid_argument("sgcl::crypto::tsp::respond: a TSA certificate without a critical extendedKeyUsage of timeStamping alone");
        }
        auto req = tsp::request::parse(request_der);
        if (!req) {
            return rejection(failure::bad_data_format, "the request does not read");
        }
        const RequestState& rs = *TspAccess::state(*req);
        if (rs.version != 1) {
            return rejection(failure::bad_data_format, "a request of a version other than 1");
        }
        if (!imprint_hash(rs.hash)) {
            return rejection(failure::bad_alg, "a message imprint of a hash this TSA does not stamp (SHA-1 among them)");
        }
        if (rs.digest.size() != digest_size(rs.hash)) {
            return rejection(failure::bad_data_format, "a message imprint of another length than its hash's");
        }
        if (rs.extensions) {
            return rejection(failure::unaccepted_extension, "a request with extensions");
        }
        asn1::oid policy = *policy_oid;
        if (!rs.policy.empty() && rs.policy != o.policy) {
            bool known = false;
            for (const auto& p : o.policies) {
                known = known || p == rs.policy;
            }
            if (!known) {
                return rejection(failure::unaccepted_policy, "a policy this TSA does not stamp under");
            }
            policy = asn1::oid(rs.policy);
        }
        // the TSTInfo
        const time::datetime when = o.time ? *o.time : time::now();
        vector<asn1> ti{asn1::integer(1), asn1::object_identifier(policy), imprint(rs.hash, rs.digest), integer_of(random_integer(20)),
                        asn1::generalized_time(when)};
        if (o.accuracy) {
            const int64_t us = std::max<int64_t>(0, o.accuracy->microseconds());
            const int64_t secs = us / 1000000, millis = (us / 1000) % 1000, micros = us % 1000;
            vector<asn1> acc;
            if (secs > 0 || (millis == 0 && micros == 0)) {
                acc.push_back(asn1::integer(secs));
            }
            if (millis > 0) {
                acc.push_back(asn1::implicit_tag(0, asn1::integer(millis)));
            }
            if (micros > 0) {
                acc.push_back(asn1::implicit_tag(1, asn1::integer(micros)));
            }
            ti.push_back(asn1::sequence(acc));
        }
        if (o.ordering) {
            ti.push_back(asn1::boolean(true));
        }
        if (!rs.nonce.empty()) {
            ti.push_back(integer_of(rs.nonce));
        }
        const asn1 tst = asn1::sequence(ti);
        const auto content = tst.bytes();
        // the token: signed attributes content type, message digest,
        // signing-certificate-v2 of the TSA's certificate
        cms::SignerInput in;
        in.signer = &tsa;
        in.use = &use;
        in.hash = cms::hash_of(key.kind());
        in.content_type = cms::ct_tst_info;
        in.content_digest = cms::digest_of_bytes(in.hash, content);
        in.more.push_back(cms::signing_certificate_v2(tsa, hash_id::sha256));
        auto signer = cms::make_signer_info(in);
        if (!signer) {
            return unexpected(signer.error());
        }
        vector<asn1> certs;
        if (rs.certificate) {
            certs.push_back(*asn1::parse(tsa.raw(), asn1::ber));
            for (const auto& c : o.certificates) {
                certs.push_back(*asn1::parse(c.raw(), asn1::ber));
            }
        }
        auto token_der = cms::make_signed_data(cms::ct_tst_info, &content, {in.hash}, certs, {}, {signer->signer_info});
        auto token_el = asn1::parse(slice<const byte>(token_der));
        const asn1 status = asn1::sequence({asn1::integer(0)});
        return copy(asn1::sequence({status, *token_el}).bytes());
    }
}

namespace sgcl::inline v1::crypto::tsp {
    stamper local_stamper(const x509::certificate& tsa, const x509::signing_key& key, const respond_options& o) {
        return stamper([tsa, key, o](tsp::request r) { return detail::local_stamp(std::move(r), tsa, key, o); });
    }
}
