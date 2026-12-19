//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// CAdES baseline signatures (ETSI EN 319 122-1): made, raised to a level,
// verified, on the SignedData of detail/signed_data.h
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/cades.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/esig.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/tsp.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/crypto/x509_revocation.h>
#include <sgcl/crypto/x509_signing_key.h>
#include <sgcl/encoding/asn1.h>
#include <sgcl/time/datetime.h>
#include <src/crypto/detail/cms.h>
#include <src/crypto/detail/esig_core.h>
#include <src/crypto/detail/signed_data.h>
#include <src/crypto/detail/owned_bytes.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <functional>
#include <new>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>
#include <string>

namespace sgcl::inline v1::crypto::cades::detail {
    namespace cms = crypto::detail::cms;
    namespace ec = crypto::detail::esig;
    using encoding::asn1;
    using oid = asn1::oid;
    using esig::level;

    namespace {
        constexpr std::string_view Who = "sgcl::crypto::cades: ";
        const oid MimeType{"0.4.0.1733.2.1"};
        const oid CommitmentType{"1.2.840.113549.1.9.16.2.16"};
        const oid SignerLocation{"1.2.840.113549.1.9.16.2.17"};
        const oid SignerAttrV2{"0.4.0.19122.1.1"};
        const oid SigPolicyId{"1.2.840.113549.1.9.16.2.15"};
        const oid SpqUri{"1.2.840.113549.1.9.16.5.1"};
        const oid ArchiveV3{"0.4.0.1733.2.4"};
        const oid HashIndexV3{"0.4.0.19122.1.5"};
        const oid Role{"2.5.4.72"};

        error fail(errc code, std::string_view what) {
            return cms::fail(code, Who, what);
        }

        vector<byte> copy(span<const byte> b) {
            return vector<byte>(b.data(), b.data() + b.size());
        }

