//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/net/dns.h>
#include <src/net/detail/dns_message.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

// The data of a resource record in its two forms: the presentation form
// of a master file (RFC 1035 §5.1 and the RFC of each type) and the wire
// form (uncompressed, as a zone keeps it and as DNSSEC's canonical form
// starts from). Each type is a list of fields (DnsField), read and written
// by one interpreter per direction, so that a type's two forms cannot
// disagree; the types without a list here are generic (RFC 3597: "\# n
// hex"). From a message, a record's data is read through the message's
// reader (names in it may be compressed, RFC 3597 §4) into the
// uncompressed form, checked whole on the way; written back, the names of
// the types of RFC 1035 (NS, CNAME, SOA, PTR, MX) are compressed, the
// others never are.
//
// Everything here is unmanaged and on the caller's stack or in a managed
// object's std containers: strings of bytes that hold no tracked word.
namespace sgcl::inline v1::net::detail {
    using DnsBytes = std::vector<uint8_t>;

    // A word of presentation text: as written, its escapes kept (they mean
    // different things in a name and in a character-string), the quotes
    // of a quoted one taken off
    struct DnsToken {
        std::string_view text;
        bool quoted = false;
    };

    // ------------------------------------------------------------ types
    struct DnsTypeName {
        uint16_t type;
        const char* name;
    };

    // IANA's mnemonics: every type this library names, typed or not
    inline constexpr DnsTypeName DnsTypeNames[] = {
        {1, "A"}, {2, "NS"}, {3, "MD"}, {4, "MF"}, {5, "CNAME"}, {6, "SOA"}, {7, "MB"}, {8, "MG"}, {9, "MR"},
        {10, "NULL"}, {11, "WKS"}, {12, "PTR"}, {13, "HINFO"}, {14, "MINFO"}, {15, "MX"}, {16, "TXT"}, {17, "RP"},
        {18, "AFSDB"}, {19, "X25"}, {20, "ISDN"}, {21, "RT"}, {22, "NSAP"}, {23, "NSAP-PTR"}, {24, "SIG"},
        {25, "KEY"}, {26, "PX"}, {27, "GPOS"}, {28, "AAAA"}, {29, "LOC"}, {30, "NXT"}, {33, "SRV"}, {35, "NAPTR"},
        {36, "KX"}, {37, "CERT"}, {38, "A6"}, {39, "DNAME"}, {41, "OPT"}, {42, "APL"}, {43, "DS"}, {44, "SSHFP"},
        {45, "IPSECKEY"}, {46, "RRSIG"}, {47, "NSEC"}, {48, "DNSKEY"}, {49, "DHCID"}, {50, "NSEC3"},
        {51, "NSEC3PARAM"}, {52, "TLSA"}, {53, "SMIMEA"}, {55, "HIP"}, {59, "CDS"}, {60, "CDNSKEY"},
        {61, "OPENPGPKEY"}, {62, "CSYNC"}, {63, "ZONEMD"}, {64, "SVCB"}, {65, "HTTPS"}, {99, "SPF"}, {108, "EUI48"},
        {109, "EUI64"}, {249, "TKEY"}, {250, "TSIG"}, {251, "IXFR"}, {252, "AXFR"}, {255, "ANY"}, {256, "URI"},
        {257, "CAA"}};

