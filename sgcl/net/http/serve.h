//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/array.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/server.h>
#include <sgcl/net/tls.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/io/file.h>

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace sgcl::inline v1::io {
    class fs;        // virtual_fs.h
    class fs_file;   // fs_file.h
}

// A directory served over HTTP in one call, a handler over https with the
// certificate and the key read from their files, and what a handler of the
// program's answers a file or content with: net::http::serve, serve_tls,
// file_server, serve_file, serve_content. The answers hold to RFC 9110's
// validators, conditional requests and ranges (detail/content.h), as Go's
// ServeContent answers them.
namespace sgcl::inline v1::net::http {
    // How a served file's ETag is made
    enum class etag_kind : uint8_t {
        none,     // no ETag: the conditionals and If-Range go by Last-Modified alone
        weak,     // W/"<size>-<modified, in ns>" in hex, of the file's metadata: nothing read
        strong,   // "<XXH3-128 of the bytes>" in hex: the bytes read once, the digest kept per file
    };

    // How the files and the content are answered (serve, file_server,
    // serve_file, serve_content)
    struct serve_options {
        etag_kind etag = etag_kind::weak;   // the ETag made for a representation that has none of the handler's
        bool ranges = true;                 // Range answered (206, multipart/byteranges); false: Accept-Ranges: none, the whole body
        // --- a file_server's (and serve()'s)
        bool precompressed = true;          // name.br, name.zst, name.gz beside a file served by Accept-Encoding (its q-values;
                                            // br, zstd, gzip at equal ones): Content-Encoding, an ETag of the variant's own,
                                            // Vary: Accept-Encoding on every file
        bool immutable_fingerprints = true; // a name with a content fingerprint (stem.<8 to 64 of 0-9a-z, a digit among them>.ext,
                                            // as http::assets makes them): Cache-Control: public, max-age=31536000, immutable
        string fallback;                    // a file ("index.html") a GET or HEAD gets (200) for a missing name without an
                                            // extension that accepts text/html: the client routes of a single-page app;
                                            // a missing name with an extension stays 404. Empty: none
        string cache_control;               // Cache-Control of every other file ("no-cache" for an app's index.html); empty: none
    };

    namespace detail {
        // What fstat says of a file: the strong digests' key, its length and
        // its time
        struct FileStamp {
            uint64_t device = 0;
            uint64_t inode = 0;
            uint64_t size = 0;
            int64_t modified_ns = 0;
            bool regular = false;
            bool directory = false;

            SGCL_INLINE_HOT bool operator==(const FileStamp& o) const noexcept {
                return device == o.device && inode == o.inode && size == o.size && modified_ns == o.modified_ns;
            }
        };

        SGCL_API optional<FileStamp> file_stamp(int fd) noexcept;

        // v in lower-case hex, no leading zeros
        SGCL_API void append_hex(std::string& out, uint64_t v);

        SGCL_API void append_hex(std::string& out, const array<byte, 16>& d);

        // The strong digests of the files served by the process, by what
        // fstat says of them (device, inode, size, time to the nanosecond):
        // a file's bytes read once while it stays as it is. Plain memory
        // under a mutex, never freed (a static destructor may still serve a
        // request), dropped whole past StrongDigestsMax files
        struct StrongDigests {
            struct KeyHash {
                SGCL_INLINE_HOT size_t operator()(const FileStamp& k) const noexcept {
                    uint64_t h = k.inode * 0x9E3779B97F4A7C15ull ^ k.device ^ (k.size << 1) ^ uint64_t(k.modified_ns) * 0xC2B2AE3D27D4EB4Full;
                    return size_t(h ^ (h >> 29));
                }
            };
            std::mutex lock;
            std::unordered_map<FileStamp, array<byte, 16>, KeyHash> digests;
        };

        inline constexpr size_t StrongDigestsMax = 4096;

        SGCL_API StrongDigests& strong_digests() noexcept;

        // The digest of the file's bytes (XXH3-128), read from its start by
        // pread in blocks of plain memory; nullopt when a read fails or the
        // file changed while it was read
        SGCL_API optional<array<byte, 16>> file_digest(int fd, const FileStamp& st) noexcept;

        // The ETag of a file by the kind asked: "" for none
        SGCL_API std::string file_etag(etag_kind kind, int fd, const FileStamp& st) noexcept;

        // The ETag of bytes in memory: weak, of their 64-bit digest; strong,
        // of the 128-bit one
        SGCL_API std::string bytes_etag(etag_kind kind, const slice<const byte>& data) noexcept;

