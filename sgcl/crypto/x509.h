//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/crypto/detail/der.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/detail/x509_hostname.h>   // IWYU pragma: keep (header_budget: no other header of sgcl/ includes it, nothing here uses it)
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/ed448.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/p384.h>
#include <sgcl/crypto/p521.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/core/array.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/variant.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/error.h>
#include <sgcl/time/datetime.h>
#include <sgcl/crypto/family.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

// The distinguished names of X.509 (RFC 5280 §4.1.2.4, X.501): a SEQUENCE
// of RelativeDistinguishedNames, each a SET of attributes, each a type (an
// OBJECT IDENTIFIER) and a value. The values of the six string types of
// RFC 5280 are read into UTF-8 as Go's x509 reads them (PrintableString
// with '*' and '&', which real certificates hold; T61String as Latin-1;
// BMPString as UCS-2, its surrogates and noncharacters refused; UTF8String,
// IA5String and NumericString checked); a value of another type is kept as
// its DER and written as '#' and its hex, as RFC 4514 §2.4 has it.
namespace sgcl::inline v1::crypto::detail {
    // "2.5.4.3" of the content of an OBJECT IDENTIFIER that oid_valid took
    SGCL_API std::string oid_text(const unsigned char* p, size_t n) noexcept;

    SGCL_API void append_utf8(std::string& s, uint32_t c) noexcept;

    // Whether the bytes are UTF-8 as Go's utf8.Valid has it: no overlong
    // form, no surrogate, nothing above U+10FFFF
    SGCL_API bool utf8_valid(const unsigned char* p, size_t n) noexcept;

    SGCL_API bool ia5_valid(const unsigned char* p, size_t n) noexcept;

    // The set of PrintableString, and the two characters outside it that
    // certificates hold in one: '*' (wildcards) and '&'
    SGCL_INLINE_HOT bool printable_char(unsigned char b) noexcept {
        return (b >= 'a' && b <= 'z') || (b >= 'A' && b <= 'Z') || (b >= '0' && b <= '9') || (b >= '\'' && b <= ')') || (b >= '+' && b <= '/')
            || b == ' ' || b == ':' || b == '=' || b == '?' || b == '*' || b == '&';
    }

    // The text of a value of one of the six string types, in UTF-8: true
    // and the text in out when tag is one of them and the value is valid
    // for it; false with is_string set when it is one of them and is not
    // valid (the name, and the certificate, cannot be read); false with
    // is_string clear for any other type
    SGCL_API bool asn1_string(unsigned char tag, const unsigned char* p, size_t n, std::string& out, bool& is_string) noexcept;

    SGCL_API std::string hex_text(const unsigned char* p, size_t n) noexcept;
}

namespace sgcl::inline v1::crypto::x509 {
    class name;

    namespace detail {
        using namespace sgcl::crypto::detail;
        SGCL_API bool parse_name(DerReader& in, name& out) noexcept;
    }

    // A distinguished name (RFC 5280 §4.1.2.4): the issuer or the subject
    // of a certificate. Its attributes in the order of the encoding, and the
    // common ones by name, as Go's pkix.Name has them: common_name() the
    // last CN, country() every C, and so on. A value; the bytes it was read
    // from are the certificate's raw_subject() and raw_issuer(), which is
    // what chains are built by.
    class name {
    public:
        // One attribute: its type as a dotted OID ("2.5.4.3" for CN) and
        // its value, as text when it is one of the string types (text is
        // true), else '#' and the hex of its DER
        struct attribute {
            string oid;
            string value;
            bool text = false;
        };

        name() = default;

        SGCL_INLINE_HOT const vector<attribute>& attributes() const noexcept {
            return _attributes;
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return _attributes.empty();
        }

        // CN, the last one where there are more, as Go's CommonName
        SGCL_INLINE_HOT string common_name() const noexcept {
            return _last("2.5.4.3");
        }

        // SERIALNUMBER (2.5.4.5), the last one
        SGCL_INLINE_HOT string serial_number() const noexcept {
            return _last("2.5.4.5");
        }

        SGCL_INLINE_HOT vector<string> country() const noexcept {
            return _all("2.5.4.6");
        }

        SGCL_INLINE_HOT vector<string> organization() const noexcept {
            return _all("2.5.4.10");
        }

        SGCL_INLINE_HOT vector<string> organizational_unit() const noexcept {
            return _all("2.5.4.11");
        }

        SGCL_INLINE_HOT vector<string> locality() const noexcept {
            return _all("2.5.4.7");
        }

        // ST, the state or province
        SGCL_INLINE_HOT vector<string> province() const noexcept {
            return _all("2.5.4.8");
        }

        SGCL_INLINE_HOT vector<string> street_address() const noexcept {
            return _all("2.5.4.9");
        }

        SGCL_INLINE_HOT vector<string> postal_code() const noexcept {
            return _all("2.5.4.17");
        }

        // The name as Go's pkix.Name.String() writes it, roughly RFC 2253:
        // "CN=www.example.com,O=Example\, Inc.,C=US". The common attributes
        // in the fixed order SERIALNUMBER, CN, OU, O, POSTALCODE, STREET,
        // L, ST, C (the values of one type joined by '+', in reverse of the
        // encoding's order), then every other attribute as its dotted OID
        // in reverse of the encoding's order; ',', '+', '"', '\', '<', '>',
        // ';', a leading '#' and a leading or trailing space escaped with
        // '\'
        SGCL_API string to_string() const noexcept;

        SGCL_API friend bool operator==(const name& a, const name& b) noexcept;

    private:
        friend bool detail::parse_name(crypto::detail::DerReader& in, name& out) noexcept;

        vector<attribute> _attributes;

        SGCL_API static bool _is_common(const string& oid) noexcept;

        SGCL_API string _last(const char* oid) const noexcept;

        SGCL_API vector<string> _all(const char* oid) const noexcept;

        SGCL_API static void _escape(std::string& s, const string& value) noexcept;
    };

    namespace detail {
        // The most attributes a name may have (§11 A7): real names have
        // under a dozen
        inline constexpr size_t max_name_attributes = 64;

        // The types an attribute's value may have besides the six strings:
        // what both Go (any element) and OpenSSL (its DirectoryString of
        // B_ASN1_PRINTABLE: BIT STRING, UniversalString, SEQUENCE and the
        // universal types it has no name for) read, so that a name read
        // here is one every common parser reads. INTEGER, BOOLEAN, OCTET
        // STRING, OBJECT IDENTIFIER, the times and every tag outside the
        // universal class are not
        SGCL_INLINE_HOT bool other_value_type(unsigned char tag) noexcept {
            switch (tag) {
                case 0x03: case 0x07: case 0x08: case 0x09: case 0x0b: case 0x0d: case 0x0e: case 0x0f:
                case 0x30: case 0x1c: case 0x1d: case 0x1f:
                    return true;
                default:
                    return false;
            }
        }

