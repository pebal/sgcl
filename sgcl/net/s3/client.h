//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/mixin/reader.h>
#include <sgcl/io/reader.h>
#include <sgcl/net/http/response.h>
#include <sgcl/net/s3/types.h>
#include <sgcl/net/sigv4.h>
#include <sgcl/net/family.h>
#include <sgcl/net/mixin/message_body.h>
#include <sgcl/net/http/client.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

// The client of S3 (Amazon S3's REST API, and what speaks it: MinIO,
// Cloudflare R2, Backblaze B2, GCS's interoperability, Ceph, the module's
// own s3::server): buckets, objects read whole, by range or as a stream,
// written whole or as a stream (in parts past a size, several in flight),
// copied, listed, removed one or a thousand at a time, versions, multipart
// uploads by hand, lifecycles, presigned URLs; every request signed with
// AWS Signature Version 4
namespace sgcl::inline v1::net::s3 {
    // How a client reaches its service: the credentials (empty: the
    // environment's), the region of the signatures, the addressing (path
    // style, https://host/bucket/key, or virtual-hosted,
    // https://bucket.host/key; none: path style for an endpoint of a port
    // or an IP address, virtual-hosted otherwise; a bucket whose name
    // cannot be a host's always in the path), the HTTP client (TLS,
    // proxy, timeouts, pool), how many times a request that failed for
    // a reason that may pass is sent again, the checksum sent with every
    // write (as the AWS SDKs do since 2025: CRC32; none: none sent)
    struct options {
        sigv4::credentials credentials;
        string region = string("us-east-1");
        optional<bool> path_style;
        net::http::client http;
        int retries = 3;
        s3::checksum checksum = s3::checksum::crc32;
    };

    namespace detail {
        struct ClientState;   // src/net/s3/client_state.h (the library's alone)

        struct ObjectState;   // src/net/s3/client_state.h (the library's alone)

        struct ObjectAccess;
    }

