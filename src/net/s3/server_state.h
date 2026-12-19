//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/s3/server.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/s3/types.h>
#include <sgcl/net/sigv4.h>

#include <sgcl/net/s3/server.h>
#include <sgcl/async/mutex.h>
#include <src/crypto/detail/key_gate.h>
#include <src/core/detail/counted_memory.h>
#include <src/net/s3/detail/store.h>
#include <array>
#include <atomic>
#include <mutex>
#include <string_view>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <utility>

namespace sgcl::inline v1::net::s3 {
    namespace detail {
        // A request's query, its names and values as the target spelled them
        // decoded: counted plain memory, the request's coroutines holding it
        // across their suspensions (RULES 3.6 e; DESIGN 1429)
        using Query = std::map<sgcl::detail::CountedString, sgcl::detail::CountedString, std::less<>,
                               sgcl::detail::CountedAllocator<std::pair<const sgcl::detail::CountedString, sgcl::detail::CountedString>>>;

        // What a request carries once it is read: its bucket and key, its
        // query, who signed it. The library's own since DESIGN 1429 (it
        // stood in sgcl/net/s3/server.h): the request's coroutines hold it
        // across their suspensions, its texts the peer's, counted (RULES 3.6
        // e)
        struct Ctx {
            string request_id;
            sgcl::detail::CountedString method;
            sgcl::detail::CountedString bucket;
            sgcl::detail::CountedString key;
            Query query;
            optional<sigv4::verified> auth;
            crypto::secret_text secret;   // the signing key's, for aws-chunked; gone with the request
            string access_key;
            bool head = false;
        };

        SGCL_API void list_buckets(ServerState& s, const Ctx& c, const net::http::request& r, net::http::response_writer& w);

        SGCL_API async::task<> get_object(tracked_ptr<ServerState> s, Ctx c, net::http::request r, net::http::response_writer w) noexcept;

        SGCL_API async::task<> put_object(tracked_ptr<ServerState> s, Ctx c, net::http::request r, net::http::response_writer w) noexcept;

        SGCL_API async::task<> copy_object(tracked_ptr<ServerState> s, Ctx c, net::http::request r, net::http::response_writer w) noexcept;

        // A text of the request as the plain string the store's functions
        // take
        inline std::string plain(std::string_view v) {
            return std::string(v);
        }

        inline bool has(const Ctx& c, const char* q) {
            return c.query.count(q) != 0;
        }

        SGCL_API std::string qv(const Ctx& c, const char* q);

        // The same as a view into the request's query, living as long as
        // the Ctx: nothing copied
        SGCL_API std::string_view qview(const Ctx& c, const char* q) noexcept;

        inline error s3_error(const char* code, const char* message, int status) {
            return error(string(code), string(message), status);
        }

        inline error s3_error(const char* code, const std::string& message, int status) {
            return error(string(code), string(message), status);
        }

        // An error decided under the store's lock and made after it (store.h:
        // StoreLockName): the code and the message as the literals the errors
        // are made of, or a message of plain text built under the lock
        struct Refusal {
            const char* code = nullptr;
            const char* message = nullptr;
            int status = 0;
            std::string text;   // plain: a message built under the lock, used when not empty

            explicit operator bool() const noexcept {
                return code != nullptr;
            }

            error make() const {
                return text.empty() ? s3_error(code, message, status) : s3_error(code, text, status);
            }
        };

        inline Refusal no_such_bucket() noexcept {
            return Refusal{"NoSuchBucket", "The specified bucket does not exist", 404};
        }

        inline Refusal no_such_key() noexcept {
            return Refusal{"NoSuchKey", "The specified key does not exist.", 404};
        }

        inline Refusal no_such_version() noexcept {
            return Refusal{"NoSuchVersion", "The specified version does not exist.", 404};
        }

        // The upload named is gone; `detail`: the message that says what may have happened
        inline Refusal no_such_upload(bool detail = true) noexcept {
            return Refusal{"NoSuchUpload", detail ? "The specified upload does not exist. The upload ID may be invalid, or the upload may have been aborted or completed." : "The specified upload does not exist.", 404};
        }