        // What is answered: a regular file (its descriptor, read by pread
        // and sent by sendfile) or bytes in memory, `size` of them
        struct ServedContent {
            const io::file* file = nullptr;
            const io::fs_file* tree_file = nullptr;   // a file of a tree, read by read_at in blocks
            slice<const byte> bytes;
            uint64_t size = 0;
        };

        // Parts of a multipart/byteranges answer past this are not built in
        // memory: the whole body goes instead (RFC 9110 §14.2 lets a server
        // ignore a Range)
        inline constexpr uint64_t MultipartRangesMax = uint64_t(16) << 20;

        SGCL_API void write_piece(WriterImpl& w, const ServedContent& c, uint64_t at, uint64_t n);

        // The answer to a request for the content, its validators known:
        // the handler's ETag and Last-Modified on the writer first, else
        // `etag` and `modified` (in whole seconds; nullopt, or the epoch,
        // for none), then the preconditions, Content-Type by the name, the
        // ranges, the body
        SGCL_API void answer_content(const request& req, response_writer w, std::string_view name, const ServedContent& c,
                                   const serve_options& o, std::string etag, optional<int64_t> modified);

        // An open file answered, what fstat said of it known: its length,
        // its time and its tag (and its bytes, for a strong tag)
        SGCL_API void answer_stamped(const request& req, response_writer w, std::string_view name, const io::file& f, const FileStamp& st,
                                   const serve_options& o);

        // An open file answered: fstat first; one that is not a regular
        // file is 500 (a pipe has no length to range over)
        SGCL_API void answer_file(const request& req, response_writer w, std::string_view name, const io::file& f, const serve_options& o);

        // A file to serve, opened: what it is, and the file and its stamp
        // when it is a regular one
        struct OpenedFile {
            enum kind_t : uint8_t { missing, directory, other, regular } kind = missing;
            io::file file;
            FileStamp stamp;
        };

        // The file at path opened for reading and its fstat, two calls of
        // the system as Go's os.Open and Stat: O_NONBLOCK, so that the open
        // of a FIFO does not wait for a writer (a regular file's reads,
        // pread and sendfile take no notice of the flag); anything but a
        // regular file closed at once
        SGCL_API OpenedFile open_served(const string& path) noexcept;

        // The file at path answered: not there, or not a regular file, 404
        SGCL_API void answer_path(const request& req, response_writer w, const string& path, const serve_options& o);

        // One request for a file under the directory: the name through
        // io::path::under, so that no name reaches a file outside it
        // ("..%2f" included); a directory by its index.html, the URL of a
        // directory without its slash redirected (301) to it with one; a
        // name that is not a file, or not under the directory, 404. Then
        // the file answered: Content-Type by the extension, Last-Modified,
        // the ETag of the options, the conditionals and the ranges, the
        // body by sendfile over TCP
        SGCL_API void serve_under(const string& directory, const string& name, const request& req, response_writer w, const serve_options& o);

        // The name a file server serves for a request: the route's {path...}
        // value when the route has one ("" for the directory itself), else
        // the URL's path without its first slash, unescaped
        SGCL_API string served_name(const request& req);
    }

    namespace detail {
        struct FileServerState;   // src/net/http/serve.cpp (the library's alone)
    }

    // The handler serve() runs, for a server of the program's (Go's
    // http.FileServer): the route's {path...} value is the name under the
    // directory (or in the tree), or the URL's path when the route has no
    // such wildcard:
    //
    //     srv.route("GET /static/{path...}", net::http::file_server("public"));
    //     srv.route("GET /{path...}", net::http::file_server(io::embedded_fs(app_files), {.fallback = "index.html"}));
    //
    // A handle of one word: copies share the directory or the tree, the
    // options and what is known of the files' precompressed variants (a
    // table of up to 4096 names, each looked at again after a second)
    class file_server {
    public:
        // The disk's directory, its files opened by their paths (a name
        // through io::path::under, which keeps it inside by its text; a link
        // inside the directory is followed, as Go's http.Dir follows it)
        SGCL_API explicit file_server(const string& directory, const serve_options& o = {}) noexcept;

        // Any tree (io::fs): a dir_fs (its files sent by sendfile, a link
        // never followed out of it), files embedded in the program, a tree in
        // memory, an overlay of them; a name that is no valid name of a tree
        // ("a//b", "./a") is 404; an empty tree throws std::invalid_argument
        SGCL_API explicit file_server(const io::fs& tree, const serve_options& o = {});

        SGCL_API void operator()(request req, response_writer w) const;