    // An object as a read gives it: what describes it, and its body as a
    // stream to read (or whole: bytes(), text()); the connection goes back
    // to the client's pool once the body is read to its end. A handle of
    // one word
    class object
    : public net::mixin::message_body<object> {
    public:
        using families = sgcl::families<net::family::message_body>;

        SGCL_API const object_info& info() const noexcept;

        // The body; of a range, the range's bytes. Read with
        // get_options::verify_checksum, its end is an error when the bytes do
        // not have the checksum the object was written with
        SGCL_API io::reader body() const noexcept;

        // `bytes()` on this thread (mixin::message_body), `co_await async_bytes()` in a task
        async::task<expected<vector<byte>, error>> async_bytes() const noexcept {
            return _co_bytes(_s);
        }

        async::task<expected<string, error>> async_text() const noexcept {
            return _co_text(_s);
        }

        // A range's first and last byte (Content-Range); none for the whole
        // object. info().size is the whole object's size either way
        SGCL_API optional<pair<uint64_t, uint64_t>> content_range() const noexcept;

        // The body given up unread (the connection closed when it holds more)
        SGCL_API void close() const;

        friend bool operator==(const object& a, const object& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct detail::ObjectAccess;

        explicit object(tracked_ptr<detail::ObjectState> s) noexcept
        : _s(std::move(s)) {
        }

        SGCL_API static async::task<expected<vector<byte>, error>> _co_bytes(tracked_ptr<detail::ObjectState> s) noexcept;

        SGCL_API static async::task<expected<string, error>> _co_text(tracked_ptr<detail::ObjectState> s) noexcept;

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT object(sgcl::detail::FromWord, const tracked_ptr<detail::ObjectState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::ObjectState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::ObjectState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::ObjectState> _s;
    };

    namespace detail {
        struct ObjectAccess {
            static object make(tracked_ptr<ObjectState> s) noexcept {
                return object(std::move(s));
            }

            static const tracked_ptr<ObjectState>& state(const object& o) noexcept {
                return o._s;
            }
        };

        // A reader of bytes the reader owns
        struct MemoryReaderState;   // src/net/s3/client_state.h (the library's alone)

        class MemoryReader : public io::mixin::reader<MemoryReader> {
        public:
            using families = sgcl::families<io::family::reader>;

            explicit MemoryReader(tracked_ptr<MemoryReaderState> s) noexcept
            : _s(std::move(s)) {
            }

            SGCL_API expected<size_t, io::error> read(span<byte> out) noexcept;

            async::task<expected<size_t, io::error>> async_read(slice<byte> out) noexcept {
                return _co_read(_s, out);
            }

        private:
            SGCL_API static async::task<expected<size_t, io::error>> _co_read(tracked_ptr<MemoryReaderState> s, slice<byte> out) noexcept;

            tracked_ptr<MemoryReaderState> _s;
        };

        // One call of the API: the method, the bucket and the key, the query
        // (encoded), the fields, the body
        struct Call {
            std::string method;
            string bucket;
            string key;
            std::string query;
            vector<pair<string, string>> fields;
            // the fields whose value is a secret (an SSE-C key's base64): the
            // request's secret fields (net::http::request::set_secret_header,
            // DESIGN 1347), each value zeroed when the call is done with it
            vector<pair<string, crypto::secret_text>> secret_fields;
            enum class Body : uint8_t { none, bytes, stream };
            Body body = Body::none;
            slice<const byte> bytes;             // with its owner: every attempt sends it as it is (DESIGN 1007)
            io::reader stream;
            uint64_t length = 0;
            checksum trailer = checksum::none;   // a stream's checksum, sent in the aws-chunked trailer
            bool service = false;                // of the service, no bucket named (ListBuckets alone)
        };

        // A reader passing a stream through, its checksum computed on the way
        struct SummingState;   // src/net/s3/client_state.h (the library's alone)

        SGCL_API async::task<expected<size_t, io::error>> summing_read(tracked_ptr<SummingState> s, slice<byte> out) noexcept;

        class SummingReader : public io::mixin::reader<SummingReader> {
        public:
            using families = sgcl::families<io::family::reader>;

            explicit SummingReader(tracked_ptr<SummingState> s) noexcept
            : _s(std::move(s)) {
            }

            // The caller's span handed on to the stream summed (as io's
            // tee_reader hands it on), the sum and the check at the end then
            SGCL_API expected<size_t, io::error> read(span<byte> out);

            async::task<expected<size_t, io::error>> async_read(slice<byte> out) noexcept {
                return summing_read(_s, out);
            }

        private:
            friend struct io::detail::SourceBounce;

            // read hands the span on to the stream summed (io/reader.h:
            // SourceBounce): whether that stream bounces a read of `request`
            SGCL_API bool _reads_through_async(size_t request) const noexcept;

            tracked_ptr<SummingState> _s;
        };

        // A write's checksum of bytes in its fields: x-amz-checksum-<alg> and
        // x-amz-sdk-checksum-algorithm
        SGCL_API void checksum_fields(vector<pair<string, string>>& f, checksum alg, const slice<const byte>& data);

        // An answer's checksum, from its x-amz-checksum-<alg> field
        SGCL_API void checksum_of(object_info& o, const net::http::response& r);

        // The length of a checksum's base64
        inline size_t checksum_base64_size(checksum c) noexcept {
            return c == checksum::crc32 || c == checksum::crc32c ? 8 : c == checksum::crc64nvme ? 12 : c == checksum::sha1 ? 28 : 44;
        }

        SGCL_API void add_query(std::string& q, std::string_view name, std::string_view value, bool always = false);

        // The URL of a call: the bucket in the host when virtual-hosted and
        // its name can be a host's (valid_bucket: lower case, 3 to 63, no
        // IPv4 shape), in the path otherwise, as the AWS SDKs put such a
        // name: a legacy one ("My_Bucket") in a host would not parse, or
        // would name the lower-cased bucket. A dotted name stays in the host
        // (path_style = true for an endpoint whose wildcard certificate
        // does not cover it)
        SGCL_API std::string url_of(const ClientState& s, std::string_view bucket, std::string_view key, std::string_view query);

        // The code of a status without an <Error> body (a HEAD's, a proxy's)
        SGCL_API string code_of_status(int st);

        inline error bad_key(std::string_view key) {
            return error(string("InvalidObjectName"), string("a key of 1 to 1024 bytes, without a segment \".\" or \"..\""), 0, string(key), string());
        }

        inline error bad_bucket(std::string_view bucket) {
            return error(string("InvalidBucketName"), string("a bucket of 3 to 63 lower-case letters, digits, '.' and '-'"), 0, string(bucket), string());
        }

        // A bucket's name as a request may put it in the URL's host or path:
        // 1 to 255 of letters, digits, '.', '-' and '_' (S3's names and the
        // legacy ones of us-east-1, the relaxed ones of S3-compatible
        // services), not "." or "..": nothing in it ends the host or a
        // segment, starts the query or names a user ("evil.com/x?" would make
        // the request another host's, signed for it, its body sent there).
        // The rules of a new name are valid_bucket's (create_bucket, presign)
        SGCL_API bool bucket_in_url(std::string_view b) noexcept;

        SGCL_API error bad_bucket_in_url(std::string_view bucket);

        SGCL_API bool retryable(const error& e) noexcept;

        // The call sent, signed; a status other than 2xx made the error its
        // body names. Sent again after a pause (100 ms, doubling, with
        // jitter) on what may pass, when its body can be sent again
        SGCL_API async::task<expected<net::http::response, error>> send(tracked_ptr<ClientState> s, Call c) noexcept;

        // What describes an object, from a response's fields
        SGCL_API object_info info_of(const net::http::response& r, std::string_view key);

        SGCL_API void get_fields(Call& c, const get_options& o);

        SGCL_API void put_fields(Call& c, std::string_view key, const put_options& o, bool content = true);

        SGCL_API void condition_fields(vector<pair<string, string>>& f, const put_options& o);

        SGCL_API string content_md5(const slice<const byte>& data);

        // What guards a body of bytes: the checksum asked for, as the AWS SDKs
        // send it (no Content-MD5 beside it: an MD5 of the body more); none:
        // nothing but the signature's SHA-256 (or TLS)
        inline void body_integrity(vector<pair<string, string>>& f, checksum alg, const slice<const byte>& data) {
            checksum_fields(f, alg, data);
        }

        SGCL_API async::task<expected<std::string, error>> read_body(net::http::response r) noexcept;

        // ---- the operations, as tasks

        SGCL_API async::task<expected<vector<string>, error>> co_buckets(tracked_ptr<ClientState> s) noexcept;

        SGCL_API async::task<expected<void, error>> co_simple(tracked_ptr<ClientState> s, Call c) noexcept;

        SGCL_API async::task<expected<void, error>> co_create_bucket(tracked_ptr<ClientState> s, string bucket) noexcept;

        SGCL_API async::task<expected<bool, error>> co_bucket_exists(tracked_ptr<ClientState> s, string bucket) noexcept;

        SGCL_API async::task<expected<void, error>> co_set_versioning(tracked_ptr<ClientState> s, string bucket, bool enabled) noexcept;

        SGCL_API async::task<expected<void, error>> co_set_lifecycle(tracked_ptr<ClientState> s, string bucket, vector<lifecycle_rule> rules) noexcept;

        SGCL_API async::task<expected<vector<lifecycle_rule>, error>> co_lifecycle(tracked_ptr<ClientState> s, string bucket) noexcept;

        SGCL_API async::task<expected<object, error>> co_get(tracked_ptr<ClientState> s, string bucket, string key, get_options o) noexcept;

        SGCL_API async::task<expected<object_info, error>> co_head(tracked_ptr<ClientState> s, string bucket, string key, get_options o) noexcept;

        SGCL_API async::task<expected<uint64_t, error>> co_download(tracked_ptr<ClientState> s, string bucket, string key, string path, get_options o) noexcept;

        SGCL_API object_info put_answer(const net::http::response& r, std::string_view key, uint64_t size);

        SGCL_API async::task<expected<object_info, error>> co_put_bytes(tracked_ptr<ClientState> s, string bucket, string key, slice<const byte> data, put_options o) noexcept;

        SGCL_API async::task<expected<string, error>> co_create_multipart(tracked_ptr<ClientState> s, string bucket, string key, put_options o) noexcept;

        SGCL_API async::task<expected<string, error>> co_upload_part_bytes(tracked_ptr<ClientState> s, string bucket, string key, string upload_id, int number, slice<const byte> data, optional<sse_customer_key> sse_c) noexcept;

        SGCL_API async::task<expected<string, error>> co_upload_part_stream(tracked_ptr<ClientState> s, string bucket, string key, string upload_id, int number, io::reader body, uint64_t length) noexcept;

        SGCL_API std::string complete_xml(const vector<pair<int, string>>& parts);

        SGCL_API async::task<expected<object_info, error>> co_complete(tracked_ptr<ClientState> s, string bucket, string key, string upload_id, vector<pair<int, string>> parts, uint64_t size) noexcept;

        SGCL_API async::task<expected<void, error>> co_abort(tracked_ptr<ClientState> s, string bucket, string key, string upload_id) noexcept;

        // A body of parts: read part_size bytes at a time, each part sent by
        // a task of its own that owns its bytes, `concurrency` of them in
        // flight; the upload aborted on a failure
        SGCL_API async::task<expected<object_info, error>> co_put_multipart(tracked_ptr<ClientState> s, string bucket, string key, io::reader body, put_options o) noexcept;

        SGCL_API async::task<expected<object_info, error>> co_put_stream(tracked_ptr<ClientState> s, string bucket, string key, io::reader body, optional<uint64_t> length, put_options o) noexcept;

        SGCL_API async::task<expected<object_info, error>> co_upload(tracked_ptr<ClientState> s, string bucket, string key, string path, put_options o) noexcept;

        SGCL_API async::task<expected<void, error>> co_remove(tracked_ptr<ClientState> s, string bucket, string key, string version) noexcept;

        SGCL_API async::task<expected<vector<error>, error>> co_remove_many(tracked_ptr<ClientState> s, string bucket, vector<string> keys) noexcept;

        SGCL_API std::string copy_source(std::string_view bucket, std::string_view key, std::string_view version);

        SGCL_API async::task<expected<object_info, error>> co_copy(tracked_ptr<ClientState> s, string from_bucket, string from_key, string to_bucket, string to_key, put_options o) noexcept;

        SGCL_API async::task<expected<listing, error>> co_list(tracked_ptr<ClientState> s, string bucket, list_options o, bool versions) noexcept;

        SGCL_API async::task<expected<vector<part_info>, error>> co_list_parts(tracked_ptr<ClientState> s, string bucket, string key, string upload_id) noexcept;

        SGCL_API async::task<expected<vector<upload_info>, error>> co_list_uploads(tracked_ptr<ClientState> s, string bucket, string prefix) noexcept;

        struct ClientAccess;
    }

    // A client of an S3 service. A handle of one word whose state is made
    // by the constructor: a copy is the same client, sharing its HTTP
    // client's pool. Every operation has a form that waits on the calling
    // thread and an async_ form for a task; an error is the service's
    // (its code, message and status) or the transport's
    class client {
    public:
        // The service at endpoint: "https://s3.eu-central-1.amazonaws.com",
        // "http://127.0.0.1:9000", "https://<account>.r2.cloudflarestorage.com";
        // invalid_argument for one that is not an http:// or https:// URL.
        // The text is read (its scheme, host and path kept apart), a null
        // pointer or a literal 0 is none
        SGCL_API explicit client(string_view endpoint, const options& o = {});

        client(std::nullptr_t, const options& o = {}) = delete;

        client(const client&) noexcept = default;
        client& operator=(const client&) noexcept = default;

        // The end of the client's work (RULES 3.17): the bytes of its
        // credentials' secret and session token zeroed and freed at once, or
        // by the last signature running on another thread when it ends, for
        // this handle and every copy; a second call does nothing. Then every
        // operation answers an error of the transport, io::errc::closed,
        // before any request is sent, and a presigned URL the same; a
        // request already sent goes on to its end (an aws-chunked body signs
        // its chunks with the key derived for it)
        SGCL_API void close() noexcept;

        // ---- buckets

        // The buckets of the credentials' account
        expected<vector<string>, error> buckets() const {
            return async_buckets().wait();
        }

        async::task<expected<vector<string>, error>> async_buckets() const noexcept {
            return detail::co_buckets(_s);
        }

        // A new bucket, in the client's region; InvalidBucketName (status 0)
        // for a name S3 refuses, BucketAlreadyOwnedByYou or BucketAlreadyExists
        expected<void, error> create_bucket(const string& bucket) const {
            return async_create_bucket(bucket).wait();
        }

        async::task<expected<void, error>> async_create_bucket(string bucket) const noexcept {
            return detail::co_create_bucket(_s, std::move(bucket));
        }

        // An empty bucket removed; BucketNotEmpty for one that holds objects
        expected<void, error> remove_bucket(const string& bucket) const {
            return async_remove_bucket(bucket).wait();
        }

        SGCL_API async::task<expected<void, error>> async_remove_bucket(string bucket) const noexcept;

        // Whether the bucket is there (and the credentials may see it)
        expected<bool, error> bucket_exists(const string& bucket) const {
            return async_bucket_exists(bucket).wait();
        }

        async::task<expected<bool, error>> async_bucket_exists(string bucket) const noexcept {
            return detail::co_bucket_exists(_s, std::move(bucket));
        }

        // Versioning turned on, or suspended (versions kept stay)
        expected<void, error> set_versioning(const string& bucket, bool enabled) const {
            return async_set_versioning(bucket, enabled).wait();
        }

        async::task<expected<void, error>> async_set_versioning(string bucket, bool enabled) const noexcept {
            return detail::co_set_versioning(_s, std::move(bucket), enabled);
        }

        // The bucket's lifecycle rules set (none: removed), and read back
        expected<void, error> set_lifecycle(const string& bucket, const vector<lifecycle_rule>& rules) const {
            return async_set_lifecycle(bucket, rules).wait();
        }

        async::task<expected<void, error>> async_set_lifecycle(string bucket, vector<lifecycle_rule> rules) const noexcept {
            return detail::co_set_lifecycle(_s, std::move(bucket), std::move(rules));
        }

        expected<vector<lifecycle_rule>, error> lifecycle(const string& bucket) const {
            return async_lifecycle(bucket).wait();
        }

        async::task<expected<vector<lifecycle_rule>, error>> async_lifecycle(string bucket) const noexcept {
            return detail::co_lifecycle(_s, std::move(bucket));
        }

        // ---- objects

        // An object read: what describes it and its body as a stream; a
        // range's bytes alone; NoSuchKey, NotModified (304) for If-None-Match,
        // PreconditionFailed for If-Match, InvalidRange
        expected<object, error> get(const string& bucket, const string& key, const get_options& o = {}) const {
            return async_get(bucket, key, o).wait();
        }

        async::task<expected<object, error>> async_get(string bucket, string key, get_options o = {}) const noexcept {
            return detail::co_get(_s, std::move(bucket), std::move(key), std::move(o));
        }

        // An object saved to a file, through path + ".part" renamed at its
        // end: the bytes written
        expected<uint64_t, error> download(const string& bucket, const string& key, const string& path, const get_options& o = {}) const {
            return async_download(bucket, key, path, o).wait();
        }

        async::task<expected<uint64_t, error>> async_download(string bucket, string key, string path, get_options o = {}) const noexcept {
            return detail::co_download(_s, std::move(bucket), std::move(key), std::move(path), std::move(o));
        }

        // What describes an object, without its body
        expected<object_info, error> head(const string& bucket, const string& key, const get_options& o = {}) const {
            return async_head(bucket, key, o).wait();
        }

        async::task<expected<object_info, error>> async_head(string bucket, string key, get_options o = {}) const noexcept {
            return detail::co_head(_s, std::move(bucket), std::move(key), std::move(o));
        }

        // An object written: bytes or text (one request, its checksum),
        // or a stream (one request when its length is known and at most
        // part_size, else in parts, `concurrency` in flight). What the
        // service answered: the ETag, the version. The synchronous forms
        // read the caller's bytes or text where they lie and copy them once
        // into a buffer of the call's own (peak: the body twice), every
        // attempt sending that buffer; a text, every kind of it (a literal,
        // a std::string, a string, a piece of one, a view), takes the
        // view's form, bytes the span's; a char array is read to its NUL,
        // as std reads it (DESIGN 980). Bytes already in an owner go
        // without a copy through async_put(…, slice).wait() (DESIGN 1007)
        SGCL_API expected<object_info, error> put(const string& bucket, const string& key, span<const byte> data, const put_options& o = {}) const;

        SGCL_API expected<object_info, error> put(const string& bucket, const string& key, string_view text, const put_options& o = {}) const;

        expected<object_info, error> put(const string& bucket, const string& key, const io::reader& body, optional<uint64_t> length, const put_options& o = {}) const {
            return async_put(bucket, key, body, length, o).wait();
        }

        // The bytes as a slice, held by the task with their owner and sent
        // as they are, no copy (DESIGN 1007); a text of the family with
        // bytes of its own (a string, a piece of one, a class with a view)
        // by its slice, a view copied into a string before the task starts
        // (DESIGN 827, 974); a text built per call passes its as_string()
        SGCL_API async::task<expected<object_info, error>> async_put(string bucket, string key, slice<const byte> data, put_options o = {}) const noexcept;

        template<class T>
            requires sgcl::req::declares<T, sgcl::family::text> && requires(const T& t) { slice<const byte>(t); }
        async::task<expected<object_info, error>> async_put(string bucket, string key, const T& text, put_options o = {}) const noexcept {
            return async_put(std::move(bucket), std::move(key), slice<const byte>(text), std::move(o));   // a string's or a piece's own: no copy
        }

        // An expected of such a text, passed whole (async_put(b, k,
        // io::read_text(p))), is taken as its value: kept as the text is, its
        // slice with its owner; without a value, bad_expected_access<E> with
        // the error's message, at the call, as async_put(b, k, *e) throws
        // (DESIGN 1078, 1082)
        template<class B, class E>
        requires sgcl::req::declares<B, sgcl::family::text> && requires(const B& t) { slice<const byte>(t); }
        async::task<expected<object_info, error>> async_put(string bucket, string key, const expected<B, E>& text, put_options o = {}) const {
            return async_put(std::move(bucket), std::move(key), text.value(), std::move(o));
        }

        SGCL_API async::task<expected<object_info, error>> async_put(string bucket, string key, string_view text, put_options o = {}) const noexcept;

        SGCL_API async::task<expected<object_info, error>> async_put(string bucket, string key, io::reader body, optional<uint64_t> length, put_options o = {}) const noexcept;

        // A file written as an object, in parts when it is past part_size;
        // its type by its extension when the options name none
        expected<object_info, error> upload(const string& bucket, const string& key, const string& path, const put_options& o = {}) const {
            return async_upload(bucket, key, path, o).wait();
        }

        async::task<expected<object_info, error>> async_upload(string bucket, string key, string path, put_options o = {}) const noexcept {
            return detail::co_upload(_s, std::move(bucket), std::move(key), std::move(path), std::move(o));
        }

        // An object removed (a delete marker in a versioned bucket), or a
        // version of it; removing what is not there is no error
        expected<void, error> remove(const string& bucket, const string& key, const string& version_id = {}) const {
            return async_remove(bucket, key, version_id).wait();
        }

        async::task<expected<void, error>> async_remove(string bucket, string key, string version_id = {}) const noexcept {
            return detail::co_remove(_s, std::move(bucket), std::move(key), std::move(version_id));
        }

        // Many removed (DeleteObjects, a thousand a request): the errors of
        // the keys not removed, each its resource the key
        expected<vector<error>, error> remove(const string& bucket, const vector<string>& keys) const {
            return async_remove(bucket, keys).wait();
        }

        async::task<expected<vector<error>, error>> async_remove(string bucket, vector<string> keys) const noexcept {
            return detail::co_remove_many(_s, std::move(bucket), std::move(keys));
        }

        // An object copied on the service's side; its metadata kept unless
        // the options give a type, metadata or the content fields (then
        // replaced by them); in parts past 5 GB
        expected<object_info, error> copy(const string& from_bucket, const string& from_key, const string& to_bucket, const string& to_key, const put_options& o = {}) const {
            return async_copy(from_bucket, from_key, to_bucket, to_key, o).wait();
        }

        async::task<expected<object_info, error>> async_copy(string from_bucket, string from_key, string to_bucket, string to_key, put_options o = {}) const noexcept {
            return detail::co_copy(_s, std::move(from_bucket), std::move(from_key), std::move(to_bucket), std::move(to_key), std::move(o));
        }

        // The keys of a bucket (ListObjectsV2): under a prefix, grouped at
        // a delimiter, every page by default
        expected<listing, error> list(const string& bucket, const list_options& o = {}) const {
            return async_list(bucket, o).wait();
        }

        async::task<expected<listing, error>> async_list(string bucket, list_options o = {}) const noexcept {
            return detail::co_list(_s, std::move(bucket), std::move(o), false);
        }

        // The versions and the delete markers (ListObjectVersions)
        expected<listing, error> list_versions(const string& bucket, const list_options& o = {}) const {
            return async_list_versions(bucket, o).wait();
        }

        async::task<expected<listing, error>> async_list_versions(string bucket, list_options o = {}) const noexcept {
            return detail::co_list(_s, std::move(bucket), std::move(o), true);
        }

        // ---- multipart uploads by hand

        // An upload begun: its id
        expected<string, error> create_multipart(const string& bucket, const string& key, const put_options& o = {}) const {
            return async_create_multipart(bucket, key, o).wait();
        }

        async::task<expected<string, error>> async_create_multipart(string bucket, string key, put_options o = {}) const noexcept {
            return detail::co_create_multipart(_s, std::move(bucket), std::move(key), std::move(o));
        }

        // A part sent (1 to 10000; all but the last at least 5 MB): its ETag
        SGCL_API expected<string, error> upload_part(const string& bucket, const string& key, const string& upload_id, int number, const io::reader& body, uint64_t length) const;

        SGCL_API async::task<expected<string, error>> async_upload_part(string bucket, string key, string upload_id, int number, io::reader body, uint64_t length) const noexcept;

        // A part of bytes or text in memory (sent with its checksum): the
        // same forms as put's and at the same costs, the synchronous ones
        // copying the span or the view once, the task holding a slice with
        // its owner, a view copied before the task starts
        SGCL_API expected<string, error> upload_part(const string& bucket, const string& key, const string& upload_id, int number, span<const byte> data) const;

        SGCL_API expected<string, error> upload_part(const string& bucket, const string& key, const string& upload_id, int number, string_view text) const;

        SGCL_API async::task<expected<string, error>> async_upload_part(string bucket, string key, string upload_id, int number, slice<const byte> data) const noexcept;

        template<class T>
            requires sgcl::req::declares<T, sgcl::family::text> && requires(const T& t) { slice<const byte>(t); }
        async::task<expected<string, error>> async_upload_part(string bucket, string key, string upload_id, int number, const T& text) const noexcept {
            return async_upload_part(std::move(bucket), std::move(key), std::move(upload_id), number, slice<const byte>(text));   // a string's or a piece's own: no copy
        }

        // An expected of such a text, passed whole, is taken as its value, as
        // async_put's is; without a value, bad_expected_access<E> at the call
        // (DESIGN 1078, 1082)
        template<class B, class E>
        requires sgcl::req::declares<B, sgcl::family::text> && requires(const B& t) { slice<const byte>(t); }
        async::task<expected<string, error>> async_upload_part(string bucket, string key, string upload_id, int number, const expected<B, E>& text) const {
            return async_upload_part(std::move(bucket), std::move(key), std::move(upload_id), number, text.value());
        }

        SGCL_API async::task<expected<string, error>> async_upload_part(string bucket, string key, string upload_id, int number, string_view text) const noexcept;

        // The upload completed of its parts (number, ETag) in ascending order
        expected<object_info, error> complete_multipart(const string& bucket, const string& key, const string& upload_id, const vector<pair<int, string>>& parts) const {
            return async_complete_multipart(bucket, key, upload_id, parts).wait();
        }

        async::task<expected<object_info, error>> async_complete_multipart(string bucket, string key, string upload_id, vector<pair<int, string>> parts) const noexcept {
            return detail::co_complete(_s, std::move(bucket), std::move(key), std::move(upload_id), std::move(parts), 0);
        }

        expected<void, error> abort_multipart(const string& bucket, const string& key, const string& upload_id) const {
            return async_abort_multipart(bucket, key, upload_id).wait();
        }

        async::task<expected<void, error>> async_abort_multipart(string bucket, string key, string upload_id) const noexcept {
            return detail::co_abort(_s, std::move(bucket), std::move(key), std::move(upload_id));
        }

        expected<vector<part_info>, error> list_parts(const string& bucket, const string& key, const string& upload_id) const {
            return async_list_parts(bucket, key, upload_id).wait();
        }

        async::task<expected<vector<part_info>, error>> async_list_parts(string bucket, string key, string upload_id) const noexcept {
            return detail::co_list_parts(_s, std::move(bucket), std::move(key), std::move(upload_id));
        }

        expected<vector<upload_info>, error> list_multipart_uploads(const string& bucket, const string& prefix = {}) const {
            return async_list_multipart_uploads(bucket, prefix).wait();
        }

        async::task<expected<vector<upload_info>, error>> async_list_multipart_uploads(string bucket, string prefix = {}) const noexcept {
            return detail::co_list_uploads(_s, std::move(bucket), std::move(prefix));
        }

        // ---- presigned URLs

        // A URL that reads (GET) or writes (PUT) the object without
        // credentials until it expires (1 s to 7 days; outside them
        // std::invalid_argument, before anything is checked). The key and the
        // bucket checked as every other call checks them (InvalidObjectName,
        // InvalidBucketName): a key of a segment ".." or a bucket of a "/"
        // would make the URL of another object, or of another host, handed
        // to whoever gets the URL
        expected<string, error> presign_get(string_view bucket, string_view key, duration expires = 15 * minute) const {
            return _presign("GET", bucket, key, expires);
        }

        expected<string, error> presign_put(string_view bucket, string_view key, duration expires = 15 * minute) const {
            return _presign("PUT", bucket, key, expires);
        }

        friend bool operator==(const client& a, const client& b) noexcept {
            return a._s == b._s;
        }

    private:
        SGCL_API static async::task<expected<object_info, error>> _co_put(tracked_ptr<detail::ClientState> s, string bucket, string key, slice<const byte> data, put_options o) noexcept;

        SGCL_API expected<string, error> _presign(const char* method, string_view bucket, string_view key, duration expires) const;

        tracked_ptr<detail::ClientState> _s;
    };

}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::s3::options) == 1072);
    static_assert(alignof(sgcl::net::s3::options) == 8);
    static_assert(sizeof(sgcl::net::s3::object) == 8);
    static_assert(alignof(sgcl::net::s3::object) == 8);
    static_assert(sizeof(sgcl::net::s3::client) == 8);
    static_assert(alignof(sgcl::net::s3::client) == 8);
}
#endif
// ABI layout end
