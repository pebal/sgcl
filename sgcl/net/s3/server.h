//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/settings.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/net/s3/types.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/server.h>
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/time/datetime.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>

// A server of S3's REST API on one node: buckets, objects read whole or
// by range and written whole, as aws-chunked or in parts, copied, listed,
// removed, versions and delete markers, conditional requests, SigV4 and
// presigned URLs checked, SSE-S3 and SSE-C, lifecycle rules applied by
// itself, and an event for each change once it is durable; the bytes on
// disk (a directory) or in memory. An HTTP handler, mounted on the
// program's http::server, or served in one line by s3::serve
namespace sgcl::inline v1::net::s3 {
    // What an access key may do with a bucket
    enum class access : uint8_t {
        none,         // nothing
        read,         // list, read, head
        read_write    // and write, copy, remove, multipart uploads
    };

    // An access key, its secret, and what it may do: its buckets (a name
    // or "*", each with its access; none listed: every bucket, read_write)
    // and whether it may make, remove and configure buckets. The secret is
    // a crypto::secret_text (a literal sets it, a string by name), copied
    // with the key and zeroed by the server's close(); an empty secret is
    // refused (std::invalid_argument) by the server's constructor, serve
    // and async_serve
    struct key {
        string access_key;
        crypto::secret_text secret_key;
        vector<pair<string, access>> buckets;
        bool admin = false;
    };

    // What a request asks, as the authorization hook sees it
    enum class operation : uint8_t {
        list_buckets,
        create_bucket,
        remove_bucket,
        head_bucket,
        configure_bucket,   // versioning, lifecycle: read or set
        list_objects,       // ListObjects, ListObjectsV2, ListObjectVersions, ListMultipartUploads
        get_object,
        head_object,
        put_object,
        copy_object,        // a write of the destination; the source is checked as get_object too
        remove_object,      // DeleteObject, each key of DeleteObjects
        multipart           // create, upload a part, complete, abort, list the parts
    };

    // A request as the hook sees it: whose key (empty: anonymous), what,
    // which bucket, key and version, from where
    struct request_info {
        string access_key;
        s3::operation operation = s3::operation::get_object;
        string bucket;
        string key;
        string version_id;
        endpoint client;
    };

    // A change of an object, once it is durable
    struct event {
        enum class kind : uint8_t {
            created,                 // an object written (put, copy, complete) in a bucket without versions
            removed,                 // an object or a version removed
            version_created,         // a new version in a versioned bucket
            delete_marker_created,   // a delete marker made by a removal in a versioned bucket
            expired                  // removed by a lifecycle rule
        };

        enum event::kind kind = event::kind::created;
        string bucket;
        string key;
        string version_id;
        string etag;
        uint64_t size = 0;
        time::datetime time;
        string access_key;           // "" for a lifecycle's expiry and anonymous requests
    };

    // How a server works: its keys and the hook asked after them, whether
    // requests without a signature reach the hook, its region, the domain
    // of virtual-hosted buckets, the limits, the master key of SSE-S3, the
    // events, the lifecycle's pace, the clock's skew taken, the origins of
    // browsers allowed (CORS)
    struct server_options {
        vector<s3::key> keys;
        function<bool(const request_info&)> authorize;   // after the key's own permissions; false: 403 AccessDenied
        bool allow_anonymous = false;                    // unsigned requests: to the hook with access_key ""
        string region = string("us-east-1");
        string domain;                                   // "s3.example.com": bucket.s3.example.com is the bucket's; "" : path style only
        uint64_t max_object = uint64_t(5) << 40;         // 5 TB
        uint64_t max_part = uint64_t(5) << 30;           // 5 GB, S3's
        optional<crypto::secret_bytes> master_key;       // SSE-S3: 32 bytes wrapping each object's data key; none: SSE-S3 refused (501)
        bool encrypt_all = false;                        // SSE-S3 for every object written (needs master_key)
        function<async::task<>(const event&)> on_event;  // each event, in order, in the server's own task
        size_t event_queue = 1024;
        bool block_when_full = true;                     // false: an event past the queue is dropped and counted
        duration lifecycle_interval = hour;
        duration clock_skew = 15 * minute;
        vector<string> cors_origins;                     // "https://app.example.com", "*"; empty: no CORS
        function<void(const string&)> on_error;          // on_event's exception (the next event goes on); a line on stderr by default
        // A bucket's unfinished multipart uploads at most: a
        // CreateMultipartUpload past them is answered 503 SlowDown; an upload
        // that completes, aborts or expires (a lifecycle's
        // abort_multipart_days) gives its place back. Zero: none
        size_t max_uploads = 10000;
        // An access key's unfinished uploads in one bucket at most (a tenth
        // of max_uploads by default; the anonymous callers one client): past
        // it 503 SlowDown, as past max_uploads; an upload counts for the key
        // that began it. Zero: none
        size_t max_uploads_per_key = 1000;
    };

    namespace detail {
        struct StoreState;   // src/net/s3/detail/store_state.h (the library's alone)
        struct StorageAccess;
    }

    // Where a server keeps its buckets: a directory (durable: every
    // object's bytes and description written to a temporary name, synced
    // and renamed; the index read back at the start), or memory. A handle
    // of one word; copies are the same storage
    class storage {
    public:
        // The storage of a directory, made when missing; its index read
        // (every bucket, version and upload), what no description refers to
        // removed. The errors of the directory; EINVAL for one of another format
        SGCL_API static expected<storage, io::error> directory(string_view root);