        // An error answered: its XML (none for HEAD), its status
        SGCL_API void answer_error(net::http::response_writer& w, const Ctx& c, const error& e);

        SGCL_API void answer_xml(net::http::response_writer& w, const std::string& xml, int status = 200);

        SGCL_API async::task<> emit(tracked_ptr<ServerState> s, event e) noexcept;

        using EventKind = enum event::kind;   // a parameter's type (the member `kind` hides the enum's name)

        SGCL_API event event_of(EventKind k, std::string_view bucket, const Version& v, std::string_view access_key);

        SGCL_API async::mutex& key_lock(ServerState& s, std::string_view bucket, std::string_view key);

        // ---- authentication and authorization

        SGCL_API const s3::key* key_of(const ServerState& s, std::string_view ak);

        SGCL_API access access_to(const s3::key& k, std::string_view bucket);

        inline bool writes(operation o) noexcept {
            return o == operation::put_object || o == operation::copy_object || o == operation::remove_object || o == operation::multipart;
        }

        inline bool admin_only(operation o) noexcept {
            return o == operation::create_bucket || o == operation::remove_bucket || o == operation::configure_bucket;
        }

        // Whether the request may do the operation on the bucket and key:
        // its key's permissions, then the program's hook
        SGCL_API bool allowed(const ServerState& s, const Ctx& c, operation op, std::string_view bucket, std::string_view key, std::string_view version, const net::http::request& r);

        SGCL_API error auth_error(const io::error& e);

        // ---- reading a request's body

        // What a body gave once written to a blob: its segment, MD5, size,
        // and the checksum asked for (checked against the one sent)
        struct Received {
            Segment segment;
            std::array<unsigned char, 16> md5{};
            uint64_t size = 0;
            checksum alg = checksum::none;
            std::string checksum;     // base64
        };

        // The trailer fields an aws-chunked body ended with
        struct TrailerFields {
            vector<pair<string, string>> fields;
        };

        // The checksum a write asks for: from an x-amz-checksum-<alg> field
        // (its value), from x-amz-trailer (its value in the body's
        // trailer), from x-amz-sdk-checksum-algorithm (computed only), else
        // the upload's for a part. InvalidRequest for two of them
        struct WantChecksum {
            checksum alg = checksum::none;
            std::string value;        // base64 given in a field; "" : none or in the trailer
            std::string trailer;      // the trailer field that carries it
        };

        SGCL_API expected<WantChecksum, error> wanted_checksum(const net::http::request& r, checksum fallback);

        inline error bad_checksum(checksum c) {
            return s3_error("BadDigest", "The " + std::string(to_string(c).as_string_view()) + " you specified did not match the calculated checksum.", 400);
        }

        // The request's body read, its signature's promises checked (the
        // SHA-256 it declares, aws-chunked's chunks and trailer, Content-MD5,
        // the checksum, the decoded length), written to a new blob of dir,
        // encrypted under key when one is given; at most `limit` bytes. The
        // blob is removed again when anything fails. The key is taken over by the blob's writer
        SGCL_API async::task<expected<Received, error>> receive(tracked_ptr<ServerState> s, Ctx c, net::http::request r, std::string dir, optional<crypto::secret<32>> key, uint64_t limit,
                                                              checksum fallback = checksum::crc64nvme) noexcept;

        // ---- encryption of a request

        // Every key here is a secret (RULES 3.17, DESIGN 779): crypto::secret<32>, zeroed by its own
        // destructor (a coroutine's frame zeroes the ones it holds when it ends), moved along, cloned only by
        // name; the key's base64 stays only in the request's field, where the protocol sends it

        // The SSE-C key of the request's fields (or of its copy source's):
        // none when it names none; InvalidArgument for one that is not 32
        // bytes or whose MD5 differs. Decoded straight into a wiping buffer
        // and from there into the secret; its MD5 made by a hasher zeroed
        // after it (key_md5)
        SGCL_API expected<optional<crypto::secret<32>>, error> customer_key(const net::http::request& r, bool copy_source = false);

