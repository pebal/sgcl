//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/s3/types.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/layout.h>
#include <sgcl/time/zone.h>

#include <sgcl/net/s3/types.h>
#include <sgcl/core/detail/text_checks.h>   // escape_controls (RULES 4 "Errors")
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/sha1.h>
#include <sgcl/net/sigv4.h>
#include <sgcl/crypto/md5.h>
#include <sgcl/hash/crc.h>
#include <sgcl/hash/crc32.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/xml.h>
#include <src/net/detail/secret_base64.h>
#include <src/net/s3/types_state.h>
#include <src/net/detail/mail_auth.h>
#include <string>
#include <string_view>
#include <cassert>
#include <cstring>

#include <cstdint>
#include <cstdio>
#include <utility>

namespace sgcl::inline v1::net::s3 {
    namespace detail {
        std::string checksum_field(checksum c) {
            std::string n(to_string(c).as_string_view());
            for (char& ch : n) {
                ch = char(ch | 0x20);
            }
            return "x-amz-checksum-" + n;
        }

        checksum checksum_named(std::string_view n) noexcept {
            for (checksum c : {checksum::crc32, checksum::crc32c, checksum::crc64nvme, checksum::sha1, checksum::sha256}) {
                std::string_view want = c == checksum::crc32 ? "crc32" : c == checksum::crc32c ? "crc32c" : c == checksum::crc64nvme ? "crc64nvme" : c == checksum::sha1 ? "sha1" : "sha256";
                if (mail_iequal(n, want)) {
                    return c;
                }
            }
            return checksum::none;
        }

        std::string checksum_raw(checksum c, std::string_view b64) {
            auto d = encoding::base64::standard.decode(string(b64));
            size_t want = c == checksum::crc32 || c == checksum::crc32c ? 4 : c == checksum::crc64nvme ? 8 : c == checksum::sha1 ? 20 : c == checksum::sha256 ? 32 : 0;
            if (!d || d->size() != want || want == 0) {
                return std::string();
            }
            return std::string(reinterpret_cast<const char*>(d->data()), d->size());
        }

        void xml_escape(std::string& out, std::string_view s) {
            for (char c : s) {
                switch (c) {
                    case '&': out += "&amp;"; break;
                    case '<': out += "&lt;"; break;
                    case '>': out += "&gt;"; break;
                    case '"': out += "&quot;"; break;
                    case '\'': out += "&apos;"; break;
                    case '\r': out += "&#13;"; break;
                    default: out += c;
                }
            }
        }

        std::string iso_time(const time::datetime& t) {
            int64_t ms = t.unix_milli();
            int64_t secs = ms >= 0 ? ms / 1000 : (ms - 999) / 1000;
            std::string a = sigv4::detail::amz_time(secs);   // YYYYMMDDTHHMMSSZ
            char buf[40];
            std::snprintf(buf, sizeof buf, "%.4s-%.2s-%.2sT%.2s:%.2s:%.2s.%03dZ", a.data(), a.data() + 4, a.data() + 6, a.data() + 9, a.data() + 11, a.data() + 13, int(ms - secs * 1000));
            return buf;
        }

        time::datetime parse_time(std::string_view s) {
            auto t = time::datetime::parse(string(s), time::rfc3339);
            if (t) {
                return *t;
            }
            return time::datetime::from_unix(0, time::zone::utc());
        }

        std::string unquoted(std::string_view etag) {
            for (;;) {
                if (etag.size() >= 2 && etag.front() == '"' && etag.back() == '"') {
                    etag = etag.substr(1, etag.size() - 2);
                }
                if (etag.substr(0, 2) != "W/") {
                    return std::string(etag);
                }
                etag.remove_prefix(2);
            }
        }

        uint64_t number_of(const encoding::xml& e, const char* name) {
            std::string v = text_of(e, name);
            uint64_t n = 0;
            for (char c : v) {
                if (c < '0' || c > '9') {
                    return 0;
                }
                n = n * 10 + uint64_t(c - '0');
            }
            return n;
        }

