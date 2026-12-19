//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/encoding/error.h>
#include <sgcl/io/error.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/response.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/encoding/json.h>
#include <sgcl/io/file.h>

#include <cstdint>

// A file downloaded in one line, and the response's readers that need JSON
// and files: net::http::download(url, path), client::download, and
// response::json, json<T>, save.
namespace sgcl::inline v1::net::http {
    namespace detail {
        // The client of net::http::download: one for the process, made at the
        // first download (Go's http.DefaultClient)
        SGCL_API const client& default_client_instance() noexcept;

        // The response's body appended to an open file: the bytes written,
        // or the first error, and whether it was the file's (a write) or
        // the body's (a read: the network). The buffer is managed: a
        // file's write may run on the blocking pool
        struct BodyWritten {
            expected<uint64_t, io::error> result;
            bool file_failed = false;
        };

        SGCL_API async::task<BodyWritten> write_body(response r, io::file f) noexcept;

        // The response's body into the file, through a temporary beside path
        // renamed over path at the end (io's TempBeside: a name of its own
        // made with O_EXCL, never a file, a link or a FIFO somebody put
        // there: audit codec-enc 1, the same pattern): the bytes written,
        // or the first error (the temporary removed, the file at path as it
        // was). The directory's open, the O_EXCL create, the rename and the
        // removal of a temporary not committed run on the blocking pool, as
        // download()'s calls on its part do: a slow or a network file system
        // never holds the task's worker (final review of P12, finding 2).
        // The pool's job reaches `temp` in this frame, which waits for it
        SGCL_API async::task<expected<uint64_t, io::error>> save_body(response r, string path) noexcept;

        // The ".part" of a download and its ".part.meta" are names others
        // know (the part is continued by a later call), so they are never
        // opened through what somebody put there (audit codec-enc 1, for
        // net's download): a part made anew with whatever is at the name
        // removed first and O_EXCL (create_fresh), a part continued only
        // when it is a regular file of this user's, opened without
        // following a link and without waiting on a FIFO (open_own_regular),
        // the meta read the same way
        SGCL_API expected<io::file, io::error> part_created(const string& part) noexcept;

        SGCL_API expected<io::file, io::error> part_continued(const string& part) noexcept;

        // what an earlier call left: the meta's text and the part's size,
        // each only of a regular file of this user's (else none, and the
        // download starts over)
        SGCL_API optional<pair<string, uint64_t>> part_left(const string& part, const string& meta) noexcept;

        // The status of a response as an error: net::errc::http_status
        // with the method, the URL, the code and its phrase
        SGCL_API io::error status_error(const string& url, int s) noexcept;

        // The validator a resumption's If-Range carries (RFC 9110 §13.1.5):
        // a strong ETag, else the Last-Modified; "" when the response gave
        // neither, and then a download is never continued, since a Range
        // without If-Range would append the bytes of a newer file to the
        // start of an older one
        SGCL_API string resume_validator(const response& r) noexcept;

        // GET of url through the client, a 2xx saved to path. Not resumed
        // (no options): the body through path + ".part", as it always was.
        // With options, the part may be continued: from an earlier call
        // (resume, the URL and the validator read from path + ".part.meta")
        // and within this call (retries, after a body broken off), each
        // time a Range from the part's size with If-Range; a 206 from that
        // byte is appended, a 200 starts the part over, a 416 that says the
        // file is the part's size completes it
        SGCL_API async::task<expected<response, io::error>> download(client c, string url, string path, download_options o) noexcept;

    }

    // The file at url saved to path through a client of the process's (curl
    // -fo path url): the body streamed through path + ".part", a status
    // other than 2xx the error net::errc::http_status and no file; the
    // response, its body read. A body broken off is continued from where it
    // stopped (Range with If-Range) o.retries times, when the server named a
    // strong validator; o.resume continues a part an earlier call left. From
    // a thread; a task writes `co_await net::http::async_download(url, path)`
    SGCL_API expected<response, io::error> download(const string& url, const string& path, const download_options& o = {});

    SGCL_API async::task<expected<response, io::error>> async_download(string url, string path, download_options o = {}) noexcept;

    // --- response: the readers that need JSON and files ---

    template<class T>
    SGCL_INLINE_HOT expected<T, io::error> response::json() const {
        return async_json<T>().wait();
    }

    template<class T>
    async::task<expected<T, io::error>> response::async_json() const noexcept {
        auto text = co_await async_text();
        if (!text) {
            co_return unexpected(text.error());
        }
        auto v = encoding::json::parse<T>(*text);
        if (!v) {
            co_return unexpected(encoding::detail::to_io_error(v.error(), "json"));
        }
        co_return std::move(*v);
    }
}
