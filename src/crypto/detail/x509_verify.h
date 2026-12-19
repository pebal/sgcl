//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/crypto/detail/x509_hostname.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/core/detail/text_checks.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

// The checks of a chain that look at one certificate or at the chain as a
// whole, over the parsed data: the signature of a child by its parent
// (with RFC 5280 §4.2.1.9's rule that only a CA's key signs certificates),
// the name constraints of every CA over the names below it (§4.2.1.10),
// the extended key usages nested down the chain, and the host name and the
// IP address of the leaf (RFC 6125). The chain building is x509.h's.
namespace sgcl::inline v1::crypto::x509::detail {
    // The error of a check that failed. The message names the certificates
    // at fault by their names, which are the other side's text (a CN of
    // "x\nERROR ..." would forge a line of every log that prints the
    // message): their controls, C1 and bidirectional controls are written
    // as \xHH (escape_controls), the names themselves (to_string, Go's
    // form) kept as they are
    inline error reject(reason why, const std::string& what) noexcept {
        return error(why, string("sgcl::crypto::x509: " + ::sgcl::detail::escape_controls(what)));
    }

    // "CN=GTS CA 1C3,O=Google Trust Services LLC,C=US", or the serial when
    // the subject is empty: how a message names a certificate
    SGCL_API std::string describe(const CertData& c) noexcept;

    // The hash a signature algorithm signs, and whether the algorithm is
    // one verified here; MD2, MD5 and SHA-1 refused as insecure. `what`
    // names the signed object in the message ("the certificate \"CN=x\"")
    SGCL_API expected<void, error> signature_hash(signature_algorithm alg, const string& alg_oid, const std::string& what, hash_id& id) noexcept;

    SGCL_API expected<void, error> signature_hash(const CertData& child, hash_id& id) noexcept;

    // Whether `key` signed `tbs` with the algorithm: the algorithm one of
    // the list, the key of that algorithm, the signature valid. `what` and
    // `signer` name the two in the messages. The checks of a certificate,
    // an OCSP response and a CRL share it
    SGCL_API expected<void, error> check_signed(signature_algorithm alg, const string& alg_oid, span<const byte> tbs, span<const byte> sig, bool whole,
                                              const public_key& key, const std::string& what, const std::string& signer, const string& key_error = string()) noexcept;

    // Whether parent's key signed child: parent a CA (a version 3
    // certificate needs basicConstraints with cA; a keyUsage, where there
    // is one, needs keyCertSign), the algorithm one of the list, the key of
    // that algorithm, the signature valid. Never an exception: every input
    // here comes from a certificate
    SGCL_API expected<void, error> check_signature(const CertData& child, const CertData& parent) noexcept;

    // The validity of one certificate at a time (seconds since 1970)
    SGCL_API expected<void, error> check_time(const CertData& c, int64_t now) noexcept;

    SGCL_API expected<void, error> check_critical(const CertData& c) noexcept;

    // The leaf against the DNS name asked. A name written as an IP address
    // is never matched against dNSNames (RFC 6125 Appendix B.2): addresses
    // are verified as bytes, against the iPAddresses
    SGCL_API expected<void, error> check_hostname(const CertData& c, std::string_view host) noexcept;

    // An address given by the program: 4 or 16 bytes, an IPv4-mapped IPv6
    // address (::ffff:a.b.c.d, what a 16-byte form of an IPv4 address is)
    // taken as its 4 bytes, since a certificate never holds that form
    SGCL_API ip_address address_of(span<const byte> ip);

    SGCL_API expected<void, error> check_ip(const CertData& c, const ip_address& a) noexcept;

    // The host of a mailbox or of a URI against a constraint of its kind
    // (RFC 5280 §4.2.1.10): ".example.com" every host below example.com,
    // "example.com" that host alone (a dNSName constraint covers the names
    // below it too: dns_has_suffix), "" every host; folded
    SGCL_INLINE_HOT bool host_in_constraint(std::string_view constraint, std::string_view host) noexcept {
        if (constraint.empty() || constraint[0] == '.') {
            return x509_names::dns_has_suffix(constraint, host);
        }
        return x509_names::equal_fold(constraint, host);
    }

