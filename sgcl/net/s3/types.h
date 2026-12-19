//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API, SGCL_TYPE_VISIBLE
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/error.h>
#include <sgcl/net/error.h>   // IWYU pragma: keep (the namespace net::detail of the using-directive: a namespace the tool does not count as a use)
#include <sgcl/time/datetime.h>
#include <sgcl/core/family.h>

#include <cstddef>
#include <cstdint>
#include <utility>

// What the client and the server of S3 share: the error, what an object
// is described by, a listing, the options of a read and of a write, the
// encryption a write asks for, a bucket's lifecycle rules, and the XML
// of the REST API both ways (detail)
namespace sgcl::inline v1::net::s3 {
    // An error of S3: the service's (its XML <Error>: the code, the
    // message, the resource, the request's id; the HTTP status), or a
    // transport's (no code; the io::error kept). One type for the client,
    // which reads it, and the server, which writes it. A value
    class SGCL_TYPE_VISIBLE error {
    public:
        using families = sgcl::families<sgcl::family::error>;
        error() noexcept = default;

        // What a server answers: "NoSuchKey", "The specified key does not exist.", 404
        error(const string& code, const string& message, int status) noexcept
        : _code(code), _message(message), _status(status) {
        }

        error(const string& code, const string& message, int status, const string& resource, const string& request_id) noexcept
        : _code(code), _message(message), _resource(resource), _request_id(request_id), _status(status) {
        }

        // A failure of the transport: the connection, TLS, a timeout
        explicit error(const io::error& e) noexcept
        : _transport(e) {
        }

        // "NoSuchKey", "AccessDenied", "SignatureDoesNotMatch", ...; "" for
        // a failure of the transport
        SGCL_INLINE_HOT const string& code() const noexcept {
            return _code;
        }

        // "NoSuchKey: The specified key does not exist. (404)", or the
        // transport's own message
        SGCL_API string message() const;

        // The service's message alone
        SGCL_INLINE_HOT const string& text() const noexcept {
            return _message;
        }

        // The HTTP status; 0 for a failure of the transport
        SGCL_INLINE_HOT int status() const noexcept {
            return _status;
        }

        SGCL_INLINE_HOT const string& resource() const noexcept {
            return _resource;
        }

        SGCL_INLINE_HOT const string& request_id() const noexcept {
            return _request_id;
        }

        // The transport's error; none for an answer of the service
        SGCL_INLINE_HOT const optional<io::error>& transport() const noexcept {
            return _transport;
        }

        SGCL_API friend bool operator==(const error& a, const error& b) noexcept;

    private:
        string _code;
        string _message;
        string _resource;
        string _request_id;
        int _status = 0;
        optional<io::error> _transport;
    };

    // The checksums of S3's flexible checksums (x-amz-checksum-*): sent
    // with a write, checked by the server against the body and kept with
    // the object, given back by a read that asks for them
    enum class checksum : uint8_t {
        none,
        crc32,       // CRC-32 (ISO-HDLC, zlib's)
        crc32c,      // CRC-32C (Castagnoli)
        crc64nvme,   // CRC-64/NVME
        sha1,
        sha256
    };

    // "CRC32", "CRC32C", "CRC64NVME", "SHA1", "SHA256" (S3's names); "" for none
    SGCL_API string to_string(checksum c);

    // An object as HEAD, a listing, a write or a copy describe it
    struct object_info {
        string key;
        uint64_t size = 0;
        string etag;                                // without its quotes; "<md5 hex>", or "<hex>-<parts>" of a multipart upload
        time::datetime last_modified;
        string content_type;
        string version_id;                          // "" for an object of an unversioned bucket ("null")
        bool delete_marker = false;
        bool is_latest = true;
        vector<pair<string, string>> metadata;      // x-amz-meta-*: the names in lower case without the prefix
        string cache_control;
        string content_disposition;
        string content_encoding;
        string storage_class;
        s3::checksum checksum_algorithm = s3::checksum::none;   // of the checksum below; none when the answer gave none
        string checksum;                            // base64; a multipart upload's composite one "<base64>-<parts>"

        friend bool operator==(const object_info&, const object_info&) noexcept = default;
    };

    // A page of a bucket's keys (ListObjectsV2) or of their versions
    // (ListObjectVersions), or all of them
    struct listing {
        vector<object_info> objects;                // in the keys' order (byte order); versions newest first
        vector<string> prefixes;                    // CommonPrefixes under a delimiter
        bool truncated = false;
        string next_token;                          // the next page's continuation token (ListObjectVersions: key marker)
        string next_version;                        // ListObjectVersions: the next page's version id marker

        friend bool operator==(const listing&, const listing&) noexcept = default;
    };

    // What a listing asks: the keys under a prefix, grouped at a delimiter
    // ("/": directories), after a key, from a continuation token, a page's
    // size; all pages by default
    struct list_options {
        string prefix;
        string delimiter;
        string start_after;
        string token;   // rules-lint: ok a page's next_token, not a secret
        string version_marker;                      // list_versions: a page's next_version
        size_t max_keys = 1000;
        bool all_pages = true;
    };

    // A key of SSE-C: the program's AES-256 key, sent with each request of
    // the object (the server never stores it). A crypto::secret<32> (RULES
    // 3.17, DESIGN 765): made from a secret_bytes of 32 bytes (copied) or a
    // secret<32> (taken over), copied by name, sse_customer_key(k), and with
    // the options that hold it, never by passing it; compared in constant
    // time; its bytes zeroed when it goes
    struct sse_customer_key {
        crypto::secret<32> key;