        // A UniversalString's content: code points of four bytes, none a
        // surrogate or above U+10FFFF (kept as '#' and hex, as Go keeps
        // it; OpenSSL reads it as text and refuses anything else)
        SGCL_API bool ucs4_valid(const unsigned char* p, size_t n) noexcept;

        // A Name: SEQUENCE OF SET OF AttributeTypeAndValue, each SET not
        // empty and each attribute exactly a type and a value. False for
        // anything else, a string value not valid for its type included,
        // and for more than max_name_attributes attributes
        SGCL_API bool parse_name(DerReader& in, name& out) noexcept;
    }
}

// The values a certificate holds and the parser that reads them (RFC 5280
// §4.1 and §4.2), over the module's one DER reader. What the parser takes
// is what Go's x509.ParseCertificate takes, but stricter where DER is:
// nothing after an element that ends a structure (a TBSCertificate, an
// extension, a name's attribute), the times in their one form, a version
// 1 or 2 certificate without extensions. What a certificate may hold is
// bounded (§11 A7): its size, its extensions, the names of its SAN and the
// subtrees of its name constraints, the attributes of a name; the depth of
// nesting is the reader's. A public key of an algorithm the module has no
// type for, or one its type refuses (an RSA key under 1024 bits, a point
// off the curve), leaves the certificate readable and its key none, as Go
// leaves a key of an unknown algorithm; a key whose DER is broken is a
// certificate that cannot be read.
namespace sgcl::inline v1::crypto::x509 {
    // An IP address of a certificate (an iPAddress of the SAN, RFC 5280
    // §4.2.1.6): the bytes in network order, size of them used, 4 or 16.
    // As bytes and never as text, as Go keeps it; net::ip_address converts
    // from and to it through its bytes
    struct ip_address {
        array<byte, 16> bytes{};
        uint8_t size = 0;

        SGCL_INLINE_HOT friend bool operator==(const ip_address& a, const ip_address& b) noexcept {
            return a.size == b.size && std::memcmp(a.bytes.data(), b.bytes.data(), a.size) == 0;
        }
    };

    // An IP range of name constraints: an address and a mask of the same
    // size, the mask ones then zeros (10.0.0.0/255.0.0.0)
    struct ip_range {
        ip_address address;
        ip_address mask;

        // Whether the address is in the range: of the same size, and
        // equal to the range's address under the mask
        SGCL_API bool contains(const ip_address& a) const noexcept;
    };

    // The bits of keyUsage (RFC 5280 §4.2.1.3), as flags
    enum class key_usage : uint16_t {
        digital_signature = 1 << 0,
        content_commitment = 1 << 1,
        key_encipherment = 1 << 2,
        data_encipherment = 1 << 3,
        key_agreement = 1 << 4,
        cert_sign = 1 << 5,
        crl_sign = 1 << 6,
        encipher_only = 1 << 7,
        decipher_only = 1 << 8
    };

    SGCL_INLINE_HOT constexpr key_usage operator|(key_usage a, key_usage b) noexcept {
        return key_usage(uint16_t(a) | uint16_t(b));
    }

    SGCL_INLINE_HOT constexpr key_usage operator&(key_usage a, key_usage b) noexcept {
        return key_usage(uint16_t(a) & uint16_t(b));
    }

    // The purposes of extKeyUsage (RFC 5280 §4.2.1.12) the module knows by
    // name, Go's ExtKeyUsage; any other is kept as its OID
    enum class ext_key_usage : uint8_t {
        any = 1,
        server_auth,
        client_auth,
        code_signing,
        email_protection,
        ipsec_end_system,
        ipsec_tunnel,
        ipsec_user,
        time_stamping,
        ocsp_signing,
        microsoft_server_gated_crypto,
        netscape_server_gated_crypto,
        microsoft_commercial_code_signing,
        microsoft_kernel_code_signing
    };

    // The algorithm a certificate is signed with, Go's SignatureAlgorithm.
    // Those over MD2, MD5 and SHA-1 are named so that they can be refused
    // by name; the module verifies the RSA, RSA-PSS and ECDSA ones over
    // SHA-256, SHA-384 and SHA-512, and Ed25519
    enum class signature_algorithm : uint8_t {
        unknown = 0,
        md2_with_rsa,
        md5_with_rsa,
        sha1_with_rsa,
        sha256_with_rsa,
        sha384_with_rsa,
        sha512_with_rsa,
        sha256_with_rsa_pss,
        sha384_with_rsa_pss,
        sha512_with_rsa_pss,
        ecdsa_with_sha1,
        ecdsa_with_sha256,
        ecdsa_with_sha384,
        ecdsa_with_sha512,
        ed25519,
        ed448   // appended (c1-g3b): the earlier values unchanged
    };

    // What a certificate's public key is: none for an algorithm the module
    // has no type for (DSA, X25519, ML-DSA) or a key its type refuses
    // (p521, then ed448 appended: the earlier values unchanged)
    enum class key_kind : uint8_t {
        none = 0,
        rsa,
        p256,
        p384,
        ed25519,
        p521,
        ed448
    };

    namespace detail {
        struct CertParser;
        struct PublicKeyAccess;   // src/crypto/pkcs11.cpp: a key of a token's attributes
    }

    // The public key of a certificate, one of the module's key types or
    // none: kind() says which, and rsa(), p256(), p384(), ed25519(), p521(), ed448() give it
    // (std::logic_error for another kind); algorithm() is the OID of the
    // SubjectPublicKeyInfo whatever the kind
    class public_key {
    public:
        using value_type = variant<monostate, crypto::rsa::public_key, crypto::p256::public_key, crypto::p384::public_key, crypto::ed25519::public_key,
                                   crypto::p521::public_key, crypto::ed448::public_key>;

        public_key() = default;

        SGCL_INLINE_HOT key_kind kind() const noexcept {
            return key_kind(_key.index());
        }

        SGCL_INLINE_HOT bool has_value() const noexcept {
            return _key.index() != 0;
        }

        SGCL_INLINE_HOT const crypto::rsa::public_key& rsa() const {
            return _get<crypto::rsa::public_key, 1>("an RSA key");
        }

        SGCL_INLINE_HOT const crypto::p256::public_key& p256() const {
            return _get<crypto::p256::public_key, 2>("a P-256 key");
        }

        SGCL_INLINE_HOT const crypto::p384::public_key& p384() const {
            return _get<crypto::p384::public_key, 3>("a P-384 key");
        }