    // The more types the server reads and writes by number
    namespace dns_type {
        inline constexpr uint16_t hinfo = 13;
        inline constexpr uint16_t rp = 17;
        inline constexpr uint16_t loc = 29;
        inline constexpr uint16_t naptr = 35;
        inline constexpr uint16_t cert = 37;
        inline constexpr uint16_t dname = 39;
        inline constexpr uint16_t ds = 43;
        inline constexpr uint16_t sshfp = 44;
        inline constexpr uint16_t ipseckey = 45;
        inline constexpr uint16_t rrsig = 46;
        inline constexpr uint16_t dnskey = 48;
        inline constexpr uint16_t dhcid = 49;
        inline constexpr uint16_t nsec3 = 50;
        inline constexpr uint16_t nsec3param = 51;
        inline constexpr uint16_t tlsa = 52;
        inline constexpr uint16_t smimea = 53;
        inline constexpr uint16_t cds = 59;
        inline constexpr uint16_t cdnskey = 60;
        inline constexpr uint16_t openpgpkey = 61;
        inline constexpr uint16_t csync = 62;
        inline constexpr uint16_t zonemd = 63;
        inline constexpr uint16_t spf = 99;
        inline constexpr uint16_t eui48 = 108;
        inline constexpr uint16_t eui64 = 109;
        inline constexpr uint16_t tsig = 250;
        inline constexpr uint16_t ixfr = 251;
        inline constexpr uint16_t axfr = 252;
        inline constexpr uint16_t uri = 256;
        inline constexpr uint16_t caa = 257;
    }

    SGCL_INLINE_HOT bool dns_ascii_iequal(std::string_view a, std::string_view b) noexcept {
        if (a.size() != b.size()) {
            return false;
        }
        for (size_t i = 0; i < a.size(); ++i) {
            char x = a[i], y = b[i];
            x = char(x | (uint8_t(x - 'A') < 26 ? 0x20 : 0));
            y = char(y | (uint8_t(y - 'A') < 26 ? 0x20 : 0));
            if (x != y) {
                return false;
            }
        }
        return true;
    }

    // A decimal number of at most `max`, the whole text
    SGCL_API bool dns_number(std::string_view s, uint64_t max, uint64_t& out) noexcept;

    // The longest mnemonic of DnsTypeNames ("NSEC3PARAM"), checked where
    // they are sorted for dns_type_from_text
    inline constexpr size_t DnsMaxTypeName = 10;

    // "A", "TYPE65280" (any case); nullopt for a word that names no type.
    // A binary search of the mnemonics, sorted once at compile time
    SGCL_API optional<uint16_t> dns_type_from_text(std::string_view s) noexcept;

    // The mnemonic, or TYPEnnn
    SGCL_API std::string dns_type_text(uint16_t type) noexcept;

    // A TTL: seconds, or BIND's units ("1w2d3h4m5s", any case, in any
    // order of units, each at most once); at most 2^32 - 1
    SGCL_API bool dns_ttl_from_text(std::string_view s, uint32_t& out) noexcept;

    // ------------------------------------------------------------ the codecs of fields
    SGCL_API bool dns_hex_value(char c, uint8_t& v) noexcept;

    // Hex digits (pairs) appended to out
    SGCL_API bool dns_hex_decode(std::string_view s, DnsBytes& out) noexcept;

    SGCL_API void dns_hex_encode(const uint8_t* p, size_t n, std::string& out, bool upper = true) noexcept;

    // Base64 with padding (RFC 4648 §4), the text whole; appended to out
    SGCL_API bool dns_base64_decode(std::string_view s, DnsBytes& out) noexcept;

    SGCL_API void dns_base64_encode(const uint8_t* p, size_t n, std::string& out) noexcept;

    // Base32 of the extended hex alphabet (RFC 4648 §7) without padding, any
    // case (NSEC3's hashes, RFC 5155 §3.3)
    SGCL_API bool dns_base32hex_decode(std::string_view s, DnsBytes& out) noexcept;

    SGCL_API void dns_base32hex_encode(const uint8_t* p, size_t n, std::string& out, bool upper = true) noexcept;

    // A character-string's bytes from its text (escapes \DDD and \X read),
    // appended to out without its length; false for a bad escape
    SGCL_API bool dns_text_bytes(std::string_view s, DnsBytes& out) noexcept;

    // A character-string written quoted: '"' and '\' escaped, the bytes
    // outside printable ASCII as \DDD
    SGCL_API void dns_quote(const uint8_t* p, size_t n, std::string& out) noexcept;

    // A name of the text: "@" the origin, a name without its final dot
    // relative to the origin
    SGCL_API bool dns_name_of_text(std::string_view s, const DnsName& origin, DnsName& out) noexcept;

