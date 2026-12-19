//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/crypto/x509_revocation.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/x509_revocation.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/crypto/detail/der.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <limits>
#include <mutex>
#include <string>
#include <utility>

// The parsers of revocation and their bounds (sgcl/crypto/x509_revocation.h's
// values, read and checked here)
namespace sgcl::inline v1::crypto::x509::detail {
    inline constexpr size_t max_ocsp_size = size_t(1) << 20;
    inline constexpr size_t max_single_responses = 256;
    inline constexpr size_t max_revocation_extensions = 64;

    namespace oid {
        inline constexpr unsigned char ocsp_basic[] = {0x2b, 0x06, 0x01, 0x05, 0x05, 0x07, 0x30, 0x01, 0x01};
        inline constexpr unsigned char ocsp_nonce[] = {0x2b, 0x06, 0x01, 0x05, 0x05, 0x07, 0x30, 0x01, 0x02};
        inline constexpr unsigned char ocsp_no_check[] = {0x2b, 0x06, 0x01, 0x05, 0x05, 0x07, 0x30, 0x01, 0x05};
    }

    SGCL_INLINE_HOT vector<byte> bytes_vector(const unsigned char* p, size_t n) noexcept {
        const byte* b = reinterpret_cast<const byte*>(p);
        return vector<byte>(b, b + n);
    }

    SGCL_INLINE_HOT bool same_bytes(const vector<byte>& a, const unsigned char* p, size_t n) noexcept {
        return a.size() == n && (n == 0 || std::memcmp(a.data(), p, n) == 0);
    }

    SGCL_INLINE_HOT bool same_slice(span<const byte> a, span<const byte> b) noexcept {
        return a.size() == b.size() && (a.size() == 0 || std::memcmp(a.data(), b.data(), a.size()) == 0);
    }

    SGCL_INLINE_HOT time::datetime utc(int64_t seconds) noexcept {
        return time::datetime::from_unix(seconds, time::zone::utc());
    }

    // The hash of a CertID's AlgorithmIdentifier: SHA-1 or SHA-2, with NULL
    // or no parameters; false for another
    SGCL_API bool read_hash_algorithm(DerReader& r, hash_id& id) noexcept;

    // The OID content of a hash a CertID may name
    SGCL_API void hash_oid(hash_id id, const unsigned char*& p, size_t& n);

    // The bytes of a key's BIT STRING in a SubjectPublicKeyInfo (without
    // the count of unused bits): what issuerKeyHash and a responder's
    // byKey are hashes of
    SGCL_API bool key_bits(span<const byte> spki, const unsigned char*& p, size_t& n) noexcept;

    // The delegated OCSP responders whose certificates were found signed by
    // their issuer, by the SHA-256 of the responder's DER and of the
    // issuer's key: a responder answers for its CA for days, so the
    // signature of its certificate is checked once per process rather than
    // with every response (the response's own signature is checked every
    // time). A memo of successes only, of a pure function of the bytes: 32
    // entries, the oldest replaced, under a lock of its own. Plain bytes, no
    // tracked word: a static of the process
    class ResponderMemo {
    public:
        using Key = std::array<unsigned char, 32>;

        SGCL_API static Key key(const CertData& responder, const CertData& issuer) noexcept;

        SGCL_API static bool known(const Key& k) noexcept;

        static void add(const Key& k) noexcept {
            auto& m = _memo();
            std::lock_guard<std::mutex> g(m.lock);
            m.keys[m.next] = k;
            m.next = (m.next + 1) % m.keys.size();
            m.size = m.size < m.keys.size() ? m.size + 1 : m.size;
        }

    private:
        struct Memo {
            std::mutex lock;
            std::array<Key, 32> keys{};
            size_t next = 0;
            size_t size = 0;
        };

        static Memo& _memo() noexcept {
            static Memo* m = new Memo();   // never destroyed: nothing of it runs at exit
            return *m;
        }
    };

    // A CertID (RFC 6960 §4.1.1) read
    struct CertId {
        hash_id hash = hash_id::sha1;
        DerReader name_hash, key_hash, serial;
    };