        bool same(span<const byte> a, span<const byte> b) noexcept {
            return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size()) == 0);
        }

        asn1 attribute(const oid& type, const asn1& value) {
            return asn1::sequence({asn1::object_identifier(type), asn1::set_of({value})});
        }

        asn1 time_of(const time::datetime& when) {
            const int year = when.year();
            return year >= 1950 && year < 2050 ? asn1::utc_time(when) : asn1::generalized_time(when);
        }

        // ESSCertIDv2 without its issuerSerial (EN 319 122-1 table 1, g)
        asn1 signing_certificate(const x509::certificate& c, hash_id h) {
            auto d = cms::digest_of_bytes(h, c.raw());
            const asn1 id = h == hash_id::sha256 ? asn1::sequence({asn1::octet_string(d)}) : asn1::sequence({cms::algorithm(cms::oid_of(h)), asn1::octet_string(d)});
            return attribute(cms::attr_signing_certificate_v2, asn1::sequence({asn1::sequence({id})}));
        }

        // The signed attributes beyond content-type and message-digest
        vector<asn1> signed_attributes(const x509::certificate& signer, const esig::sign_options& o, hash_id h) {
            vector<asn1> out;
            out.push_back(attribute(cms::attr_signing_time, time_of(o.signing_time ? *o.signing_time : time::now())));
            out.push_back(signing_certificate(signer, h));
            if (!o.content_type.empty()) {
                out.push_back(attribute(MimeType, asn1::utf8_string(o.content_type)));
            }
            if (o.commitment != esig::commitment::none) {
                out.push_back(attribute(CommitmentType, asn1::sequence({asn1::object_identifier(oid(ec::commitment_oid(o.commitment)))})));
            }
            if (o.place) {
                vector<asn1> postal;
                for (const auto* s : {&o.place->street, &o.place->postal_code, &o.place->region}) {
                    if (!s->empty()) {
                        postal.push_back(asn1::utf8_string(*s));
                    }
                }
                vector<asn1> loc;
                if (!o.place->country.empty()) {
                    loc.push_back(asn1::explicit_tag(0, asn1::utf8_string(o.place->country)));
                }
                if (!o.place->city.empty()) {
                    loc.push_back(asn1::explicit_tag(1, asn1::utf8_string(o.place->city)));
                }
                if (!postal.empty()) {
                    loc.push_back(asn1::explicit_tag(2, asn1::sequence(postal)));
                }
                out.push_back(attribute(SignerLocation, asn1::sequence(loc)));
            }
            if (!o.roles.empty()) {
                vector<asn1> claimed;
                for (const auto& r : o.roles) {
                    claimed.push_back(attribute(Role, asn1::utf8_string(r)));
                }
                out.push_back(attribute(SignerAttrV2, asn1::sequence({asn1::explicit_tag(0, asn1::sequence(claimed))})));
            }
            if (o.policy) {
                vector<asn1> id{asn1::object_identifier(oid(o.policy->id)),
                                asn1::sequence({cms::algorithm(cms::oid_of(o.policy->hash)), asn1::octet_string(o.policy->digest)})};
                if (!o.policy->uri.empty()) {
                    id.push_back(asn1::sequence({asn1::sequence({asn1::object_identifier(SpqUri), asn1::ia5_string(o.policy->uri)})}));
                }
                out.push_back(attribute(SigPolicyId, asn1::sequence(id)));
            }
            return out;
        }

        // A SignedData being built or raised: its parts, each an element kept as it is
        struct Root {
            oid content_type;
            bool attached = false;
            vector<byte> content;                 // attached: the content's own copy
            vector<hash_id> digests;
            vector<asn1> certificates;            // CertificateChoices elements
            vector<asn1> crls;                    // RevocationInfoChoice elements
            vector<asn1> signer_infos;
        };

        vector<byte> write(const Root& r) {
            const slice<const byte> c = r.content.as_slice();
            return cms::make_signed_data(r.content_type, r.attached ? &c : nullptr, r.digests, r.certificates, r.crls, r.signer_infos);
        }

        expected<Root, error> read(const slice<const byte>& der) {
            auto p = cms::parse_signed_data(der, Who);
            if (!p) {
                return unexpected(p.error());
            }
            Root r;
            r.content_type = p->content_type;
            r.attached = p->attached;
            if (p->attached) {
                r.content = copy(p->content);
            }
            for (const asn1 a : p->digest_algorithms) {
                auto o = a.size() >= 1 ? a[0].as_oid() : nullopt;
                auto h = o ? cms::digest_of(*o) : nullopt;
                if (h) {
                    r.digests.push_back(*h);
                }
            }
            r.certificates = vector<asn1>(p->certificate_elements.begin(), p->certificate_elements.end());
            r.crls = vector<asn1>(p->crls.begin(), p->crls.end());
            for (const asn1 si : p->signer_infos) {
                r.signer_infos.push_back(si);
            }
            return r;
        }

        // The certificates, each unless the SignedData holds it: the held ones
        // looked up by their bytes (a scan of them for each was quadratic in a
        // signature of many)
        void add_certificates(Root& r, const x509::chain& certs) {
            ec::BytesSet held;
            for (const auto& have : r.certificates) {
                held.insert(have.bytes());
            }
            for (const auto& c : certs) {
                if (held.insert(c.raw())) {   // c outlives the set: certs is the caller's
                    r.certificates.push_back(*asn1::parse(c.raw(), asn1::ber));
                }
            }
        }

        // The CRLs and OCSP responses, each unless the SignedData holds it
        void add_revocations(Root& r, const vector<x509::revocation_list>& crls, const vector<x509::ocsp_response>& ocsp) {
            ec::BytesSet held;
            for (const auto& have : r.crls) {
                held.insert(have.bytes());
            }
            auto add = [&](const asn1& e) {
                if (!held.contains(e.bytes())) {
                    r.crls.push_back(e);
                    held.insert(r.crls.back().bytes());
                }
            };
            for (const auto& c : crls) {
                add(*asn1::parse(c.raw(), asn1::ber));
            }
            for (const auto& c : ocsp) {
                add(asn1::implicit_tag(1, asn1::sequence({asn1::object_identifier(cms::ri_ocsp_response), *asn1::parse(c.raw(), asn1::ber)})));
            }
        }

        // The SignedData's certificates and revocation data as extend adds to
        // them, read once for all SignerInfos (the re-review 3 of c1-g13's F1:
        // each SignerInfo parsed every certificate and built the sets of the
        // certificates and of the CRLs again): the certificates parsed, in
        // their order, a set of their bytes and of the CRLs' and OCSP
        // responses', the signers indexed, and `base`, the options'
        // certificates then the SignedData's without duplicates (what a
        // chain handed to the revocation source carries after its signer)
        struct Held {
            Root& r;
            const x509::chain& extra;
            x509::chain parsed, base;
            ec::BytesSet certs, crls, in_base;
            cms::SignerIndex signers;

            Held(Root& root, const x509::chain& e)
            : r(root), extra(e) {
                for (const auto& c : extra) {
                    if (in_base.insert(c.raw())) {   // the options' certificates outlive the loop
                        base.push_back(c);
                    }
                }
                for (const auto& e : r.certificates) {
                    certs.insert(e.bytes());   // the elements stay in r.certificates
                    if (auto c = x509::certificate::parse(e.bytes())) {
                        parsed.push_back(*c);
                        signers.add(*c);
                        if (in_base.insert(e.bytes())) {
                            base.push_back(*c);
                        }
                    }
                }
                for (const auto& e : r.crls) {
                    crls.insert(e.bytes());
                }
            }

            // The signer: the first of the SignedData's certificates the sid
            // names, else the first of the options'
            optional<x509::certificate> signer_of(const asn1& si) const {
                if (auto c = signers.find(si[1])) {
                    return c;
                }
                for (const auto& c : extra) {
                    if (cms::names(si[1], c)) {
                        return c;
                    }
                }
                return nullopt;
            }

            // The certificates the SignedData does not hold, appended
            void add_certificates(const x509::chain& add) {
                for (const auto& c : add) {
                    if (certs.contains(c.raw())) {
                        continue;
                    }
                    r.certificates.push_back(*asn1::parse(c.raw(), asn1::ber));
                    const auto b = r.certificates.back().bytes();
                    certs.insert(b);
                    if (auto pc = x509::certificate::parse(b)) {
                        parsed.push_back(*pc);
                        signers.add(*pc);
                        if (in_base.insert(b)) {
                            base.push_back(*pc);
                        }
                    }
                }
            }

            // The CRLs and OCSP responses the SignedData does not hold, appended
            void add_revocations(const vector<x509::revocation_list>& lists, const vector<x509::ocsp_response>& ocsp) {
                auto add = [&](const asn1& e) {
                    if (!crls.contains(e.bytes())) {
                        r.crls.push_back(e);
                        crls.insert(r.crls.back().bytes());
                    }
                };
                for (const auto& c : lists) {
                    add(*asn1::parse(c.raw(), asn1::ber));
                }
                for (const auto& c : ocsp) {
                    add(asn1::implicit_tag(1, asn1::sequence({asn1::object_identifier(cms::ri_ocsp_response), *asn1::parse(c.raw(), asn1::ber)})));
                }
            }
        };

        // The unsigned attributes of a SignerInfo, each as it is
        vector<asn1> unsigned_of(const asn1& si) {
            vector<asn1> out;
            for (const asn1 f : si) {
                if (f.is_context(1)) {
                    for (const asn1 a : f) {
                        out.push_back(a);
                    }
                }
            }
            return out;
        }

        size_t count_of(const vector<asn1>& attrs, const oid& type) {
            size_t n = 0;
            for (const auto& a : attrs) {
                n += a.size() == 2 && a[0].as_oid() == optional<oid>(type) ? 1 : 0;
            }
            return n;
        }

        x509::chain certificates_of(const Root& r) {
            x509::chain out;
            for (const auto& e : r.certificates) {
                if (auto c = x509::certificate::parse(e.bytes())) {
                    out.push_back(std::move(*c));
                }
            }
            return out;
        }

        // The SignerInfos a verification or an extension takes: each costs its
        // own signature, chain and time-stamps, which a SET no signature covers
        // lets an input copy
        constexpr size_t MaxSignerInfos = 64;

        // The SignedData's side of an ATSHashIndexV3 (EN 319 122-1 §5.5.2):
        // the hashes of its certificates and of its CRLs, made once for every
        // SignerInfo an extension stamps (the review of c1-g13's E2: each
        // SignerInfo hashed them again)
        struct IndexParts {
            vector<asn1> certs, crls;
        };

        IndexParts index_parts(const Root& r, hash_id h) {
            IndexParts out;
            for (const auto& c : r.certificates) {
                out.certs.push_back(asn1::octet_string(cms::digest_of_bytes(h, c.bytes())));
            }
            for (const auto& c : r.crls) {
                out.crls.push_back(asn1::octet_string(cms::digest_of_bytes(h, c.bytes())));
            }
            return out;
        }

        // ATSHashIndexV3 of the SignedData as it is now: its parts', then the
        // SignerInfo's unsigned attributes' hashes
        vector<byte> hash_index(const IndexParts& parts, const asn1& si, hash_id h) {
            vector<asn1> attrs;
            for (const auto& a : unsigned_of(si)) {
                for (const asn1 v : a[1]) {
                    vector<byte> both = copy(a[0].bytes());
                    auto vb = v.bytes();
                    both.insert(both.end(), vb.begin(), vb.end());
                    attrs.push_back(asn1::octet_string(cms::digest_of_bytes(h, both)));
                }
            }
            return copy(asn1::sequence({cms::algorithm(cms::oid_of(h)), asn1::sequence(parts.certs), asn1::sequence(parts.crls), asn1::sequence(attrs)}).bytes());
        }

        // The input of an archive-time-stamp-v3's imprint (§5.5.3): eContentType,
        // the hash of the content (made once by the caller), the SignerInfo's
        // fields up to its signature, the index
        vector<byte> archive_input(const Root& r, const asn1& si, span<const byte> content_digest, span<const byte> index) {
            vector<byte> in = copy(asn1::object_identifier(r.content_type).bytes());
            in.insert(in.end(), content_digest.begin(), content_digest.end());
            for (const asn1 f : si) {
                if (f.is_context(1)) {
                    break;
                }
                auto b = f.bytes();
                in.insert(in.end(), b.begin(), b.end());
            }
            in.insert(in.end(), index.begin(), index.end());
            return in;
        }

        // The verification's side of an archive time-stamp's check, made once
        // for each hash (the re-review of c1-g13's R1): of the SignedData, the
        // hashes of its certificates and CRLs, sorted
        struct SortedHashes {
            bool made = false;
            std::vector<std::string> certs, crls;
        };

        // Of one SignerInfo, each hash: its unsigned attributes' hashes
        // (type and value, §5.5.2) sorted, and the front of the archive
        // input (§5.5.3: eContentType, the content's digest, the fields up to
        // the signature) hashed, which each token's index then continues
        struct SignerHashes {
            bool made = false;
            std::vector<std::string> attrs;
            std::optional<ec::Hasher> front;
        };

        // The slot of a hash ec::stamp_hash takes: SHA-256, SHA-384, SHA-512
        size_t stamp_slot(hash_id h) noexcept {
            return h == hash_id::sha384 ? 1 : h == hash_id::sha512 ? 2 : 0;
        }

        std::string text_of(span<const byte> b) {
            return std::string(reinterpret_cast<const char*>(b.data()), b.size());
        }

        std::string hash_text(hash_id h, span<const byte> b) {
            const auto d = cms::digest_of_bytes(h, b);
            return text_of(span<const byte>(d.data(), d.size()));
        }

        array<byte, 32> sha256_of(span<const byte> b) {
            sha256 s;
            s.update(b);
            return s.digest();
        }

        const SortedHashes& sorted_parts(SortedHashes& s, const Root& r, hash_id h) {
            if (!s.made) {
                for (const auto& c : r.certificates) {
                    s.certs.push_back(hash_text(h, c.bytes()));
                }
                for (const auto& c : r.crls) {
                    s.crls.push_back(hash_text(h, c.bytes()));
                }
                std::sort(s.certs.begin(), s.certs.end());
                std::sort(s.crls.begin(), s.crls.end());
                s.made = true;
            }
            return s;
        }

        SignerHashes& signer_hashes(SignerHashes& s, const Root& r, const asn1& si, const vector<asn1>& attrs, hash_id h, cms::ContentDigests& digests) {
            if (!s.made) {
                for (const auto& a : attrs) {
                    for (const asn1 v : a[1]) {
                        vector<byte> both = copy(a[0].bytes());
                        auto vb = v.bytes();
                        both.insert(both.end(), vb.begin(), vb.end());
                        s.attrs.push_back(hash_text(h, span<const byte>(both.data(), both.size())));
                    }
                }
                std::sort(s.attrs.begin(), s.attrs.end());
                ec::Hasher f(h);
                f.update(asn1::object_identifier(r.content_type).bytes());
                f.update(digests.of(h));
                for (const asn1 x : si) {
                    if (x.is_context(1)) {
                        break;
                    }
                    f.update(x.bytes());
                }
                s.front = f;
                s.made = true;
            }
            return s;
        }

        // Whether every entry of an index's list is among the sorted hashes
        bool all_present(const asn1& list, const std::vector<std::string>& sorted) {
            for (const asn1 e : list) {
                auto b = e.as_bytes();
                if (!b) {
                    return false;
                }
                if (!std::binary_search(sorted.begin(), sorted.end(), std::string_view(reinterpret_cast<const char*>(b->data()), b->size()))) {
                    return false;
                }
            }
            return true;
        }

        // A token with the ats-hash-index-v3 as an unsigned attribute of its SignerInfo
        expected<vector<byte>, error> with_index(const tsp::token& t, const vector<byte>& index) {
            auto r = read(t.raw());
            if (!r || r->signer_infos.size() != 1) {
                return unexpected(fail(errc::malformed, "a time-stamp token of other than one signer"));
            }
            auto attrs = unsigned_of(r->signer_infos[0]);
            attrs.push_back(attribute(HashIndexV3, *asn1::parse(index.as_slice())));
            r->signer_infos[0] = cms::with_unsigned(r->signer_infos[0], attrs);
            return write(*r);
        }

        // The SignerInfo's signature value (the OCTET STRING's content)
        slice<const byte> signature_value(const asn1& si) {
            for (size_t i = 3; i < si.size(); ++i) {
                if (si[i].is(asn1::type::octet_string) && !si[i].is_context(0)) {
                    return *si[i].as_bytes();
                }
            }
            return {};
        }

        // What a signature's level already holds, of a SignerInfo
        // The level a SignerInfo holds, as verify reads it: B-T only with a
        // signature-time-stamp whose token reads (an attribute of that type
        // whose values do not is no time-stamp, and raise adds one)
        level held(const asn1& si) {
            auto attrs = unsigned_of(si);
            bool stamped = false;
            for (const auto& a : attrs) {
                if (!stamped && a.size() == 2 && a[0].as_oid() == optional<oid>(cms::attr_signature_time_stamp)) {
                    for (const asn1 v : a[1]) {
                        stamped = stamped || bool(tsp::token::parse(v.bytes()));
                    }
                }
            }
            if (!stamped) {
                return level::b_b;
            }
            return count_of(attrs, ArchiveV3) > 0 ? level::b_lta : level::b_t;
        }

        // The TSA certificates of the time-stamps of a SignerInfo's unsigned attributes
        x509::chain tsa_certificates(const asn1& si) {
            x509::chain out;
            for (const auto& a : unsigned_of(si)) {
                auto t = a[0].as_oid();
                if (t == optional<oid>(cms::attr_signature_time_stamp) || t == optional<oid>(ArchiveV3)) {
                    for (const asn1 v : a[1]) {
                        if (auto tok = tsp::token::parse(v.bytes())) {
                            for (const auto& c : tok->certificates()) {
                                out.push_back(c);
                            }
                        }
                    }
                }
            }
            ec::make_unique(out);
            return out;
        }

        // The SignedData raised to o.level: each SignerInfo's missing parts added
        async::task<expected<vector<byte>, error>> raise(Root r, span<const byte> content, esig::sign_options o) {
            if (int(o.level) >= int(level::b_t) && !o.timestamps) {
                throw std::invalid_argument("sgcl::crypto::cades: a level of B-T or above without sign_options::timestamps");
            }
            // as verify takes them: each SignerInfo costs its stamps and data
            if (r.signer_infos.size() > MaxSignerInfos) {
                co_return unexpected(fail(errc::unsupported, "more than 64 SignerInfos"));
            }
            const hash_id archive_hash = o.hash == hash_id::sha1 ? hash_id::sha256 : o.hash;
            if (o.level == level::b_lta && !ec::stamp_hash(archive_hash)) {
                co_return unexpected(fail(errc::unsupported, "an archive time-stamp of a hash other than SHA-256, SHA-384, SHA-512"));
            }
            const x509::chain extra = o.certificates;
            optional<Held> parts;   // read at the first SignerInfo raised to B-LT
            for (auto& si : r.signer_infos) {
                const level have = held(si);
                auto dalg = si[2].size() >= 1 ? si[2][0].as_oid() : nullopt;
                const hash_id h = dalg && cms::digest_of(*dalg) ? *cms::digest_of(*dalg) : hash_id::sha256;
                // B-T: a signature-time-stamp over the signature value
                if (int(o.level) >= int(level::b_t) && int(have) < int(level::b_t)) {
                    auto token = co_await ec::stamp(o, h, cms::digest_of_bytes(h, signature_value(si)));
                    if (!token) {
                        co_return unexpected(token.error());
                    }
                    auto attrs = unsigned_of(si);
                    attrs.push_back(attribute(cms::attr_signature_time_stamp, *asn1::parse(token->raw(), asn1::ber)));
                    si = cms::with_unsigned(si, attrs);
                }
                // B-LT: the chains' certificates and revocation data in the SignedData
                if (int(o.level) >= int(level::b_lt)) {
                    if (!parts) {
                        parts.emplace(r, extra);
                    }
                    auto signer = parts->signer_of(si);
                    if (!signer) {
                        co_return unexpected(fail(errc::verification, "the signer's certificate is neither in the SignedData nor given"));
                    }
                    // the signer's chain material: the signer, the options'
                    // certificates, the SignedData's; made whole only for a
                    // revocation source (which is handed each chain), else
                    // what of it the SignedData may lack (the rest it holds)
                    x509::chain chain{*signer};
                    if (o.revocation) {
                        const auto sb = signer->raw();
                        for (const auto& c : parts->base) {
                            const auto cb = c.raw();
                            if (cb.size() != sb.size() || std::memcmp(cb.data(), sb.data(), sb.size()) != 0) {
                                chain.push_back(c);
                            }
                        }
                    } else {
                        ec::append_unique(chain, extra);
                    }
                    const auto tsas = tsa_certificates(si);
                    vector<x509::chain> chains{chain};
                    if (!tsas.empty()) {
                        chains.push_back(tsas);
                    }
                    auto data = co_await ec::gather(o, chains);
                    if (!data) {
                        co_return unexpected(data.error());
                    }
                    parts->add_certificates(chain);
                    parts->add_certificates(tsas);
                    parts->add_certificates(data->certificates);
                    parts->add_revocations(data->crls, data->ocsp);
                }
            }
            // B-LTA: an archive-time-stamp-v3 per SignerInfo, again on a renewal
            if (o.level == level::b_lta) {
                if (!r.attached && content.empty() && !r.signer_infos.empty()) {
                    // a detached signature's content is the caller's; an empty one is the empty content
                }
                const span<const byte> data = r.attached ? span<const byte>(r.content.data(), r.content.size()) : content;
                // what every SignerInfo's archive input shares, made once: the
                // content's digest, the certificates' and CRLs' hashes (the
                // archive tokens added go to the SignerInfos, not to these)
                const hash_id h = archive_hash;
                if (std::find(r.digests.begin(), r.digests.end(), h) == r.digests.end()) {
                    r.digests.push_back(h);
                }
                const auto content_digest = cms::digest_of_bytes(h, data);
                const auto parts = index_parts(r, h);
                for (auto& si : r.signer_infos) {
                    const auto index = hash_index(parts, si, h);
                    auto input = archive_input(r, si, span<const byte>(content_digest.data(), content_digest.size()), index);
                    auto token = co_await ec::stamp(o, h, cms::digest_of_bytes(h, input));
                    if (!token) {
                        co_return unexpected(token.error());
                    }
                    auto indexed = with_index(*token, index);
                    if (!indexed) {
                        co_return unexpected(indexed.error());
                    }
                    auto attrs = unsigned_of(si);
                    attrs.push_back(attribute(ArchiveV3, *asn1::parse(slice<const byte>(*indexed), asn1::ber)));
                    si = cms::with_unsigned(si, attrs);
                }
            }
            co_return write(r);
        }

        async::task<expected<vector<byte>, error>> make(span<const byte> content, bool detached, x509::certificate signer, x509::signing_key key,
                                                        esig::sign_options o) {
            const hash_id h = key.kind() == x509::key_kind::ed25519 ? hash_id::sha512 : (o.hash == hash_id::sha1 ? hash_id::sha256 : o.hash);
            // the key's one use, on this thread's stack: opened before
            // anything reads the key (a pkcs12 file's held open against its
            // close()), ended before the first co_await (DESIGN 1035 round 3)
            auto si = [&]() -> expected<cms::Signer, error> {
                const x509::detail::SignerUse use(key);
                if (!use) {
                    return unexpected(x509::detail::SignerUse::closed());
                }
                auto spki = key.public_key_der();
                if (!same(span<const byte>(spki.data(), spki.size()), signer.raw_subject_public_key_info())) {
                    throw std::invalid_argument("sgcl::crypto::cades: the certificate is not the key's");
                }
                if (key.kind() == x509::key_kind::ed448) {
                    // RFC 8419 §3: Ed448's digests are SHAKE256 of 512 bits, which the module does not write
                    throw std::invalid_argument("sgcl::crypto::cades: an Ed448 key does not sign CAdES");
                }
                if (int(o.level) >= int(level::b_t) && !o.timestamps) {
                    throw std::invalid_argument("sgcl::crypto::cades: a level of B-T or above without sign_options::timestamps");
                }
                cms::SignerInput in;
                in.signer = &signer;
                in.use = &use;
                in.hash = h;
                in.content_type = cms::data;
                in.content_digest = cms::digest_of_bytes(h, content);
                in.more = signed_attributes(signer, o, h);
                return cms::make_signer_info(in);
            }();
            if (!si) {
                co_return unexpected(si.error());   // the key's failure: a token's error, a closed pkcs12 file's key (review 1000 O-3)
            }
            Root r;
            r.content_type = cms::data;
            r.attached = !detached;
            if (!detached) {
                r.content = copy(content);
            }
            r.digests.push_back(h);
            add_certificates(r, x509::chain{signer});
            add_certificates(r, o.certificates);
            r.signer_infos.push_back(si->signer_info);
            if (o.level == level::b_b) {
                co_return write(r);
            }
            co_return co_await raise(std::move(r), content, std::move(o));
        }

        // --- verification -------------------------------------------------------

        // The validation data a SignedData carries: its certificates, its
        // CRLs, its OCSP responses (RFC 5940), and the certificates of the
        // time-stamps' tokens
        esig::validation_data carried(const Root& r) {
            esig::validation_data d;
            d.certificates = certificates_of(r);
            ec::make_unique(d.certificates);
            for (const auto& e : r.crls) {
                if (e.is(asn1::type::sequence)) {
                    if (auto crl = x509::revocation_list::parse(e.bytes())) {
                        d.crls.push_back(std::move(*crl));
                    }
                } else if (e.is_context(1) && e.size() == 2 && e[0].as_oid() == optional<oid>(cms::ri_ocsp_response)) {
                    if (auto resp = x509::ocsp_response::parse(e[1].bytes())) {
                        d.ocsp.push_back(std::move(*resp));
                    }
                }
            }
            return d;
        }

        void read_properties(const asn1& signed_attrs, esig::report& rep) {
            for (const asn1 a : signed_attrs) {
                if (a.size() != 2 || a[1].size() < 1) {
                    continue;
                }
                auto t = a[0].as_oid();
                const asn1 v = a[1][0];
                if (t == optional<oid>(CommitmentType) && v.size() >= 1) {
                    if (auto o = v[0].as_oid()) {
                        rep.commitment = ec::commitment_of(o->to_string().as_string_view());
                    }
                } else if (t == optional<oid>(SignerAttrV2)) {
                    for (const asn1 part : v) {
                        if (part.is_context(0) && part.size() == 1) {
                            for (const asn1 attr : part[0]) {
                                if (attr.size() == 2 && attr[0].as_oid() == optional<oid>(Role)) {
                                    for (const asn1 rv : attr[1]) {
                                        if (auto s = rv.as_string()) {
                                            rep.roles.push_back(*s);
                                        }
                                    }
                                }
                            }
                        }
                    }
                } else if (t == optional<oid>(SignerLocation)) {
                    esig::place p;
                    for (const asn1 part : v) {
                        if (part.is_context(0) && part.size() == 1) {
                            p.country = part[0].as_string().value_or(string());
                        } else if (part.is_context(1) && part.size() == 1) {
                            p.city = part[0].as_string().value_or(string());
                        } else if (part.is_context(2) && part.size() == 1) {
                            size_t k = 0;
                            for (const asn1 line : part[0]) {
                                auto s = line.as_string().value_or(string());
                                (k == 0 ? p.street : k == 1 ? p.postal_code : p.region) = s;
                                ++k;
                            }
                        }
                    }
                    rep.place = p;
                } else if (t == optional<oid>(SigPolicyId) && v.is(asn1::type::sequence) && v.size() >= 2) {
                    esig::policy p;
                    if (auto o = v[0].as_oid()) {
                        p.id = string(o->to_string());
                    }
                    if (v[1].size() == 2) {
                        auto ho = v[1][0].size() >= 1 ? v[1][0][0].as_oid() : nullopt;
                        if (auto h = ho ? cms::digest_of(*ho) : nullopt) {
                            p.hash = *h;
                        }
                        if (auto d = v[1][1].as_bytes()) {
                            p.digest = copy(*d);
                        }
                    }
                    if (v.size() >= 3) {
                        for (const asn1 q : v[2]) {
                            if (q.size() == 2 && q[0].as_oid() == optional<oid>(SpqUri)) {
                                p.uri = q[1].as_string().value_or(string());
                            }
                        }
                    }
                    rep.policy = p;
                }
            }
        }

        expected<verified, error> check(const slice<const byte>& der, const span<const byte>* detached, const esig::verify_options& o) {
            auto p = cms::parse_signed_data(der, Who);
            if (!p) {
                return unexpected(p.error());
            }
            auto root = read(der);
            if (!root) {
                return unexpected(root.error());
            }
            if (p->attached && detached) {
                return unexpected(fail(errc::malformed, "a detached content given for a signature that carries its own"));
            }
            if (!p->attached && !detached) {
                return unexpected(fail(errc::malformed, "a detached signature without its content"));
            }
            const span<const byte> content = p->attached ? span<const byte>(p->content) : *detached;
            if (p->signer_infos.size() > MaxSignerInfos) {
                return unexpected(fail(errc::unsupported, "more than 64 SignerInfos"));
            }
            const auto now = ec::now_of(o);
            const auto data = carried(*root);
            // one pool of the TSAs' intermediates for every token (TsaCheck)
            ec::TsaCheck tsa(o, data.certificates);
            // what stays along the verification, made once (the re-review of
            // c1-g13's R1, R2: SignerInfos and archive time-stamps an input
            // copies repeated it): the content's digests, the sorted hashes of
            // the SignedData's certificates and CRLs of each hash, the archive
            // time-stamps verified, one revocation check
            cms::ContentDigests digests(content);
            std::array<SortedHashes, 3> parts;   // SHA-256, SHA-384, SHA-512 (stamp_hash)
            std::unordered_map<std::string, size_t, sgcl::detail::KeyedHash, std::equal_to<>> archived;   // keys from input: keyed
            vector<esig::timestamp> archived_stamps;
            ec::RevocationCheck revocation(data);
            // the signers' certificates indexed once (the SignedData's, then
            // the options'), the signers' chains built from one pool, the
            // signature time-stamps verified once for the same signature
            // value at the same time (the re-review 3 of c1-g13: each
            // SignerInfo scanned every certificate and built a pool of them)
            cms::SignerIndex signers;
            for (const auto& c : p->certificates) {
                signers.add(c);
            }
            for (const auto& c : o.chain.intermediates.certificates()) {
                signers.add(c);
            }
            const auto signer_base = ec::signer_options(o, data.certificates, now);
            std::unordered_map<std::string, size_t, sgcl::detail::KeyedHash, std::equal_to<>> stamped;   // keys from input: keyed
            vector<esig::timestamp> stamped_results;
            verified out;
            for (const asn1 si : p->signer_infos) {
                auto c = cms::check_signer(si, *p, digests, signers, Who);
                if (!c) {
                    return unexpected(c.error());
                }
                if (p->content_type != cms::data) {
                    return unexpected(fail(errc::verification, "a content of another type than id-data (EN 319 122-1 table 1, f)"));
                }
                // the signing certificate's binding: signing-certificate-v2, or v1
                auto v2 = cms::attribute_values(c->signed_attributes, cms::attr_signing_certificate_v2);
                auto v1 = cms::attribute_values(c->signed_attributes, cms::attr_signing_certificate);
                if (v2.size() + v1.size() != 1 || (v2.size() == 1 ? v2[0] : v1[0]).size() != 1) {
                    return unexpected(fail(errc::verification, "a signature without one signing certificate attribute"));
                }
                if (auto b = cms::check_signing_certificate(v2.size() == 1 ? v2[0][0] : v1[0][0], v2.size() == 1, c->signer, Who); !b) {
                    return unexpected(b.error());
                }
                esig::report rep;
                rep.signing_time = c->signing_time;
                read_properties(c->signed_attributes, rep);
                const auto attrs = unsigned_of(si);
                // the archive time-stamps, newest last: each checked over its input
                // as the SignedData is now, its TSA at the next one's time
                vector<pair<tsp::token, size_t>> archives;
                for (size_t k = 0; k < attrs.size(); ++k) {
                    if (attrs[k][0].as_oid() == optional<oid>(ArchiveV3)) {
                        for (const asn1 v : attrs[k][1]) {
                            auto t = tsp::token::parse(v.bytes());
                            if (!t) {
                                return unexpected(t.error());
                            }
                            archives.emplace_back(std::move(*t), k);
                        }
                    }
                }
                std::string why;
                level reached = level::b_b;
                bool lta = !archives.empty();
                if (archives.size() > ec::MaxArchiveTimeStamps) {
                    why = "more than 64 archive time-stamps";
                    lta = false;
                }
                // of this SignerInfo, each hash: its unsigned attributes' hashes
                // sorted, the archive input's front (content type, the
                // content's digest, the fields up to the signature) hashed
                std::array<SignerHashes, 3> own;
                for (size_t k = 0; k < archives.size() && lta; ++k) {
                    const auto& tok = archives[k].first;
                    const auto when = k + 1 < archives.size() ? archives[k + 1].first.time() : now;
                    // the index the token carries, checked against what is there now
                    auto tr = read(tok.raw());
                    const auto tattrs = tr && tr->signer_infos.size() == 1 ? unsigned_of(tr->signer_infos[0]) : vector<asn1>();
                    optional<asn1> index;
                    for (const auto& a : tattrs) {
                        if (a[0].as_oid() == optional<oid>(HashIndexV3) && a[1].size() == 1) {
                            index = a[1][0];
                        }
                    }
                    if (!index || index->size() != 4 || !(*index)[0].is(asn1::type::sequence) || (*index)[0].size() < 1) {
                        why = "an archive time-stamp without its ats-hash-index-v3";
                        lta = false;
                        break;
                    }
                    auto ho = (*index)[0][0].as_oid();
                    auto h = ho ? cms::digest_of(*ho) : nullopt;
                    if (!h || *h == hash_id::sha1) {
                        why = "an ats-hash-index-v3 of a hash the module does not take";
                        lta = false;
                        break;
                    }
                    if (!ec::stamp_hash(*h)) {
                        why = "an archive time-stamp of a message imprint other than SHA-256, SHA-384, SHA-512 (SHA-1 refused as insecure)";
                        lta = false;
                        break;
                    }
                    const auto& whole = sorted_parts(parts[stamp_slot(*h)], *root, *h);
                    auto& mine = signer_hashes(own[stamp_slot(*h)], *root, si, attrs, *h, digests);
                    // each entry of the index among the hashes, sorted once (an
                    // index and a signature of thousands of parts stay n log n)
                    if (!all_present((*index)[1], whole.certs) || !all_present((*index)[2], whole.crls) || !all_present((*index)[3], mine.attrs)) {
                        why = "an ats-hash-index-v3 that names a part the signature no longer holds";
                        lta = false;
                        break;
                    }
                    ec::Hasher input = *mine.front;
                    input.update(index->bytes());
                    const auto digest = input.digest();
                    // a token verified over the same input at the same time (a
                    // copy, in this SignerInfo or another): its result again
                    std::string key = text_of(sha256_of(tok.raw()));
                    key += text_of(span<const byte>(digest.data(), digest.size()));
                    const int64_t at_us = when.unix_micro();
                    key.append(reinterpret_cast<const char*>(&at_us), sizeof at_us);
                    if (auto f = archived.find(key); f != archived.end()) {
                        rep.timestamps.push_back(archived_stamps[f->second]);
                        continue;
                    }
                    auto v = tsa.check(tok, *h, span<const byte>(digest.data(), digest.size()), when);
                    if (!v) {
                        why = "an archive time-stamp that does not verify: " + std::string(v.error().message().as_string_view());
                        lta = false;
                        break;
                    }
                    archived.emplace(std::move(key), archived_stamps.size());
                    archived_stamps.push_back({esig::timestamp_kind::archive, v->time, v->tsa});
                    rep.timestamps.push_back({esig::timestamp_kind::archive, v->time, v->tsa});
                }
                // the signature time-stamps: over the signature value, their TSAs at the
                // first archive time-stamp's time, else now
                const auto stamp_check_time = !archives.empty() && lta ? archives[0].first.time() : now;
                ec::BytesSet seen_tokens;   // of this SignerInfo: a copy of a token verified once
                for (const auto& a : attrs) {
                    if (a[0].as_oid() != optional<oid>(cms::attr_signature_time_stamp)) {
                        continue;
                    }
                    for (const asn1 v : a[1]) {
                        if (!seen_tokens.insert(v.bytes())) {
                            continue;   // the same token again (its bytes are the SignedData's): verified once
                        }
                        // the same token over the same signature value at the same
                        // time in another SignerInfo (a copy): its result again
                        std::string key = text_of(sha256_of(v.bytes()));
                        key += text_of(c->signature);
                        const int64_t at_us = stamp_check_time.unix_micro();
                        key.append(reinterpret_cast<const char*>(&at_us), sizeof at_us);
                        esig::timestamp done;
                        if (auto f = stamped.find(key); f != stamped.end()) {
                            done = stamped_results[f->second];
                        } else {
                            auto tok = tsp::token::parse(v.bytes());
                            if (!tok) {
                                return unexpected(tok.error());
                            }
                            const auto digest = cms::digest_of_bytes(tok->hash(), c->signature);
                            auto vr = tsa.check(*tok, tok->hash(), span<const byte>(digest.data(), digest.size()), stamp_check_time);
                            if (!vr) {
                                return unexpected(fail(errc::verification, "a signature time-stamp that does not verify: " + std::string(vr.error().message().as_string_view())));
                            }
                            done = {esig::timestamp_kind::signature, vr->time, vr->tsa};
                            stamped.emplace(std::move(key), stamped_results.size());
                            stamped_results.push_back(done);
                        }
                        rep.timestamps.push_back(done);
                        if (!rep.proven_time || done.time.unix_micro() < rep.proven_time->unix_micro()) {
                            rep.proven_time = done.time;
                        }
                    }
                }
                // the signer's chain at the proven time, else now
                const auto at = rep.proven_time ? *rep.proven_time : now;
                auto so = signer_base;   // the pool shared, the time this signature's
                so.time = at;
                auto chain = c->signer.verify(so);
                if (!chain) {
                    return unexpected(chain.error());
                }
                rep.signer = *chain;
                if (rep.proven_time) {
                    reached = level::b_t;
                    // B-LT: revocation data of the signer's chain and of the TSAs' at the time
                    auto lt = revocation.check(*chain, *rep.proven_time, Who);
                    for (const auto& ts : rep.timestamps) {
                        if (lt && ts.kind == esig::timestamp_kind::signature) {
                            lt = revocation.check(ts.tsa, ts.time, Who);
                        }
                    }
                    if (lt) {
                        reached = level::b_lt;
                        if (lta) {
                            reached = level::b_lta;
                        }
                    } else {
                        why = std::string(lt.error().message().as_string_view());
                    }
                } else {
                    why = "no signature time-stamp";
                }
                if (auto r = ec::require(o, reached, why, Who); !r) {
                    return unexpected(r.error());
                }
                rep.level = reached;
                out.signatures.push_back(std::move(rep));
            }
            if (p->attached) {
                out.content = copy(p->content);
            }
            return out;
        }
    }
}

