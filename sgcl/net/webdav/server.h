//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/virtual_fs.h>

#include <cstddef>
#include <cstdint>
#include <utility>

// A WebDAV server (RFC 4918, classes 1 and 2) of a directory, as an HTTP
// handler: PROPFIND, PROPPATCH, MKCOL, GET, HEAD, PUT, DELETE, COPY, MOVE,
// LOCK, UNLOCK, OPTIONS, over an io::fs (a directory: dir_fs); every path
// resolved within the tree as the SFTP server's are (io::fs::resolve), so
// that no request reaches outside it.
//
// The tree's calls and the locks' and properties' tables are taken under
// one lock that serves its waiters in turn (DavFairLock). A request holds
// it for its checks and its metadata; the long work lets it go between
// steps: a GET's bytes are read a block at a time, each under the lock,
// and sent outside it; a COPY, a MOVE across devices, a DELETE of a tree
// and a large PUT give it up between files and between blocks, so that
// one request never stops the others for as long as its data takes.
namespace sgcl::inline v1::net::webdav {
    // The settings of a server: where it is mounted, what it allows, who
    // holds its locks and what one request may make
    struct server_options {
        string prefix;                                    // the URL path the root is served under ("/dav"); empty: "/"
        bool read_only = false;                           // only OPTIONS, GET, HEAD, PROPFIND: the rest 403
        size_t max_body = size_t(1) << 30;                // the largest PUT taken; past it 413
        size_t max_xml_body = size_t(1) << 20;            // the largest body of PROPFIND, PROPPATCH, LOCK, MKCOL (XML); past it 413
        function<bool(const http::request&)> authorize;   // each request checked (its Authorization); a refusal 401; empty: none, unless allow_anonymous
        function<string(const http::request&)> principal; // who sends the request (the user authorize let in): a lock is its taker's; empty: one for all
        uint64_t max_copy_bytes = uint64_t(1) << 30;      // the bytes one COPY may make; past them 507, nothing made
        size_t max_copy_entries = 100000;                 // the files and collections one COPY may make; past them 507
        size_t max_property_bytes = size_t(16) << 20;     // the dead properties' bytes the server holds in memory; past them 507
        // a client's locks at most (507 past it, as past the table's 65536;
        // 0 counts as 1): the client is principal's answer where it gives
        // one, else request::authenticated_user(), else the remote address
        // as the request carries it (after real_ip where the program mounts
        // it). Not caught: a client that chooses its identity (many
        // addresses, the addresses of an IPv6 /64, a principal reading
        // unchecked input) fills the table with 64 identities; memory and
        // the work per operation stay bounded. It holds while the key is an
        // address or a checked identity; lifting it takes keying IPv6
        // addresses by their /64 and a principal read only after authorize
        size_t max_locks_per_client = 1024;
        // A client's bytes of the dead properties at most, the client as for
        // max_locks_per_client (a tenth of max_property_bytes by default): a
        // PROPPATCH or a COPY that would pass it 507, as past
        // max_property_bytes. A property counts for the client that set it
        // (or made it by a COPY) until another sets it, it is removed or its
        // resource goes; a MOVE keeps its client. Zero: none
        size_t max_property_bytes_per_client = (size_t(16) << 20) / 10;
        // Without authorize: false (the default) refuses every request, read
        // ones too, with authorize's own 401 and its WWW-Authenticate
        // challenge, before its body is read or the tree is touched; true
        // serves every request as it comes, a server open to whoever
        // reaches it. With authorize set it changes nothing
        bool allow_anonymous = false;
    };

    // A WebDAV server of a directory (RFC 4918, classes 1 and 2), an HTTP
    // handler of a route: the directory's files and collections as
    // resources, properties by PROPFIND (live ones; dead ones PROPPATCH
    // sets, kept in memory), exclusive write locks in memory, each its
    // taker's. Every path is resolved within the root (a ".." or a symlink
    // that leads out stays in it), as the SFTP server's; the calls on the
    // tree then follow no link (a link put on a resolved name's way since
    // is refused, never followed). A GET is streamed
    // a block at a time (a Range of one span answered with 206). A handle
    // of one word: copies share the tree and its locks.
    //
    //     net::webdav::server dav("/srv/files", {.prefix = "/dav", .authorize = check});
    //     srv.route("/dav/", [dav](http::request r, http::response_writer w) { return dav.async_serve(r, w); });
    class server {
    public:
        server() noexcept = default;

        // The directory (io::dir_fs(root)); one that is not there: every
        // request answered with its error
        SGCL_API explicit server(string_view root, const server_options& o = {});

        // Any tree (DESIGN 625): a memory_fs, an overlay, a mapped_fs (a
        // path mapping per user is a mapped_fs; authorize decides on the
        // request); an empty tree throws std::invalid_argument
        SGCL_API explicit server(const io::fs& tree, const server_options& o = {});

        // An HTTP request served: its method's work on the tree, its answer
        // written; after close() 503. An empty handle: logic_error
        async::task<> async_serve(http::request r, http::response_writer w) const {
            return _co_serve(io::detail::held(_s, "net::webdav::server"), std::move(r), std::move(w));
        }

        // The server closed: every request that starts later answered 503
        // without touching the tree; a request at work runs to its end on
        // the open tree. Returns at once, waiting for none. The tree it made
        // of a root is closed once: here when no request is at work, else by
        // the last request as it ends; a tree the program gave is left open,
        // the program's to close. Again: nothing. An empty handle:
        // logic_error
        SGCL_API void close() const;

        explicit operator bool() const noexcept {
            return bool(_s);
        }

        friend bool operator==(const server& a, const server& b) noexcept {
            return a._s == b._s;
        }

    private:
        struct State;   // src/net/webdav/server_state.h (the library's alone)

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT server(sgcl::detail::FromWord, const tracked_ptr<State>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<State>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<State>& _handle_word() const noexcept {
            return _s;
        }

        SGCL_API void _init(const server_options& o);

        SGCL_API static async::task<> _co_serve(tracked_ptr<State> s, http::request r, http::response_writer w) noexcept;

        // The rest of a GET's file sent a block at a time: each flushed (the
        // head, with the Content-Length, goes with the first) before the
        // next is read, so that one block of it is in memory; a file that
        // shrank meanwhile ends the response short of its length (the
        // connection broken off). The handle closed at the end
        SGCL_API static async::task<> _co_stream(tracked_ptr<State> s, http::response_writer w, int handle, uint64_t at, uint64_t end) noexcept;

        tracked_ptr<State> _s;
    };

}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::webdav::server_options) == 144);
    static_assert(alignof(sgcl::net::webdav::server_options) == 8);
    static_assert(sizeof(sgcl::net::webdav::server) == 8);
    static_assert(alignof(sgcl::net::webdav::server) == 8);
}
#endif
// ABI layout end