    inline void dns_put_name(const DnsName& n, DnsBytes& out) noexcept {
        out.insert(out.end(), n.bytes, n.bytes + n.size);
    }

    inline void dns_put16(DnsBytes& out, uint32_t v) noexcept {
        out.push_back(uint8_t(v >> 8));
        out.push_back(uint8_t(v));
    }

    inline void dns_put32(DnsBytes& out, uint32_t v) noexcept {
        dns_put16(out, v >> 16);
        dns_put16(out, v & 0xFFFF);
    }

    SGCL_INLINE_HOT uint32_t dns_u32(const uint8_t* p) noexcept {
        return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
    }

    // A name in uncompressed wire form at p (n bytes left): its size, 0
    // when it is no name (a pointer, a bad label, past the end)
    SGCL_API size_t dns_wire_name_size(const uint8_t* p, size_t n) noexcept;

    inline void dns_wire_name_read(const uint8_t* p, size_t size, DnsName& out) noexcept {
        copy_bytes(out.bytes, p, size);
        out.size = uint16_t(size);
    }

    SGCL_API void dns_name_text(const DnsName& n, std::string& out) noexcept;

    // A name of `size` bytes in wire form as a master file under $ORIGIN
    // writes it (RFC 1035 §5.1): "@" for the origin, its labels before the
    // origin without the final dot for a name below it, absolute with its
    // dot otherwise (and for no origin). The origin's suffix is matched at a
    // label boundary: with any_case without case, as DNS compares names (RFC
    // 1035 §2.3.3, RFC 4343), for an owner and the data names of the types
    // dns_canonical_names lists: such a name reads back with its origin part
    // in the origin's case, its own labels in theirs, the same record; else
    // by the origin's bytes, so that a data name whose case the record keeps
    // (NSEC's next name, SVCB's target, IPSECKEY's gateway: two records when
    // only the case differs, RFC 6840 §5.1) reads back as its bytes, written
    // whole when they differ (DESIGN 926)
    SGCL_API void dns_name_text(const uint8_t* name, size_t size, const DnsName* origin, bool any_case, std::string& out) noexcept;

    // The DNSSEC algorithms' mnemonics (RFC 4034 A.1, IANA), read as their numbers
    SGCL_API bool dns_algorithm_from_text(std::string_view s, uint8_t& out) noexcept;

    // CERT's types (RFC 4398 §2.1)
    inline constexpr DnsTypeName DnsCertTypes[] = {{1, "PKIX"}, {2, "SPKI"}, {3, "PGP"}, {4, "IPKIX"}, {5, "ISPKI"},
                                                    {6, "IPGP"}, {7, "ACPKIX"}, {8, "IACPKIX"}, {253, "URI"}, {254, "OID"}};

    // ------------------------------------------------------------ RRSIG's times
    // Days from 1970-01-01 of a civil date (Howard Hinnant's algorithm)
    SGCL_API int64_t dns_days_from_civil(int64_t y, unsigned m, unsigned d) noexcept;

    SGCL_API void dns_civil_from_days(int64_t z, int64_t& y, unsigned& m, unsigned& d) noexcept;

    // YYYYMMDDHHmmSS (UTC) or seconds, as RFC 4034 §3.2 reads them: the
    // time modulo 2^32
    SGCL_API bool dns_time_from_text(std::string_view s, uint32_t& out) noexcept;

    SGCL_API void dns_time_text(uint32_t t, std::string& out) noexcept;