        // A storage in memory, empty
        SGCL_API static storage memory();

        // The buckets it holds, by name
        SGCL_API vector<string> buckets() const;

        SGCL_API bool is_memory() const noexcept;

        friend bool operator==(const storage& a, const storage& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct detail::StorageAccess;

        explicit storage(tracked_ptr<detail::StoreState> s) noexcept
        : _s(std::move(s)) {
        }

        tracked_ptr<detail::StoreState> _s;
    };

    namespace detail {
        struct StorageAccess {
            static const tracked_ptr<StoreState>& state(const storage& s) noexcept {
                return s._s;
            }
        };

        struct ServerState;   // src/net/s3/server_state.h (the library's alone)

        SGCL_API async::task<expected<void, error>> make_bucket(tracked_ptr<ServerState> s, std::string name, bool versioning) noexcept;

        SGCL_API expected<void, error> remove_bucket(ServerState& s, const std::string& name);

        // ---- the lifecycle

        SGCL_API async::task<> apply_lifecycle(tracked_ptr<ServerState> s) noexcept;

        SGCL_API async::task<> serve(tracked_ptr<ServerState> s, net::http::request r, net::http::response_writer w) noexcept;
    }

    // A server of S3's API over a storage (DESIGN 525). A handle of one
    // word whose state is made by the constructor: copies are the same
    // server. Its handler goes on a route of the program's http::server
    // (its max_body_bytes raised: zero, no bound, for uploads), or
    // s3::serve serves it alone
    //
    //     net::s3::server s3(net::s3::storage::directory("/srv/s3").value(), o);
    //     srv.max_body_bytes = 0;
    //     srv.route("/", s3.handler());
    class server {
    public:
        SGCL_API server(const storage& st, const server_options& o);

        server(const server&) noexcept = default;
        server& operator=(const server&) noexcept = default;

        // A request served: its operation done, its answer written
        async::task<> async_serve(net::http::request r, net::http::response_writer w) const noexcept {
            return detail::serve(_s, std::move(r), std::move(w));
        }

        // The same as a handler value, for server::route
        SGCL_API net::http::handler handler() const;

        // The events as a channel to receive from, when no on_event is set:
        // from the first call on, each change is queued (a full queue holding
        // the writes back, or dropping, as the options say)
        SGCL_API async::receive_channel<event> events() const;

        // The events dropped at a full queue (block_when_full false)
        SGCL_API uint64_t events_dropped() const noexcept;

        // A bucket made by the program (as CreateBucket makes one), with
        // versioning on when asked
        expected<void, error> create_bucket(string_view bucket, bool versioning = false) const {
            return detail::make_bucket(_s, std::string(bucket), versioning).wait();
        }

        // A bucket's lifecycle rules set (none: removed)
        SGCL_API expected<void, error> set_lifecycle(string_view bucket, const vector<lifecycle_rule>& rules) const;

        // The lifecycle rules applied now (the timer does it every
        // lifecycle_interval)
        async::task<> async_apply_lifecycle() const noexcept {
            return detail::apply_lifecycle(_s);
        }

        void apply_lifecycle() const {
            async_apply_lifecycle().wait();
        }

        // The timer stopped and the events' queue closed: what is queued is
        // still delivered; requests are still answered, a signed one
        // refused whatever secret signed it (the keys' secrets zeroed)
        SGCL_API void close() const;

        friend bool operator==(const server& a, const server& b) noexcept {
            return a._s == b._s;
        }

    private:
        tracked_ptr<detail::ServerState> _s;
    };

    namespace detail {
        SGCL_API async::task<expected<void, io::error>> co_serve(string address, string root, vector<s3::key> keys, async::stop_token stop) noexcept;
    }

    // One line: a server of the directory at the address until stop is
    // requested, with these keys (each with its buckets and its admin
    // right, as the program gives them; DESIGN 765: the one form).
    // `serve(":9000", "/srv/s3", {{"minio", "minio123", {}, true}})`
    // `serve(...)` on this thread, `co_await async_serve(...)` in a task
    SGCL_API expected<void, io::error> serve(const string& address, const string& root, const vector<s3::key>& keys, async::stop_token stop = {});

    SGCL_API async::task<expected<void, io::error>> async_serve(string address, string root, vector<s3::key> keys, async::stop_token stop = {});
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::s3::key) == 128);
    static_assert(alignof(sgcl::net::s3::key) == 8);
    static_assert(sizeof(sgcl::net::s3::request_info) == 80);
    static_assert(alignof(sgcl::net::s3::request_info) == 8);
    static_assert(sizeof(sgcl::net::s3::event) == 72);
    static_assert(alignof(sgcl::net::s3::event) == 8);
    static_assert(sizeof(sgcl::net::s3::server_options) == 336);
    static_assert(alignof(sgcl::net::s3::server_options) == 8);
    static_assert(sizeof(sgcl::net::s3::storage) == 8);
    static_assert(alignof(sgcl::net::s3::storage) == 8);
    static_assert(sizeof(sgcl::net::s3::server) == 8);
    static_assert(alignof(sgcl::net::s3::server) == 8);
}
#endif
// ABI layout end