    SGCL_API bool read_cert_id(DerReader& r, CertId& id) noexcept;

    // Whether a CertID names the certificate whose serial and issuer are
    // these: the serial's bytes, the hashes of the issuer's name and key
    SGCL_API bool cert_id_matches(hash_id hash, const vector<byte>& name_hash, const vector<byte>& key_hash, const vector<byte>& serial, const CertData& cert, const CertData& issuer) noexcept;

    struct OcspRequestData;   // sgcl/crypto/x509_revocation.h

    inline error ocsp_fail(size_t at, const char* what) noexcept {
        return error(errc::malformed, uint64_t(at), string(std::string("sgcl::crypto::x509: ") + what));
    }

    // Extensions: SEQUENCE OF Extension, at most 64, each once; f(oid,
    // critical, value) for each, false to refuse the list (the offset of
    // the extension in `at`)
    template<class F>
    bool read_extensions(DerReader list, vector<extension>& out, size_t& at, F&& f) noexcept {
        size_t count = 0;
        while (!list.empty()) {
            at = list.offset();
            DerReader ext, o, value;
            bool critical = false;
            if (++count > max_revocation_extensions || !list.read(der::sequence, ext) || !ext.read_oid(o)) {
                return false;
            }
            if (ext.peek(der::boolean) && !ext.read_bool(critical)) {
                return false;
            }
            if (!ext.read(der::octet_string, value) || !ext.empty()) {
                return false;
            }
            extension e;
            e.oid = string(oid_text(o.data(), o.size()));
            for (auto& seen : out) {
                if (seen.oid == e.oid) {
                    return false;
                }
            }
            e.critical = critical;
            e.value = bytes_vector(value.data(), value.size());
            out.push_back(std::move(e));
            if (!f(o, critical, value)) {
                return false;
            }
        }
        return true;
    }

    // The nonce extension's value (RFC 8954 §2.1): an OCTET STRING of 1 to
    // 128 bytes inside the extnValue; RFC 6960's older responders put the
    // bytes bare, which is taken too
    SGCL_API void read_nonce(DerReader value, vector<byte>& out) noexcept;

    // der is the caller's: the parse reads it in place, raw is copied after
    SGCL_API expected<void, error> parse_ocsp_request(OcspRequestData& d, span<const byte> der) noexcept;

    // The longest serial number a request is made for. RFC 5280 §4.1.2.2
    // allows 20 octets; a certificate's parser takes any (as Go's does),
    // so some room is left for CAs that write longer ones
    inline constexpr size_t max_ocsp_serial = 64;

    // An OCSP request of one certificate written (RFC 6960 §4.1.1): the
    // CertID of `hash`, a nonce extension when one is given; nullopt when
    // it does not fit the writer (a serial or a nonce longer than the
    // caller let through)
    SGCL_API optional<vector<byte>> write_ocsp_request(hash_id hash, const vector<byte>& name_hash, const vector<byte>& key_hash, const vector<byte>& serial, const vector<byte>& nonce);

    struct OcspData;   // sgcl/crypto/x509_revocation.h

    // der is the caller's: the parse reads it in place, raw is copied after
    SGCL_API expected<void, error> parse_ocsp_response(OcspData& d, span<const byte> der) noexcept;

    // One entry of a CRL as an index into its bytes: no copy of a serial,
    // no allocation for an entry
    struct CrlEntry {
        uint32_t serial_at = 0;
        uint32_t serial_size = 0;
        int64_t revoked = 0;
        int64_t invalidity = std::numeric_limits<int64_t>::min();   // min: none
        uint8_t reason = 0;
        bool unhandled_critical = false;     // a critical entry extension not known here (certificateIssuer among them)
    };

    struct CrlData;   // sgcl/crypto/x509_revocation.h

    // INTEGER bytes in their shortest form, sign aside (a serial, a CRL
    // number)
    SGCL_INLINE_HOT bool integer_ok(const DerReader& r) noexcept {
        const unsigned char* p = r.data();
        size_t n = r.size();
        return n != 0 && !(n > 1 && ((p[0] == 0x00 && (p[1] & 0x80) == 0) || (p[0] == 0xff && (p[1] & 0x80) != 0)));
    }