    // ------------------------------------------------------------ the layouts
    enum class DnsField : uint8_t {
        u8,
        u16,
        u32,
        ttl32,          // u32 with BIND's units read
        name,
        ipv4,
        ipv6,
        cstr,           // one character-string
        cstrs,          // character-strings to the end, at least one (TXT)
        hex,            // hex to the end, at least one byte (spaces between allowed)
        b64,            // base64 to the end, at least one byte
        b64_opt,        // base64 to the end, possibly nothing
        b32_len8,       // a length byte and base32hex (NSEC3's next hashed owner)
        salt,           // a length byte and hex, "-" for none (NSEC3, NSEC3PARAM)
        bitmap,         // the type bitmap of NSEC/NSEC3/CSYNC to the end
        time32,         // RRSIG's times
        type16,         // RRSIG's type covered, a mnemonic
        alg8,           // a DNSSEC algorithm, number or mnemonic
        cert16,         // CERT's type, number or mnemonic
        svcparams,      // SVCB/HTTPS SvcParams to the end
        loc,            // LOC whole (RFC 1876)
        caa_tag,        // a length byte and an alphanumeric tag, unquoted
        rest_text,      // the bytes to the end as one quoted string (CAA's value, URI's target)
        eui48,
        eui64,
        gateway,        // IPSECKEY's gateway, by the gateway type before it
        end
    };

    struct DnsLayout {
        uint16_t type;
        DnsField fields[9];
    };

    inline constexpr DnsLayout DnsLayouts[] = {
        {1, {DnsField::ipv4, DnsField::end}},
        {2, {DnsField::name, DnsField::end}},
        {5, {DnsField::name, DnsField::end}},
        {6, {DnsField::name, DnsField::name, DnsField::u32, DnsField::ttl32, DnsField::ttl32, DnsField::ttl32, DnsField::ttl32, DnsField::end}},
        {12, {DnsField::name, DnsField::end}},
        {13, {DnsField::cstr, DnsField::cstr, DnsField::end}},
        {15, {DnsField::u16, DnsField::name, DnsField::end}},
        {16, {DnsField::cstrs, DnsField::end}},
        {17, {DnsField::name, DnsField::name, DnsField::end}},
        {28, {DnsField::ipv6, DnsField::end}},
        {29, {DnsField::loc, DnsField::end}},
        {33, {DnsField::u16, DnsField::u16, DnsField::u16, DnsField::name, DnsField::end}},
        {35, {DnsField::u16, DnsField::u16, DnsField::cstr, DnsField::cstr, DnsField::cstr, DnsField::name, DnsField::end}},
        {37, {DnsField::cert16, DnsField::u16, DnsField::alg8, DnsField::b64, DnsField::end}},
        {39, {DnsField::name, DnsField::end}},
        {43, {DnsField::u16, DnsField::alg8, DnsField::u8, DnsField::hex, DnsField::end}},
        {44, {DnsField::u8, DnsField::u8, DnsField::hex, DnsField::end}},
        {45, {DnsField::u8, DnsField::u8, DnsField::u8, DnsField::gateway, DnsField::b64_opt, DnsField::end}},
        {46, {DnsField::type16, DnsField::alg8, DnsField::u8, DnsField::u32, DnsField::time32, DnsField::time32, DnsField::u16, DnsField::name, DnsField::b64}},
        {47, {DnsField::name, DnsField::bitmap, DnsField::end}},
        {48, {DnsField::u16, DnsField::u8, DnsField::alg8, DnsField::b64, DnsField::end}},
        {49, {DnsField::b64, DnsField::end}},
        {50, {DnsField::u8, DnsField::u8, DnsField::u16, DnsField::salt, DnsField::b32_len8, DnsField::bitmap, DnsField::end}},
        {51, {DnsField::u8, DnsField::u8, DnsField::u16, DnsField::salt, DnsField::end}},
        {52, {DnsField::u8, DnsField::u8, DnsField::u8, DnsField::hex, DnsField::end}},
        {53, {DnsField::u8, DnsField::u8, DnsField::u8, DnsField::hex, DnsField::end}},
        {59, {DnsField::u16, DnsField::alg8, DnsField::u8, DnsField::hex, DnsField::end}},
        {60, {DnsField::u16, DnsField::u8, DnsField::alg8, DnsField::b64, DnsField::end}},
        {61, {DnsField::b64, DnsField::end}},
        {62, {DnsField::u32, DnsField::u16, DnsField::bitmap, DnsField::end}},
        {63, {DnsField::u32, DnsField::u8, DnsField::u8, DnsField::hex, DnsField::end}},
        {64, {DnsField::u16, DnsField::name, DnsField::svcparams, DnsField::end}},
        {65, {DnsField::u16, DnsField::name, DnsField::svcparams, DnsField::end}},
        {99, {DnsField::cstrs, DnsField::end}},
        {108, {DnsField::eui48, DnsField::end}},
        {109, {DnsField::eui64, DnsField::end}},
        {256, {DnsField::u16, DnsField::u16, DnsField::rest_text, DnsField::end}},
        {257, {DnsField::u8, DnsField::caa_tag, DnsField::rest_text, DnsField::end}},
    };