        // 32 bytes; another length is invalid_argument
        SGCL_API explicit sse_customer_key(const crypto::secret_bytes& bytes);

        explicit sse_customer_key(crypto::secret<32>&& k) noexcept
        : key(std::move(k)) {
        }

        explicit sse_customer_key(const sse_customer_key& other) noexcept
        : key(other.key.clone()) {
        }

        SGCL_API sse_customer_key& operator=(const sse_customer_key& other) noexcept;

        sse_customer_key(sse_customer_key&&) noexcept = default;
        sse_customer_key& operator=(sse_customer_key&&) noexcept = default;

        friend bool operator==(const sse_customer_key&, const sse_customer_key&) noexcept = default;
    };

    // The encryption a write asks the server for
    enum class sse : uint8_t {
        none,   // none asked (a server that encrypts everything still does)
        s3      // SSE-S3: AES256, keys of the server's
    };

    // A part of an object: bytes first to last, both included; none: to
    // the end
    struct byte_range {
        uint64_t first = 0;
        optional<uint64_t> last;

        friend bool operator==(const byte_range&, const byte_range&) noexcept = default;
    };

    // What a read asks: a range, conditions, a version, the SSE-C key
    struct get_options {
        optional<byte_range> range;
        string if_match;                            // an ETag (quotes optional): 412 PreconditionFailed when it differs
        string if_none_match;                       // an ETag or "*": 304 when it matches
        optional<time::datetime> if_modified_since;
        optional<time::datetime> if_unmodified_since;
        string version_id;
        optional<sse_customer_key> sse_customer;
        bool verify_checksum = false;               // x-amz-checksum-mode ENABLED: the checksum kept given in info(), a whole body checked against it
        int part_number = 0;                        // 1..10000: that part of a multipart object (?partNumber=), its checksum with verify_checksum; 0: none
    };

    // What a write asks: the fields stored with the object, a condition,
    // the encryption, and how a large body goes (multipart)
    struct put_options {
        string content_type;                        // "" : by the key's extension (encoding::mime)
        vector<pair<string, string>> metadata;      // x-amz-meta-*: names without the prefix
        string cache_control;
        string content_disposition;
        string content_encoding;
        string if_none_match;                       // "*": written only when the key has no object
        string if_match;                            // an ETag: written only over that object
        s3::sse server_side = s3::sse::none;
        optional<sse_customer_key> sse_customer;
        size_t part_size = size_t(16) << 20;        // a body past it, or of unknown length, goes in parts of this size (at least 5 MB)
        size_t concurrency = 4;                     // parts in flight
    };

    // A rule of a bucket's lifecycle (the part of S3's
    // LifecycleConfiguration the server applies)
    struct lifecycle_rule {
        string id;
        string prefix;                              // the keys it applies to; "" : every key
        optional<int> expire_days;                  // current versions older than this: removed (a delete marker in a versioned bucket)
        optional<int> noncurrent_expire_days;       // noncurrent versions older than this: removed
        optional<int> abort_multipart_days;         // multipart uploads begun longer ago: aborted

        friend bool operator==(const lifecycle_rule&, const lifecycle_rule&) noexcept = default;
    };

    // A part of a multipart upload as ListParts gives it
    struct part_info {
        int number = 0;
        string etag;
        uint64_t size = 0;
        time::datetime last_modified;
        string checksum;                            // base64, of the upload's algorithm; "" : none

        friend bool operator==(const part_info&, const part_info&) noexcept = default;
    };

    // A multipart upload in progress
    struct upload_info {
        string key;
        string upload_id;
        time::datetime initiated;

        friend bool operator==(const upload_info&, const upload_info&) noexcept = default;
    };

    namespace detail {
        using namespace sgcl::net::detail;
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::s3::error) == 80);
    static_assert(alignof(sgcl::net::s3::error) == 8);
    static_assert(sizeof(sgcl::net::s3::object_info) == 136);
    static_assert(alignof(sgcl::net::s3::object_info) == 8);
    static_assert(sizeof(sgcl::net::s3::listing) == 72);
    static_assert(alignof(sgcl::net::s3::listing) == 8);
    static_assert(sizeof(sgcl::net::s3::list_options) == 56);
    static_assert(alignof(sgcl::net::s3::list_options) == 8);
    static_assert(sizeof(sgcl::net::s3::sse_customer_key) == 32);
    static_assert(alignof(sgcl::net::s3::sse_customer_key) == 1);
    static_assert(sizeof(sgcl::net::s3::byte_range) == 24);
    static_assert(alignof(sgcl::net::s3::byte_range) == 8);
    static_assert(sizeof(sgcl::net::s3::get_options) == 144);
    static_assert(alignof(sgcl::net::s3::get_options) == 8);
    static_assert(sizeof(sgcl::net::s3::put_options) == 128);
    static_assert(alignof(sgcl::net::s3::put_options) == 8);
    static_assert(sizeof(sgcl::net::s3::lifecycle_rule) == 40);
    static_assert(alignof(sgcl::net::s3::lifecycle_rule) == 8);
    static_assert(sizeof(sgcl::net::s3::part_info) == 48);
    static_assert(alignof(sgcl::net::s3::part_info) == 8);
    static_assert(sizeof(sgcl::net::s3::upload_info) == 32);
    static_assert(alignof(sgcl::net::s3::upload_info) == 8);
}
#endif
// ABI layout end
