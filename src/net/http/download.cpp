//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/http/download.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/blocking.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/thread.h>   // IWYU pragma: keep (dies_in_sweep: its inline body)
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/json.h>
#include <sgcl/io/detail/beneath.h>
#include <sgcl/io/error.h>
#include <sgcl/io/file.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/reader.h>
#include <sgcl/net/error.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response.h>
#include <sgcl/net/http/status.h>

#include <sgcl/net/http/download.h>
#include <sgcl/core/box.h>
#include <src/net/http/detail/content.h>
#include <cerrno>
#include <fcntl.h>
#include <optional>
#include <sys/stat.h>
#include <unistd.h>
#include <src/net/detail/url_text.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::net::http {
    async::task<expected<encoding::json, io::error>> response::async_json() const noexcept {
        auto text = co_await async_text();
        if (!text) {
            co_return unexpected(text.error());
        }
        auto v = encoding::json::parse(*text);
        if (!v) {
            co_return unexpected(encoding::detail::to_io_error(v.error(), "json"));
        }
        co_return std::move(*v);
    }
}

namespace sgcl::inline v1::net::http {
    namespace detail {
        const client& default_client_instance() noexcept {
            static const box<client> shared;
            return *shared;
        }

        async::task<BodyWritten> write_body(response r, io::file f) noexcept {
            io::reader body = r.body();
            vector<byte> buffer(32768);
            uint64_t done = 0;
            for (;;) {
                auto n = co_await body.async_read(buffer.as_slice());
                if (!n) {
                    co_return BodyWritten{unexpected(n.error()), false};
                }
                if (*n == 0) {
                    co_return BodyWritten{done, false};
                }
                auto w = co_await f.async_write(buffer.as_slice().first(*n));
                if (!w) {
                    r.close();
                    co_return BodyWritten{unexpected(w.error()), true};
                }
                done += *n;
            }
        }

        // The temporary of save_body, in a managed object that the jobs of
        // the blocking pool hold (RULES 3.9: a job holds what it touches,
        // never a pointer into the frame): plain memory and descriptors
        struct SaveTemp {
            std::optional<io::detail::TempBeside> temp;   // plain: the temporary file's path and its descriptor, one a download (DESIGN 886)
        };

        // The temporary ended when the save ends, however it ends (its
        // directory's descriptor closed, a temporary not committed
        // removed), never left to the collector; in the sweep of an
        // abandoned frame a holder dying with it ends it in its own
        // destructor (DESIGN 675)
        struct SaveTempEnd {
            const tracked_ptr<SaveTemp>& t;

            ~SaveTempEnd() {
                if (auto h = t.if_alive()) {
                    h->temp.reset();
                }
            }
        };

        async::task<expected<uint64_t, io::error>> save_body(response r, string path) noexcept {
            const tracked_ptr<SaveTemp> t = make_tracked<SaveTemp>();
            t->temp.emplace();
            const SaveTempEnd end{t};
            auto opened = co_await async::spawn_blocking([t, path]() noexcept {
                const int fd = t->temp->open(path.as_string_view());
                return pair<int, int>(fd, fd < 0 ? errno : 0);
            });
            if (opened.first < 0) {
                r.close();
                co_return unexpected(io::error(error_code(opened.second, std::system_category()), "open", path));
            }
            io::file f = io::from_fd(opened.first, path);
            auto written = co_await write_body(r, f);
            auto& done = written.result;
            if (!done) {
                (void)f.close();
                (void)co_await async::spawn_blocking([t]() noexcept {
                    t->temp->discard();
                    return 0;
                });
                co_return unexpected(done.error());
            }
            if (auto c = f.close(); !c) {
                (void)co_await async::spawn_blocking([t]() noexcept {
                    t->temp->discard();
                    return 0;
                });
                co_return unexpected(c.error());
            }
            const int failed = co_await async::spawn_blocking([t]() noexcept {
                if (t->temp->commit()) {
                    return 0;
                }
                const int e = errno;
                t->temp->discard();
                return e;
            });
            if (failed) {
                co_return unexpected(io::error(error_code(failed, std::system_category()), "rename", path));
            }
            co_return done;
        }