    // Name constraints over a chain (leaf first): the names of every
    // certificate with a SAN checked against the constraints of every
    // certificate above it — a permitted list of a kind lets through only
    // what one of its entries covers, an excluded one stops what any
    // covers; a name of a kind no list names passes. A self-issued
    // certificate other than the leaf is not checked (RFC 5280 §6.1.3 (b),
    // (c): a CA's key rollover). A dNSName constraint covers its domain and
    // the names below it, an rfc822Name or URI constraint without a leading
    // '.' one host (RFC 5280 §4.2.1.10; Go takes both as domains). Common
    // names are not names here (Go and the CA/Browser Forum's profile)
    class ConstraintChecker {
    public:
        static constexpr size_t max_comparisons = 1000000;

        SGCL_API expected<void, error> check(const std::vector<const CertData*>& chain) noexcept;

    private:
        size_t _count = 0;

        SGCL_INLINE_HOT expected<void, error> _tick(const CertData& ca) noexcept {
            if (++_count > max_comparisons) {
                return unexpected<error>(reject(reason::too_many_constraints, "the name constraints of " + describe(ca) + " take more than a million comparisons"));
            }
            return {};
        }

        static error _fail(const CertData& ca, const CertData& c, const char* kind, const std::string& name, bool excluded) noexcept {
            return reject(reason::name_constraints, std::string(kind) + " \"" + name + "\" of " + describe(c) + (excluded ? " is excluded by the name constraints of " : " is not permitted by the name constraints of ") + describe(ca));
        }

        SGCL_API expected<void, error> _ip(const CertData& ca, const CertData& c, const ip_address& ip) noexcept;

        // A dNSName (host_only false: a constraint covers the names below
        // it, and an excluded one a wildcard that could match it) or a
        // URI's host (true: host_in_constraint)
        SGCL_API expected<void, error> _dns(const CertData& ca, const CertData& c, std::string_view name, const vector<string>& permitted, const vector<string>& excluded, const char* kind,
                                            bool host_only) noexcept;

        // A mailbox against the email constraints: a constraint with '@'
        // is one mailbox (the local part exact, the domain folded), any
        // other a host or, with a leading '.', the hosts below a domain
        SGCL_INLINE_HOT bool _email_match(const string& constraint, const std::string& local, const std::string& domain) noexcept {
            std::string_view s = constraint.as_string_view();
            if (s.find('@') != std::string_view::npos) {
                std::string cl, cd;
                return x509_names::parse_mailbox(s, cl, cd) && cl == local && x509_names::to_lower(cd) == domain;
            }
            return host_in_constraint(s, domain);
        }

        SGCL_API expected<void, error> _email(const CertData& ca, const CertData& c, const std::string& local, const std::string& domain) noexcept;
    };

    // The extended key usages asked (none: serverAuth; any: no check)
    // against the chain, nested as Go nests them: walking down from the
    // root, a certificate with a list of usages (and without anyExtendedKeyUsage)
    // crosses out every usage asked it does not hold; the chain passes
    // while one usage asked is left
    SGCL_API expected<void, error> check_key_usages(const std::vector<const CertData*>& chain, const vector<ext_key_usage>& asked) noexcept;

    // Whether the certificate is self-issued: its issuer and subject the
    // same bytes (RFC 5280 §6.1: the same name, as the chain compares them)
    SGCL_API bool self_issued(const CertData& c) noexcept;

    // Whether candidate is already in the chain: the same subject, key and
    // SAN (a loop of cross-signatures, not only the same bytes)
    SGCL_API bool already_in_chain(const CertData& candidate, const std::vector<const CertData*>& chain) noexcept;
}