    SGCL_API const DnsLayout* dns_layout(uint16_t type) noexcept;

    SGCL_INLINE_HOT size_t dns_layout_size(const DnsLayout& l) noexcept {
        size_t n = 0;
        while (n < 9 && l.fields[n] != DnsField::end) {
            ++n;
        }
        return n;
    }

    // Whether the type's names in the data are lowercased in DNSSEC's
    // canonical form (RFC 4034 §6.2 as RFC 6840 §5.1 leaves it)
    SGCL_INLINE_HOT bool dns_canonical_names(uint16_t type) noexcept {
        switch (type) {
            case 2: case 3: case 4: case 5: case 6: case 7: case 8: case 9: case 12: case 14: case 15: case 17:
            case 18: case 21: case 24: case 26: case 30: case 33: case 35: case 36: case 39: case 46:
                return true;
            default:
                return false;
        }
    }

    // Whether the type's names may be compressed in a message (RFC 3597 §4: the types of RFC 1035)
    SGCL_INLINE_HOT bool dns_compressible(uint16_t type) noexcept {
        return type == dns_type::ns || type == dns_type::cname || type == dns_type::soa || type == dns_type::ptr || type == dns_type::mx;
    }

    // ------------------------------------------------------------ the type bitmap (RFC 4034 §4.1.2)
    SGCL_API void dns_bitmap_write(std::vector<uint16_t> types, DnsBytes& out) noexcept;

    // The bitmap's types in order; false when it is malformed (windows out
    // of order, a length of 0 or past 32, a last byte of zero, past the end)
    SGCL_API bool dns_bitmap_read(const uint8_t* p, size_t n, std::vector<uint16_t>* types) noexcept;

    // ------------------------------------------------------------ SvcParams (RFC 9460 §2.1, Appendix A)
    inline constexpr const char* DnsSvcKeyNames[] = {"mandatory", "alpn", "no-default-alpn", "port", "ipv4hint", "ech", "ipv6hint", "dohpath"};

    SGCL_API optional<uint16_t> dns_svc_key_from_text(std::string_view s) noexcept;

    SGCL_API void dns_svc_key_text(uint16_t k, std::string& out) noexcept;

    // A value-list's items (RFC 9460 Appendix A.1): the value read as a
    // character-string first, then split at its commas, where a backslash
    // makes the byte after it (a comma, a backslash) part of the item: so
    // "a\\,b" in a zone file is one item "a,b", "a\,b" two
    SGCL_API bool dns_value_list(std::string_view s, std::vector<DnsBytes>& items) noexcept;

    SGCL_API bool dns_svcparams_from_text(const DnsToken* tokens, size_t n, DnsBytes& out, std::string& error) noexcept;

    SGCL_API void dns_svcparams_text(const uint8_t* p, size_t n, std::string& out) noexcept;

    // ------------------------------------------------------------ LOC (RFC 1876)
    // A size or precision in centimetres as its byte: mantissa << 4 | exponent
    SGCL_API uint8_t dns_loc_size(uint64_t cm) noexcept;

    SGCL_API uint64_t dns_loc_cm(uint8_t b) noexcept;

    // "123.45" metres (a sign allowed where `sign`) as centimetres; an "m" at the end allowed
    SGCL_API bool dns_loc_metres(std::string_view s, bool sign, int64_t& cm) noexcept;

