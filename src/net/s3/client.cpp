//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/s3/client.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/checked.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/io/file.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/functions.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/stream.h>
#include <sgcl/net/error.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response.h>
#include <sgcl/net/s3/types.h>
#include <sgcl/net/sigv4.h>
#include <sgcl/net/url.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/layout.h>
#include <src/core/detail/counted_memory.h>
#include <src/crypto/detail/key_gate.h>

#include <sgcl/net/s3/client.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/md5.h>
#include <sgcl/encoding/mime.h>
#include <sgcl/encoding/xml.h>
#include <src/net/detail/mail_auth.h>
#include <src/net/s3/types_state.h>
#include <src/net/s3/client_state.h>
#include <src/net/http/detail/client_use.h>
#include <src/net/sigv4_state.h>
#include <sgcl/io/detail/tables.h>   // reads_through_async: SummingReader's answer for its stream
#include <algorithm>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::net::s3 {
    auto object::info() const noexcept -> const object_info& {
        return _s->info;
    }

    auto object::body() const noexcept -> io::reader {
        return _s->body;
    }

    auto object::content_range() const noexcept -> optional<pair<uint64_t, uint64_t>> {
        return _s->range;
    }

    void object::close() const {
        _s->res.close();
    }

    auto object::_co_bytes(tracked_ptr<detail::ObjectState> s) noexcept -> async::task<expected<vector<byte>, error>> {
        if (s->checked) {
            auto b = co_await io::async_read_all(s->body);
            if (!b) {
                co_return unexpected(error(b.error()));
            }
            co_return std::move(*b);
        }
        auto b = co_await s->res.async_bytes();
        if (!b) {
            co_return unexpected(error(b.error()));
        }
        co_return std::move(*b);
    }

    auto object::_co_text(tracked_ptr<detail::ObjectState> s) noexcept -> async::task<expected<string, error>> {
        if (s->checked) {
            auto b = co_await _co_bytes(s);
            if (!b) {
                co_return unexpected(b.error());
            }
            co_return string(std::string_view(reinterpret_cast<const char*>(b->data()), b->size()));
        }
        auto b = co_await s->res.async_text();
        if (!b) {
            co_return unexpected(error(b.error()));
        }
        co_return std::move(*b);
    }

    namespace detail {
        constinit std::atomic<void (*)(const char*)> upload_opened_test_hook{nullptr};

        auto MemoryReader::read(span<byte> out) noexcept -> expected<size_t, io::error> {
            size_t n = std::min(out.size(), _s->data.size() - _s->at);
            if (n) {
                copy_bytes(out.data(), _s->data.data() + _s->at, n);
            }
            _s->at += n;
            return n;
        }

        // What a read of the stream gave into out, summed, and the check at
        // the stream's end: the read's result
        static expected<size_t, io::error> summed(SummingState& s, span<const byte> out, const expected<size_t, io::error>& n) {
            if (!n) {
                return unexpected(n.error());
            }
            s.sum.update(out.first(*n));
            if (*n == 0 && !out.empty() && s.verify && !s.ended) {
                s.ended = true;
                if (s.sum.raw() != s.want) {
                    return unexpected(io::error(error_code(EBADMSG, std::system_category()), "s3",
                                                string("the body's " + std::string(to_string(s.sum.kind).as_string_view()) + " checksum does not match the object's")));
                }
            }
            return *n;
        }

        async::task<expected<size_t, io::error>> summing_read(tracked_ptr<SummingState> s, slice<byte> out) noexcept {
            auto n = co_await s->in.async_read(out);
            co_return summed(*s, out, n);
        }

        auto SummingReader::read(span<byte> out) -> expected<size_t, io::error> {
            auto n = _s->in.read(out);
            return summed(*_s, out, n);
        }

        bool SummingReader::_reads_through_async(size_t request) const noexcept {
            return io::detail::reads_through_async(_s->in, request);
        }

        void checksum_fields(vector<pair<string, string>>& f, checksum alg, const slice<const byte>& data) {
            if (alg == checksum::none) {
                return;
            }
            Checksummer sum(alg);
            sum.update(data);
            f.push_back({string(checksum_field(alg)), string(sum.base64())});
            f.push_back({string("x-amz-sdk-checksum-algorithm"), to_string(alg)});
        }

        void checksum_of(object_info& o, const net::http::response& r) {
            for (auto f : r.headers()) {   // one pass over the fields, no name made per algorithm
                std::string_view n = f.first.as_string_view();
                if (n.size() > 15 && mail_iequal(n.substr(0, 15), "x-amz-checksum-")) {
                    checksum c = checksum_named(n.substr(15));
                    if (c != checksum::none && !f.second.empty()) {
                        o.checksum_algorithm = c;
                        o.checksum = f.second;
                    }
                }
            }
        }

        void add_query(std::string& q, std::string_view name, std::string_view value, bool always) {
            if (value.empty() && !always) {
                return;
            }
            if (!q.empty()) {
                q += '&';
            }
            sigv4::detail::uri_encode(q, name, false);
            q += '=';
            sigv4::detail::uri_encode(q, value, false);
        }

        std::string url_of(const ClientState& s, std::string_view bucket, std::string_view key, std::string_view query) {
            const bool in_path = s.path_style || !valid_bucket(bucket);
            std::string u(s.scheme.as_string_view());
            u += "://";
            if (!bucket.empty() && !in_path) {
                u += bucket;
                u += '.';
            }
            u += s.host.as_string_view();
            u += s.base.as_string_view();
            u += '/';
            if (!bucket.empty() && in_path) {
                u += bucket;
                if (!key.empty()) {
                    u += '/';
                }
            }
            u += key_path(key);
            if (!query.empty()) {
                u += '?';
                u += query;
            }
            return u;
        }

        string code_of_status(int st) {
            switch (st) {
                case 301: return string("PermanentRedirect");
                case 304: return string("NotModified");
                case 400: return string("BadRequest");
                case 403: return string("AccessDenied");
                case 404: return string("NotFound");
                case 405: return string("MethodNotAllowed");
                case 409: return string("Conflict");
                case 412: return string("PreconditionFailed");
                case 416: return string("InvalidRange");
                case 500: return string("InternalError");
                case 501: return string("NotImplemented");
                case 503: return string("SlowDown");
            }
            return string("HTTP" + std::to_string(st));
        }

        bool bucket_in_url(std::string_view b) noexcept {
            size_t bad = 0;
            for (char ch : b) {
                const auto u = uint8_t(ch);
                bad += !((u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9') || u == '.' || u == '-' || u == '_');
            }
            return !b.empty() && b.size() <= 255 && bad == 0 && b != "." && b != "..";
        }

        bool retryable(const error& e) noexcept {
            if (e.transport()) {
                return e.transport()->code() != net::errc::invalid_url;   // a URL that does not parse never will
            }
            std::string_view c = e.code().as_string_view();
            return e.status() == 500 || e.status() == 502 || e.status() == 503 || e.status() == 504 || c == "SlowDown" || c == "RequestTimeout" || c == "InternalError";
        }

        // A request of the call signed (SigV4, or aws-chunked with its
        // writer) under a use of the credentials, in a plain frame of its
        // own: the use never spans a co_await. False when the client is
        // closed (close(), DESIGN 1101): nothing signed
        SGCL_NOINLINE bool sign_call(ClientState& s, const Call& c, net::http::request& req, bool https) {
            const crypto::detail::KeyUse<ClientState> use(s);
            if (!use) {
                return false;
            }
            sigv4::options so;
            so.region = s.region;
            so.service = string("s3");
            so.time = time::now();
            switch (c.body) {
                case Call::Body::none:
                    if (c.method == "PUT" || c.method == "POST") {
                        req.set_header("Content-Length", "0");
                    }
                    sigv4::sign(req, s.creds, so);
                    break;
                case Call::Body::bytes:
                    net::http::detail::RequestAccess::set_body(req, c.bytes);   // the slice as it is: no copy, every attempt (DESIGN 1007)
                    sigv4::sign(req, s.creds, so);
                    break;
                case Call::Body::stream:
                    if (c.trailer != checksum::none) {
                        // aws-chunked with the checksum in its trailer: unsigned
                        // chunks over https, signed over plain http
                        tracked_ptr sum = make_tracked<SummingState>();
                        sum->in = c.stream;
                        sum->sum = Checksummer(c.trailer);
                        std::string field = checksum_field(c.trailer);
                        vector<pair<string, string>> shape = {{string(field), string(std::string(checksum_base64_size(c.trailer), 'A'))}};
                        const uint64_t length = sigv4::chunked_length(c.length, 64 * 1024, shape, !https);
                        req.set_header("X-Amz-Content-Sha256", string(https ? sigv4::streaming_unsigned_trailer_payload_hash : sigv4::streaming_trailer_payload_hash));
                        req.set_header("Content-Encoding", "aws-chunked");
                        req.set_header("X-Amz-Decoded-Content-Length", string(std::to_string(c.length)));
                        req.set_header("x-amz-trailer", string(field));
                        req.set_header("x-amz-sdk-checksum-algorithm", to_string(c.trailer));
                        req.set_header("Content-Length", string(std::to_string(length)));
                        sigv4::sign(req, s.creds, so);
                        auto seed = https ? string() : sigv4::signature_of(req);
                        req.headers().erase("Content-Length");
                        auto trailers = [sum, field]() {
                            return vector<pair<string, string>>{{string(field), string(sum->sum.base64())}};
                        };
                        req.set_body(sigv4::chunked_writer(io::reader(SummingReader(sum)), seed, s.creds, so, 64 * 1024, trailers), length);
                    } else if (https) {
                        so.unsigned_payload = true;
                        req.set_body(c.stream, c.length);
                        sigv4::sign(req, s.creds, so);
                    } else {
                        // plain http: the body signed chunk by chunk (aws-chunked)
                        req.set_header("X-Amz-Content-Sha256", string(sigv4::streaming_payload_hash));
                        req.set_header("Content-Encoding", "aws-chunked");
                        req.set_header("X-Amz-Decoded-Content-Length", string(std::to_string(c.length)));
                        req.set_header("Content-Length", string(std::to_string(sigv4::chunked_length(c.length))));
                        sigv4::sign(req, s.creds, so);
                        auto seed = sigv4::signature_of(req);
                        req.headers().erase("Content-Length");
                        req.set_body(sigv4::chunked_writer(c.stream, seed, s.creds, so), sigv4::chunked_length(c.length));
                    }
                    break;
            }
            return true;
        }

        // rules-lint: ok the program's call, held for the call it awaits (its query, which may carry a service's marker, taken counted on entry)
        async::task<expected<net::http::response, error>> send(tracked_ptr<ClientState> s, Call c) noexcept {
            // the bucket checked for every call here, before its URL is made
            // of it (bucket_in_url): a bucket of a "/", "?", "@" or ":" would
            // name another host or path ("evil.com/x?" before the endpoint's
            // host), signed for it and sent there with the body; an empty one
            // would make a call of the bucket one of the service. Only the
            // list of buckets names none
            if (!c.service && !bucket_in_url(c.bucket.as_string_view())) {
                co_return unexpected(bad_bucket_in_url(c.bucket.as_string_view()));
            }
            const bool replayable = c.body != Call::Body::stream;
            const bool https = s->scheme.as_string_view() == "https";
            // the query, kept for every attempt across the answer's wait, may
            // carry the service's marker of a listing's page before (list,
            // list_parts, list_uploads): counted, at its size, and the call's
            // block given back before the first wait (RULES 3.6 e, DESIGN 1433)
            const sgcl::detail::CountedString query(c.query.data(), c.query.size());
            std::string().swap(c.query);
            for (int attempt = 0;; ++attempt) {
                // the URL made of it a temporary of the request's, its own text managed
                net::http::request req(string(c.method), string(url_of(*s, c.bucket.as_string_view(), c.key.as_string_view(), std::string_view(query))));
                for (auto& f : c.fields) {
                    req.set_header(f.first, f.second);
                }
                for (auto& f : c.secret_fields) {
                    req.set_secret_header(f.first, f.second);   // each value copied into the request's own secret
                }
                // the library's own request: its secret fields (the SSE-C
                // keys, sign's session token) zeroed once it went, whatever
                // came of it, not left to the request's sweep
                auto forget = [&] {
                    net::http::detail::RequestAccess::forget_secrets(req);
                };
                if (!sign_call(*s, c, req, https)) {
                    forget();
                    co_return unexpected(error(io::error(io::errc::closed, "s3", string("the client is closed"))));
                }
                auto sent = net::http::detail::send_with(s->cfg, net::http::detail::ClientAccess::pool(s->http), req);
                if (!sent) {
                    forget();
                    co_return unexpected(error(io::error(io::errc::closed, "s3", string("the client is closed"))));
                }
                auto res = co_await std::move(*sent);
                forget();
                error failed;
                if (!res) {
                    failed = error(res.error());
                } else if (res->ok()) {
                    co_return std::move(*res);
                } else {
                    const int st = res->status();
                    // rules-lint: ok the program's request body, held for the call it awaits
                    std::string body;
                    if (c.method != "HEAD") {
                        auto text = co_await io::async_read_all(io::limit_reader(res->body(), 64 * 1024));
                        if (text) {
                            body.assign(reinterpret_cast<const char*>(text->data()), text->size());
                        }
                    }
                    res->close();
                    if (auto e = error_of(body, st)) {
                        failed = *e;
                    } else {
                        failed = error(code_of_status(st), string(), st, string(key_path(c.key.as_string_view())), res->header("x-amz-request-id"));
                    }
                }
                if (attempt >= s->retries || !replayable || !retryable(failed)) {
                    co_return unexpected(failed);
                }
                uint64_t r = 0;
                crypto::random::fill(span<byte>(reinterpret_cast<byte*>(&r), sizeof r));
                int64_t base = int64_t(100) << std::min(attempt, 8);
                co_await async::sleep(std::chrono::milliseconds(base / 2 + int64_t(r % uint64_t(base))));
            }
        }

        object_info info_of(const net::http::response& r, std::string_view key) {
            object_info o;
            o.key = string(key);
            const auto& h = r.headers();
            if (auto n = r.content_length()) {
                o.size = *n;
            }
            o.etag = string(unquoted(h.get("ETag").as_string_view()));
            if (auto t = h.date("Last-Modified")) {
                o.last_modified = *t;
            }
            o.content_type = h.get("Content-Type");
            o.version_id = h.get("x-amz-version-id");
            if (o.version_id.as_string_view() == "null") {
                o.version_id = string();
            }
            o.delete_marker = h.get("x-amz-delete-marker").as_string_view() == "true";
            o.cache_control = h.get("Cache-Control");
            o.content_disposition = h.get("Content-Disposition");
            o.content_encoding = h.get("Content-Encoding");
            o.storage_class = h.get("x-amz-storage-class");
            checksum_of(o, r);
            for (auto f : h) {
                std::string n = sigv4::detail::lowered(f.first.as_string_view());
                if (meta_field(n)) {
                    o.metadata.push_back({string(n.substr(11)), f.second});
                }
            }
            return o;
        }

        void get_fields(Call& c, const get_options& o) {
            vector<pair<string, string>>& f = c.fields;
            if (o.range) {
                std::string r = "bytes=" + std::to_string(o.range->first) + "-";
                if (o.range->last) {
                    r += std::to_string(*o.range->last);
                }
                f.push_back({string("Range"), string(r)});
            }
            if (!o.if_match.empty()) {
                f.push_back({string("If-Match"), string(etag_quoted(unquoted(o.if_match.as_string_view())))});
            }
            if (!o.if_none_match.empty()) {
                f.push_back({string("If-None-Match"), o.if_none_match.as_string_view() == "*" ? o.if_none_match : string(etag_quoted(unquoted(o.if_none_match.as_string_view())))});
            }
            if (o.if_modified_since) {
                f.push_back({string("If-Modified-Since"), o.if_modified_since->format(time::http)});
            }
            if (o.if_unmodified_since) {
                f.push_back({string("If-Unmodified-Since"), o.if_unmodified_since->format(time::http)});
            }
            if (o.sse_customer) {
                sse_customer_fields(f, c.secret_fields, *o.sse_customer);
            }
            if (o.verify_checksum) {
                f.push_back({string("x-amz-checksum-mode"), string("ENABLED")});
            }
        }

        void put_fields(Call& c, std::string_view key, const put_options& o, bool content) {
            vector<pair<string, string>>& f = c.fields;
            if (content) {
                string type = o.content_type;
                if (type.empty()) {
                    type = encoding::mime::type_by_extension(string(key));
                    if (type.empty()) {
                        type = string("application/octet-stream");
                    }
                }
                f.push_back({string("Content-Type"), type});
            }
            for (auto& m : o.metadata) {
                f.push_back({string::concat("x-amz-meta-", m.first), m.second});
            }
            if (!o.cache_control.empty()) {
                f.push_back({string("Cache-Control"), o.cache_control});
            }
            if (!o.content_disposition.empty()) {
                f.push_back({string("Content-Disposition"), o.content_disposition});
            }
            if (!o.content_encoding.empty()) {
                f.push_back({string("Content-Encoding"), o.content_encoding});
            }
            if (o.server_side == sse::s3) {
                f.push_back({string("x-amz-server-side-encryption"), string("AES256")});
            }
            if (o.sse_customer) {
                sse_customer_fields(f, c.secret_fields, *o.sse_customer);
            }
        }

        void condition_fields(vector<pair<string, string>>& f, const put_options& o) {
            if (!o.if_none_match.empty()) {
                f.push_back({string("If-None-Match"), o.if_none_match.as_string_view() == "*" ? o.if_none_match : string(etag_quoted(unquoted(o.if_none_match.as_string_view())))});
            }
            if (!o.if_match.empty()) {
                f.push_back({string("If-Match"), string(etag_quoted(unquoted(o.if_match.as_string_view())))});
            }
        }

        async::task<expected<std::string, error>> read_body(net::http::response r) noexcept {
            auto t = co_await r.async_text();
            if (!t) {
                co_return unexpected(error(t.error()));
            }
            co_return std::string(t->as_string_view());
        }

        async::task<expected<vector<string>, error>> co_buckets(tracked_ptr<ClientState> s) noexcept {
            Call c;
            c.method = "GET";
            c.service = true;
            auto res = co_await send(s, std::move(c));
            if (!res) {
                co_return unexpected(res.error());
            }
            auto body = co_await read_body(*res);
            if (!body) {
                co_return unexpected(body.error());
            }
            auto doc = encoding::xml::parse(string(*body), {.keep_whitespace = true});
            if (!doc) {
                co_return unexpected(error(string("MalformedXML"), string("ListAllMyBucketsResult that is not XML"), 0));
            }
            vector<string> out;
            for (auto b : doc->child("Buckets").children("Bucket")) {
                out.push_back(string(text_of(b, "Name")));
            }
            co_return out;
        }

        // rules-lint: ok the program's call, held for the call it awaits
        async::task<expected<void, error>> co_simple(tracked_ptr<ClientState> s, Call c) noexcept {
            auto res = co_await send(s, std::move(c));
            if (!res) {
                co_return unexpected(res.error());
            }
            res->close();
            co_return expected<void, error>();
        }

        async::task<expected<void, error>> co_create_bucket(tracked_ptr<ClientState> s, string bucket) noexcept {
            if (!valid_bucket(bucket.as_string_view())) {
                co_return unexpected(bad_bucket(bucket.as_string_view()));
            }
            Call c;
            c.method = "PUT";
            c.bucket = bucket;
            if (s->region.as_string_view() != "us-east-1") {
                XmlOut x;
                x.open("CreateBucketConfiguration", true);
                x.leaf("LocationConstraint", s->region.as_string_view());
                x.close("CreateBucketConfiguration");
                c.body = Call::Body::bytes;
                c.bytes = slice<const byte>(string(x.s));
                c.fields.push_back({string("Content-Type"), string("application/xml")});
            }
            co_return co_await co_simple(s, std::move(c));
        }

        async::task<expected<bool, error>> co_bucket_exists(tracked_ptr<ClientState> s, string bucket) noexcept {
            Call c;
            c.method = "HEAD";
            c.bucket = bucket;
            auto res = co_await send(s, std::move(c));
            if (res) {
                res->close();
                co_return true;
            }
            if (res.error().status() == 404) {
                co_return false;
            }
            co_return unexpected(res.error());
        }

        async::task<expected<void, error>> co_set_versioning(tracked_ptr<ClientState> s, string bucket, bool enabled) noexcept {
            // rules-lint: ok the program's configuration, as XML, held for the call it awaits
            XmlOut x;
            x.open("VersioningConfiguration", true);
            x.leaf("Status", enabled ? "Enabled" : "Suspended");
            x.close("VersioningConfiguration");
            Call c;
            c.method = "PUT";
            c.bucket = bucket;
            c.query = "versioning=";
            c.body = Call::Body::bytes;
            c.bytes = slice<const byte>(string(x.s));
            c.fields.push_back({string("Content-Type"), string("application/xml")});
            co_return co_await co_simple(s, std::move(c));
        }

        async::task<expected<void, error>> co_set_lifecycle(tracked_ptr<ClientState> s, string bucket, vector<lifecycle_rule> rules) noexcept {
            Call c;
            c.bucket = bucket;
            c.query = "lifecycle=";
            if (rules.empty()) {
                c.method = "DELETE";
                co_return co_await co_simple(s, std::move(c));
            }
            // rules-lint: ok the program's rules, as XML, held for the call it awaits
            std::string x = lifecycle_xml(rules);
            c.method = "PUT";
            c.body = Call::Body::bytes;
            c.bytes = slice<const byte>(string(x));
            c.fields.push_back({string("Content-Type"), string("application/xml")});
            c.fields.push_back({string("Content-MD5"), content_md5(c.bytes)});
            co_return co_await co_simple(s, std::move(c));
        }

        async::task<expected<vector<lifecycle_rule>, error>> co_lifecycle(tracked_ptr<ClientState> s, string bucket) noexcept {
            Call c;
            c.method = "GET";
            c.bucket = bucket;
            c.query = "lifecycle=";
            auto res = co_await send(s, std::move(c));
            if (!res) {
                if (res.error().code().as_string_view() == "NoSuchLifecycleConfiguration") {
                    co_return vector<lifecycle_rule>();
                }
                co_return unexpected(res.error());
            }
            auto body = co_await read_body(*res);
            if (!body) {
                co_return unexpected(body.error());
            }
            co_return lifecycle_of(*body);
        }

        async::task<expected<object, error>> co_get(tracked_ptr<ClientState> s, string bucket, string key, get_options o) noexcept {
            if (!valid_key(key.as_string_view())) {
                co_return unexpected(bad_key(key.as_string_view()));
            }
            Call c;
            c.method = "GET";
            c.bucket = bucket;
            c.key = key;
            add_query(c.query, "versionId", o.version_id.as_string_view());
            if (o.part_number > 0) {
                add_query(c.query, "partNumber", std::to_string(o.part_number));
            }
            get_fields(c, o);
            auto res = co_await send(s, std::move(c));
            if (!res) {
                co_return unexpected(res.error());
            }
            tracked_ptr st = make_tracked<ObjectState>(*res);
            st->info = info_of(*res, key.as_string_view());
            // the checksum of the whole object checked at the body's end (a
            // composite one, of the parts' checksums, cannot be)
            if (o.verify_checksum && (res->status() == 200 || o.part_number > 0) && st->info.checksum_algorithm != checksum::none && st->info.checksum.as_string_view().find('-') == std::string_view::npos) {
                std::string want = checksum_raw(st->info.checksum_algorithm, st->info.checksum.as_string_view());
                if (!want.empty()) {
                    tracked_ptr v = make_tracked<SummingState>();
                    v->in = res->body();
                    v->sum = Checksummer(st->info.checksum_algorithm);
                    v->want = want;
                    v->verify = true;
                    st->body = io::reader(SummingReader(v));
                    st->checked = true;
                }
            }
            // Content-Range: bytes first-last/total
            std::string_view cr = res->header("Content-Range").as_string_view();
            if (res->status() == 206 && cr.substr(0, 6) == "bytes ") {
                size_t dash = cr.find('-'), slash = cr.find('/');
                if (dash != std::string_view::npos && slash != std::string_view::npos && dash < slash) {
                    uint64_t a = std::strtoull(std::string(cr.substr(6, dash - 6)).c_str(), nullptr, 10);
                    uint64_t b = std::strtoull(std::string(cr.substr(dash + 1, slash - dash - 1)).c_str(), nullptr, 10);
                    st->range = pair<uint64_t, uint64_t>(a, b);
                    if (cr.substr(slash + 1) != "*") {
                        st->info.size = std::strtoull(std::string(cr.substr(slash + 1)).c_str(), nullptr, 10);
                    }
                }
            }
            co_return ObjectAccess::make(st);
        }

        async::task<expected<object_info, error>> co_head(tracked_ptr<ClientState> s, string bucket, string key, get_options o) noexcept {
            if (!valid_key(key.as_string_view())) {
                co_return unexpected(bad_key(key.as_string_view()));
            }
            Call c;
            c.method = "HEAD";
            c.bucket = bucket;
            c.key = key;
            add_query(c.query, "versionId", o.version_id.as_string_view());
            if (o.part_number > 0) {
                add_query(c.query, "partNumber", std::to_string(o.part_number));
            }
            get_fields(c, o);
            auto res = co_await send(s, std::move(c));
            if (!res) {
                if (res.error().status() == 404 && res.error().code().as_string_view() == "NotFound") {
                    co_return unexpected(error(string("NoSuchKey"), string("The specified key does not exist."), 404, key, res.error().request_id()));
                }
                co_return unexpected(res.error());
            }
            res->close();
            co_return info_of(*res, key.as_string_view());
        }

        async::task<expected<uint64_t, error>> co_download(tracked_ptr<ClientState> s, string bucket, string key, string path, get_options o) noexcept {
            auto obj = co_await co_get(s, bucket, key, o);
            if (!obj) {
                co_return unexpected(obj.error());
            }
            const auto& st = ObjectAccess::state(*obj);
            if (!st->checked) {
                auto n = co_await st->res.async_save(path);
                if (!n) {
                    co_return unexpected(error(n.error()));
                }
                co_return *n;
            }
            // through the checking reader: to path + ".part", renamed once the checksum holds
            // rules-lint: ok the program's path, held for the call it awaits
            std::string part = std::string(path.as_string_view()) + ".part";
            auto f = co_await io::async_create(string(part));
            if (!f) {
                co_return unexpected(error(f.error()));
            }
            uint64_t total = 0;
            vector<byte> buf;   // managed: the reads and writes are given slices with their owner (DESIGN 825)
            sgcl::detail::VectorOverwrite::resize(buf, 256 * 1024);   // only the bytes a read wrote are written
            for (;;) {
                auto n = co_await st->body.async_read(buf.as_slice());
                if (!n || (*n > 0 && !co_await f->async_write(buf.as_slice(0, *n)))) {
                    (void)f->close();
                    (void)io::remove(string(part));
                    co_return unexpected(n ? error(string("InternalError"), string("the file could not be written"), 0) : error(n.error()));
                }
                if (*n == 0) {
                    break;
                }
                total += *n;
            }
            (void)f->close();
            auto r = co_await io::async_rename(string(part), path);
            if (!r) {
                (void)io::remove(string(part));
                co_return unexpected(error(r.error()));
            }
            co_return total;
        }

        object_info put_answer(const net::http::response& r, std::string_view key, uint64_t size) {
            object_info o;
            o.key = string(key);
            o.size = size;
            o.etag = string(unquoted(r.header("ETag").as_string_view()));
            o.version_id = r.header("x-amz-version-id");
            if (o.version_id.as_string_view() == "null") {
                o.version_id = string();
            }
            o.last_modified = time::now();
            checksum_of(o, r);
            return o;
        }

        async::task<expected<object_info, error>> co_put_bytes(tracked_ptr<ClientState> s, string bucket, string key, slice<const byte> data, put_options o) noexcept {
            if (!valid_key(key.as_string_view())) {
                co_return unexpected(bad_key(key.as_string_view()));
            }
            Call c;
            c.method = "PUT";
            c.bucket = bucket;
            c.key = key;
            put_fields(c, key.as_string_view(), o);
            condition_fields(c.fields, o);
            body_integrity(c.fields, s->sum, data);
            const uint64_t size = data.size();
            c.body = Call::Body::bytes;
            c.bytes = std::move(data);
            auto res = co_await send(s, std::move(c));
            if (!res) {
                co_return unexpected(res.error());
            }
            res->close();
            co_return put_answer(*res, key.as_string_view(), size);
        }

        async::task<expected<string, error>> co_create_multipart(tracked_ptr<ClientState> s, string bucket, string key, put_options o) noexcept {
            if (!valid_key(key.as_string_view())) {
                co_return unexpected(bad_key(key.as_string_view()));
            }
            Call c;
            c.method = "POST";
            c.bucket = bucket;
            c.key = key;
            c.query = "uploads=";
            put_fields(c, key.as_string_view(), o);
            condition_fields(c.fields, o);
            if (s->sum != checksum::none) {
                c.fields.push_back({string("x-amz-checksum-algorithm"), to_string(s->sum)});
            }
            auto res = co_await send(s, std::move(c));
            if (!res) {
                co_return unexpected(res.error());
            }
            auto body = co_await read_body(*res);
            if (!body) {
                co_return unexpected(body.error());
            }
            auto doc = encoding::xml::parse(string(*body), {.keep_whitespace = true});
            if (!doc || exact_of(*doc, "UploadId").empty()) {
                co_return unexpected(error(string("MalformedXML"), string("InitiateMultipartUploadResult without an UploadId"), 0));
            }
            co_return string(exact_of(*doc, "UploadId"));
        }

        async::task<expected<string, error>> co_upload_part_bytes(tracked_ptr<ClientState> s, string bucket, string key, string upload_id, int number, slice<const byte> data, optional<sse_customer_key> sse_c) noexcept {
            Call c;
            c.method = "PUT";
            c.bucket = bucket;
            c.key = key;
            add_query(c.query, "partNumber", std::to_string(number));
            add_query(c.query, "uploadId", upload_id.as_string_view());
            body_integrity(c.fields, s->sum, data);
            if (sse_c) {
                sse_customer_fields(c.fields, c.secret_fields, *sse_c);
            }
            c.body = Call::Body::bytes;
            c.bytes = std::move(data);
            auto res = co_await send(s, std::move(c));
            if (!res) {
                co_return unexpected(res.error());
            }
            res->close();
            co_return string(unquoted(res->header("ETag").as_string_view()));
        }

        async::task<expected<string, error>> co_upload_part_stream(tracked_ptr<ClientState> s, string bucket, string key, string upload_id, int number, io::reader body, uint64_t length) noexcept {
            Call c;
            c.method = "PUT";
            c.bucket = bucket;
            c.key = key;
            add_query(c.query, "partNumber", std::to_string(number));
            add_query(c.query, "uploadId", upload_id.as_string_view());
            c.body = Call::Body::stream;
            c.stream = body;
            c.length = length;
            c.trailer = s->sum;
            auto res = co_await send(s, std::move(c));
            if (!res) {
                co_return unexpected(res.error());
            }
            res->close();
            co_return string(unquoted(res->header("ETag").as_string_view()));
        }

        std::string complete_xml(const vector<pair<int, string>>& parts) {
            XmlOut x;
            x.open("CompleteMultipartUpload", true);
            for (auto& p : parts) {
                x.open("Part");
                x.leaf("PartNumber", std::to_string(p.first));
                x.leaf("ETag", etag_quoted(p.second.as_string_view()));
                x.close("Part");
            }
            x.close("CompleteMultipartUpload");
            return x.s;
        }

        async::task<expected<object_info, error>> co_complete(tracked_ptr<ClientState> s, string bucket, string key, string upload_id, vector<pair<int, string>> parts, uint64_t size) noexcept {
            Call c;
            c.method = "POST";
            c.bucket = bucket;
            c.key = key;
            add_query(c.query, "uploadId", upload_id.as_string_view());
            c.body = Call::Body::bytes;
            // the parts' XML made into the body's managed string at once: its
            // ETags may be the service's (put's and copy's parts), and no plain
            // copy of it waits through the call (RULES 3.6 e, DESIGN 1433)
            c.bytes = slice<const byte>(string(complete_xml(parts)));
            c.fields.push_back({string("Content-Type"), string("application/xml")});
            auto res = co_await send(s, std::move(c));
            if (!res) {
                co_return unexpected(res.error());
            }
            auto body = co_await read_body(*res);
            if (!body) {
                co_return unexpected(body.error());
            }
            // a 200 may carry an <Error> (S3 answers before the work ends)
            if (auto e = error_of(*body, res->status())) {
                co_return unexpected(*e);
            }
            auto doc = encoding::xml::parse(string(*body), {.keep_whitespace = true});
            object_info o;
            o.key = key;
            o.size = size;
            o.etag = doc ? string(unquoted(text_of(*doc, "ETag"))) : string();
            o.version_id = res->header("x-amz-version-id");
            if (o.version_id.as_string_view() == "null") {
                o.version_id = string();
            }
            o.last_modified = time::now();
            for (checksum k : {checksum::crc32, checksum::crc32c, checksum::crc64nvme, checksum::sha1, checksum::sha256}) {
                std::string v = doc ? text_of(*doc, ("Checksum" + std::string(to_string(k).as_string_view())).c_str()) : std::string();
                if (!v.empty()) {
                    o.checksum_algorithm = k;
                    o.checksum = string(v);
                }
            }
            co_return o;
        }

        async::task<expected<void, error>> co_abort(tracked_ptr<ClientState> s, string bucket, string key, string upload_id) noexcept {
            Call c;
            c.method = "DELETE";
            c.bucket = bucket;
            c.key = key;
            add_query(c.query, "uploadId", upload_id.as_string_view());
            co_return co_await co_simple(s, std::move(c));
        }

        // The parts of a stream read into buffers of their own, or of bytes
        // in memory (in_memory) sent as pieces of `whole`, no copy
        static async::task<expected<object_info, error>> co_put_parts(tracked_ptr<ClientState> s, string bucket, string key, io::reader body, slice<const byte> whole,
                                                                      bool in_memory, put_options o) noexcept {
            const size_t part = std::max(o.part_size, size_t(5) << 20);
            const size_t window = std::max<size_t>(o.concurrency, 1);
            auto id = co_await co_create_multipart(s, bucket, key, o);
            if (!id) {
                co_return unexpected(id.error());
            }
            vector<pair<int, string>> done;
            vector<async::task<expected<string, error>>> flight;
            vector<int> numbers;
            optional<error> failed;
            uint64_t total = 0;
            size_t settled = 0;   // the parts in flight before it are awaited, in order
            // a part's buffer grows with what the body gives: 64 KiB, then
            // twice what came, never past the part (IngressReserve); after
            // a whole part the next one is whole once its first bytes come.
            // A body of 100 bytes took a zeroed part of 16 MiB, and a body
            // of whole parts one more only to find its end
            const sgcl::detail::IngressReserve r{.declared = part};
            for (int number = 1; !failed; ++number) {
                vector<byte> buf;
                slice<const byte> piece;
                size_t got = 0;
                if (in_memory) {
                    got = std::min(part, whole.size() - size_t(total));
                    piece = whole.subslice(size_t(total), got);
                } else {
                    sgcl::detail::VectorOverwrite::resize(buf, r.initial());   // each byte read before it is sent (resize(got) below)
                }
                while (!in_memory && got < part) {
                    if (got == buf.size()) {
                        sgcl::detail::VectorOverwrite::resize(buf, number > 1 ? part : r.next(got));
                    }
                    auto n = co_await body.async_read(buf.as_slice(got, buf.size() - got));
                    if (!n) {
                        failed = error(n.error());
                        break;
                    }
                    if (*n == 0) {
                        break;
                    }
                    got += *n;
                }
                if (failed || (got == 0 && number > 1)) {
                    break;
                }
                if (number > 10000) {
                    failed = error(string("EntityTooLarge"), string("more than 10000 parts: a larger part_size"), 0);
                    break;
                }
                if (!in_memory) {
                    buf.resize(got);
                    piece = buf.as_slice();
                }
                total += got;
                auto t = co_upload_part_bytes(s, bucket, key, *id, number, std::move(piece), o.sse_customer);
                (void)t.spawn();
                flight.push_back(std::move(t));
                numbers.push_back(number);
                while (flight.size() - settled >= window) {
                    auto r = co_await std::move(flight[settled]);
                    if (!r) {
                        failed = r.error();
                    } else {
                        done.push_back({numbers[settled], *r});
                    }
                    ++settled;
                }
                if (got < part) {
                    break;
                }
            }
            for (; settled < flight.size(); ++settled) {
                auto r = co_await std::move(flight[settled]);
                if (!r) {
                    if (!failed) {
                        failed = r.error();
                    }
                } else {
                    done.push_back({numbers[settled], *r});
                }
            }
            if (failed) {
                (void)co_await co_abort(s, bucket, key, *id);
                co_return unexpected(*failed);
            }
            std::sort(done.begin(), done.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
            co_return co_await co_complete(s, bucket, key, *id, std::move(done), total);
        }

        async::task<expected<object_info, error>> co_put_multipart(tracked_ptr<ClientState> s, string bucket, string key, io::reader body, put_options o) noexcept {
            return co_put_parts(std::move(s), std::move(bucket), std::move(key), std::move(body), slice<const byte>(), false, std::move(o));
        }

        async::task<expected<object_info, error>> co_put_stream(tracked_ptr<ClientState> s, string bucket, string key, io::reader body, optional<uint64_t> length, put_options o) noexcept {
            if (!valid_key(key.as_string_view())) {
                co_return unexpected(bad_key(key.as_string_view()));
            }
            const size_t part = std::max(o.part_size, size_t(5) << 20);
            if (!length || *length > part) {
                co_return co_await co_put_multipart(s, bucket, key, body, o);
            }
            Call c;
            c.method = "PUT";
            c.bucket = bucket;
            c.key = key;
            put_fields(c, key.as_string_view(), o);
            condition_fields(c.fields, o);
            c.body = Call::Body::stream;
            c.stream = body;
            c.length = *length;
            c.trailer = s->sum;
            auto res = co_await send(s, std::move(c));
            if (!res) {
                co_return unexpected(res.error());
            }
            res->close();
            co_return put_answer(*res, key.as_string_view(), *length);
        }

        async::task<expected<object_info, error>> co_upload(tracked_ptr<ClientState> s, string bucket, string key, string path, put_options o) noexcept {
            // the names checked before the file is opened
            if (!bucket_in_url(bucket.as_string_view())) {
                co_return unexpected(bad_bucket_in_url(bucket.as_string_view()));
            }
            if (!valid_key(key.as_string_view())) {
                co_return unexpected(bad_key(key.as_string_view()));
            }
            auto f = co_await io::async_open(path);
            if (!f) {
                co_return unexpected(error(f.error()));
            }
            if (auto hook = upload_opened_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                hook(std::string(path.as_string_view()).c_str());
            }
            // The file closed on every way out once it is open: a failed
            // stat, the put's answer or its error (a connection's error or a
            // timeout ending it early; the reader it is given closes
            // nothing), never left to the collector (RULES 3.13; DESIGN 1082 J)
            auto st = co_await io::async_stat(path);
            if (!st) {
                (void)f->close();
                co_return unexpected(error(st.error()));
            }
            if (o.content_type.empty()) {
                o.content_type = encoding::mime::type_by_extension(path);
            }
            auto r = co_await co_put_stream(s, bucket, key, io::reader(*f), uint64_t(st->size), o);
            (void)f->close();
            co_return r;
        }

        async::task<expected<void, error>> co_remove(tracked_ptr<ClientState> s, string bucket, string key, string version) noexcept {
            if (!valid_key(key.as_string_view())) {
                co_return unexpected(bad_key(key.as_string_view()));
            }
            Call c;
            c.method = "DELETE";
            c.bucket = bucket;
            c.key = key;
            add_query(c.query, "versionId", version.as_string_view());
            co_return co_await co_simple(s, std::move(c));
        }

        async::task<expected<vector<error>, error>> co_remove_many(tracked_ptr<ClientState> s, string bucket, vector<string> keys) noexcept {
            vector<error> failed;
            for (size_t at = 0; at < keys.size(); at += 1000) {
                // rules-lint: ok the program's keys, as XML, held for the call it awaits
                XmlOut x;
                x.open("Delete", true);
                x.leaf("Quiet", "true");
                for (size_t i = at; i < std::min(keys.size(), at + 1000); ++i) {
                    x.open("Object");
                    x.leaf("Key", keys[i].as_string_view());
                    x.close("Object");
                }
                x.close("Delete");
                Call c;
                c.method = "POST";
                c.bucket = bucket;
                c.query = "delete=";
                c.body = Call::Body::bytes;
                c.bytes = slice<const byte>(string(x.s));
                c.fields.push_back({string("Content-Type"), string("application/xml")});
                c.fields.push_back({string("Content-MD5"), content_md5(c.bytes)});
                auto res = co_await send(s, std::move(c));
                if (!res) {
                    co_return unexpected(res.error());
                }
                auto body = co_await read_body(*res);
                if (!body) {
                    co_return unexpected(body.error());
                }
                auto doc = encoding::xml::parse(string(*body), {.keep_whitespace = true});
                if (!doc) {
                    co_return unexpected(error(string("MalformedXML"), string("DeleteResult that is not XML"), 0));
                }
                for (auto e : doc->children("Error")) {
                    failed.push_back(error(string(text_of(e, "Code")), string(text_of(e, "Message")), 0, string(exact_of(e, "Key")), string()));
                }
            }
            co_return failed;
        }

        std::string copy_source(std::string_view bucket, std::string_view key, std::string_view version) {
            std::string out = "/";
            out += bucket;
            out += '/';
            out += key_path(key);
            if (!version.empty()) {
                out += "?versionId=";
                sigv4::detail::uri_encode(out, version, false);
            }
            return out;
        }

        async::task<expected<object_info, error>> co_copy(tracked_ptr<ClientState> s, string from_bucket, string from_key, string to_bucket, string to_key, put_options o) noexcept {
            if (!valid_key(from_key.as_string_view()) || !valid_key(to_key.as_string_view())) {
                co_return unexpected(bad_key(valid_key(from_key.as_string_view()) ? to_key.as_string_view() : from_key.as_string_view()));
            }
            // both buckets before the source is asked for (send checks each
            // request's own, the source's goes in x-amz-copy-source too)
            if (!bucket_in_url(from_bucket.as_string_view()) || !bucket_in_url(to_bucket.as_string_view())) {
                co_return unexpected(bad_bucket_in_url(bucket_in_url(from_bucket.as_string_view()) ? to_bucket.as_string_view() : from_bucket.as_string_view()));
            }
            const bool replace = !o.content_type.empty() || !o.metadata.empty() || !o.cache_control.empty() || !o.content_disposition.empty() || !o.content_encoding.empty();
            // past 5 GB a copy goes in parts (UploadPartCopy)
            get_options ho;
            ho.sse_customer = o.sse_customer;
            auto src = co_await co_head(s, from_bucket, from_key, ho);
            if (!src) {
                co_return unexpected(src.error());
            }
            const uint64_t limit = uint64_t(5) << 30;
            if (src->size > limit) {
                put_options mo = o;
                if (!replace) {
                    mo.content_type = src->content_type;
                    mo.metadata = src->metadata;
                    mo.cache_control = src->cache_control;
                    mo.content_disposition = src->content_disposition;
                    mo.content_encoding = src->content_encoding;
                }
                auto id = co_await co_create_multipart(s, to_bucket, to_key, mo);
                if (!id) {
                    co_return unexpected(id.error());
                }
                const uint64_t part = std::max<uint64_t>(o.part_size, uint64_t(512) << 20);
                vector<pair<int, string>> parts;
                int number = 1;
                for (uint64_t at = 0; at < src->size; at += part, ++number) {
                    Call c;
                    c.method = "PUT";
                    c.bucket = to_bucket;
                    c.key = to_key;
                    add_query(c.query, "partNumber", std::to_string(number));
                    add_query(c.query, "uploadId", id->as_string_view());
                    c.fields.push_back({string("x-amz-copy-source"), string(copy_source(from_bucket.as_string_view(), from_key.as_string_view(), src->version_id.as_string_view()))});
                    c.fields.push_back({string("x-amz-copy-source-range"), string("bytes=" + std::to_string(at) + "-" + std::to_string(std::min(src->size, at + part) - 1))});
                    auto res = co_await send(s, std::move(c));
                    if (!res) {
                        (void)co_await co_abort(s, to_bucket, to_key, *id);
                        co_return unexpected(res.error());
                    }
                    const int st = res->status();
                    auto body = co_await read_body(*res);
                    if (!body) {
                        (void)co_await co_abort(s, to_bucket, to_key, *id);
                        co_return unexpected(body.error());
                    }
                    auto doc = encoding::xml::parse(string(*body), {.keep_whitespace = true});
                    if (!doc || doc->local_name().as_string_view() != "CopyPartResult") {
                        // the error made of the service's answer before the abort's
                        // exchange, the answer let go of first (RULES 3.6 e, DESIGN 1433)
                        error failed = error_of(*body, st).value_or(error(string("MalformedXML"), string("CopyPartResult expected"), 0));
                        std::string().swap(*body);
                        (void)co_await co_abort(s, to_bucket, to_key, *id);
                        co_return unexpected(failed);
                    }
                    parts.push_back({number, string(unquoted(text_of(*doc, "ETag")))});
                }
                co_return co_await co_complete(s, to_bucket, to_key, *id, std::move(parts), src->size);
            }
            Call c;
            c.method = "PUT";
            c.bucket = to_bucket;
            c.key = to_key;
            c.fields.push_back({string("x-amz-copy-source"), string(copy_source(from_bucket.as_string_view(), from_key.as_string_view(), src->version_id.as_string_view()))});
            c.fields.push_back({string("x-amz-metadata-directive"), string(replace ? "REPLACE" : "COPY")});
            if (replace) {
                put_fields(c, to_key.as_string_view(), o);
            } else if (o.server_side == sse::s3) {
                c.fields.push_back({string("x-amz-server-side-encryption"), string("AES256")});
            }
            if (o.sse_customer) {
                if (!replace) {
                    sse_customer_fields(c.fields, c.secret_fields, *o.sse_customer);
                }
                sse_customer_fields(c.fields, c.secret_fields, *o.sse_customer, true);
            }
            auto res = co_await send(s, std::move(c));
            if (!res) {
                co_return unexpected(res.error());
            }
            auto body = co_await read_body(*res);
            if (!body) {
                co_return unexpected(body.error());
            }
            if (auto e = error_of(*body, res->status())) {
                co_return unexpected(*e);
            }
            auto doc = encoding::xml::parse(string(*body), {.keep_whitespace = true});
            object_info out;
            out.key = to_key;
            out.size = src->size;
            out.etag = doc ? string(unquoted(text_of(*doc, "ETag"))) : string();
            out.last_modified = doc ? parse_time(text_of(*doc, "LastModified")) : time::now();
            out.version_id = res->header("x-amz-version-id");
            if (out.version_id.as_string_view() == "null") {
                out.version_id = string();
            }
            co_return out;
        }

        async::task<expected<listing, error>> co_list(tracked_ptr<ClientState> s, string bucket, list_options o, bool versions) noexcept {
            listing all;
            string token = o.token;
            string version = o.version_marker;
            for (;;) {
                Call c;
                c.method = "GET";
                c.bucket = bucket;
                if (versions) {
                    add_query(c.query, "versions", "", true);
                    add_query(c.query, "key-marker", token.as_string_view());
                    add_query(c.query, "version-id-marker", version.as_string_view());
                } else {
                    add_query(c.query, "list-type", "2");
                    add_query(c.query, "continuation-token", token.as_string_view());
                    add_query(c.query, "start-after", o.start_after.as_string_view());
                }
                add_query(c.query, "prefix", o.prefix.as_string_view());
                add_query(c.query, "delimiter", o.delimiter.as_string_view());
                add_query(c.query, "max-keys", std::to_string(std::clamp<size_t>(o.max_keys, 1, 1000)));
                auto res = co_await send(s, std::move(c));
                if (!res) {
                    co_return unexpected(res.error());
                }
                auto body = co_await read_body(*res);
                if (!body) {
                    co_return unexpected(body.error());
                }
                auto page = listing_of(*body);
                if (!page) {
                    co_return unexpected(page.error());
                }
                for (auto& x : page->objects) {
                    all.objects.push_back(std::move(x));
                }
                for (auto& p : page->prefixes) {
                    all.prefixes.push_back(p);
                }
                all.truncated = page->truncated;
                all.next_token = page->next_token;
                all.next_version = page->next_version;
                if (!o.all_pages || !page->truncated || page->next_token.empty()) {
                    if (o.all_pages) {
                        all.truncated = false;
                        all.next_token = string();
                        all.next_version = string();
                    }
                    co_return all;
                }
                token = page->next_token;
                version = page->next_version;
            }
        }

        async::task<expected<vector<part_info>, error>> co_list_parts(tracked_ptr<ClientState> s, string bucket, string key, string upload_id) noexcept {
            vector<part_info> out;
            sgcl::detail::CountedString marker;   // the server's: counted, let go of once the next page's query holds it (send keeps it counted; RULES 3.6 e, DESIGN 1433)
            for (;;) {
                Call c;
                c.method = "GET";
                c.bucket = bucket;
                c.key = key;
                add_query(c.query, "uploadId", upload_id.as_string_view());
                add_query(c.query, "part-number-marker", std::string_view(marker));
                sgcl::detail::CountedString().swap(marker);   // once, in the query
                auto res = co_await send(s, std::move(c));
                if (!res) {
                    co_return unexpected(res.error());
                }
                auto body = co_await read_body(*res);
                if (!body) {
                    co_return unexpected(body.error());
                }
                auto doc = encoding::xml::parse(string(*body), {.keep_whitespace = true});
                if (!doc) {
                    co_return unexpected(error(string("MalformedXML"), string("ListPartsResult that is not XML"), 0));
                }
                for (auto p : doc->children("Part")) {
                    part_info i;
                    i.number = int(number_of(p, "PartNumber"));
                    i.etag = string(unquoted(text_of(p, "ETag")));
                    for (checksum k : {checksum::crc32, checksum::crc32c, checksum::crc64nvme, checksum::sha1, checksum::sha256}) {
                        std::string v = text_of(p, ("Checksum" + std::string(to_string(k).as_string_view())).c_str());
                        if (!v.empty()) {
                            i.checksum = string(v);
                        }
                    }
                    i.size = number_of(p, "Size");
                    i.last_modified = parse_time(text_of(p, "LastModified"));
                    out.push_back(std::move(i));
                }
                if (!flag_of(*doc, "IsTruncated")) {
                    co_return out;
                }
                marker.assign(text_of(*doc, "NextPartNumberMarker"));
                if (marker.empty()) {
                    co_return out;
                }
            }
        }

        async::task<expected<vector<upload_info>, error>> co_list_uploads(tracked_ptr<ClientState> s, string bucket, string prefix) noexcept {
            vector<upload_info> out;
            sgcl::detail::CountedString key_marker, id_marker;   // the server's: counted, let go of once the next page's query holds them (send keeps it counted; RULES 3.6 e, DESIGN 1433)
            for (;;) {
                Call c;
                c.method = "GET";
                c.bucket = bucket;
                add_query(c.query, "uploads", "", true);
                add_query(c.query, "prefix", prefix.as_string_view());
                add_query(c.query, "key-marker", std::string_view(key_marker));
                add_query(c.query, "upload-id-marker", std::string_view(id_marker));
                sgcl::detail::CountedString().swap(key_marker);   // once, in the query
                sgcl::detail::CountedString().swap(id_marker);
                auto res = co_await send(s, std::move(c));
                if (!res) {
                    co_return unexpected(res.error());
                }
                auto body = co_await read_body(*res);
                if (!body) {
                    co_return unexpected(body.error());
                }
                auto doc = encoding::xml::parse(string(*body), {.keep_whitespace = true});
                if (!doc) {
                    co_return unexpected(error(string("MalformedXML"), string("ListMultipartUploadsResult that is not XML"), 0));
                }
                for (auto u : doc->children("Upload")) {
                    out.push_back(upload_info{string(exact_of(u, "Key")), string(exact_of(u, "UploadId")), parse_time(text_of(u, "Initiated"))});
                }
                if (!flag_of(*doc, "IsTruncated")) {
                    co_return out;
                }
                key_marker.assign(exact_of(*doc, "NextKeyMarker"));
                id_marker.assign(text_of(*doc, "NextUploadIdMarker"));
                if (key_marker.empty()) {
                    co_return out;
                }
            }
        }
    }

    client::client(string_view endpoint, const options& o)
    : _s(make_tracked<detail::ClientState>()) {
        auto u = net::url::parse(endpoint);
        if (!u || (u->scheme() != "http" && u->scheme() != "https") || !u->has_host()) {
            throw invalid_argument("s3::client: the endpoint is an http:// or https:// URL");
        }
        _s->scheme = u->scheme();
        _s->host = u->host();
        std::string base(u->path().as_string_view());
        while (!base.empty() && base.back() == '/') {
            base.pop_back();
        }
        _s->base = string(base);
        _s->creds = o.credentials;
        if (_s->creds.access_key.empty()) {
            if (auto env = sigv4::credentials::from_environment()) {
                _s->creds = *env;
            }
        }
        _s->region = o.region.empty() ? string("us-east-1") : o.region;
        _s->path_style = o.path_style ? *o.path_style : (u->port().has_value() || u->host_address().has_value() || u->hostname().as_string_view() == "localhost");
        _s->cfg = net::http::detail::ClientAccess::settings(o.http);
        _s->http = o.http;
        _s->http.credentials.reset();   // the settings hold them, closed by close()
        _s->retries = o.retries < 0 ? 0 : o.retries;
        _s->sum = o.checksum;
    }

    auto client::async_remove_bucket(string bucket) const noexcept -> async::task<expected<void, error>> {
        detail::Call c;
        c.method = "DELETE";
        c.bucket = std::move(bucket);
        return detail::co_simple(_s, std::move(c));
    }

    auto client::_co_put(tracked_ptr<detail::ClientState> s, string bucket, string key, slice<const byte> data, put_options o) noexcept -> async::task<expected<object_info, error>> {
        if (data.size() > std::max(o.part_size, size_t(5) << 20)) {
            co_return co_await detail::co_put_parts(s, std::move(bucket), std::move(key), io::reader(), std::move(data), true, std::move(o));   // the parts pieces of the slice
        }
        co_return co_await detail::co_put_bytes(s, std::move(bucket), std::move(key), std::move(data), std::move(o));
    }

    auto client::_presign(const char* method, string_view bucket, string_view key, duration expires) const -> expected<string, error> {
        sigv4::detail::check_expires(expires, method[0] == 'G' ? "s3::client::presign_get" : "s3::client::presign_put");
        if (!detail::valid_bucket(bucket)) {
            return unexpected(detail::bad_bucket(bucket));
        }
        if (!detail::valid_key(key)) {
            return unexpected(detail::bad_key(key));
        }
        std::string url = detail::url_of(*_s, bucket, key, {});
        sigv4::options so;
        so.region = _s->region;
        const crypto::detail::KeyUse<detail::ClientState> use(*sgcl::detail::nonnull(_s));
        if (!use) {
            return unexpected(error(io::error(io::errc::closed, method[0] == 'G' ? "s3 presign_get" : "s3 presign_put", string("the client is closed"))));
        }
        return sigv4::presign(method, string(url), _s->creds, expires, so);
    }

    void client::close() noexcept {
        detail::ClientState& s = *sgcl::detail::nonnull(_s);
        crypto::detail::close_keys(s);
        // http's credentials zeroed, at once or by the request copying them
        // beside this, and the pool's spaces answered with them dropped
        // (RULES 3.17, package 1340)
        net::http::detail::close_settings(*net::http::detail::ClientAccess::pool(s.http), *s.cfg);
    }
}

namespace sgcl::inline v1::net::s3 {
    namespace detail {
        error bad_bucket_in_url(std::string_view bucket) {
            return error(string("InvalidBucketName"), string("a bucket of 1 to 255 letters, digits, '.', '-' and '_', not \".\" or \"..\""), 0, string(bucket),
                         string());
        }

        string content_md5(const slice<const byte>& data) {
            auto d = crypto::md5::of(data);
            return encoding::base64::standard.encode(span<const byte>(d.data(), d.size()));
        }
    }

    // The synchronous forms copy the caller's span or view once into an
    // owner of the call's (a string: managed, RULES 3.6), then run as the
    // task does on it; the task holds the program's slice with its owner,
    // no copy (DESIGN 1007), a view copied into a string before it starts
    auto client::put(const string& bucket, const string& key, span<const byte> data, const put_options& o) const -> expected<object_info, error> {
        const string copy(string_view(reinterpret_cast<const char*>(data.data()), data.size()));   // the one copy: the span is the caller's for the call alone
        return _co_put(_s, bucket, key, slice<const byte>(copy), o).wait();
    }

    auto client::put(const string& bucket, const string& key, string_view text, const put_options& o) const -> expected<object_info, error> {
        return put(bucket, key, std::as_bytes(span<const char>(text)), o);
    }

    auto client::async_put(string bucket, string key, slice<const byte> data, put_options o) const noexcept -> async::task<expected<object_info, error>> {
        return _co_put(_s, std::move(bucket), std::move(key), std::move(data), std::move(o));
    }

    auto client::async_put(string bucket, string key, string_view text, put_options o) const noexcept -> async::task<expected<object_info, error>> {
        return _co_put(_s, std::move(bucket), std::move(key), slice<const byte>(string(text)), std::move(o));   // copied before the task starts
    }

    auto client::async_put(string bucket, string key, io::reader body, optional<uint64_t> length, put_options o) const noexcept -> async::task<expected<object_info, error>> {
        return detail::co_put_stream(_s, std::move(bucket), std::move(key), std::move(body), length, std::move(o));
    }

    auto client::upload_part(const string& bucket, const string& key, const string& upload_id, int number, const io::reader& body, uint64_t length) const -> expected<string, error> {
        return async_upload_part(bucket, key, upload_id, number, body, length).wait();
    }

    auto client::async_upload_part(string bucket, string key, string upload_id, int number, io::reader body, uint64_t length) const noexcept -> async::task<expected<string, error>> {
        return detail::co_upload_part_stream(_s, std::move(bucket), std::move(key), std::move(upload_id), number, std::move(body), length);
    }

    auto client::upload_part(const string& bucket, const string& key, const string& upload_id, int number, span<const byte> data) const -> expected<string, error> {
        const string copy(string_view(reinterpret_cast<const char*>(data.data()), data.size()));   // the one copy, as put's
        return detail::co_upload_part_bytes(_s, bucket, key, upload_id, number, slice<const byte>(copy), nullopt).wait();
    }

    auto client::upload_part(const string& bucket, const string& key, const string& upload_id, int number, string_view text) const -> expected<string, error> {
        return upload_part(bucket, key, upload_id, number, std::as_bytes(span<const char>(text)));
    }

    auto client::async_upload_part(string bucket, string key, string upload_id, int number, slice<const byte> data) const noexcept -> async::task<expected<string, error>> {
        return detail::co_upload_part_bytes(_s, std::move(bucket), std::move(key), std::move(upload_id), number, std::move(data), nullopt);
    }

    auto client::async_upload_part(string bucket, string key, string upload_id, int number, string_view text) const noexcept -> async::task<expected<string, error>> {
        return detail::co_upload_part_bytes(_s, std::move(bucket), std::move(key), std::move(upload_id), number, slice<const byte>(string(text)), nullopt);   // copied before the task starts
    }
}

namespace sgcl::inline v1::net::s3 {
    namespace detail {
        auto MemoryReader::_co_read(tracked_ptr<MemoryReaderState> s, slice<byte> out) noexcept -> async::task<expected<size_t, io::error>> {
            co_return MemoryReader(s).read(out);
        }
    }
}
