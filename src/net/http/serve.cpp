//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/http/serve.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/io/error.h>
#include <sgcl/io/file.h>
#include <sgcl/io/path.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/status.h>
#include <sgcl/net/tls.h>
#include <sgcl/net/url.h>
#include <sgcl/time/zone.h>

#include <sgcl/net/http/serve.h>
#include <sgcl/io/fs_file.h>
#include <sgcl/time/datetime.h>
#include <src/net/http/form_state.h>
#include <sgcl/crypto/read_secret.h>
#include <sgcl/hash/xxh3.h>
#include <src/net/http/detail/content.h>
#include <src/net/http/detail/mime.h>
#include <src/net/http/request_state.h>
#include <src/net/http/response_writer_state.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <cerrno>
#include <cstdio>
#include <memory>
#include <vector>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net::http {
    namespace detail {
        void append_hex(std::string& out, uint64_t v) {
            static constexpr char digits[] = "0123456789abcdef";
            char b[16];
            int n = 0;
            do {
                b[n++] = digits[v & 15];
                v >>= 4;
            } while (v);
            while (n) {
                out += b[--n];
            }
        }

        void append_hex(std::string& out, const array<byte, 16>& d) {
            static constexpr char digits[] = "0123456789abcdef";
            for (byte b : d) {
                out += digits[uint8_t(b) >> 4];
                out += digits[uint8_t(b) & 15];
            }
        }

        optional<array<byte, 16>> file_digest(int fd, const FileStamp& st) noexcept {
            auto& table = strong_digests();
            {
                std::lock_guard<std::mutex> g(table.lock);
                if (auto it = table.digests.find(st); it != table.digests.end()) {
                    return it->second;
                }
            }
            constexpr size_t Block = 256 * 1024;
            auto block = std::make_unique_for_overwrite<byte[]>(Block);
            hash::xxh3_128 h;
            uint64_t at = 0;
            while (at < st.size) {
                ssize_t got = ::pread(fd, block.get(), size_t(std::min<uint64_t>(Block, st.size - at)), off_t(at));
                if (got < 0 && errno == EINTR) {
                    continue;
                }
                if (got <= 0) {
                    return nullopt;
                }
                h.update(span<const byte>(block.get(), size_t(got)));
                at += uint64_t(got);
            }
            auto again = file_stamp(fd);
            if (!again || !(*again == st)) {
                return nullopt;   // written while it was read: no tag to vouch for its bytes
            }
            auto d = h.digest();
            std::lock_guard<std::mutex> g(table.lock);
            if (table.digests.size() >= StrongDigestsMax) {
                table.digests.clear();
            }
            table.digests.emplace(st, d);
            return d;
        }

        std::string file_etag(etag_kind kind, int fd, const FileStamp& st) noexcept {
            std::string out;
            if (kind == etag_kind::weak) {
                out = "W/\"";
                append_hex(out, st.size);
                out += '-';
                append_hex(out, uint64_t(st.modified_ns));
                out += '"';
            } else if (kind == etag_kind::strong) {
                if (auto d = file_digest(fd, st)) {
                    out = "\"";
                    append_hex(out, *d);
                    out += '"';
                }
            }
            return out;
        }

        std::string bytes_etag(etag_kind kind, const slice<const byte>& data) noexcept {
            std::string out;
            if (kind == etag_kind::weak) {
                out = "W/\"";
                append_hex(out, hash::xxh3_64::of(data));
                out += '"';
            } else if (kind == etag_kind::strong) {
                out = "\"";
                append_hex(out, hash::xxh3_128::of(data));
                out += '"';
            }
            return out;
        }

        // Bytes [at, at + n) of a tree's file read into the body by read_at,
        // straight into its blocks
        void append_tree_region(WriterImpl& w, const io::fs_file& f, uint64_t at, uint64_t n) {
            uint64_t from = at;
            const uint64_t end = at + n;
            w.body.append_read([&](std::byte* to, size_t room) -> size_t {
                if (from >= end) {
                    return 0;
                }
                auto got = f.read_at(span<byte>(reinterpret_cast<byte*>(to), size_t(std::min<uint64_t>(room, end - from))), from);
                if (!got || *got == 0) {
                    return 0;   // the file shrank or failed: the body is what there was
                }
                from += *got;
                return *got;
            });
        }

        void write_piece(WriterImpl& w, const ServedContent& c, uint64_t at, uint64_t n) {
            if (c.file) {
                w.write_region(*c.file, at, n);
            } else if (c.tree_file) {
                w.touched = true;
                w.take_file();
                append_tree_region(w, *c.tree_file, at, n);
            } else {
                w.touched = true;
                w.take_file();
                w.body.append(c.bytes.data() + at, size_t(n));
            }
        }

        void answer_content(const request& req, response_writer w, std::string_view name, const ServedContent& c,
                                   const serve_options& o, std::string etag, optional<int64_t> modified) {
            auto& wi = *WriterAccess::impl(w);
            http::headers& out = wi.fields;
            if (auto own = HeadersAccess::find(out, "etag")) {
                etag.assign(*own);
            } else if (!etag.empty()) {
                out.set("ETag", string(std::string_view(etag)));
            }
            if (auto lm = out.date("Last-Modified")) {
                modified = lm->unix_seconds();
            } else if (modified && *modified != 0) {
                out.set_date("Last-Modified", time::datetime::from_unix(*modified, time::zone::utc()));
            }
            if (modified && *modified == 0) {
                modified.reset();   // the epoch is no time (Go's isZeroTime)
            }
            const string method = req.method();
            const std::string_view m = method.as_string_view();
            const http::headers& in = RequestAccess::impl(req)->fields;
            switch (check_preconditions(in, m, etag, modified)) {
                case Precondition::not_modified:
                    out.erase("Content-Type");
                    out.erase("Content-Length");
                    out.erase("Content-Encoding");
                    if (!etag.empty()) {
                        out.erase("Last-Modified");
                    }
                    wi.status = status::not_modified;
                    wi.touched = true;
                    return;
                case Precondition::failed:
                    wi.status = status::precondition_failed;
                    wi.touched = true;
                    return;
                case Precondition::proceed:
                    break;
            }
            if (!HeadersAccess::count(out, "content-type")) {
                out.set("Content-Type", content_type_of(name));
            }
            const bool encoded = HeadersAccess::count(out, "content-encoding") != 0;
            const bool get_or_head = m == "GET" || m == "HEAD";
            RangeSet ranges;
            if (o.ranges && get_or_head) {
                if (auto field = HeadersAccess::find(in, "range"); field && if_range_allows(in, etag, modified)) {
                    ranges = parse_ranges(*field, c.size);
                }
            }
            if (ranges.verdict == RangeVerdict::invalid || ranges.verdict == RangeVerdict::unsatisfiable) {
                out.erase("ETag");
                out.erase("Last-Modified");
                out.erase("Cache-Control");
                out.erase("Content-Encoding");
                if (ranges.verdict == RangeVerdict::unsatisfiable) {
                    out.set("Content-Range", string(std::string_view(content_range(nullptr, c.size))));
                }
                w.error(status::range_not_satisfiable);
                return;
            }
            if (!o.ranges) {
                out.set("Accept-Ranges", "none");
            } else if (!encoded) {
                out.set("Accept-Ranges", "bytes");
            }
            const bool head = m == "HEAD";
            auto length_only = [&](uint64_t n) {
                char digits[24];
                int k = std::snprintf(digits, sizeof digits, "%llu", (unsigned long long)n);
                out.set("Content-Length", string(std::string_view(digits, size_t(k))));
                wi.touched = true;
            };
            if (ranges.verdict == RangeVerdict::ranges && ranges.ranges.size() == 1) {
                const ByteRange r = ranges.ranges[0];
                wi.status = status::partial_content;
                out.set("Content-Range", string(std::string_view(content_range(&r, c.size))));
                if (head) {
                    length_only(r.length);
                } else {
                    write_piece(wi, c, r.start, r.length);
                }
                return;
            }
            if (ranges.verdict == RangeVerdict::ranges) {
                // multipart/byteranges (RFC 9110 §14.6): each part's head
                // made first, so that the length is known
                const string ctype = out.get("Content-Type");
                const string boundary = form_boundary();
                std::vector<std::string> heads;
                heads.reserve(ranges.ranges.size());
                uint64_t total = 0;
                for (size_t i = 0; i < ranges.ranges.size(); ++i) {
                    std::string h = i ? "\r\n--" : "--";
                    h += boundary.as_string_view();
                    h += "\r\n";
                    if (!ctype.empty()) {
                        h += "Content-Type: ";
                        h += ctype.as_string_view();
                        h += "\r\n";
                    }
                    h += "Content-Range: ";
                    h += content_range(&ranges.ranges[i], c.size);
                    h += "\r\n\r\n";
                    total += h.size() + ranges.ranges[i].length;
                    heads.push_back(std::move(h));
                }
                std::string tail = "\r\n--";
                tail += boundary.as_string_view();
                tail += "--\r\n";
                total += tail.size();
                uint64_t data = 0;
                for (auto& r : ranges.ranges) {
                    data += r.length;
                }
                if (data <= MultipartRangesMax) {
                    wi.status = status::partial_content;
                    out.set("Content-Type", string::concat("multipart/byteranges; boundary=", boundary));
                    if (head) {
                        length_only(total);
                        return;
                    }
                    wi.touched = true;
                    wi.take_file();
                    for (size_t i = 0; i < heads.size(); ++i) {
                        wi.body.append(heads[i]);
                        if (c.file) {
                            wi.append_region(c.file->fd(), ranges.ranges[i].start, ranges.ranges[i].length);
                        } else if (c.tree_file) {
                            append_tree_region(wi, *c.tree_file, ranges.ranges[i].start, ranges.ranges[i].length);
                        } else {
                            wi.body.append(c.bytes.data() + ranges.ranges[i].start, size_t(ranges.ranges[i].length));
                        }
                    }
                    wi.body.append(tail);
                    return;
                }
                // too much to build in memory: the whole body below
            }
            wi.status = status::ok;
            wi.touched = true;
            if (head) {
                length_only(c.size);
            } else if (c.size) {
                write_piece(wi, c, 0, c.size);
            }
        }

        void answer_stamped(const request& req, response_writer w, std::string_view name, const io::file& f, const FileStamp& st,
                                   const serve_options& o) {
            ServedContent c;
            c.file = &f;
            c.size = st.size;
            const int64_t seconds = st.modified_ns >= 0 ? st.modified_ns / 1000000000 : -((-st.modified_ns + 999999999) / 1000000000);
            std::string etag;
            if (!HeadersAccess::count(WriterAccess::impl(w)->fields, "etag")) {
                etag = file_etag(o.etag, f.fd(), st);
            }
            answer_content(req, w, name, c, o, std::move(etag), seconds);
        }

        void serve_under(const string& directory, const string& name, const request& req, response_writer w, const serve_options& o) {
            auto path = io::path::under(directory, name.empty() ? string(".") : name);
            if (!path) {
                w.error(status::not_found);
                return;
            }
            string served = *path;
            auto opened = open_served(served);
            if (opened.kind == OpenedFile::directory) {
                const string url_path = req.url().path();
                if (url_path.empty() || url_path.as_string_view().back() != '/') {
                    w.redirect(url_path + "/", status::moved_permanently);
                    return;
                }
                served = io::path::join(served, "index.html");
                opened = open_served(served);
            }
            if (opened.kind != OpenedFile::regular) {
                w.error(status::not_found);
                return;
            }
            answer_stamped(req, w, served.as_string_view(), opened.file, opened.stamp, o);
        }

        string served_name(const request& req) {
            for (auto& p : RequestAccess::impl(req)->path_values) {
                if (p.first == "path") {
                    return p.second;
                }
            }
            std::string_view path = req.url().path().as_string_view();
            if (!path.empty() && path.front() == '/') {
                path.remove_prefix(1);
            }
            return string(std::string_view(net::detail::url_unescape(path)));
        }
    }

    void serve_content(const request& req, const response_writer& w, string_view name, const slice<const byte>& content, const serve_options& o) {
        detail::ServedContent c;
        c.bytes = content;
        c.size = content.size();
        std::string etag;
        if (!detail::HeadersAccess::count(detail::WriterAccess::impl(w)->fields, "etag")) {
            etag = detail::bytes_etag(o.etag, content);
        }
        detail::answer_content(req, w, name, c, o, std::move(etag), nullopt);
    }
}

