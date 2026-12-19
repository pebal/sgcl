//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/io/detail/bind.h>

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/io/error.h>
#include <sgcl/net/webdav/types.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/request.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/time/datetime.h>

#include <chrono>
#include <string>
#include <string_view>
#include <utility>

// A WebDAV client (RFC 4918) over an HTTP client: a remote tree listed,
// read, written, made, removed, copied, moved and locked
namespace sgcl::inline v1::net::webdav {
    namespace detail {
        // A failure's status as the errno a file system would give
        SGCL_API io::error dav_status_error(int status, const char* op, const std::string& path) noexcept;

        // RFC 1123's date (getlastmodified) read
        SGCL_API optional<time::datetime> dav_parse_date(std::string_view s) noexcept;

        // A multistatus read into resources: each response's href decoded
        // and made relative to the base path, its 200 propstat's properties
        SGCL_API expected<vector<resource>, io::error> dav_read_multistatus(const std::string& text, const std::string& base_path, const char* op, const std::string& path);

        inline constexpr const char* DavPropfind =
            "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<D:propfind xmlns:D=\"DAV:\"><D:prop><D:resourcetype/><D:getcontentlength/><D:getlastmodified/>"
            "<D:getetag/><D:getcontenttype/></D:prop></D:propfind>";
    }

    // The settings of a client
    struct client_options {
        string user;          // HTTP Basic credentials; empty: none (or the URL's)
        crypto::secret_text password;   // kept by the client as the Basic credential it sends with every request
    };

    // A client of a WebDAV server's tree, the URL's path its root ("/" of
    // the calls). Paths name resources under the root ("/docs/a.txt");
    // a failure is the errno a file system would give: ENOENT for a
    // resource or a parent that is not there, EEXIST for one that is,
    // EACCES for a refusal, EBUSY for a locked one; another status is
    // net::errc::http_status. A handle of one word.
    //
    //     net::webdav::client dav("https://files.example.com/dav/", {.user = "alice", .password = "secret"});
    //     for (auto& r : *dav.list("/")) println("{} {}", r.path, r.size);
    class client {
        struct State;   // src/net/webdav/client_state.h (the library's alone)

    public:
        client() noexcept = default;

        // A client of the tree through an HTTP client of the default
        // settings, the handle's own: close() closes it
        SGCL_API explicit client(string_view url, const client_options& o = {});

        // The same through the program's HTTP client (its TLS, proxy,
        // timeouts): its settings taken now, its credentials among them;
        // close() ends the handle's use of it, the program's client staying
        // open
        SGCL_API client(string_view url, const http::client& h, const client_options& o = {});

        // The members of a collection (PROPFIND, Depth 1), the collection itself left out
        // `list(...)` on this thread, `co_await async_list(...)` in a task
        expected<vector<resource>, io::error> list(const string& path = string("/")) const {
            return async_list(path).wait();
        }

        async::task<expected<vector<resource>, io::error>> async_list(string path = string("/")) const {
            return _co_list(io::detail::held(_s, "net::webdav::client"), std::move(path));
        }

        // A resource's properties (PROPFIND, Depth 0)
        // `stat(...)` on this thread, `co_await async_stat(...)` in a task
        expected<resource, io::error> stat(const string& path) const {
            return async_stat(path).wait();
        }

        async::task<expected<resource, io::error>> async_stat(string path) const {
            return _co_stat(io::detail::held(_s, "net::webdav::client"), std::move(path));
        }

        // A file's bytes (GET)
        // `read(...)` on this thread, `co_await async_read(...)` in a task
        expected<string, io::error> read(const string& path) const {
            return async_read(path).wait();
        }

        async::task<expected<string, io::error>> async_read(string path) const {
            return _co_read(io::detail::held(_s, "net::webdav::client"), std::move(path));
        }

        // A file made or replaced with the bytes (PUT); its parent must exist
        // `write(...)` on this thread, `co_await async_write(...)` in a task
        expected<void, io::error> write(const string& path, const string& data) const {
            return async_write(path, data).wait();
        }

        async::task<expected<void, io::error>> async_write(string path, string data) const {
            return _co_simple(io::detail::held(_s, "net::webdav::client"), string("PUT"), std::move(path), std::move(data), string(), string(), "webdav write");
        }

        // A collection made (MKCOL); its parent must exist
        // `mkdir(...)` on this thread, `co_await async_mkdir(...)` in a task
        expected<void, io::error> mkdir(const string& path) const {
            return async_mkdir(path).wait();
        }

        async::task<expected<void, io::error>> async_mkdir(string path) const {
            return _co_simple(io::detail::held(_s, "net::webdav::client"), string("MKCOL"), std::move(path), string(), string(), string(), "webdav mkdir");
        }

        // A file or a whole collection removed (DELETE)
        // `remove(...)` on this thread, `co_await async_remove(...)` in a task
        expected<void, io::error> remove(const string& path) const {
            return async_remove(path).wait();
        }

        async::task<expected<void, io::error>> async_remove(string path) const {
            return _co_simple(io::detail::held(_s, "net::webdav::client"), string("DELETE"), std::move(path), string(), string(), string(), "webdav remove");
        }

