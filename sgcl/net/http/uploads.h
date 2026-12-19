//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/io/reader.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/server.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/retry.h>
#include <sgcl/core/decision.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/error.h>

#include <chrono>
#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::io {
    class fs;   // virtual_fs.h
}

// Resumable uploads, server and client: tus 1.0 (core, creation,
// creation-with-upload, termination, checksum sha1/sha256, expiration) and
// the IETF's draft-ietf-httpbis-resumable-upload-14 (interop version 10; 6,
// tusd's, taken too: 104 Upload Resumption Supported, Upload-Complete,
// Upload-Offset, Upload-Length, Upload-Limit, PATCH of
// application/partial-upload, offset retrieval by HEAD or GET), both on one
// store: an upload a broken connection cut is continued from the offset the
// server acknowledged.
namespace sgcl::inline v1::net::http {
    struct upload_options {
        string prefix = "/uploads/";                       // the URL path of the creations; an upload's is prefix + its id
        uint64_t max_size = uint64_t(16) << 30;            // an upload's declared or final size (Tus-Max-Size, Upload-Limit max-size)
        duration expire = std::chrono::hours(24);          // an unfinished upload removed after this long without an append (Upload-Expires)
        size_t max_uploads = 10000;                        // unfinished uploads at once (more: 503); as many complete ones kept, the oldest given up past it
        bool tus = true;
        bool ietf = true;
        // whether an upload may be made: the request, its declared size (0
        // when deferred); deny's code answers (403 when none)
        function<decision<void>(const request&, uint64_t declared_size)> admit_upload;
        // a whole upload: its id, its file's name in the storage and its
        // size; the program takes or copies the file here (renames it away:
        // safe, no DELETE or eviction removes it while this runs); what is
        // left in the storage is removed at the expiry, or sooner when
        // max_uploads later uploads, any client's, have completed
        function<void(const string& id, const string& name_in_storage, uint64_t size)> on_complete;
        // an acknowledged offset is durable: each append synced (F_FULLFSYNC
        // on macOS, fsync elsewhere) before its answer; false: written, not
        // waited for (a crash may lose acknowledged bytes; tusd's own way,
        // twice the throughput on macOS)
        bool sync = true;
        // a client's unfinished uploads at most (503 past it, as past
        // max_uploads; 0 counts as 1), so that one client cannot fill the
        // table: the default a tenth of max_uploads'. The client is
        // request::authenticated_user() where an authentication middleware
        // set one, else the remote address as the request carries it (after
        // real_ip where the program mounts it): behind a proxy without
        // real_ip every client is the proxy, one share
        size_t max_uploads_per_client = 1000;
        // an unfinished upload that has received no byte removed after this
        // long instead of `expire` (its slot given back); zero: `expire`. A
        // client continues within seconds of its creation (tus-js-client
        // retries after 0, 1, 3 and 5 s); one that comes back later gets 404
        // and creates the upload again, losing no byte
        duration expire_empty = std::chrono::minutes(10);
        // a removal of an upload's files that the storage (the program's
        // io::fs) threw on, the expiry's sweep's or a request's: the sweep
        // and the request go on; a line on stderr by default
        function<void(const string&)> on_error;
    };

    namespace detail {
        struct UploadsState;   // src/net/http/uploads.cpp (the library's alone)
    }

    // The handler of the prefix, both protocols on one store: creation
    // (POST to the prefix), the offset (HEAD), an append (PATCH at the
    // offset only: 409 on another), a cancel (DELETE), tus's OPTIONS. Each
    // append is written through io::fs_file::write_at as its bytes come and
    // synced before its offset is acknowledged, so an acknowledged byte
    // survives a crash; a body cut short keeps what came (synced), unless a
    // tus checksum was asked, which needs the whole. An upload's file is
    // <id> in the storage beside <id>.info (its acknowledged offset, length
    // and metadata), so a server started again continues the uploads it
    // finds from the offsets they acknowledged. A DELETE of an upload whose
    // append runs takes it at once: the append is answered 404 when it ends. A route's body
    // limit (server::max_body_bytes) bounds an append: a client sends
    // chunks within it. A handle of one word; the expiry's task ends with
    // the last copy
    //
    //     net::http::uploads up(io::dir_fs("/var/uploads").value(),
    //                           {.on_complete = [](const string& id, const string& name, uint64_t n) { ... }});
    //     srv.route("/uploads/", up.serve());
    class uploads {
    public:
        // storage: where the parts go (a dir_fs, a memory_fs in tests); an
        // empty one throws std::invalid_argument
        SGCL_API explicit uploads(const io::fs& storage, const upload_options& o = {});

        SGCL_API handler serve() const;

        // The uploads unfinished now
        SGCL_API size_t unfinished() const noexcept;

        // The same store: copies of one handle
        SGCL_INLINE_HOT friend bool operator==(const uploads& a, const uploads& b) noexcept {
            return a._s == b._s;
        }

    private:
        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT uploads(sgcl::detail::FromWord, const tracked_ptr<detail::UploadsState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::UploadsState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::UploadsState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::UploadsState> _s;
    };

    // How a client sends: the bytes of one append (the reader's bytes kept
    // in memory until the server acknowledged them, so that a cut append is
    // sent again from the server's offset), the retries of a broken
    // connection, a 5xx or an answer with the server's Upload-Offset, and the
    // protocol: the IETF draft at interop version 10, then 6 (tusd's) when
    // the server answers 10 as tus does, then tus (or tus at once:
    // prefer_tus)
    struct upload_client_options {
        size_t chunk = size_t(8) << 20;
        async::retry_policy retry;
        bool prefer_tus = false;
    };

    // The reader's `size` bytes sent as a resumable upload to url (the
    // creation URL): the upload's URL. A retry asks the server's offset
    // (HEAD) and goes on from it; an offset before the bytes held is the
    // error (the reader cannot go back). upload() blocks the thread; a task
    // writes `co_await net::http::async_upload(...)`
    SGCL_API expected<string, io::error> upload(const client& c, const string& url, const io::reader& body, uint64_t size,
                                                const upload_client_options& o = {});

    SGCL_API async::task<expected<string, io::error>> async_upload(client c, string url, io::reader body, uint64_t size,
                                                                   upload_client_options o = {}) noexcept;
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::http::upload_options) == 160);
    static_assert(alignof(sgcl::net::http::upload_options) == 8);
    static_assert(sizeof(sgcl::net::http::uploads) == 8);
    static_assert(alignof(sgcl::net::http::uploads) == 8);
    static_assert(sizeof(sgcl::net::http::upload_client_options) == 64);
    static_assert(alignof(sgcl::net::http::upload_client_options) == 8);
}
#endif
// ABI layout end