        // The MD5 of an SSE-C key (the protocol's check of the key, and the
        // key-MD5 a version keeps): the hasher, which holds the key's bytes
        // in its block, zeroed on its way out
        SGCL_API std::array<unsigned char, 16> key_md5(const crypto::secret<32>& key) noexcept;

        // The encryption a write asks for: the SseInfo to store and the data
        // key to seal the bytes with (none: plain). Move-only, as its key:
        // never copied (a function that reads it takes it by const&)
        struct WriteSse {
            SseInfo info;
            optional<crypto::secret<32>> data_key;
        };

        SGCL_API expected<WriteSse, error> write_sse(const ServerState& s, const net::http::request& r, std::string_view bucket, std::string_view key);

        // The data key of a version for a read: none for a plain one; the
        // request's SSE-C key checked for an SSE-C one
        SGCL_API expected<optional<crypto::secret<32>>, error> read_key(const ServerState& s, const net::http::request& r, std::string_view bucket, const Version& v, bool copy_source = false);

        // A second, independent copy of a key (one for the blob's writer, one for the ETag)
        inline optional<crypto::secret<32>> clone_key(const optional<crypto::secret<32>>& k) noexcept {
            return k ? optional<crypto::secret<32>>(k->clone()) : optional<crypto::secret<32>>();
        }

        // The ETag of a version's bytes: their MD5, or, for SSE-C, an opaque
        // one (an MD5 of the plaintext would tell what it is)
        SGCL_API std::string etag_of(const std::array<unsigned char, 16>& md5, const WriteSse& sse);

        // ---- the index

        SGCL_API BucketPlain* bucket_of(StoreState& s, std::string_view name);

        // The current version of a key; none when it has none or its newest is a delete marker
        SGCL_API const Version* current(const BucketPlain& b, std::string_view key);

        SGCL_API const Version* version_of_id(const BucketPlain& b, std::string_view key, std::string_view id);

        // A version committed: its description saved (the commit point),
        // then the index: a new version first, or the null version replaced;
        // the blobs no version refers to any more removed. The event queued
        SGCL_API async::task<expected<Version, error>> commit(tracked_ptr<ServerState> s, std::string bucket, Version v, std::string if_none_match, std::string if_match, optional<EventKind> as = nullopt, bool keep_segments = false) noexcept;

        // A version removed from the index and the disk, its blobs with it
        SGCL_API async::task<bool> drop_version(tracked_ptr<ServerState> s, std::string bucket, std::string key, std::string id, EventKind kind, std::string access_key) noexcept;

        // ---- the operations

        inline std::string owner_xml(const Ctx& c) {
            return "<Owner><ID>" + std::string(c.access_key.as_string_view()) + "</ID><DisplayName>" + std::string(c.access_key.as_string_view()) + "</DisplayName></Owner>";
        }

        SGCL_API async::task<expected<void, error>> save_bucket_config(tracked_ptr<ServerState> s, std::string name) noexcept;

        // The keys of a bucket in order, for ListObjects (v1 and v2) and
        // ListObjectVersions: under the prefix, after the marker, grouped at
        // the delimiter, at most max entries (keys and prefixes together)
        SGCL_API std::string list_xml(StoreState& st, const BucketPlain& b, const Ctx& c, bool v2, bool versions);

        // list_xml in three steps, so that the walk alone runs under the
        // store's lock (StoreLockName): the query read (a continuation
        // token decoded), the keys walked into plain text, the answer made
        struct ListQuery {
            std::string prefix;
            std::string delimiter;
            std::string after;
            std::string version_after;
            size_t max = 1000;
            bool url_encode = false;
            bool v2 = false;
            bool versions = false;
        };

        struct ListPage {
            std::string body;
            std::string last_key;
            std::string last_version;
            size_t count = 0;
            bool truncated = false;
        };

        SGCL_API ListQuery list_query(const Ctx& c, bool v2, bool versions);