        SGCL_INLINE_HOT const crypto::ed25519::public_key& ed25519() const {
            return _get<crypto::ed25519::public_key, 4>("an Ed25519 key");
        }

        SGCL_INLINE_HOT const crypto::p521::public_key& p521() const {
            return _get<crypto::p521::public_key, 5>("a P-521 key");
        }

        SGCL_INLINE_HOT const crypto::ed448::public_key& ed448() const {
            return _get<crypto::ed448::public_key, 6>("an Ed448 key");
        }

        // The key as the variant, for visit
        SGCL_INLINE_HOT const value_type& value() const noexcept {
            return _key;
        }

        // "1.2.840.113549.1.1.1" (rsaEncryption), "1.2.840.10045.2.1"
        // (id-ecPublicKey), "1.3.101.112" (Ed25519), "1.3.101.113" (Ed448): the SPKI's algorithm
        SGCL_INLINE_HOT const string& algorithm() const noexcept {
            return _algorithm;
        }

    private:
        friend struct detail::CertParser;
        friend struct detail::PublicKeyAccess;

        value_type _key;
        string _algorithm;

        template<class T, size_t I>
        SGCL_INLINE_HOT const T& _get(const char* what) const {
            if (_key.index() != I) {
                throw logic_error(std::string("sgcl::crypto::x509: the public key is not ") + what);
            }
            return get<I>(_key);
        }
    };

    // An extension as it is in the certificate: its OID, whether it is
    // critical, the bytes of its extnValue
    struct extension {
        string oid;
        bool critical = false;
        vector<byte> value;
    };
}

namespace sgcl::inline v1::crypto::x509::detail {
    // The bounds of §11 A7: what no real certificate comes near, and what
    // keeps the parse and the checks of a chain small whatever the input
    inline constexpr size_t max_certificate_size = 128 * 1024;
    inline constexpr size_t max_extensions = 64;
    inline constexpr size_t max_san_names = 1024;
    inline constexpr size_t max_constraint_subtrees = 256;
    inline constexpr size_t max_policies = 64;
    inline constexpr size_t max_ext_key_usages = 64;
    inline constexpr size_t max_access_locations = 64;   // the URIs of an AIA or of the CRL distribution points

    // The OIDs read (content bytes)
    namespace oid {
        inline constexpr unsigned char md2_rsa[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x02};
        inline constexpr unsigned char md5_rsa[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x04};
        inline constexpr unsigned char sha1_rsa[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x05};
        inline constexpr unsigned char rsa_pss[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x0a};
        inline constexpr unsigned char sha256_rsa[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x0b};
        inline constexpr unsigned char sha384_rsa[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x0c};
        inline constexpr unsigned char sha512_rsa[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x0d};
        inline constexpr unsigned char mgf1[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x08};
        inline constexpr unsigned char ecdsa_sha1[] = {0x2a, 0x86, 0x48, 0xce, 0x3d, 0x04, 0x01};
        inline constexpr unsigned char ecdsa_sha256[] = {0x2a, 0x86, 0x48, 0xce, 0x3d, 0x04, 0x03, 0x02};
        inline constexpr unsigned char ecdsa_sha384[] = {0x2a, 0x86, 0x48, 0xce, 0x3d, 0x04, 0x03, 0x03};
        inline constexpr unsigned char ecdsa_sha512[] = {0x2a, 0x86, 0x48, 0xce, 0x3d, 0x04, 0x03, 0x04};
        inline constexpr unsigned char ed25519[] = {0x2b, 0x65, 0x70};
        inline constexpr unsigned char ed448[] = {0x2b, 0x65, 0x71};
        inline constexpr unsigned char sha256[] = {0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x01};
        inline constexpr unsigned char sha384[] = {0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x02};
        inline constexpr unsigned char sha512[] = {0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x03};
        inline constexpr unsigned char rsa_encryption[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x01};
        inline constexpr unsigned char ec_public_key[] = {0x2a, 0x86, 0x48, 0xce, 0x3d, 0x02, 0x01};
        inline constexpr unsigned char prime256v1[] = {0x2a, 0x86, 0x48, 0xce, 0x3d, 0x03, 0x01, 0x07};
        inline constexpr unsigned char secp384r1[] = {0x2b, 0x81, 0x04, 0x00, 0x22};
        inline constexpr unsigned char secp521r1[] = {0x2b, 0x81, 0x04, 0x00, 0x23};
        inline constexpr unsigned char authority_info_access[] = {0x2b, 0x06, 0x01, 0x05, 0x05, 0x07, 0x01, 0x01};
        inline constexpr unsigned char tls_feature[] = {0x2b, 0x06, 0x01, 0x05, 0x05, 0x07, 0x01, 0x18};   // RFC 7633
        inline constexpr unsigned char ad_ocsp[] = {0x2b, 0x06, 0x01, 0x05, 0x05, 0x07, 0x30, 0x01};
        inline constexpr unsigned char ad_ca_issuers[] = {0x2b, 0x06, 0x01, 0x05, 0x05, 0x07, 0x30, 0x02};
        inline constexpr unsigned char sha1[] = {0x2b, 0x0e, 0x03, 0x02, 0x1a};
        inline constexpr unsigned char any_ext_key_usage[] = {0x55, 0x1d, 0x25, 0x00};
        inline constexpr unsigned char kp_prefix[] = {0x2b, 0x06, 0x01, 0x05, 0x05, 0x07, 0x03};   // 1.3.6.1.5.5.7.3.x
        inline constexpr unsigned char ms_sgc[] = {0x2b, 0x06, 0x01, 0x04, 0x01, 0x82, 0x37, 0x0a, 0x03, 0x03};
        inline constexpr unsigned char ns_sgc[] = {0x60, 0x86, 0x48, 0x01, 0x86, 0xf8, 0x42, 0x04, 0x01};
        inline constexpr unsigned char ms_commercial_code_signing[] = {0x2b, 0x06, 0x01, 0x04, 0x01, 0x82, 0x37, 0x02, 0x01, 0x16};
        inline constexpr unsigned char ms_kernel_code_signing[] = {0x2b, 0x06, 0x01, 0x04, 0x01, 0x82, 0x37, 0x3d, 0x01, 0x01};

        template<size_t N>
        SGCL_INLINE_HOT bool is(const DerReader& r, const unsigned char (&o)[N]) noexcept {
            return r.size() == N && std::memcmp(r.data(), o, N) == 0;
        }
    }

    // Everything read from one certificate, held by the certificate
    // object through a tracked_ptr and never changed after the parse: a
    // copy of a certificate costs one pointer. The byte ranges index raw
    struct CertData;   // src/crypto/detail/x509_cert_state.h (the library's alone)