    // One coordinate: degrees [minutes [seconds.fff]] and its hemisphere
    SGCL_API bool dns_loc_coordinate(const DnsToken* t, size_t n, size_t& i, char positive, char negative, uint32_t max_degrees, uint32_t& out) noexcept;

    SGCL_API bool dns_loc_from_text(const DnsToken* t, size_t n, DnsBytes& out) noexcept;

    SGCL_API bool dns_loc_text(const uint8_t* p, size_t n, std::string& out) noexcept;

    // ------------------------------------------------------------ presentation -> wire
    // The data of a record of the type from its words (the master file's
    // fields after the type), names relative to origin; RFC 3597's "\#"
    // for any type. False with the reason in error
    SGCL_API bool dns_rdata_from_text(uint16_t type, const DnsToken* t, size_t n, const DnsName& origin, DnsBytes& out, std::string& error);

    // ------------------------------------------------------------ wire walking
    // The fields of a record's data in wire form walked: f(field, at, size)
    // per field; false when the data does not fill its layout exactly (a
    // type without a layout: any bytes). Names must be uncompressed here
    template<class F>
    bool dns_rdata_walk(uint16_t type, const uint8_t* p, size_t n, F&& f) {
        const DnsLayout* layout = dns_layout(type);
        if (!layout) {
            return true;
        }
        const size_t fields = dns_layout_size(*layout);
        size_t i = 0;
        uint8_t gateway_type = 0;
        for (size_t k = 0; k < fields; ++k) {
            size_t size = 0;
            const size_t left = n - i;
            switch (layout->fields[k]) {
                case DnsField::u8:
                case DnsField::alg8:
                    size = 1;
                    if (left >= 1 && type == dns_type::ipseckey && k == 1) {
                        gateway_type = p[i];
                    }
                    break;
                case DnsField::u16:
                case DnsField::type16:
                case DnsField::cert16:
                    size = 2;
                    break;
                case DnsField::u32:
                case DnsField::ttl32:
                case DnsField::time32:
                case DnsField::ipv4:
                    size = 4;
                    break;
                case DnsField::ipv6:
                    size = 16;
                    break;
                case DnsField::eui48:
                    size = 6;
                    break;
                case DnsField::eui64:
                    size = 8;
                    break;
                case DnsField::name:
                    size = dns_wire_name_size(p + i, left);
                    if (size == 0) {
                        return false;
                    }
                    break;
                case DnsField::cstr:
                case DnsField::caa_tag:
                case DnsField::b32_len8:
                case DnsField::salt:
                    if (left < 1) {
                        return false;
                    }
                    size = size_t(p[i]) + 1;
                    if ((layout->fields[k] == DnsField::caa_tag || layout->fields[k] == DnsField::b32_len8) && p[i] == 0) {
                        return false;
                    }
                    if (layout->fields[k] == DnsField::caa_tag && size <= left) {
                        // RFC 8659 §4.1: letters and digits, written unquoted
                        // in the presentation form (anything else would not
                        // read back as one word)
                        for (size_t c = i + 1; c < i + size; ++c) {
                            const uint8_t b = p[c];
                            if (!((b >= 'a' && b <= 'z') || (b >= 'A' && b <= 'Z') || (b >= '0' && b <= '9'))) {
                                return false;
                            }
                        }
                    }
                    break;
                case DnsField::cstrs: {
                    if (left == 0) {
                        return false;
                    }
                    size_t j = i;
                    while (j < n) {
                        j += size_t(p[j]) + 1;
                    }
                    if (j != n) {
                        return false;
                    }
                    size = left;
                    break;
                }
                case DnsField::hex:
                case DnsField::b64:
                    if (left == 0) {
                        return false;
                    }
                    size = left;
                    break;
                case DnsField::b64_opt:
                case DnsField::rest_text:
                    size = left;
                    break;
                case DnsField::bitmap:
                    if (!dns_bitmap_read(p + i, left, nullptr)) {
                        return false;
                    }
                    size = left;
                    break;
                case DnsField::svcparams:
                    size = left;
                    if (!dns_svc_params_ok(p + i, left)) {
                        return false;
                    }
                    break;
                case DnsField::loc:
                    size = 16;
                    if (left != 16 || p[i] != 0) {
                        return false;
                    }
                    break;
                case DnsField::gateway:
                    switch (gateway_type) {
                        case 0: size = 0; break;
                        case 1: size = 4; break;
                        case 2: size = 16; break;
                        case 3:
                            size = dns_wire_name_size(p + i, left);
                            if (size == 0) {
                                return false;
                            }
                            break;
                        default:
                            return false;
                    }
                    break;
                case DnsField::end:
                    break;
            }
            if (size > left) {
                return false;
            }
            f(layout->fields[k], i, size);
            i += size;
        }
        return i == n;
    }

