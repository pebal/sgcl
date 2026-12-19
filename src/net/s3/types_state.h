//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the declarations of sgcl/net/s3/types.h
// the library alone uses (DESIGN 571 addenda)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/sha1.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/time/datetime.h>

#include <sgcl/net/s3/types.h>
#include <sgcl/net/sigv4.h>
#include <sgcl/crypto/md5.h>
#include <sgcl/hash/crc.h>
#include <sgcl/hash/crc32.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/xml.h>
#include <src/net/detail/mail_auth.h>
#include <string>
#include <string_view>

#include <cstdint>

namespace sgcl::inline v1::net::s3 {
    namespace detail {

        // A checksum of S3's computed: update() over the bytes, raw() its
        // bytes (big-endian for the CRCs), base64() as the fields carry it
        struct Checksummer {
            checksum kind = checksum::none;
            hash::crc32 c32;
            hash::crc32c c32c;
            hash::crc c64{hash::crc_model::crc64_nvme};
            crypto::sha1 s1;
            crypto::sha256 s256;

            Checksummer() = default;

            explicit Checksummer(checksum k)
            : kind(k) {
            }

            SGCL_API void update(span<const byte> d) noexcept;

            SGCL_API std::string raw() const;

            SGCL_API std::string base64() const;
        };

        // "x-amz-checksum-crc32" and its kin
        SGCL_API std::string checksum_field(checksum c);

        // An algorithm by S3's name, either case ("CRC32", "crc32c")
        SGCL_API checksum checksum_named(std::string_view n) noexcept;

        // The raw bytes of a base64 checksum of the algorithm; "" when it is not one
        SGCL_API std::string checksum_raw(checksum c, std::string_view b64);

        inline std::string base64_of(std::string_view raw) {
            return std::string(encoding::base64::standard.encode(span<const byte>(reinterpret_cast<const byte*>(raw.data()), raw.size())).as_string_view());
        }

        inline constexpr std::string_view Ns = "http://s3.amazonaws.com/doc/2006-03-01/";

        SGCL_API void xml_escape(std::string& out, std::string_view s);

        // A small writer of the API's XML
        struct XmlOut {
            std::string s;

            XmlOut() {
                s = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
            }

            SGCL_API void open(std::string_view tag, bool ns = false);

            SGCL_API void close(std::string_view tag);

            SGCL_API void leaf(std::string_view tag, std::string_view value);
        };

        // ISO 8601 as S3's XML writes times: "2026-09-01T12:00:00.000Z"
        SGCL_API std::string iso_time(const time::datetime& t);

        SGCL_API time::datetime parse_time(std::string_view s);

        inline std::string etag_quoted(std::string_view etag) {
            return "\"" + std::string(etag) + "\"";
        }

        // The ETag without its quotes and weak marks, peeled in turn ("W/" and
        // a pair of quotes, as often as the server's value repeats them), by a
        // loop: the count of the marks comes from the server (DESIGN 545)
        SGCL_API std::string unquoted(std::string_view etag);

        inline std::string md5_hex(const slice<const byte>& data) {
            return sigv4::detail::hex(crypto::md5::of(data));
        }

        // A child's text trimmed: numbers, flags, codes, ETags, times
        inline std::string text_of(const encoding::xml& e, const char* name) {
            return std::string(mail_trim(e.child(name).text().as_string_view()));
        }

        // A child's text as it is: keys, prefixes, markers and ids, where a
        // space is part of the value
        inline std::string exact_of(const encoding::xml& e, const char* name) {
            return std::string(e.child(name).text().as_string_view());
        }

        SGCL_API uint64_t number_of(const encoding::xml& e, const char* name);

        // An <Error> document read; none when the body is not one
        SGCL_API optional<error> error_of(std::string_view body, int status);

        // The <Error> document of an error
        SGCL_API std::string error_xml(const error& e);

        // A <Contents> or <Version> element's object
        SGCL_API object_info object_of(const encoding::xml& e);

        inline bool flag_of(const encoding::xml& e, const char* name) {
            return text_of(e, name) == "true";
        }

        // ListBucketResult (v1 and v2) or ListVersionsResult read
        SGCL_API expected<listing, error> listing_of(std::string_view body);

        // Metadata names as a request's fields: x-amz-meta-<name>
        inline bool meta_field(std::string_view lower) noexcept {
            return lower.size() > 11 && lower.substr(0, 11) == "x-amz-meta-";
        }

        // A key as a path: each byte but the unreserved and "/" as %XX, as
        // the AWS SDKs write it ("a//b" keeps its empty segment: the
        // module's server takes the path as it came)
        inline std::string key_path(std::string_view key) {
            return sigv4::detail::uri_encoded(key, true);
        }

        // Whether a key can travel in a URL: 1 to 1024 bytes, no segment "."
        // or ".." (a URL takes those away)
        SGCL_API bool valid_key(std::string_view key) noexcept;

        // A bucket's name by S3's rules: 3 to 63 of lower-case letters,
        // digits, "." and "-", a letter or a digit at both ends, no "..",
        // not an IPv4 address: four runs of digits between three dots, as
        // the AWS SDKs read one ("192.168.5.4"); other names of digits and
        // dots ("2024", "2024.10") are names
        SGCL_API bool valid_bucket(std::string_view b) noexcept;

        // The LifecycleConfiguration of rules, and its rules read back
        SGCL_API std::string lifecycle_xml(const vector<lifecycle_rule>& rules);

        // The rules of a LifecycleConfiguration; MalformedXML for one that
        // does not read, NotImplemented for a rule of what is not applied
        // (transitions, tags, sizes); disabled rules passed over
        SGCL_API expected<vector<lifecycle_rule>, error> lifecycle_of(std::string_view body);

        // SSE-C's three fields of a key: the algorithm and the key's MD5 as
        // fields, the key's base64 as a secret field (DESIGN 1347), written
        // straight into a secret_text of its exact size
        SGCL_API void sse_customer_fields(vector<pair<string, string>>& out, vector<pair<string, crypto::secret_text>>& secret, const sse_customer_key& k,
                                          bool copy_source = false);
    }
}