    // The parser of one certificate into a CertData from the caller's
    // bytes, read in place (c.raw is copied after the parse, so that a
    // fuzzer's buffer of exactly the input shows an overread)
    struct CertParser {
        CertData& c;
        span<const byte> input;   // the caller's bytes, for the parse alone: the parser lives on the stack of certificate::parse

        static error fail(size_t at, const char* what) noexcept {
            return error(errc::malformed, uint64_t(at), string(std::string("sgcl::crypto::x509: ") + what));
        }

        SGCL_INLINE_HOT static string text(const DerReader& r) noexcept {
            return string(std::string(reinterpret_cast<const char*>(r.data()), r.size()));
        }

        SGCL_INLINE_HOT static vector<byte> copy(const unsigned char* p, size_t n) noexcept {
            const byte* b = reinterpret_cast<const byte*>(p);
            return vector<byte>(b, b + n);
        }

        SGCL_INLINE_HOT size_t at_of(const DerReader& r) const noexcept {
            return size_t(r.data() - reinterpret_cast<const unsigned char*>(input.data()));
        }

        SGCL_API expected<void, error> run() noexcept;

        // The AlgorithmIdentifier of the signature: an algorithm the list
        // names, or unknown (the certificate is read, never verified).
        // RSA PKCS #1 v1.5 and ECDSA with NULL or no parameters, Ed25519
        // with none, RSA-PSS with the parameters Go takes: MGF1 over the
        // same hash, the salt as long as the hash, the trailer 1
        SGCL_API expected<void, error> signature_algorithm_of(DerReader alg) noexcept;

        // The same for any structure signed as a certificate is (an OCSP
        // response, a CRL): the algorithm in `out`, its OID's text in `oid`;
        // malformed only for an AlgorithmIdentifier that is not DER
        SGCL_API static expected<void, error> read_signature_algorithm(DerReader alg, signature_algorithm& out, string& oid_out) noexcept;

        // RSASSA-PSS-params (RFC 4055 §3.1) in one of Go's three buckets
        SGCL_API static signature_algorithm pss_of(DerReader alg) noexcept;

        // The SubjectPublicKeyInfo: its structure must be DER (an
        // AlgorithmIdentifier and a BIT STRING); the key it holds becomes
        // one of the module's types when the algorithm is one of them and
        // the type takes it, else none, the certificate still read
        SGCL_API expected<void, error> public_key_of(DerReader el, size_t at) noexcept;

        SGCL_API expected<void, error> extensions_of(DerReader list) noexcept;

        SGCL_API expected<void, error> extension_of(const DerReader& o, bool critical, DerReader value, bool& unhandled) noexcept;

        // A uniformResourceIdentifier of a GeneralName read where a
        // location is (IA5, at most max_access_locations of a list)
        SGCL_API expected<void, error> location_of(const DerReader& gn, size_t at, vector<string>& out, const char* what) noexcept;

        // authorityInfoAccess (RFC 5280 §4.2.2.1): the URIs of id-ad-ocsp
        // and id-ad-caIssuers; other methods and other kinds of name
        // passed over
        SGCL_API expected<void, error> authority_info_access_of(DerReader value) noexcept;

        // cRLDistributionPoints (RFC 5280 §4.2.1.13): the URIs of each
        // point's fullName; a name relative to the issuer, the reasons and
        // the cRLIssuer read for their syntax
        SGCL_API expected<void, error> crl_distribution_points_of(DerReader value) noexcept;

        // The TLS feature extension (RFC 7633): a SEQUENCE of INTEGERs, the
        // extension types of TLS a server must answer; status_request (5)
        // is OCSP Must-Staple
        SGCL_API expected<void, error> tls_feature_of(DerReader value) noexcept;

        SGCL_API expected<void, error> san_of(DerReader value) noexcept;

        // ExtKeyUsage (RFC 5280 §4.2.1.12): one usage at least, SIZE
        // (1..MAX); an empty list is malformed (Go reads it as absent)
        SGCL_API expected<void, error> ext_key_usage_of(DerReader value) noexcept;

        SGCL_API expected<void, error> policies_of(DerReader value) noexcept;

        // NameConstraints (RFC 5280 §4.2.1.10): permitted [0] and excluded
        // [1] subtrees of DNS names, IP ranges, mailboxes and URI hosts,
        // each checked as RFC 5280 says (a mailbox or URI constraint
        // without a leading '.' is one host, where Go takes the domain);
        // a list present and empty is malformed; a subtree of another kind
        // (directoryName, otherName), or with a minimum other than zero or
        // a maximum, makes the extension unhandled, refused where it is
        // critical
        SGCL_API expected<void, error> name_constraints_of(DerReader value, bool critical, bool& unhandled) noexcept;
    };
}

// X.509 certificates (RFC 5280), Go's crypto/x509: a certificate read from
// DER or PEM with its names, its key and its extensions; a pool of them;
// and the verification of a chain from a leaf to a root of a pool, with
// the host name or the IP address the leaf is for.
//
//   auto cert = crypto::x509::certificate::from_pem(text);
//   auto chain = cert->verify({.dns_name = "example.com"});   // the system's roots, the time now
//   if (!chain) { switch (chain.error().reason()) { ... } }
//
// What verification is: a chain built from the leaf through the
// intermediates given to a root of the pool (at most ten intermediates,
// no certificate twice, no more than a hundred signatures tried), every
// signature checked (RSA PKCS #1 v1.5 and PSS, ECDSA on P-256, P-384, P-521,
// Ed25519, Ed448; over SHA-256, SHA-384, SHA-512; MD5 and SHA-1 never), every
// certificate valid at the time asked, every issuer a CA (basicConstraints,
// keyUsage keyCertSign where there is a keyUsage), the path lengths, the
// name constraints of every CA over every name below it but a self-issued
// intermediate's (RFC 5280 §6.1.3), the extended key
// usages nested down the chain (serverAuth when none is asked), no
// critical extension left unknown, and the leaf for the name asked (RFC
// 6125: dNSNames only, a wildcard only as the whole leftmost label, the
// common name never). Revocation is not part of verify(): CRLs and OCSP
// responses are x509_revocation.h's, net::tls checks them by its config. Policy
// validation is not done: a critical policyConstraints, policyMappings or
// inhibitAnyPolicy is an unhandled critical extension. It is RFC 5280
// §6's path validation, not the CA/Browser Forum's profile nor RFC 5280
// §4's rules for what a CA writes (key sizes, the common name, the forms
// of key identifiers and serials, a CA certificate as the leaf): a program
// that needs them checks them itself (the page of verify lists them). The
// implementation has not been through an independent cryptographic audit.
// README: docs/sgcl/crypto/x509.md
namespace sgcl::inline v1::crypto::x509 {
    class certificate;
    class certificate_pool;
    class certificate_request;   // below
    struct verify_options;