    // Whether the data fits its type's layout (any bytes for a type without one)
    inline bool dns_rdata_check(uint16_t type, const uint8_t* p, size_t n) {
        return dns_rdata_walk(type, p, n, [](DnsField, size_t, size_t) {});
    }

    // ------------------------------------------------------------ wire -> presentation
    // The data's presentation form, appended to out; false when the data
    // does not fit its type's layout (then written generic by the caller, if
    // it wants). Its names absolute, or, given an origin, as a master file
    // under that $ORIGIN writes them (dns_name_text)
    SGCL_API bool dns_rdata_to_text(uint16_t type, const uint8_t* p, size_t n, std::string& out, const DnsName* origin = nullptr);

    // ------------------------------------------------------------ message -> wire
    // A record's data from a message into its uncompressed form: the names
    // of the data read through the message's reader (a pointer allowed
    // where an older server compresses, RFC 3597 §4), the rest copied; the
    // result checked against the layout. False for data that does not read
    SGCL_API bool dns_rdata_from_message(const DnsReader& r, const DnsReader::Record& rec, DnsBytes& out);

    // ------------------------------------------------------------ wire -> message
    // The data written into a message, the names of RFC 1035's types
    // compressed
    SGCL_API bool dns_write_rdata(DnsWriter& w, uint16_t type, const uint8_t* p, size_t n) noexcept;

    // ------------------------------------------------------------ canonical form
    // The data with the names of its type lowercased (RFC 4034 §6.2), into out
    SGCL_API void dns_rdata_canonical(uint16_t type, const uint8_t* p, size_t n, DnsBytes& out);

    // A name's wire form lowercased (ASCII letters only, RFC 4343)
    SGCL_INLINE_HOT void dns_name_lower(DnsName& n) noexcept {
        for (size_t i = 0; i < n.size;) {
            size_t len = n.bytes[i];
            for (size_t k = 1; k <= len; ++k) {
                uint8_t& b = n.bytes[i + k];
                b = uint8_t(b | (uint8_t(b - 'A') < 26 ? 0x20 : 0));
            }
            if (len == 0) {
                break;
            }
            i += len + 1;
        }
    }

    // RFC 4034 §6.1's canonical order of two names (lowercased wire forms):
    // by their labels from the right, each compared as bytes
    SGCL_API int dns_name_compare(const DnsName& a, const DnsName& b) noexcept;

    // The same of two well-formed names in wire form (a zone version's)
    SGCL_API int dns_name_compare(const uint8_t* a, const uint8_t* b) noexcept;

    // Whether a is b or under it
    SGCL_API bool dns_name_under(const DnsName& a, const DnsName& b) noexcept;

    // The same of two well-formed names in wire form of a_size and b_size bytes
    SGCL_API bool dns_name_under(const uint8_t* a, size_t a_size, const uint8_t* b, size_t b_size) noexcept;

    // The name without its first label (the root's parent: false)
    SGCL_API bool dns_name_parent(const DnsName& a, DnsName& out) noexcept;

    // A record's line: name, TTL, IN, type, data, by tabs
    SGCL_API std::string dns_record_line(const DnsName& owner, uint16_t type, uint32_t ttl, const uint8_t* rdata, size_t n);
}