    private:
        tracked_ptr<detail::FileServerState> _s;
    };

    // The file at path answered to the request (Go's http.ServeFile): the
    // preconditions (If-Match, If-Unmodified-Since, If-None-Match,
    // If-Modified-Since), the ranges with If-Range, Content-Type by the
    // extension unless the writer has one, Last-Modified, the ETag of the
    // options unless the writer has one. The path is used as given
    // (io::path::under keeps a user's name inside a directory); not there,
    // or not a regular file, 404
    SGCL_INLINE_HOT void serve_file(const request& req, const response_writer& w, const string& path, const serve_options& o = {}) {
        detail::answer_path(req, w, path, o);
    }

    // Content answered to the request (Go's http.ServeContent): an open
    // regular file, its length and time from fstat and its bytes from its
    // start (whatever its position), or bytes in memory. `name` gives the
    // Content-Type by its extension when the writer has none. An ETag or a
    // Last-Modified the handler set on the writer first is the validator;
    // else the options' ETag (of the file's size and time, or of the
    // bytes' digest)
    SGCL_INLINE_HOT void serve_content(const request& req, const response_writer& w, string_view name, const io::file& content, const serve_options& o = {}) {
        detail::answer_file(req, w, name, content, o);
    }

    SGCL_API void serve_content(const request& req, const response_writer& w, string_view name, const slice<const byte>& content, const serve_options& o = {});

    namespace detail {
        SGCL_INLINE_HOT server file_server(const string& directory, const serve_options& o = {}) noexcept {
            server srv;
            srv.route("GET /{path...}", http::file_server(directory, o));
            return srv;
        }

        // A certificate chain and its key from their files (PEM), the key
        // read into unmanaged memory
        SGCL_API expected<net::tls::config, io::error> tls_from_files(string_view certificate_file, string_view key_file);
    }

    // The files of a directory over HTTP until the server stops, as Go's
    // http.ListenAndServe(address, http.FileServer(http.Dir(directory))):
    //
    //     net::http::serve(":8080", "public");
    //
    // GET and HEAD of /a/b.txt send directory/a/b.txt; a name that would
    // leave the directory (a "..", or "..%2f" before it is unescaped) is 404
    // and nothing is opened; a directory is its index.html (no listing), a
    // file that is not there, or is not a regular file (a FIFO), 404.
    // Content-Type by the extension, Last-Modified, a weak ETag of the
    // file's size and time (the options choose), the conditional requests
    // (304, 412) and the ranges (206, multipart/byteranges, 416), the file
    // sent by sendfile. From a thread of the program; a task writes
    // `co_await net::http::async_serve(address, directory)`
    SGCL_API expected<void, io::error> serve(const string& address, const string& directory, const serve_options& o = {});

    SGCL_API async::task<expected<void, io::error>> async_serve(string address, string directory, serve_options o = {}) noexcept;

    // A handler for every path over https, the certificate chain and its
    // private key read from their PEM files (the key never in managed
    // memory), h2 and http/1.1 by ALPN, as Go's http.ListenAndServeTLS:
    //
    //     net::http::serve_tls(":8443", "cert.pem", "key.pem", [](net::http::request req, net::http::response_writer w) { ... });
    //
    // A file that cannot be read, or a key that is not the certificate's,
    // is the error, before anything listens
    template<class H>
    SGCL_INLINE_HOT expected<void, io::error> serve_tls(const string& address, string_view certificate_file, string_view key_file, H handler) {
        auto cfg = detail::tls_from_files(certificate_file, key_file);
        if (!cfg) {
            return unexpected(cfg.error());
        }
        server srv;
        srv.route("/", std::move(handler));
        return srv.serve_tls(address, *cfg);
    }

    // The same with a TLS config of the program's: an identity of its own,
    // or identity_for (acme::manager's tls_config(), certificates obtained
    // and renewed by themselves):
    //
    //     net::http::serve_tls(":443", manager.tls_config(), handler);
    //
    // The config's ALPN list completed as server::serve_tls completes it
    template<class H>
    SGCL_INLINE_HOT expected<void, io::error> serve_tls(const string& address, const net::tls::config& c, H handler) {
        server srv;
        srv.route("/", std::move(handler));
        return srv.serve_tls(address, c);
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::http::serve_options) == 24);
    static_assert(alignof(sgcl::net::http::serve_options) == 8);
    static_assert(sizeof(sgcl::net::http::file_server) == 8);
    static_assert(alignof(sgcl::net::http::file_server) == 8);
}
#endif
// ABI layout end