    // A chain, the leaf first and the root last
    using chain = vector<certificate>;

    namespace detail {
        struct PoolData;   // src/crypto/x509_state.h (the library's alone)
        struct PoolAccess;
        class ChainBuilder;   // src/crypto/x509_state.h
    }

    // A certificate: read once, never changed, a value that costs a pointer
    // to copy (the parse is shared). Everything it holds is readable, a
    // key of an algorithm the module does not have included (key().kind()
    // is none); what it may be used for is verify()'s question
    class certificate {
    public:
        // A certificate in DER: errc::malformed with the offset for
        // anything that is not one, or is not strict DER, or passes the
        // bounds of a certificate (128 KiB, 64 extensions, 1024 names in
        // its SAN, 256 subtrees of name constraints)
        [[nodiscard]] SGCL_API static expected<certificate, error> parse(span<const byte> der) noexcept;

        // The first CERTIFICATE block of a PEM text (RFC 7468), whatever
        // is around it: the blocks are read one by one, as
        // certificate_pool::append_pem reads them, and one that cannot be
        // read as PEM, or is of another type, is passed over. The
        // certificate's parse, or errc::malformed for a text with no
        // CERTIFICATE block that reads (the message names the first PEM
        // error when there was one)
        [[nodiscard]] SGCL_API static expected<certificate, error> from_pem(string_view text) noexcept;

        // The whole certificate, its TBSCertificate (what the signature
        // covers), its issuer and subject names and its
        // SubjectPublicKeyInfo, as the bytes of the encoding
        SGCL_API slice<const byte> raw() const noexcept;

        SGCL_API slice<const byte> raw_tbs() const noexcept;

        SGCL_API slice<const byte> raw_issuer() const noexcept;

        SGCL_API slice<const byte> raw_subject() const noexcept;

        SGCL_API slice<const byte> raw_subject_public_key_info() const noexcept;

        // 1, 2 or 3
        SGCL_API int version() const noexcept;

        // The serial number as the certificate has it: the INTEGER's
        // bytes, big-endian two's complement in the shortest form (a 00 in
        // front of a first byte of 80 or more; negative numbers, which
        // RFC 5280 forbids and a few old roots hold, start with a set bit)
        SGCL_API const vector<byte>& serial_number() const noexcept;

        SGCL_API const name& issuer() const noexcept;

        SGCL_API const name& subject() const noexcept;

        // The validity, in UTC. A time the certificate holds outside
        // datetime's years (1678 to 2261: 99991231235959Z, "no expiry")
        // is the end of that range here; verification compares the times
        // as the certificate has them
        SGCL_API time::datetime not_before() const noexcept;

        SGCL_API time::datetime not_after() const noexcept;

        SGCL_API const x509::public_key& public_key() const noexcept;

        SGCL_API x509::signature_algorithm signature_algorithm() const noexcept;

        // The OID of the signature algorithm, "1.2.840.113549.1.1.11"
        SGCL_API const string& signature_algorithm_oid() const noexcept;

        SGCL_API const vector<byte>& signature() const noexcept;

        // Every extension, in the order of the certificate
        SGCL_API const vector<extension>& extensions() const noexcept;

        // basicConstraints: whether there is one, its cA, its
        // pathLenConstraint (nullopt when absent)
        SGCL_API bool has_basic_constraints() const noexcept;

        SGCL_API bool is_ca() const noexcept;

        SGCL_API optional<int64_t> max_path_length() const noexcept;

        // keyUsage: whether there is one, and its bits
        SGCL_API bool has_key_usage() const noexcept;

        SGCL_API x509::key_usage key_usage() const noexcept;

        SGCL_API bool allows(x509::key_usage u) const noexcept;

        // extKeyUsage: the purposes known by name, and the OIDs of the rest
        SGCL_API const vector<ext_key_usage>& ext_key_usages() const noexcept;

        SGCL_API const vector<string>& unknown_ext_key_usages() const noexcept;

        // subjectAltName, by kind
        SGCL_API const vector<string>& dns_names() const noexcept;

        SGCL_API const vector<string>& email_addresses() const noexcept;

        SGCL_API const vector<ip_address>& ip_addresses() const noexcept;

        SGCL_API const vector<string>& uris() const noexcept;

        // authorityKeyIdentifier's keyIdentifier, subjectKeyIdentifier
        SGCL_API const vector<byte>& authority_key_id() const noexcept;

        SGCL_API const vector<byte>& subject_key_id() const noexcept;

        // nameConstraints, by kind: the permitted and the excluded subtrees
        SGCL_API bool has_name_constraints() const noexcept;

        SGCL_API const vector<string>& permitted_dns_domains() const noexcept;

        SGCL_API const vector<string>& excluded_dns_domains() const noexcept;

        SGCL_API const vector<ip_range>& permitted_ip_ranges() const noexcept;

        SGCL_API const vector<ip_range>& excluded_ip_ranges() const noexcept;

        SGCL_API const vector<string>& permitted_email_addresses() const noexcept;

        SGCL_API const vector<string>& excluded_email_addresses() const noexcept;

        SGCL_API const vector<string>& permitted_uri_domains() const noexcept;

        SGCL_API const vector<string>& excluded_uri_domains() const noexcept;

        // certificatePolicies, as their OIDs
        SGCL_API const vector<string>& policies() const noexcept;

        // authorityInfoAccess: the URIs of the OCSP responders
        // (id-ad-ocsp) and of the issuer's certificate (id-ad-caIssuers),
        // Go's OCSPServer and IssuingCertificateURL
        SGCL_API const vector<string>& ocsp_servers() const noexcept;

        SGCL_API const vector<string>& issuing_certificate_urls() const noexcept;

        // cRLDistributionPoints: the URIs of the points' full names, Go's
        // CRLDistributionPoints
        SGCL_API const vector<string>& crl_distribution_points() const noexcept;

        // Whether the TLS feature extension (RFC 7633) asks for
        // status_request: OCSP Must-Staple, a server that must staple a
        // response for the certificate
        SGCL_API bool must_staple() const noexcept;

        // The OIDs of the critical extensions not handled here: a
        // certificate with one does not verify
        SGCL_API const vector<string>& unhandled_critical_extensions() const noexcept;

        // Whether parent signed this certificate: parent a CA (a version 3
        // parent needs basicConstraints cA, a keyUsage keyCertSign), the
        // signature of an algorithm verified here and valid under
        // parent's key. errc::verification with not_a_ca,
        // missing_cert_sign, insecure_algorithm, unsupported_algorithm or
        // invalid_signature. Go's CheckSignatureFrom
        [[nodiscard]] SGCL_API expected<void, error> check_signature_from(const certificate& parent) const noexcept;