        optional<error> error_of(std::string_view body, int status) {
            auto doc = encoding::xml::parse(string(body), {.keep_whitespace = true});
            if (!doc || doc->local_name().as_string_view() != "Error") {
                return nullopt;
            }
            return error(string(text_of(*doc, "Code")), string(text_of(*doc, "Message")), status, string(text_of(*doc, "Resource")), string(text_of(*doc, "RequestId")));
        }

        std::string error_xml(const error& e) {
            XmlOut x;
            x.open("Error");
            x.leaf("Code", e.code().as_string_view());
            x.leaf("Message", e.text().as_string_view());
            if (!e.resource().empty()) {
                x.leaf("Resource", e.resource().as_string_view());
            }
            x.leaf("RequestId", e.request_id().as_string_view());
            x.close("Error");
            return x.s;
        }

        object_info object_of(const encoding::xml& e) {
            object_info o;
            o.key = string(exact_of(e, "Key"));
            o.size = number_of(e, "Size");
            o.etag = string(unquoted(text_of(e, "ETag")));
            o.last_modified = parse_time(text_of(e, "LastModified"));
            o.storage_class = string(text_of(e, "StorageClass"));
            o.version_id = string(exact_of(e, "VersionId"));
            o.checksum_algorithm = checksum_named(text_of(e, "ChecksumAlgorithm"));
            if (o.version_id.as_string_view() == "null") {
                o.version_id = string();
            }
            std::string latest = text_of(e, "IsLatest");
            o.is_latest = latest.empty() || latest == "true";
            o.delete_marker = e.local_name().as_string_view() == "DeleteMarker";
            return o;
        }

        expected<listing, error> listing_of(std::string_view body) {
            auto doc = encoding::xml::parse(string(body), {.keep_whitespace = true});
            if (!doc) {
                return unexpected(error(string("MalformedXML"), string("a listing that is not XML"), 0));
            }
            listing l;
            std::string root(doc->local_name().as_string_view());
            if (root != "ListBucketResult" && root != "ListVersionsResult") {
                return unexpected(error(string("MalformedXML"), string("not a listing"), 0));
            }
            for (auto& c : doc->children()) {
                if (!c.is_element()) {
                    continue;
                }
                std::string n(c.local_name().as_string_view());
                if (n == "Contents" || n == "Version" || n == "DeleteMarker") {
                    l.objects.push_back(object_of(c));
                } else if (n == "CommonPrefixes") {
                    l.prefixes.push_back(string(exact_of(c, "Prefix")));
                }
            }
            l.truncated = flag_of(*doc, "IsTruncated");
            if (root == "ListVersionsResult") {
                l.next_token = string(exact_of(*doc, "NextKeyMarker"));
                l.next_version = string(exact_of(*doc, "NextVersionIdMarker"));
            } else {
                l.next_token = string(exact_of(*doc, "NextContinuationToken"));
                if (l.next_token.empty() && l.truncated) {
                    l.next_token = string(exact_of(*doc, "NextMarker"));   // v1
                }
            }
            return l;
        }

        bool valid_key(std::string_view key) noexcept {
            if (key.empty() || key.size() > 1024) {
                return false;
            }
            size_t at = 0;
            while (at <= key.size()) {
                size_t slash = key.find('/', at);
                std::string_view seg = key.substr(at, slash == std::string_view::npos ? std::string_view::npos : slash - at);
                if (seg == "." || seg == "..") {
                    return false;
                }
                if (slash == std::string_view::npos) {
                    break;
                }
                at = slash + 1;
            }
            return true;
        }

        bool valid_bucket(std::string_view b) noexcept {
            if (b.size() < 3 || b.size() > 63) {
                return false;
            }
            auto alnum = [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); };
            if (!alnum(b.front()) || !alnum(b.back())) {
                return false;
            }
            bool all_digits_dots = true;
            size_t dots = 0;
            for (size_t i = 0; i < b.size(); ++i) {
                char c = b[i];
                if (!(alnum(c) || c == '.' || c == '-')) {
                    return false;
                }
                if (c == '.' && i + 1 < b.size() && b[i + 1] == '.') {
                    return false;
                }
                all_digits_dots &= (c >= '0' && c <= '9') || c == '.';
                dots += c == '.';
            }
            // the ends are digits and no two dots meet: each of the four runs has one
            return !(all_digits_dots && dots == 3);
        }