namespace sgcl::inline v1::net::http {
    namespace detail {
        optional<FileStamp> file_stamp(int fd) noexcept {
            struct stat st;
            if (fd < 0 || ::fstat(fd, &st) != 0) {
                return nullopt;
            }
            FileStamp out;
            out.device = uint64_t(st.st_dev);
            out.inode = uint64_t(st.st_ino);
            out.size = uint64_t(st.st_size);
#if defined(__APPLE__)
            out.modified_ns = int64_t(st.st_mtimespec.tv_sec) * 1000000000 + st.st_mtimespec.tv_nsec;
#else
            out.modified_ns = int64_t(st.st_mtim.tv_sec) * 1000000000 + st.st_mtim.tv_nsec;
#endif
            out.regular = S_ISREG(st.st_mode);
            out.directory = S_ISDIR(st.st_mode);
            return out;
        }

        StrongDigests& strong_digests() noexcept {
            static StrongDigests* table = new StrongDigests;
            return *table;
        }

        void answer_file(const request& req, response_writer w, std::string_view name, const io::file& f, const serve_options& o) {
            auto st = file_stamp(f.fd());
            if (!st || !st->regular) {
                w.error(status::internal_server_error);
                return;
            }
            answer_stamped(req, w, name, f, *st, o);
        }