        // Whether the certificate is for the DNS name: RFC 6125 against
        // its dNSNames, case folded in ASCII, a trailing '.' of the name
        // ignored, a wildcard only as the whole leftmost label and for
        // exactly one label; the common name never. A name written as an
        // IP address is refused: an address is verified by verify_ip.
        // errc::verification, reason hostname_mismatch
        [[nodiscard]] SGCL_API expected<void, error> verify_hostname(string_view host) const noexcept;

        // Whether the certificate is for the IP address, 4 or 16 bytes in
        // network order, byte for byte against its iPAddresses (RFC 5280
        // §4.2.1.6); a 16-byte IPv4-mapped address (::ffff:a.b.c.d) is
        // taken as its IPv4 address. Another length is
        // std::invalid_argument: the address is the program's
        [[nodiscard]] SGCL_API expected<void, error> verify_ip(span<const byte> ip) const;

        // A text, which bytes take as its characters, is not an address:
        // "192.0.2.10" would be ten bytes (net::ip_address gives the four)
        template<class T>
        requires std::is_convertible_v<const T&, std::string_view>
        expected<void, error> verify_ip(const T& text) const = delete;

        // The chain from this certificate to a root: the system's roots,
        // the time now, serverAuth, no name
        [[nodiscard]] SGCL_API expected<x509::chain, error> verify() const;

        // The chain as the options ask; errc::verification with the
        // reason when there is none (verify_options says what each field
        // does)
        [[nodiscard]] SGCL_API expected<x509::chain, error> verify(const verify_options& options) const;

        // The same bytes
        SGCL_API friend bool operator==(const certificate& a, const certificate& b) noexcept;

    private:
        friend class certificate_pool;
        friend struct detail::PoolAccess;
        friend class detail::ChainBuilder;

        tracked_ptr<const detail::CertData> _d;

        SGCL_INLINE_HOT explicit certificate(tracked_ptr<const detail::CertData> d) noexcept
        : _d(std::move(d)) {
        }
    };

    // A set of certificates: the roots a chain must end in, or the
    // intermediates it may pass through. A handle, as Go's *CertPool: a
    // copy shares the certificates, and add() through one is seen through
    // every copy; clone() makes a pool of its own. Reading from many
    // threads at once is safe, adding while another thread verifies is
    // not
    class certificate_pool {
    public:
        SGCL_API certificate_pool() noexcept;

        // The system's roots, loaded once per process, at the first call,
        // and cloned for each (a change to the pool returned touches no
        // other). On macOS the Keychain's trust settings (Security.framework:
        // the system's anchors, less those an administrator or the user
        // distrusted, with those they trusted for TLS), and the files below
        // when Security cannot be read. Elsewhere, and on macOS when
        // SSL_CERT_FILE or SSL_CERT_DIR is set: the file SSL_CERT_FILE names,
        // else the first of the bundles Go looks for
        // (/etc/ssl/certs/ca-certificates.crt, /etc/pki/tls/certs/ca-bundle.crt,
        // /etc/ssl/ca-bundle.pem, /etc/pki/tls/cacert.pem,
        // /etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem, /etc/ssl/cert.pem
        // — the last is macOS's), else every file of SSL_CERT_DIR or of
        // /etc/ssl/certs and /etc/pki/tls/certs. errc::unsupported when
        // none of them holds a certificate
        SGCL_API static expected<certificate_pool, error> system();

        // The same, the files read on the blocking pool, for a task
        SGCL_API static async::task<expected<certificate_pool, error>> async_system() noexcept;

        // Every CERTIFICATE block of a PEM text that parses, as Go's
        // AppendCertsFromPEM: blocks of other types and certificates that
        // do not parse are passed over
        SGCL_INLINE_HOT static certificate_pool from_pem(string_view text) noexcept {
            certificate_pool p;
            p.append_pem(text);
            return p;
        }

        // The certificates of a PEM file, as append_pem reads them (a block
        // that does not read passed over); the file system's error as
        // io::error (is_not_found for a file that is not there)
        [[nodiscard]] SGCL_API static expected<certificate_pool, io::error> from_file(string_view path);

        // The same, the file read on the blocking pool, for a task
        [[nodiscard]] SGCL_API static async::task<expected<certificate_pool, io::error>> async_from_file(string path) noexcept;

        // The certificate, unless the pool has it already
        SGCL_API void add(const certificate& c) noexcept;

        // The certificates of a PEM text added: how many parsed (Go's
        // AppendCertsFromPEM is true when one did)
        SGCL_API size_t append_pem(string_view text) noexcept;

        SGCL_API size_t size() const noexcept;

        SGCL_API bool empty() const noexcept;

        // The certificates in the order they were added
        SGCL_API const vector<certificate>& certificates() const noexcept;

        // Whether the pool has this very certificate (the same bytes)
        [[nodiscard]] SGCL_API bool contains(const certificate& c) const noexcept;

        // A pool of its own with the same certificates
        SGCL_API certificate_pool clone() const noexcept;

    private:
        friend struct detail::PoolAccess;
        friend class detail::ChainBuilder;

        tracked_ptr<detail::PoolData> _d;

        SGCL_INLINE_HOT explicit certificate_pool(tracked_ptr<detail::PoolData> d) noexcept
        : _d(std::move(d)) {
        }
    };

    // What verify() checks against, each field with its default:
    //
    //   roots          the pool a chain must end in; nullopt: the system's
    //                  (certificate_pool::system(), loaded once)
    //   intermediates  certificates a chain may pass through; none
    //   dns_name       the DNS name the leaf must be for (verify_hostname);
    //                  empty: no name checked
    //   ip             the IP address the leaf must be for, 4 or 16 bytes
    //                  (verify_ip); empty: no address checked
    //   time           the instant every certificate must be valid at;
    //                  nullopt: time::now()
    //   key_usages     the extended key usages one of which the chain must
    //                  allow; empty: server_auth; ext_key_usage::any: any
    //
    //   cert.verify({.roots = pool, .dns_name = "example.com"})
    struct verify_options {
        optional<certificate_pool> roots;
        certificate_pool intermediates;
        string dns_name;
        slice<const byte> ip;
        optional<time::datetime> time;
        vector<ext_key_usage> key_usages;
    };

    namespace detail {
        struct PoolAccess {
            SGCL_INLINE_HOT static const PoolData& data(const certificate_pool& p) noexcept {
                return *p._d;
            }

            SGCL_INLINE_HOT static certificate_pool make(tracked_ptr<PoolData> d) noexcept {
                return certificate_pool(std::move(d));
            }