        std::string lifecycle_xml(const vector<lifecycle_rule>& rules) {
            XmlOut x;
            x.open("LifecycleConfiguration", true);
            for (auto& r : rules) {
                x.open("Rule");
                if (!r.id.empty()) {
                    x.leaf("ID", r.id.as_string_view());
                }
                x.open("Filter");
                x.leaf("Prefix", r.prefix.as_string_view());
                x.close("Filter");
                x.leaf("Status", "Enabled");
                if (r.expire_days) {
                    x.open("Expiration");
                    x.leaf("Days", std::to_string(*r.expire_days));
                    x.close("Expiration");
                }
                if (r.noncurrent_expire_days) {
                    x.open("NoncurrentVersionExpiration");
                    x.leaf("NoncurrentDays", std::to_string(*r.noncurrent_expire_days));
                    x.close("NoncurrentVersionExpiration");
                }
                if (r.abort_multipart_days) {
                    x.open("AbortIncompleteMultipartUpload");
                    x.leaf("DaysAfterInitiation", std::to_string(*r.abort_multipart_days));
                    x.close("AbortIncompleteMultipartUpload");
                }
                x.close("Rule");
            }
            x.close("LifecycleConfiguration");
            return x.s;
        }

        expected<vector<lifecycle_rule>, error> lifecycle_of(std::string_view body) {
            auto doc = encoding::xml::parse(string(body), {.keep_whitespace = true});
            if (!doc || doc->local_name().as_string_view() != "LifecycleConfiguration") {
                return unexpected(error(string("MalformedXML"), string("not a LifecycleConfiguration"), 400));
            }
            vector<lifecycle_rule> out;
            for (auto& r : doc->children()) {
                if (!r.is_element() || r.local_name().as_string_view() != "Rule") {
                    continue;
                }
                if (text_of(r, "Status") != "Enabled") {
                    continue;
                }
                lifecycle_rule rule;
                rule.id = string(text_of(r, "ID"));
                auto filter = r.child("Filter");
                if (filter.exists()) {
                    if (filter.child("Tag").exists() || filter.child("And").exists() || filter.child("ObjectSizeGreaterThan").exists() || filter.child("ObjectSizeLessThan").exists()) {
                        return unexpected(error(string("NotImplemented"), string("a lifecycle filter of tags or sizes is not served"), 501));
                    }
                    rule.prefix = string(exact_of(filter, "Prefix"));
                } else {
                    rule.prefix = string(exact_of(r, "Prefix"));
                }
                if (r.child("Transition").exists() || r.child("NoncurrentVersionTransition").exists()) {
                    return unexpected(error(string("NotImplemented"), string("lifecycle transitions are not served"), 501));
                }
                auto days = [&](const encoding::xml& e, const char* name) -> optional<int> {
                    if (!e.exists()) {
                        return nullopt;
                    }
                    std::string v = text_of(e, name);
                    if (v.empty() || v.size() > 6) {
                        return nullopt;
                    }
                    int n = 0;
                    for (char c : v) {
                        if (c < '0' || c > '9') {
                            return nullopt;
                        }
                        n = n * 10 + (c - '0');
                    }
                    return n;
                };
                rule.expire_days = days(r.child("Expiration"), "Days");
                rule.noncurrent_expire_days = days(r.child("NoncurrentVersionExpiration"), "NoncurrentDays");
                rule.abort_multipart_days = days(r.child("AbortIncompleteMultipartUpload"), "DaysAfterInitiation");
                out.push_back(std::move(rule));
            }
            return out;
        }