        OpenedFile open_served(const string& path) noexcept {
            OpenedFile out;
            int fd;
            do {
                fd = ::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
            } while (fd < 0 && errno == EINTR);
            if (fd < 0) {
                return out;
            }
            auto st = file_stamp(fd);
            if (!st || !st->regular) {
                out.kind = st && st->directory ? OpenedFile::directory : OpenedFile::other;
                ::close(fd);
                return out;
            }
            out.kind = OpenedFile::regular;
            out.stamp = *st;
            out.file = io::detail::FileAccess::from_descriptor(fd, path, false, true, false);
            return out;
        }

        void answer_path(const request& req, response_writer w, const string& path, const serve_options& o) {
            auto opened = open_served(path);
            if (opened.kind != OpenedFile::regular) {
                w.error(status::not_found);
                return;
            }
            answer_stamped(req, w, path.as_string_view(), opened.file, opened.stamp, o);
        }

        expected<net::tls::config, io::error> tls_from_files(string_view certificate_file, string_view key_file) {
            auto chain = io::read_text(certificate_file);
            if (!chain) {
                return unexpected(chain.error());
            }
            auto key = crypto::read_secret(key_file);
            if (!key) {
                return unexpected(key.error());
            }
            auto id = net::tls::identity::from_pem(*chain, span<const byte>(*key));
            if (!id) {
                return unexpected(id.error());
            }
            net::tls::config cfg;
            cfg.identities = {*id};
            return cfg;
        }
    }
}

namespace sgcl::inline v1::net::http {
    expected<void, io::error> serve(const string& address, const string& directory, const serve_options& o) {
        return detail::file_server(directory, o).serve(address);
    }

    async::task<expected<void, io::error>> async_serve(string address, string directory, serve_options o) noexcept {
        return detail::file_server(directory, o).async_serve(address);
    }
}