            SGCL_INLINE_HOT static const tracked_ptr<PoolData>& ptr(const certificate_pool& p) noexcept {
                return p._d;
            }

            SGCL_INLINE_HOT static const CertData& data(const certificate& c) noexcept {
                return *c._d;
            }
        };

    }
}

// A certificate request read (PKCS #10, RFC 2986 §4): Go's
// x509.ParseCertificateRequest. The subject, the public key and the
// extensions asked for (an extensionRequest attribute, PKCS #9 §5.4.2, as
// every CA reads them; other attributes are passed over), read by the
// certificate's parser over the same rules and bounds; the signature checked
// by check_signature, never by the parse.
namespace sgcl::inline v1::crypto::x509 {
    namespace detail {
        inline constexpr unsigned char oid_extension_request[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x09, 0x0e};   // 1.2.840.113549.1.9.14
    }

    class certificate_request {
    public:
        // A request in DER: errc::malformed with the offset for anything
        // that is not one, or is not strict DER, or passes the bounds of a
        // certificate
        [[nodiscard]] SGCL_API static expected<certificate_request, error> parse(span<const byte> der) noexcept;

        // The first CERTIFICATE REQUEST block of a PEM text (or NEW
        // CERTIFICATE REQUEST, as old tools write it), the others passed over
        [[nodiscard]] SGCL_API static expected<certificate_request, error> from_pem(string_view text) noexcept;

        // The whole request, and its CertificationRequestInfo (what the
        // signature covers), subject and SubjectPublicKeyInfo as bytes
        SGCL_API slice<const byte> raw() const noexcept;

        SGCL_API slice<const byte> raw_tbs() const noexcept;

        SGCL_API slice<const byte> raw_subject() const noexcept;

        SGCL_API slice<const byte> raw_subject_public_key_info() const noexcept;

        SGCL_API const name& subject() const noexcept;

        SGCL_API const x509::public_key& public_key() const noexcept;

        SGCL_API x509::signature_algorithm signature_algorithm() const noexcept;

        SGCL_API const vector<byte>& signature() const noexcept;

        // The extensions asked for, in their order
        SGCL_API const vector<extension>& extensions() const noexcept;

        // The names of the subjectAltName asked for, by kind
        SGCL_API const vector<string>& dns_names() const noexcept;

        SGCL_API const vector<x509::ip_address>& ip_addresses() const noexcept;

        SGCL_API const vector<string>& email_addresses() const noexcept;

        SGCL_API const vector<string>& uris() const noexcept;

        // Whether the request is signed by the private key of its own
        // public key: errc::verification with insecure_algorithm,
        // unsupported_algorithm or invalid_signature. Go's CheckSignature
        [[nodiscard]] SGCL_API expected<void, error> check_signature() const noexcept;

        // The same bytes
        SGCL_API friend bool operator==(const certificate_request& a, const certificate_request& b) noexcept;

    private:
        tracked_ptr<const detail::CertData> _d;

        SGCL_INLINE_HOT explicit certificate_request(tracked_ptr<const detail::CertData> d) noexcept
        : _d(std::move(d)) {
        }

        // CertificationRequest ::= SEQUENCE { certificationRequestInfo,
        // signatureAlgorithm, signature BIT STRING }, the info SEQUENCE {
        // version 0, subject, subjectPKInfo, attributes [0] IMPLICIT SET OF
        // Attribute }
        SGCL_API static expected<void, error> _run(detail::CertData& c, span<const byte> der) noexcept;
    };
}

// The key what is made here is signed with (signing_key), in a public header
// of its own (DESIGN 1035), which includes this header: here, after the
// certificate's types it needs and before the creation that names it
#include <sgcl/crypto/x509_signing_key.h>

// Certificates and certificate requests made (RFC 5280 §4.1, RFC 2986 §4),
// Go's x509.CreateCertificate and x509.CreateCertificateRequest: a template
// of the fields, the public key of the subject, the issuer and the key that
// signs. What is written is DER, the extensions in the order RFC 5280 lists
// them; the result is read back by the module's own parser, so a template
// that cannot make a certificate the parser takes is refused before the
// certificate is handed out.
namespace sgcl::inline v1::crypto::x509 {
    // signing_key and detail::SignerUse are defined in x509_signing_key.h,
    // included above; declared here for a program that includes that header
    // first (its include of x509.h reaches this part before its own body)
    class signing_key;

    namespace detail {
        class SignerUse;
    }

    // The fields of a certificate to make (Go's x509.Certificate as a
    // template). Defaults: a serial of 128 random bits, valid from now for a
    // year, keyUsage digitalSignature (and keyEncipherment for an RSA key)
    // for a leaf, keyCertSign, cRLSign and digitalSignature for a CA
    struct certificate_template {
        vector<byte> serial_number;                 // big-endian, positive; empty: 16 random bytes
        string common_name;                         // the subject's CN; empty: none
        vector<string> organization;                // the subject's O
        optional<time::datetime> not_before;        // none: now
        optional<time::datetime> not_after;         // none: a year after not_before
        vector<string> dns_names;                   // subjectAltName
        vector<x509::ip_address> ip_addresses;
        vector<string> email_addresses;
        vector<string> uris;
        bool is_ca = false;                         // basicConstraints cA
        optional<int64_t> max_path_length;          // a CA's pathLenConstraint; none: no limit
        optional<x509::key_usage> key_usage;        // none: the defaults above
        vector<ext_key_usage> ext_key_usages;       // extKeyUsage; empty: none written
        vector<extension> extensions;               // more, written after the module's own (an OID of these replaces the module's)
        bool critical_ext_key_usage = false;        // extKeyUsage marked critical (a time-stamping authority's, RFC 3161 §2.3)
    };

    // The fields of a certificate request to make (PKCS #10): the subject
    // and the names the certificate is asked for, as Go's
    // x509.CertificateRequest
    struct certificate_request_template {
        string common_name;
        vector<string> organization;
        vector<string> dns_names;
        vector<x509::ip_address> ip_addresses;
        vector<string> email_addresses;
        vector<string> uris;
        vector<extension> extensions;               // more extensions asked for (extensionRequest)
    };

    namespace detail {
        using DerBytes = std::vector<unsigned char>;

        SGCL_INLINE_HOT void der_append(DerBytes& out, const unsigned char* p, size_t n) {
            size_t at = out.size();
            out.resize(at + n);
            if (n) {
                sgcl::detail::copy_bytes(out.data() + at, p, n);
            }
        }

        SGCL_INLINE_HOT void der_append(DerBytes& out, const DerBytes& b) {
            der_append(out, b.data(), b.size());
        }

        SGCL_API void der_header(DerBytes& out, unsigned char tag, size_t len);

