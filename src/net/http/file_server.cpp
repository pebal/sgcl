//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// http::file_server (serve.h): a directory of the disk or a tree (io::fs),
// the precompressed variants of its files, the immutable caching of
// fingerprinted names and the fallback of a single-page app
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/path.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/serve.h>
#include <sgcl/net/http/status.h>
#include <src/net/http/file_server_state.h>
#include <sgcl/concurrent/cache.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/io/fs_file.h>
#include <sgcl/io/virtual_fs.h>
#include <src/io/fs_file_state.h>
#include <sgcl/hash/xxh3.h>
#include <src/net/http/detail/mime.h>
#include <src/net/http/detail/negotiate.h>
#include <src/net/http/request_state.h>
#include <src/net/http/response_writer_state.h>

#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::net::http {
    namespace detail {
        // What is known of a file's precompressed variants: which of them
        // are there (CodingBr | CodingZstd | CodingGzip), looked at once a
        // second at most per name
        struct VariantHash {
            using is_transparent = void;

            SGCL_INLINE_HOT size_t operator()(std::string_view s) const noexcept {
                return sgcl::detail::KeyedHash()(s);
            }

            SGCL_INLINE_HOT size_t operator()(const string& s) const noexcept {
                return sgcl::detail::KeyedHash()(s.as_string_view());
            }
        };

        struct VariantEqual {
            using is_transparent = void;

            SGCL_INLINE_HOT bool operator()(const string& a, const string& b) const noexcept {
                return a.as_string_view() == b.as_string_view();
            }

            SGCL_INLINE_HOT bool operator()(std::string_view a, const string& b) const noexcept {
                return a == b.as_string_view();
            }

            SGCL_INLINE_HOT bool operator()(const string& a, std::string_view b) const noexcept {
                return a.as_string_view() == b;
            }
        };

        using VariantTable = concurrent::cache<string, uint8_t, VariantHash, VariantEqual>;

        inline constexpr size_t VariantTableMax = 4096;

        struct FileServerState {
            // weighed one an entry: the table's buckets grow with the files
            // served, not made for VariantTableMax up front
            FileServerState()
            : variants(VariantTableMax, VariantTable::options{.ttl = std::chrono::seconds(1), .weight = [](const string&, const uint8_t&) -> size_t {
                                                                   return 1;
                                                               }}) {
            }

            string directory;   // the disk's, when tree is none
            io::fs tree;
            bool on_tree = false;
            serve_options options;
            VariantTable variants;
        };

        bool fingerprinted(std::string_view name) noexcept {
            const size_t slash = name.rfind('/');
            const std::string_view last = slash == std::string_view::npos ? name : name.substr(slash + 1);
            const size_t ext = last.rfind('.');
            if (ext == std::string_view::npos || ext == 0) {
                return false;
            }
            const size_t dot = last.rfind('.', ext - 1);
            if (dot == std::string_view::npos || dot == 0) {
                return false;
            }
            const std::string_view print = last.substr(dot + 1, ext - dot - 1);
            if (print.size() < 8 || print.size() > 64) {
                return false;
            }
            bool digit = false;
            for (char c : print) {
                if (c >= '0' && c <= '9') {
                    digit = true;
                } else if (c < 'a' || c > 'z') {
                    return false;
                }
            }
            return digit;
        }

        bool has_extension(std::string_view name) noexcept {
            const size_t slash = name.rfind('/');
            const std::string_view last = slash == std::string_view::npos ? name : name.substr(slash + 1);
            const size_t dot = last.rfind('.');
            return dot != std::string_view::npos && dot > 0;
        }

        // The caching fields of a file served, unless the handler set its own
        void cache_fields(const FileServerState& s, std::string_view name, WriterImpl& w) {
            if (s.options.precompressed) {
                add_vary(w.fields, "Accept-Encoding");
            }
            if (HeadersAccess::count(w.fields, "cache-control")) {
                return;
            }
            if (s.options.immutable_fingerprints && fingerprinted(name)) {
                w.fields.set("Cache-Control", "public, max-age=31536000, immutable");
            } else if (!s.options.cache_control.empty()) {
                w.fields.set("Cache-Control", s.options.cache_control);
            }
        }

        // An ETag of a variant: the identity's form with the coding inside
        // the quotes, so that no two representations share one
        std::string variant_etag(std::string tag, unsigned coding) {
            if (tag.size() >= 2 && tag.back() == '"') {
                tag.pop_back();
                tag += '-';
                tag += coding_name(coding);
                tag += '"';
            }
            return tag;
        }

        // ---- the disk's directory ------------------------------------

        // The variants of a file on the disk: a stat of each
        uint8_t disk_variants(const string& path) noexcept {
            uint8_t mask = 0;
            for (unsigned c : {CodingBr, CodingZstd, CodingGzip}) {
                const string v = string::concat(path.as_string_view(), coding_suffix(c));
                struct ::stat st;
                if (::stat(v.c_str(), &st) == 0 && S_ISREG(st.st_mode)) {
                    mask |= uint8_t(c);
                }
            }
            return mask;
        }

        // A variant of a file of the disk answered, the file's path known:
        // true when it was there
        bool answer_disk_variant(FileServerState& s, const string& path, unsigned c, const request& req, response_writer& w) {
            auto& wi = *WriterAccess::impl(w);
            const string vpath = string::concat(path.as_string_view(), coding_suffix(c));
            auto v = open_served(vpath);
            if (v.kind != OpenedFile::regular) {
                return false;
            }
            cache_fields(s, path.as_string_view(), wi);
            wi.fields.set("Content-Encoding", string(coding_name(c)));
            std::string etag;
            if (!HeadersAccess::count(wi.fields, "etag")) {
                etag = variant_etag(file_etag(s.options.etag, v.file.fd(), v.stamp), c);
            }
            if (!HeadersAccess::count(wi.fields, "content-type")) {
                wi.fields.set("Content-Type", content_type_of(path.as_string_view()));
            }
            ServedContent content;
            content.file = &v.file;
            content.size = v.stamp.size;
            const int64_t ns = v.stamp.modified_ns;
            answer_content(req, w, path.as_string_view(), content, s.options, std::move(etag), ns >= 0 ? ns / 1000000000 : -((-ns + 999999999) / 1000000000));
            return true;
        }

        enum class Served : uint8_t { done, missing, directory };

        // The file at a path of the disk answered: its variant first when
        // the table says it has the one the client takes (two calls of the
        // system, as the file itself costs), else the file opened (a
        // directory said so), its variants looked at when the table has
        // none for it
        Served answer_disk(FileServerState& s, const string& path, const request& req, response_writer& w, const CodingWeights& weights) {
            const bool variants = weights.acceptable && s.options.precompressed;
            optional<uint8_t> mask;
            if (variants) {
                mask = s.variants.get(path.as_string_view());
                if (mask) {
                    if (const unsigned c = choose_coding(weights, *mask)) {
                        if (answer_disk_variant(s, path, c, req, w)) {
                            return Served::done;
                        }
                        s.variants.erase(path.as_string_view());   // gone since: looked at again
                        mask.reset();
                    }
                }
            }
            auto main = open_served(path);
            if (main.kind == OpenedFile::directory) {
                return Served::directory;
            }
            if (main.kind != OpenedFile::regular) {
                return Served::missing;
            }
            if (variants && !mask) {
                mask = disk_variants(path);
                s.variants.put(path, *mask);
                if (const unsigned c = choose_coding(weights, *mask)) {
                    if (answer_disk_variant(s, path, c, req, w)) {
                        return Served::done;
                    }
                }
            }
            cache_fields(s, path.as_string_view(), *WriterAccess::impl(w));
            answer_stamped(req, w, path.as_string_view(), main.file, main.stamp, s.options);
            return Served::done;
        }

        // ---- a tree ----------------------------------------------------

        uint8_t tree_variants(const io::fs& tree, const string& name) {
            uint8_t mask = 0;
            for (unsigned c : {CodingBr, CodingZstd, CodingGzip}) {
                auto st = tree.stat(string::concat(name.as_string_view(), coding_suffix(c)));
                if (st && st->is_regular()) {
                    mask |= uint8_t(c);
                }
            }
            return mask;
        }

        // A file of the tree answered: one of a dir_fs by its descriptor
        // (sendfile), any other by read_at
        void answer_tree_file(FileServerState& s, const io::fs_file& f, const io::file_info& info, std::string_view type_name, const request& req,
                              response_writer& w, unsigned coding) {
            auto& wi = *WriterAccess::impl(w);
            const auto& st = io::detail::FsFileAccess::state(f);
            if (auto* disk = dynamic_cast<io::detail::DiskFsFile*>(st.get())) {
                if (auto stamp = file_stamp(disk->file.fd()); stamp && stamp->regular) {
                    std::string etag;
                    if (!HeadersAccess::count(wi.fields, "etag")) {
                        etag = file_etag(s.options.etag, disk->file.fd(), *stamp);
                        if (coding) {
                            etag = variant_etag(std::move(etag), coding);
                        }
                    }
                    if (!HeadersAccess::count(wi.fields, "content-type")) {
                        wi.fields.set("Content-Type", content_type_of(type_name));
                    }
                    ServedContent c;
                    c.file = &disk->file;
                    c.size = stamp->size;
                    const int64_t ns = stamp->modified_ns;
                    answer_content(req, w, type_name, c, s.options, std::move(etag), ns >= 0 ? ns / 1000000000 : -((-ns + 999999999) / 1000000000));
                    return;
                }
            }
            // any other tree: its size and time from the info, the tag of
            // them (weak) or of the bytes (strong: read once a request)
            std::string etag;
            if (!HeadersAccess::count(wi.fields, "etag")) {
                const int64_t mod = std::chrono::duration_cast<std::chrono::nanoseconds>(info.modified.time_since_epoch()).count();
                if (s.options.etag == etag_kind::weak) {
                    etag = "W/\"";
                    append_hex(etag, info.size);
                    etag += '-';
                    append_hex(etag, uint64_t(mod));
                    etag += '"';
                } else if (s.options.etag == etag_kind::strong) {
                    hash::xxh3_128 h;
                    byte block[16384];
                    uint64_t at = 0;
                    bool whole = true;
                    while (at < info.size) {
                        auto got = f.read_at(span<byte>(block, sizeof block), at);
                        if (!got || *got == 0) {
                            whole = false;
                            break;
                        }
                        h.update(span<const byte>(block, *got));
                        at += *got;
                    }
                    if (whole) {
                        etag = "\"";
                        append_hex(etag, h.digest());
                        etag += '"';
                    }
                }
                if (coding) {
                    etag = variant_etag(std::move(etag), coding);
                }
            }
            if (!HeadersAccess::count(wi.fields, "content-type")) {
                wi.fields.set("Content-Type", content_type_of(type_name));
            }
            ServedContent c;
            c.tree_file = &f;
            c.size = info.size;
            const int64_t seconds = std::chrono::duration_cast<std::chrono::seconds>(info.modified.time_since_epoch()).count();
            answer_content(req, w, type_name, c, s.options, std::move(etag), seconds);
        }

        // A file of the tree answered, in its chosen variant when it has
        // one; a directory said so
        Served answer_tree(FileServerState& s, const string& name, const request& req, response_writer& w, const CodingWeights& weights) {
            auto& wi = *WriterAccess::impl(w);
            const bool variants = weights.acceptable && s.options.precompressed;
            optional<uint8_t> mask;
            auto variant = [&](unsigned c) -> bool {
                const string vname = string::concat(name.as_string_view(), coding_suffix(c));
                if (auto f = s.tree.open_file(vname)) {
                    if (auto info = f->stat(); info && info->is_regular()) {
                        cache_fields(s, name.as_string_view(), wi);
                        wi.fields.set("Content-Encoding", string(coding_name(c)));
                        answer_tree_file(s, *f, *info, name.as_string_view(), req, w, c);
                        return true;
                    }
                }
                return false;
            };
            if (variants) {
                mask = s.variants.get(name.as_string_view());
                if (mask) {
                    if (const unsigned c = choose_coding(weights, *mask)) {
                        if (variant(c)) {
                            return Served::done;
                        }
                        s.variants.erase(name.as_string_view());
                        mask.reset();
                    }
                }
            }
            auto f = s.tree.open_file(name);
            if (!f) {
                // a directory: EISDIR from the trees of the library; asked
                // of any other's stat
                if (f.error().code() == std::errc::is_a_directory) {
                    return Served::directory;
                }
                if (f.error().code() != std::errc::no_such_file_or_directory) {
                    if (auto st = s.tree.stat(name); st && st->is_directory()) {
                        return Served::directory;
                    }
                }
                return Served::missing;
            }
            auto info = f->stat();
            if (!info) {
                return Served::missing;
            }
            if (info->is_directory()) {
                return Served::directory;
            }
            if (!info->is_regular()) {
                return Served::missing;
            }
            if (variants && !mask) {
                mask = tree_variants(s.tree, name);
                s.variants.put(name, *mask);
                if (const unsigned c = choose_coding(weights, *mask)) {
                    if (variant(c)) {
                        return Served::done;
                    }
                }
            }
            cache_fields(s, name.as_string_view(), wi);
            answer_tree_file(s, *f, *info, name.as_string_view(), req, w, 0);
            return Served::done;
        }

        // The single-page app's fallback: a GET or HEAD of a name without
        // an extension, by a client that takes text/html
        bool wants_fallback(const FileServerState& s, const RequestImpl& req, std::string_view name) noexcept {
            if (s.options.fallback.empty() || has_extension(name)) {
                return false;
            }
            const std::string_view m = req.method.as_string_view();
            if (m != "GET" && m != "HEAD") {
                return false;
            }
            static constexpr std::string_view html[1] = {"text/html"};
            return best_media(req.fields, html, 1) == 0;
        }

        // A directory's URL without its slash redirected to it with one
        // (301): true when it was
        bool redirect_directory(const request& req, response_writer& w) {
            const string url_path = req.url().path();
            if (url_path.empty() || url_path.as_string_view().back() != '/') {
                w.redirect(url_path + "/", status::moved_permanently);
                return true;
            }
            return false;
        }

        void serve_file_server(FileServerState& s, const request& req, response_writer& w) {
            const string name = served_name(req);
            const RequestImpl& ri = *RequestAccess::impl(req);
            const std::string_view m = ri.method.as_string_view();
            CodingWeights weights;
            if (s.options.precompressed && (m == "GET" || m == "HEAD")) {
                weights = coding_weights(ri.fields);
            }
            if (!s.on_tree) {
                auto path = io::path::under(s.directory, name.empty() ? string(".") : name);
                if (!path) {
                    w.error(status::not_found);
                    return;
                }
                Served r = answer_disk(s, *path, req, w, weights);
                if (r == Served::directory) {
                    if (redirect_directory(req, w)) {
                        return;
                    }
                    r = answer_disk(s, io::path::join(*path, "index.html"), req, w, weights);
                }
                if (r == Served::done) {
                    return;
                }
                if (wants_fallback(s, ri, name.as_string_view())) {
                    if (auto fb = io::path::under(s.directory, s.options.fallback); fb && answer_disk(s, *fb, req, w, weights) == Served::done) {
                        return;
                    }
                }
                w.error(status::not_found);
                return;
            }
            // a tree: names as the tree has them ("." its root)
            std::string_view n = name.as_string_view();
            const bool slash = !n.empty() && n.back() == '/';
            if (slash) {
                n.remove_suffix(1);
            }
            const string tname = n.empty() ? string(".") : string(n);
            if (!io::detail::valid_fs_name(tname.as_string_view())) {
                w.error(status::not_found);
                return;
            }
            // "name/" is a directory's or nothing
            Served r = Served::missing;
            if (slash && tname != ".") {
                if (auto st = s.tree.stat(tname); st && st->is_directory()) {
                    r = Served::directory;
                }
            } else {
                r = answer_tree(s, tname, req, w, weights);
            }
            if (r == Served::directory) {
                if (redirect_directory(req, w)) {
                    return;
                }
                r = answer_tree(s, tname == "." ? string("index.html") : string::concat(tname.as_string_view(), "/index.html"), req, w, weights);
            }
            if (r == Served::done) {
                return;
            }
            if (wants_fallback(s, ri, name.as_string_view()) && io::detail::valid_fs_name(s.options.fallback.as_string_view()) &&
                answer_tree(s, s.options.fallback, req, w, weights) == Served::done) {
                return;
            }
            w.error(status::not_found);
        }
    }

    file_server::file_server(const string& directory, const serve_options& o) noexcept
    : _s(make_tracked<detail::FileServerState>()) {
        _s->directory = directory;
        _s->options = o;
    }

    file_server::file_server(const io::fs& tree, const serve_options& o)
    : _s(make_tracked<detail::FileServerState>()) {
        if (!tree) {
            throw std::invalid_argument("sgcl::net::http::file_server: an empty fs");
        }
        _s->tree = tree;
        _s->on_tree = true;
        _s->options = o;
    }

    void file_server::operator()(request req, response_writer w) const {
        detail::serve_file_server(*_s, req, w);
    }
}