        expected<io::file, io::error> part_created(const string& part) noexcept {
            const int fd = io::detail::create_fresh(part.c_str());
            if (fd < 0) {
                return unexpected(io::last_error("open", part));
            }
            return io::from_fd(fd, part);
        }

        expected<io::file, io::error> part_continued(const string& part) noexcept {
            const int fd = io::detail::open_own_regular(part.c_str(), O_WRONLY | O_APPEND);
            if (fd < 0) {
                return unexpected(io::last_error("open", part));
            }
            return io::from_fd(fd, part);
        }

        optional<pair<string, uint64_t>> part_left(const string& part, const string& meta) noexcept {
            io::detail::UniqueFd m(io::detail::open_own_regular(meta.c_str(), O_RDONLY));
            if (!m) {
                return nullopt;
            }
            char text[4096];   // the URL and the validator: a meta longer than this is no meta of ours
            size_t got = 0;
            for (;;) {
                const ssize_t n = ::read(m.get(), text + got, sizeof text - got);
                if (n < 0 && errno == EINTR) {
                    continue;
                }
                if (n <= 0) {
                    if (n < 0) {
                        return nullopt;
                    }
                    break;
                }
                got += size_t(n);
                if (got == sizeof text) {
                    return nullopt;
                }
            }
            io::detail::UniqueFd p(io::detail::open_own_regular(part.c_str(), O_RDONLY));
            if (!p) {
                return nullopt;
            }
            struct ::stat st;
            if (::fstat(p.get(), &st) != 0) {
                return nullopt;
            }
            return pair<string, uint64_t>(string(std::string_view(text, got)), uint64_t(st.st_size));
        }

        io::error status_error(const string& target, int s) noexcept {
            const char code[4] = {char('0' + s / 100 % 10), char('0' + s / 10 % 10), char('0' + s % 10), 0};
            return net::detail::net_error(net::errc::http_status, "GET", string::concat(net::detail::url_in_message(target), " (", code, " ", reason(s), ")"));
        }

        string resume_validator(const response& r) noexcept {
            string etag = r.header("ETag");
            if (!etag.empty() && !etag_weak(etag.as_string_view()) && valid_etag(etag.as_string_view())) {
                return etag;
            }
            return r.header("Last-Modified");
        }