        void sse_customer_fields(vector<pair<string, string>>& out, vector<pair<string, crypto::secret_text>>& secret, const sse_customer_key& k, bool copy_source) {
            const auto& b64 = encoding::base64::standard;
            const span<const byte> key = k.key.bytes();
            auto digest = crypto::md5::of(key);   // tells nothing of a 256-bit key; the server sends it back
            std::string_view prefix = copy_source ? "X-Amz-Copy-Source-Server-Side-Encryption-Customer-" : "X-Amz-Server-Side-Encryption-Customer-";
            out.push_back({string::concat(prefix, "Algorithm"), string("AES256")});
            // the key's base64, as the protocol sends it, written straight
            // into wiping storage of its exact size: no text of it on the way,
            // through the constant-time coder (DESIGN 1582)
            crypto::secret_bytes text(net::detail::base64_secret_size(key.size()));
            const size_t n = net::detail::encode_base64_secret(reinterpret_cast<char*>(text.as_span().data()), key);
            assert(n == text.size());
            (void)n;
            secret.push_back({string::concat(prefix, "Key"), crypto::secret_text(std::move(text))});
            // rules-lint: ok K6: the key's MD5 header; the key takes the constant-time coder above
            out.push_back({string::concat(prefix, "Key-MD5"), b64.encode(span<const byte>(digest.data(), digest.size()))});
        }
    }
}

namespace sgcl::inline v1::net::s3 {
    sse_customer_key::sse_customer_key(const crypto::secret_bytes& bytes)
    : key(crypto::detail::SecretAccess::make<32>()) {
        if (bytes.size() != 32) {
            throw invalid_argument("s3::sse_customer_key: the key is 32 bytes");
        }
        std::memcpy(crypto::detail::SecretAccess::data(key), bytes.as_span().data(), 32);
    }

    sse_customer_key& sse_customer_key::operator=(const sse_customer_key& other) noexcept {
        key = other.key.clone();
        return *this;
    }

    auto error::message() const -> string {
        if (_transport) {
            return _transport->message();
        }
        // Code and Message are the server's text: escaped
        std::string out;
        sgcl::detail::append_escaped_controls(out, _code.as_string_view());
        if (!_message.empty()) {
            out += ": ";
            sgcl::detail::append_escaped_controls(out, _message.as_string_view());
        }
        if (_status) {
            out += " (" + std::to_string(_status) + ")";
        }
        return string(out);
    }

    bool operator==(const error& a, const error& b) noexcept {
        return a._code == b._code && a._message == b._message && a._status == b._status && a._resource == b._resource && a._request_id == b._request_id
            && a._transport.has_value() == b._transport.has_value() && (!a._transport || a._transport->code() == b._transport->code());
    }

    string to_string(checksum c) {
        switch (c) {
            case checksum::crc32: return string("CRC32");
            case checksum::crc32c: return string("CRC32C");
            case checksum::crc64nvme: return string("CRC64NVME");
            case checksum::sha1: return string("SHA1");
            case checksum::sha256: return string("SHA256");
            default: return string();
        }
    }

    namespace detail {
        void Checksummer::update(span<const byte> d) noexcept {
            switch (kind) {
                case checksum::crc32: c32.update(d); break;
                case checksum::crc32c: c32c.update(d); break;
                case checksum::crc64nvme: c64.update(d); break;
                case checksum::sha1: s1.update(d); break;
                case checksum::sha256: s256.update(d); break;
                default: break;
            }
        }

        auto Checksummer::raw() const -> std::string {
            auto bytes = [](const auto& a) { return std::string(reinterpret_cast<const char*>(a.data()), a.size()); };
            switch (kind) {
                case checksum::crc32: return bytes(c32.digest());
                case checksum::crc32c: return bytes(c32c.digest());
                case checksum::crc64nvme: return bytes(c64.digest());
                case checksum::sha1: return bytes(s1.value());
                case checksum::sha256: return bytes(s256.value());
                default: return std::string();
            }
        }

        auto Checksummer::base64() const -> std::string {
            std::string r = raw();
            return std::string(encoding::base64::standard.encode(span<const byte>(reinterpret_cast<const byte*>(r.data()), r.size())).as_string_view());
        }

        void XmlOut::open(std::string_view tag, bool ns) {
            s += '<';
            s += tag;
            if (ns) {
                s += " xmlns=\"";
                s += Ns;
                s += '"';
            }
            s += '>';
        }

        void XmlOut::close(std::string_view tag) {
            s += "</";
            s += tag;
            s += '>';
        }

        void XmlOut::leaf(std::string_view tag, std::string_view value) {
            open(tag);
            xml_escape(s, value);
            close(tag);
        }
    }
}