namespace sgcl::inline v1::crypto::cades {
    expected<vector<byte>, error> sign(span<const byte> content, const x509::certificate& signer, const x509::signing_key& key,
                                       const esig::sign_options& o) {
        return detail::make(content, false, signer, key, o).wait();
    }

    expected<vector<byte>, error> sign_detached(span<const byte> content, const x509::certificate& signer, const x509::signing_key& key,
                                                const esig::sign_options& o) {
        return detail::make(content, true, signer, key, o).wait();
    }

    async::task<expected<vector<byte>, error>> async_sign(vector<byte> content, x509::certificate signer, x509::signing_key key, esig::sign_options o) noexcept {
        co_return co_await detail::make(span<const byte>(content.data(), content.size()), false, signer, key, std::move(o));
    }

    async::task<expected<vector<byte>, error>> async_sign_detached(vector<byte> content, x509::certificate signer, x509::signing_key key,
                                                                   esig::sign_options o) noexcept {
        co_return co_await detail::make(span<const byte>(content.data(), content.size()), true, signer, key, std::move(o));
    }

    expected<vector<byte>, error> detail::extend_owned(const slice<const byte>& signature, const span<const byte>* content, const esig::sign_options& o) {
        auto r = detail::read(signature);
        if (!r) {
            return unexpected(r.error());
        }
        if (!content && !r->attached && o.level == esig::level::b_lta) {
            return unexpected(detail::fail(errc::malformed, "a detached signature raised to B-LTA without its content: extend_detached"));
        }
        return detail::raise(std::move(*r), content ? *content : span<const byte>(), o).wait();
    }