        // A copy of a file or a collection's tree (COPY); with overwrite
        // false, EEXIST for a destination there
        // `copy(...)` on this thread, `co_await async_copy(...)` in a task
        expected<void, io::error> copy(const string& from, const string& to, bool overwrite = true) const {
            return async_copy(from, to, overwrite).wait();
        }

        async::task<expected<void, io::error>> async_copy(string from, string to, bool overwrite = true) const {
            return _co_simple(io::detail::held(_s, "net::webdav::client"), string("COPY"), std::move(from), string(), std::move(to), string(overwrite ? "T" : "F"), "webdav copy");
        }

        // A file or a collection moved or renamed (MOVE)
        // `move(...)` on this thread, `co_await async_move(...)` in a task
        expected<void, io::error> move(const string& from, const string& to, bool overwrite = true) const {
            return async_move(from, to, overwrite).wait();
        }

        async::task<expected<void, io::error>> async_move(string from, string to, bool overwrite = true) const {
            return _co_simple(io::detail::held(_s, "net::webdav::client"), string("MOVE"), std::move(from), string(), std::move(to), string(overwrite ? "T" : "F"), "webdav move");
        }

        // An exclusive write lock (LOCK) for the timeout: its token, which
        // write, remove and move of the resource then need (if_token) and
        // unlock takes
        // `lock(...)` on this thread, `co_await async_lock(...)` in a task
        expected<string, io::error> lock(const string& path, duration timeout = std::chrono::hours(1)) const {
            return async_lock(path, timeout).wait();
        }

        async::task<expected<string, io::error>> async_lock(string path, duration timeout = std::chrono::hours(1)) const {
            return _co_lock(io::detail::held(_s, "net::webdav::client"), std::move(path), timeout);
        }

        // The lock of the token taken off (UNLOCK)
        // `unlock(...)` on this thread, `co_await async_unlock(...)` in a task
        expected<void, io::error> unlock(const string& path, const string& token) const {   // rules-lint: ok a lock token, not a credential
            return async_unlock(path, token).wait();
        }

        async::task<expected<void, io::error>> async_unlock(string path, string token) const {   // rules-lint: ok the same
            return _co_simple(io::detail::held(_s, "net::webdav::client"), string("UNLOCK"), std::move(path), string(), string(), string(), "webdav unlock", string::concat("<", token, ">"));
        }

        // The token of a lock the calls that change a resource present (the
        // If header); empty: none. Sent with every call, on any path: its
        // second list, (Not <DAV:no-lock>), always holds (RFC 4918 §10.4.8),
        // so a call to a resource the lock does not cover is not refused
        // with 412, and a lock that ended no longer gets in the way. Kept
        // (one store of the string's word, atomic: a call in progress on
        // another thread sends the old token or the new one, whole)
        SGCL_API void if_token(const string& token) const;   // rules-lint: ok a lock token, not a credential

        // The work ended, for every copy of the handle: the Basic credential
        // zeroed (at once, or by the call reading it beside this), the copy
        // of the HTTP client's credentials zeroed and the pool's spaces
        // answered with them dropped; an HTTP client the handle made closed
        // (http::client::close: a call in flight ends with io::errc::closed),
        // one the program gave left open, its idle connections closed. A
        // call after it answers io::errc::closed; a second close() does
        // nothing more. Throws std::logic_error on an empty handle
        SGCL_API void close() const;

        explicit operator bool() const noexcept {
            return bool(_s);
        }

        friend bool operator==(const client& a, const client& b) noexcept {
            return a._s == b._s;
        }

    private:
        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT client(sgcl::detail::FromWord, const tracked_ptr<State>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<State>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<State>& _handle_word() const noexcept {
            return _s;
        }

        SGCL_API static std::string _url(const State& s, const string& path);

        SGCL_API static http::request _request(const State& s, const char* method, const string& path);

        SGCL_API static async::task<expected<vector<resource>, io::error>> _co_propfind(tracked_ptr<State> s, string path, const char* depth, const char* op) noexcept;

        SGCL_API static async::task<expected<vector<resource>, io::error>> _co_list(tracked_ptr<State> s, string path) noexcept;

        SGCL_API static async::task<expected<resource, io::error>> _co_stat(tracked_ptr<State> s, string path) noexcept;

        SGCL_API static async::task<expected<string, io::error>> _co_read(tracked_ptr<State> s, string path) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_simple(tracked_ptr<State> s, string method, string path, string body, string destination, string overwrite,
                                                                 const char* op, string lock_token = string()) noexcept;

        SGCL_API static async::task<expected<string, io::error>> _co_lock(tracked_ptr<State> s, string path, duration timeout) noexcept;

        tracked_ptr<State> _s;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::webdav::client_options) == 96);
    static_assert(alignof(sgcl::net::webdav::client_options) == 8);
    static_assert(sizeof(sgcl::net::webdav::client) == 8);
    static_assert(alignof(sgcl::net::webdav::client) == 8);
}
#endif
// ABI layout end