        SGCL_API DerBytes der_tlv(unsigned char tag, const unsigned char* p, size_t n);

        SGCL_INLINE_HOT DerBytes der_tlv(unsigned char tag, const DerBytes& content) {
            return der_tlv(tag, content.data(), content.size());
        }

        SGCL_INLINE_HOT DerBytes der_tlv(unsigned char tag, std::string_view text) {
            return der_tlv(tag, reinterpret_cast<const unsigned char*>(text.data()), text.size());
        }

        // An INTEGER of a big-endian magnitude, in its shortest form
        SGCL_API DerBytes der_unsigned(const unsigned char* p, size_t n);

        SGCL_API DerBytes der_small(uint64_t v);

        // The content of an OBJECT IDENTIFIER of a dotted text: false for a
        // text that is not one (fewer than two arcs, a first arc past 2, a
        // second past 39 under 0 and 1, an arc that is not digits)
        SGCL_API bool oid_der(std::string_view dotted, DerBytes& out);

        template<size_t N>
        SGCL_INLINE_HOT DerBytes der_oid(const unsigned char (&o)[N]) {
            return der_tlv(der::object_identifier, o, N);
        }

        SGCL_API DerBytes der_oid_text(std::string_view dotted, const char* what);

        // PrintableString when every character is of its set, else
        // UTF8String (RFC 5280 §4.1.2.4, as Go chooses)
        SGCL_API DerBytes der_directory_string(std::string_view s);

        inline constexpr unsigned char oid_cn[] = {0x55, 0x04, 0x03};
        inline constexpr unsigned char oid_o[] = {0x55, 0x04, 0x0a};
        inline constexpr unsigned char oid_ski[] = {0x55, 0x1d, 0x0e};
        inline constexpr unsigned char oid_key_usage[] = {0x55, 0x1d, 0x0f};
        inline constexpr unsigned char oid_san[] = {0x55, 0x1d, 0x11};
        inline constexpr unsigned char oid_basic_constraints[] = {0x55, 0x1d, 0x13};
        inline constexpr unsigned char oid_aki[] = {0x55, 0x1d, 0x23};
        inline constexpr unsigned char oid_ext_key_usage[] = {0x55, 0x1d, 0x25};

        // A Name of a CN and the Os, each its own RDN, the Os first
        SGCL_API DerBytes der_name(const string& common_name, const vector<string>& organization);

        // UTCTime for the years 1950 to 2049, GeneralizedTime outside (§4.1.2.5)
        SGCL_API DerBytes der_time(const time::datetime& t);

        SGCL_API void require_ia5(std::string_view s, const char* what);

        // The GeneralNames of a subjectAltName
        SGCL_API DerBytes der_san(const vector<string>& dns, const vector<ip_address>& ips, const vector<string>& emails, const vector<string>& uris);

        SGCL_API DerBytes der_extension(const DerBytes& oid, bool critical, const DerBytes& value);

        // A BIT STRING of the bits of keyUsage, its trailing zero bits
        // unused (DER, X.690 §11.2.2)
        SGCL_API DerBytes der_key_usage(uint16_t bits);

        SGCL_API DerBytes der_ext_key_usage(const vector<ext_key_usage>& usages);

        // The subjectPublicKey's bits of a SubjectPublicKeyInfo, for the
        // key identifier (RFC 5280 §4.2.1.2, method 1: SHA-1 of them)
        SGCL_API DerBytes key_identifier(span<const byte> spki);

        SGCL_INLINE_HOT span<const byte> as_bytes(const DerBytes& b) noexcept {
            return span<const byte>(reinterpret_cast<const byte*>(b.data()), b.size());
        }

        // The signed structure: SEQUENCE { tbs, algorithm, BIT STRING
        // signature } under the caller's use of the key, or the key's
        // failure (a token's error, errc::closed for a closed pkcs12 file's
        // key)
        SGCL_API expected<DerBytes, error> der_signed(const DerBytes& tbs, const SignerUse& use);

        // The extensions of the template the module does not write itself,
        // and whether one replaces the module's of its OID
        SGCL_API bool overridden(const vector<extension>& extra, const unsigned char* o, size_t n);

        SGCL_API void der_extra(DerBytes& list, const vector<extension>& extra);
    }







    namespace detail {
        SGCL_API expected<certificate, error> make_certificate(const certificate_template& t, span<const byte> subject_key, const certificate* issuer,
                                                               const signing_key& key);
    }

    // A certificate of the template for the subject's public key (a
    // SubjectPublicKeyInfo in DER: to_pkix_der() of a public key), issued by
    // the CA `issuer` and signed with its key: Go's x509.CreateCertificate.
    // The issuer's subject becomes the certificate's issuer, its
    // subjectKeyIdentifier the authorityKeyIdentifier. The key is not
    // checked against the issuer's certificate: a certificate signed by
    // another key does not verify. A key that does not sign is the error: a
    // token's failure (the session closed, the device removed) with the
    // token's code and message, crypto::errc::closed for a closed pkcs12
    // file's key (DESIGN 1035). std::invalid_argument for a template that
    // cannot be written (not_after before not_before, a serial past 20
    // bytes, a name that is not ASCII, an OID that is not one)
    inline expected<certificate, error> create_certificate(const certificate_template& t, span<const byte> public_key_der, const certificate& issuer, const signing_key& issuer_key) {
        return detail::make_certificate(t, public_key_der, &issuer, issuer_key);
    }

    // A self-signed certificate of the template: its subject is its issuer,
    // its key the key's public half; the errors of the form above
    SGCL_API expected<certificate, error> create_certificate(const certificate_template& t, const signing_key& key);

    // A certificate request (PKCS #10, RFC 2986) of the template, for the
    // key's public half and signed with it: Go's
    // x509.CreateCertificateRequest. The names go into an extensionRequest
    // of a subjectAltName, as CAs (ACME's finalize among them) read them.
    // A key that does not sign is the error, as create_certificate's (a
    // token's failure, errc::closed for a closed pkcs12 file's key);
    // std::invalid_argument for a template that cannot be written
    SGCL_API expected<certificate_request, error> create_certificate_request(const certificate_request_template& t, const signing_key& key);
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::crypto::x509::certificate) == 8);
    static_assert(alignof(sgcl::crypto::x509::certificate) == 8);
    static_assert(sizeof(sgcl::crypto::x509::certificate_pool) == 8);
    static_assert(alignof(sgcl::crypto::x509::certificate_pool) == 8);
    static_assert(sizeof(sgcl::crypto::x509::verify_options) == 104);
    static_assert(alignof(sgcl::crypto::x509::verify_options) == 8);
}
#endif
// ABI layout end