    expected<vector<byte>, error> extend(span<const byte> signature, const esig::sign_options& o) {
        return detail::extend_owned(crypto::detail::owned_bytes(signature), nullptr, o);
    }

    expected<vector<byte>, error> extend_detached(span<const byte> signature, span<const byte> content, const esig::sign_options& o) {
        return detail::extend_owned(crypto::detail::owned_bytes(signature), &content, o);
    }

    async::task<expected<vector<byte>, error>> async_extend(vector<byte> signature, esig::sign_options o) noexcept {
        auto r = detail::read(signature);
        if (!r) {
            co_return unexpected(r.error());
        }
        if (!r->attached && o.level == esig::level::b_lta) {
            co_return unexpected(detail::fail(errc::malformed, "a detached signature raised to B-LTA without its content: extend_detached"));
        }
        co_return co_await detail::raise(std::move(*r), span<const byte>(), std::move(o));
    }

    expected<verified, error> detail::verify_owned(const slice<const byte>& signature, const span<const byte>* content, const esig::verify_options& o) {
        try {
            return detail::check(signature, content, o);
        } catch (const std::bad_alloc&) {
            throw;
        } catch (const std::invalid_argument&) {
            return unexpected(detail::fail(errc::malformed, "a signature that does not read"));
        }
    }

    expected<verified, error> verify(span<const byte> signature, const esig::verify_options& o) {
        return detail::verify_owned(crypto::detail::owned_bytes(signature), nullptr, o);
    }

    expected<verified, error> verify_detached(span<const byte> signature, span<const byte> content, const esig::verify_options& o) {
        return detail::verify_owned(crypto::detail::owned_bytes(signature), &content, o);
    }
}