    // The entries of revokedCertificates: SEQUENCE { serial, revocationDate,
    // crlEntryExtensions OPTIONAL } each. The loop of a CRL of a hundred
    // thousand entries: reads in place, nothing allocated but the index
    SGCL_API expected<void, error> parse_crl_entries(CrlData& d, DerReader list, const unsigned char* base) noexcept;

    // issuingDistributionPoint (RFC 5280 §5.2.5)
    SGCL_API bool parse_idp(CrlData& d, DerReader value) noexcept;

    // der is the caller's: the parse reads it in place, raw is copied after
    SGCL_API expected<void, error> parse_crl(CrlData& d, span<const byte> der) noexcept;

    // Whether two INTEGERs' bytes in their shortest form are the same
    // number (they are equal exactly then)
    SGCL_INLINE_HOT bool same_integer(const unsigned char* a, size_t an, const unsigned char* b, size_t bn) noexcept {
        return an == bn && std::memcmp(a, b, an) == 0;
    }

    // a <=> b for non-negative INTEGERs in their shortest form
    SGCL_API int compare_unsigned(const vector<byte>& a, const vector<byte>& b) noexcept;
}

namespace sgcl::inline v1::crypto::x509::detail {
    struct OcspRequestData {
        vector<byte> raw;
        hash_id hash = hash_id::sha1;
        vector<byte> name_hash, key_hash, serial;
        vector<byte> nonce;
    };
}
namespace sgcl::inline v1::crypto::x509::detail {
    struct OcspData {
        vector<byte> raw;
        ocsp_response_status status = ocsp_response_status::successful;
        size_t tbs_at = 0, tbs_size = 0;
        vector<byte> responder_name;          // byName: the Name's DER; empty when byKey
        vector<byte> responder_key_hash;      // byKey: SHA-1 of the responder's key; empty when byName
        int64_t produced_at = 0;
        vector<ocsp_single_response> responses;
        vector<extension> extensions;         // the responseExtensions
        vector<byte> nonce;
        bool unhandled_critical = false;      // a critical extension not known here, of the response or of a single response
        signature_algorithm sig_algorithm = signature_algorithm::unknown;
        string sig_algorithm_oid;
        vector<byte> signature;
        bool signature_whole = true;
        vector<certificate> certificates;     // the certs the responder sent

        SGCL_INLINE_HOT const unsigned char* bytes_at(size_t at) const noexcept {
            return reinterpret_cast<const unsigned char*>(raw.data()) + at;
        }
    };
}
namespace sgcl::inline v1::crypto::x509::detail {
    struct CrlData {
        vector<byte> raw;
        size_t tbs_at = 0, tbs_size = 0;
        size_t issuer_at = 0, issuer_size = 0;
        int version = 1;
        name issuer;
        int64_t this_update = 0;
        int64_t next_update = 0;
        bool has_next_update = false;
        signature_algorithm sig_algorithm = signature_algorithm::unknown;
        string sig_algorithm_oid;
        vector<byte> signature;
        bool signature_whole = true;
        vector<extension> extensions;
        vector<byte> number;                  // cRLNumber's INTEGER bytes; empty: none
        vector<byte> base_number;             // deltaCRLIndicator's; empty: not a delta
        vector<byte> authority_key_id;
        bool has_idp = false;                 // issuingDistributionPoint
        bool idp_has_point = false;           // its distributionPoint, of any form: the list is of one partition
        vector<string> idp_uris;              // the URIs of the point's fullName
        bool only_user = false, only_ca = false, only_attribute = false, indirect = false, only_some_reasons = false;
        bool unhandled_critical = false;      // a critical CRL extension not known here
        vector<CrlEntry> entries;             // managed, as the list (DESIGN 886)

        SGCL_INLINE_HOT const unsigned char* bytes_at(size_t at) const noexcept {
            return reinterpret_cast<const unsigned char*>(raw.data()) + at;
        }

        SGCL_INLINE_HOT slice<const byte> range(size_t at, size_t n) const noexcept {
            return raw.as_slice().subslice(at, n);
        }
    };
}