        SGCL_API void list_walk(const BucketPlain& b, const ListQuery& q, ListPage& page);

        SGCL_API std::string list_finish(std::string_view bucket, const Ctx& c, const ListQuery& q, const ListPage& page);

        SGCL_API std::string uploads_xml(const BucketPlain& b, const Ctx& c);

        // The fields of a version as GET and HEAD answer them
        SGCL_API void version_fields(net::http::response_writer& w, const Version& v, bool versioned, const Ctx& c);

        // The conditions of a read (RFC 9110 §13 as S3 applies them): 412
        // or 304 as an error, none when the read goes on
        SGCL_API optional<error> conditions(const net::http::request& r, const Version& v, const char* prefix = "");

        // A Range field read: [first, last] of a size; none for the whole
        // object (no field, more than one range); InvalidRange (416) for one
        // past the end
        SGCL_API expected<optional<pair<uint64_t, uint64_t>>, error> range_of(std::string_view h, uint64_t size);

        // Bytes of a reader written to the response, flushed in blocks
        SGCL_API async::task<bool> pump(io::reader in, net::http::response_writer w, uint64_t n) noexcept;

        // A version's checksum in an answer's fields: x-amz-checksum-<alg>
        // and x-amz-checksum-type
        SGCL_API void checksum_fields(net::http::response_writer& w, const Version& v);

        // The metadata of a write's fields: the content fields and x-amz-meta-*
        SGCL_API Version proto_of(const net::http::request& r, std::string_view key);

        // The user metadata's bytes allowed, names (past x-amz-meta-) and
        // values together, as AWS counts them
        inline constexpr size_t MetaBytesMax = 2048;

        SGCL_API std::string meta_size_check(const Version& v);

        // The same count read from a request's head, no version made
        SGCL_API size_t meta_bytes(const net::http::request& r) noexcept;

        // "/bucket/key[?versionId=v]" of x-amz-copy-source, decoded
        SGCL_API bool copy_source_of(std::string_view h, std::string& bucket, std::string& key, std::string& version);

        // The source version of a copy, its conditions checked
        SGCL_API expected<Version, error> copy_source_version(ServerState& s, const Ctx& c, const net::http::request& r, std::string& bucket, std::string& key);

        SGCL_API async::task<> delete_object(tracked_ptr<ServerState> s, Ctx c, net::http::request r, net::http::response_writer w) noexcept;

        SGCL_API async::task<> delete_objects(tracked_ptr<ServerState> s, Ctx c, net::http::request r, net::http::response_writer w) noexcept;

        // ---- multipart uploads

        // What a request about an upload a CompleteMultipartUpload holds is
        // answered (S3's code for an operation that conflicts with one in
        // flight): it is tried again once that one has ended
        inline Refusal upload_busy_refusal() noexcept {
            return Refusal{"OperationAborted", "A conflicting conditional operation is currently in progress against this resource. Please try again.", 409};
        }

        // A CreateMultipartUpload past the bucket's cap or its key's share
        // (DESIGN 1248): S3's answer to a request rate to reduce
        inline error slow_down() {
            return s3_error("SlowDown", "Please reduce your request rate.", 503);
        }

        inline error upload_busy() {
            return upload_busy_refusal().make();
        }

        // An upload claimed by its complete (net-mail-cloud 8): given back,
        // `completing` cleared, when the complete ends without committing
        // or ending it (held cleared then); the lock taken here
        struct CompletingClaim {
            ServerState& s;
            const Ctx& c;   // the request's, made before the claim and gone after it: its bucket and its uploadId
            bool held = true;

            SGCL_API ~CompletingClaim();
        };

        SGCL_API async::task<> create_upload(tracked_ptr<ServerState> s, Ctx c, net::http::request r, net::http::response_writer w) noexcept;

        // An upload's data key: unwrapped as the version's would be
        inline expected<optional<crypto::secret<32>>, error> upload_key(const ServerState& s, const net::http::request& r, std::string_view bucket, const UploadPlain& u) {
            return read_key(s, r, bucket, u.proto);
        }