        async::task<expected<response, io::error>> download(client c, string url, string path, download_options o) noexcept {
            const string part = string::concat(path, ".part");
            const string meta = string::concat(path, ".part.meta");
            uint64_t offset = 0;
            string validator;
            if (o.resume) {
                auto kept = co_await async::spawn_blocking([part, meta] { return part_left(part, meta); });
                if (kept) {
                    auto v = kept->first.as_string_view();
                    const size_t nl = v.find('\n');
                    if (nl != std::string_view::npos && v.substr(0, nl) == url.as_string_view()) {
                        auto rest = v.substr(nl + 1);
                        validator = string(rest.substr(0, rest.find('\n')));
                        offset = validator.empty() ? 0 : kept->second;
                    }
                }
            }
            if (offset == 0) {
                validator = string();
            }
            // what a failure leaves: with resume and a validator, the part
            // and its meta for the next call; else nothing
            auto give_up = [&](const io::error& e, bool keep) -> expected<response, io::error> {
                if (!(keep && o.resume && !validator.empty())) {
                    (void)io::remove(part);
                    (void)io::remove(meta);
                }
                return unexpected(e);
            };
            int retries = o.retries > 0 ? o.retries : 0;
            bool restarted = false;
            for (;;) {
                request req("GET", url);
                if (offset > 0) {
                    req.set_header("Range", string::concat("bytes=", std::to_string(offset), "-"));
                    req.set_header("If-Range", validator);
                }
                auto r = co_await c.async_send(req);
                if (!r) {
                    if (offset > 0 && retries > 0 && !validator.empty()) {
                        --retries;
                        continue;
                    }
                    co_return give_up(r.error(), true);
                }
                const int st = r->status();
                bool append = false;
                if (offset > 0 && st == status::partial_content) {
                    auto cr = parse_content_range(r->header("Content-Range").as_string_view());
                    if (cr && !cr->unsatisfied && cr->first == offset) {
                        append = true;
                    } else {
                        r->close();   // not the bytes after the part: started over, once
                        if (restarted) {
                            co_return give_up(status_error(url, st), false);
                        }
                        restarted = true;
                        offset = 0;
                        validator = string();
                        continue;
                    }
                } else if (offset > 0 && st == status::range_not_satisfiable) {
                    r->close();
                    auto cr = parse_content_range(r->header("Content-Range").as_string_view());
                    if (cr && cr->unsatisfied && cr->size && *cr->size == offset) {
                        // the part is the whole file already
                        if (auto m = io::rename(part, path); !m) {
                            co_return give_up(m.error(), true);
                        }
                        (void)io::remove(meta);
                        co_return r;
                    }
                    if (restarted) {
                        co_return give_up(status_error(url, st), false);
                    }
                    restarted = true;
                    offset = 0;
                    validator = string();
                    continue;
                } else if (!r->ok()) {
                    r->close();
                    co_return give_up(status_error(url, st), false);
                }
                if (!append) {
                    offset = 0;
                    validator = resume_validator(*r);
                }
                if (o.resume) {
                    if (validator.empty()) {
                        (void)io::remove(meta);
                    } else {
                        const string text = string::concat(url, "\n", validator, "\n");
                        auto w = co_await async::spawn_blocking([meta, text]() -> expected<void, io::error> {
                            auto m = part_created(meta);
                            if (!m) {
                                return unexpected(m.error());
                            }
                            auto written = m->write(text);
                            auto closed = m->close();
                            if (!written) {
                                return unexpected(written.error());
                            }
                            return closed;
                        });
                        if (!w) {
                            r->close();
                            co_return give_up(w.error(), false);
                        }
                    }
                }
                auto f = append ? co_await async::spawn_blocking([part] { return part_continued(part); })
                                : co_await async::spawn_blocking([part] { return part_created(part); });
                if (!f) {
                    r->close();
                    co_return give_up(f.error(), false);
                }
                auto written = co_await write_body(*r, *f);
                auto& done = written.result;
                auto closed = f->close();
                if (!done) {
                    const bool network = !written.file_failed && closed.has_value();
                    auto size = co_await io::async_lstat(part);
                    if (network && retries > 0 && !validator.empty() && size && size->is_regular()) {
                        --retries;
                        offset = size->size;   // continued from the bytes that arrived
                        continue;
                    }
                    co_return give_up(done.error(), network);
                }
                if (!closed) {
                    co_return give_up(closed.error(), false);
                }
                if (auto m = io::rename(part, path); !m) {
                    co_return give_up(m.error(), false);
                }
                (void)io::remove(meta);
                co_return r;
            }
        }
    }
}

namespace sgcl::inline v1::net::http {
    expected<response, io::error> client::download(const string& url, const string& path, const download_options& o) const {
        return async_download(url, path, o).wait();
    }

    async::task<expected<response, io::error>> client::async_download(string url, string path, download_options o) const noexcept {
        return detail::download(*this, std::move(url), std::move(path), std::move(o));
    }

    expected<encoding::json, io::error> response::json() const {
        return async_json().wait();
    }

    expected<uint64_t, io::error> response::save(const string& path) const {
        return async_save(path).wait();
    }

    async::task<expected<uint64_t, io::error>> response::async_save(string path) const noexcept {
        return detail::save_body(*this, std::move(path));
    }
}

namespace sgcl::inline v1::net::http {
    expected<response, io::error> download(const string& url, const string& path, const download_options& o) {
        return detail::default_client_instance().download(url, path, o);
    }

    async::task<expected<response, io::error>> async_download(string url, string path, download_options o) noexcept {
        return detail::default_client_instance().async_download(std::move(url), std::move(path), std::move(o));
    }
}