        SGCL_API async::task<> upload_part(tracked_ptr<ServerState> s, Ctx c, net::http::request r, net::http::response_writer w) noexcept;

        // The CRC of A then B from theirs and B's length (the three CRCs of
        // S3: reflected, started and ended with all ones)
        SGCL_API uint64_t crc_combine(checksum alg, uint64_t a, uint64_t b, uint64_t b_length) noexcept;

        SGCL_API async::task<> complete_upload(tracked_ptr<ServerState> s, Ctx c, net::http::request r, net::http::response_writer w) noexcept;

        SGCL_API async::task<> abort_upload(tracked_ptr<ServerState> s, Ctx c, net::http::response_writer w) noexcept;

        SGCL_API void list_parts(ServerState& s, const Ctx& c, net::http::response_writer& w);

        // The tick channel closed when the loop's frame goes, however it goes
        struct LifecycleTicks {
            async::channel<void> ticks;

            ~LifecycleTicks() {
                async::detail::QuietWakes quiet;   // a destructor's wake (rule 5 of async; DESIGN 1130)
                ticks.close();
            }
        };

        // The rules applied every interval until close() (or the server's
        // state is gone): a select on the tick and the stop, so a closed
        // server leaves no timer behind
        SGCL_API async::task<> lifecycle_loop(weak_ptr<ServerState> weak, duration interval, async::stop_token stop) noexcept;

        SGCL_API async::task<> event_loop(async::channel<event> ch, function<async::task<>(const event&)> f, function<void(const string&)> on_error) noexcept;

        // ---- the dispatch

        SGCL_API Query query_of(std::string_view q);

        SGCL_API bool cors(const ServerState& s, const net::http::request& r, net::http::response_writer& w);
    }
}

namespace sgcl::inline v1::net::s3 {
    namespace detail {
        // SSE-S3's master key and the gate of its uses: each one a data
        // key wrapped or unwrapped, synchronously, on the request's thread;
        // close() zeroes it once no use reads it (DESIGN 1101)
        struct MasterKey {
            mutable optional<crypto::secret<32>> key;   // read under a use of gate; reset (zeroed by its destructor) by wipe
            bool given = false;                          // the options gave one: a fact that stays after close()
            mutable crypto::detail::ThreadGate gate;

            void wipe() const noexcept {
                key.reset();
            }
        };

        struct ServerState {
            tracked_ptr<StoreState> store;
            // rules-lint: ok zeroed by close(): server::close() clears every key's secret_key under keys_lock (a range-for the
            // lint does not follow; NetCloseSecrets_Tests.S3ServerCloseLetsTheKeysSecretsGo)
            vector<s3::key> keys;
            function<bool(const request_info&)> authorize;
            bool allow_anonymous = false;
            string region;
            string domain;
            uint64_t max_object = 0;
            uint64_t max_part = 0;
            size_t max_uploads = 0;           // a bucket's unfinished multipart uploads (server_options; DESIGN 1248)
            size_t max_uploads_per_key = 0;   // one access key's of them
            // The master key of SSE-S3, a secret (RULES 3.17): none when the
            // options gave none; zeroed by server::close() (DESIGN 1101)
            MasterKey master;
            bool encrypt_all = false;
            function<async::task<>(const event&)> on_event;
            function<void(const string&)> on_error;   // on_event's exception told (DESIGN 1244)
            async::channel<event> events{1024};
            std::atomic<bool> events_wanted = {false};
            bool block_when_full = true;
            std::atomic<uint64_t> dropped = {0};
            duration lifecycle_interval;
            duration clock_skew;
            vector<string> cors_origins;
            vector<async::mutex> key_locks;
            std::atomic<bool> closed = {false};
            async::stop_source stop;   // close(): the lifecycle loop ends at once, its timer let go
            // The keys' secrets are read under this lock (a request's lookup
            // clones the one it needs) and zeroed under it by close(): a
            // request in flight never reads a secret being cleared
            std::mutex keys_lock;
        };
    }
}
