//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/slog/syslog.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/text_checks.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/detail/fork_lock.h>
#include <sgcl/io/error.h>
#include <sgcl/io/path.h>
#include <sgcl/io/writer.h>
#include <sgcl/slog/detail/render.h>
#include <sgcl/slog/detail/text.h>
#include <sgcl/slog/handler.h>
#include <sgcl/slog/level.h>
#include <sgcl/slog/record.h>
#include <sgcl/slog/syslog.h>
#include <sgcl/time/datetime.h>
#include <src/slog/syslog_state.h>
#include <sgcl/io/os.h>
#include <src/core/detail/os.h>   // os::MaxIoCount: a call's most bytes (DESIGN 840)

#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::slog {
    namespace detail {
        int cloexec_datagram() noexcept {
#if defined(SOCK_CLOEXEC)
            return ::socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
#else
            std::shared_lock made(io::detail::fork_lock());
            const int fd = ::socket(AF_UNIX, SOCK_DGRAM, 0);
            if (fd >= 0) {
                (void)::fcntl(fd, F_SETFD, FD_CLOEXEC);
            }
            return fd;
#endif
        }

        int unix_datagram(const char* const* paths, size_t n, const char*& used) noexcept {
            int last = ENOENT;
            for (size_t i = 0; i < n; ++i) {
                int fd = cloexec_datagram();
                if (fd < 0) {
                    return -1;
                }
                sockaddr_un a{};
                a.sun_family = AF_UNIX;
                std::string_view p(paths[i]);
                if (p.size() >= sizeof a.sun_path) {
                    ::close(fd);
                    continue;
                }
                for (size_t k = 0; k < p.size(); ++k) {
                    a.sun_path[k] = p[k];
                }
                if (::connect(fd, reinterpret_cast<const sockaddr*>(&a), socklen_t(sizeof a)) == 0) {
                    used = paths[i];
                    return fd;
                }
                last = errno;
                ::close(fd);
            }
            errno = last;
            return -1;
        }

        void syslog_text(Buf& b, std::string_view v) noexcept {
            if (!sgcl::detail::needs_escape(v)) {
                b.put(v.data(), v.size());
                return;
            }
            std::string e;
            sgcl::detail::append_escaped_controls(e, v);
            b.put(e.data(), e.size());
        }

        void sd_escaped(Buf& b, std::string_view v) noexcept {
            std::string e;
            if (sgcl::detail::needs_escape(v)) {
                sgcl::detail::append_escaped_controls(e, v);
                v = e;
            }
            for (char c : v) {
                if (c == '"' || c == '\\' || c == ']') {
                    b.put('\\');
                }
                b.put(c);
            }
        }

        string syslog_header_field(std::string_view v, size_t most, bool tag) noexcept {
            std::string out;
            for (char c : v.substr(0, v.size() < most ? v.size() : most)) {
                const unsigned char u = static_cast<unsigned char>(c);
                const bool bad = u < 33 || u > 126 || (tag && (c == ':' || c == '[' || c == ']'));
                out += bad ? '_' : c;
            }
            return out.empty() ? string("-") : string(out);
        }

        void sd_name(Buf& b, std::string_view prefix, std::string_view key) noexcept {
            size_t n = 0;
            auto put = [&](char c) {
                if (n++ < 32) {
                    b.put(c > 32 && c < 127 && c != '=' && c != ']' && c != '"' ? c : '_');
                }
            };
            for (char c : prefix) {
                put(c);
            }
            for (char c : key) {
                put(c);
            }
        }

        void syslog_message(Buf& b, Lines& w, const SyslogState& s, const record& r) {
            const RecordData& d = Access::data(r);
            int pri = int(s.o.facility) * 8 + syslog_severity(d.lvl);
            char head[96];
            time::datetime t = r.time();
            bool sd = !s.o.structured_data_id.empty() && s.o.format == SyslogFormat::rfc5424;
            if (s.o.format == SyslogFormat::rfc5424) {
                int off = int(t.offset().nanoseconds() / 60'000'000'000);
                char zone[8];
                if (off == 0 && d.utc) {
                    std::snprintf(zone, sizeof zone, "Z");
                } else {
                    std::snprintf(zone, sizeof zone, "%c%02d:%02d", off < 0 ? '-' : '+', (off < 0 ? -off : off) / 60, (off < 0 ? -off : off) % 60);
                }
                int n = std::snprintf(head, sizeof head, "<%d>1 %04d-%02d-%02dT%02d:%02d:%02d.%06d%s ", pri, t.year(), int(t.month()), t.day(), t.hour(), t.minute(),
                                      t.second(), t.nanosecond() / 1000, zone);
                b.put(head, size_t(n));
                b.put(s.host.data(), s.host.size());
                b.put(' ');
                b.put(s.app.data(), s.app.size());
                n = std::snprintf(head, sizeof head, " %d - ", s.pid);
                b.put(head, size_t(n));
                if (sd) {
                    b.put('[');
                    b.put(s.o.structured_data_id.data(), s.o.structured_data_id.size());
                    sd_attrs(b, r, std::string());
                    b.put(']');
                } else {
                    b.put('-');
                }
                b.put(' ');
            } else {
                static constexpr const char* Months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
                int n = std::snprintf(head, sizeof head, "<%d>%s %2d %02d:%02d:%02d ", pri, Months[int(t.month()) - 1], t.day(), t.hour(), t.minute(), t.second());
                b.put(head, size_t(n));
                if (s.fd < 0) {   // a remote server: the hostname; the local daemons add theirs
                    b.put(s.host.data(), s.host.size());
                    b.put(' ');
                }
                b.put(s.app.data(), s.app.size());
                n = std::snprintf(head, sizeof head, "[%d]: ", s.pid);
                b.put(head, size_t(n));
            }
            syslog_text(b, std::string_view(d.msg, d.msg_n));
            if (!sd) {
                w.line.clear();
                w.prefix.clear();
                w.redact = d.tail.redact;   // the logger's list looks into a container or a document (DESIGN 1005)
                if (d.n) {
                    text_attrs(w, d.attrs, d.n, d.tail);
                } else {
                    text_attrs(w, d.tail.a, d.tail.n);
                }
                w.redact = nullptr;   // no list kept past the record
                b.put(w.line.data(), w.line.size());
            }
        }
    }

    syslog::syslog(const io::writer& out, const options& o)
    : _s(((void)io::detail::kept(out, "slog::syslog", "writer"), _state(o, format::rfc5424))) {   // an empty out refused before the state is made (DESIGN 782)
        _s->out = out;
    }

    namespace detail {
        namespace {
            // Whether a send's error says the daemon's socket is gone (it
            // restarted, or its socket was removed), not that it is busy or
            // the message too long, where a new connection would not help
            bool syslog_lost(int e) noexcept {
                return e != EAGAIN && e != EWOULDBLOCK && e != ENOBUFS && e != EMSGSIZE && e != ENOMEM;
            }

            ssize_t syslog_send_local(const SyslogState& s, const Buf& b) noexcept {
                if (b.size() > sgcl::detail::os::MaxIoCount) {   // a datagram is never split: too large for one call, EMSGSIZE (macOS: EINVAL), dropped
                    errno = EMSGSIZE;
                    return -1;
                }
                ssize_t n;
                do {
                    n = ::send(s.fd, b.data(), b.size(), 0);
                } while (n < 0 && errno == EINTR);
                return n;
            }

            // The socket connected again to its path, under its descriptor's
            // number, close-on-exec as before (dup2 clears the flag on the
            // number it makes: dup3 with O_CLOEXEC where the system has it,
            // else dup2 and the flag set again under io's fork lock); whether
            // it was
            bool syslog_reconnect(SyslogState& s) noexcept {
                std::lock_guard g(s.reconnect_lock);
                const char* path = s.socket_path.c_str();
                const char* used = nullptr;
                const int fd = unix_datagram(&path, 1, used);
                if (fd < 0) {
                    return false;
                }
                int r;
#if defined(__linux__)
                do {
                    r = ::dup3(fd, s.fd, O_CLOEXEC);
                } while (r < 0 && errno == EINTR);
#else
                {
                    std::shared_lock made(io::detail::fork_lock());
                    do {
                        r = ::dup2(fd, s.fd);
                    } while (r < 0 && errno == EINTR);
                    if (r >= 0) {
                        (void)::fcntl(s.fd, F_SETFD, FD_CLOEXEC);
                    }
                }
#endif
                ::close(fd);
                return r >= 0;
            }

            // A write to the remote stream failed or came back short: part of
            // the message may have gone, and a frame written after it would
            // be read from the middle of this one. The handler cannot tell
            // "nothing went" from "part went": the library's own streams
            // (net's connections, io's files and descriptors) report a failed
            // write with count() 0 however many bytes the system took. So
            // every failed write lets the writer go, as close() does, and
            // every later message is dropped; its last word goes after the
            // lock
            SGCL_NOINLINE void syslog_cut(SyslogState& s, std::unique_lock<std::mutex>& g) noexcept {
                s.closed = true;
                io::writer gone = s.out;
                s.out = io::writer();
                g.unlock();
            }

            void syslog_send(SyslogState& s, const Buf& b) {
                if (s.fd >= 0) {
                    if (!s.use.enter() ||
                        (syslog_send_local(s, b) < 0 && (!syslog_lost(errno) || !syslog_reconnect(s) || syslog_send_local(s, b) < 0))) {
                        s.dropped.fetch_add(1, std::memory_order_relaxed);   // closed, or the send failed
                    }
                    if (s.use.leave()) {
                        ::close(s.fd);   // the last send after a close()
                    }
                    return;
                }
                std::unique_lock g(s.out_lock);
                if (s.closed) {
                    s.dropped.fetch_add(1, std::memory_order_relaxed);
                    return;
                }
                auto r = s.out.write(string_view(reinterpret_cast<const char*>(b.data()), b.size()));
                if (r && *r == b.size()) {
                    return;
                }
                s.dropped.fetch_add(1, std::memory_order_relaxed);
                syslog_cut(s, g);
            }

            void syslog_handle(SyslogState& s, const record& r) {
                thread_local Lines w;
                thread_local Buf b;
                // a large record's room not kept by the thread (DESIGN 561 (2)),
                // also when the writer throws
                struct Release {
                    Lines& w;
                    Buf& b;
                    ~Release() {
                        w.release_large();
                        b.release_above(Lines::Keep);
                    }
                } release{w, b};
                b.clear();
                syslog_message(b, w, s, r);
                if (s.o.octet_counting) {
                    char len[24];
                    int n = std::snprintf(len, sizeof len, "%zu ", b.size());
                    Buf framed;
                    framed.put(len, size_t(n));
                    framed.put(b.data(), b.size());
                    syslog_send(s, framed);
                } else {
                    syslog_send(s, b);
                }
            }

            void journal_handle(JournalState& s, const record& r) {
                thread_local Buf b;
                b.clear();
                journal_message(b, s.identifier, s.pid, r);
                if (!s.use.enter() || b.size() > sgcl::detail::os::MaxIoCount ||
                    ::send(s.fd, b.data(), b.size(), 0) < 0) {   // closed, or a datagram too large for one call dropped, never split (DESIGN 840)
                    s.dropped.fetch_add(1, std::memory_order_relaxed);
                }
                if (s.use.leave()) {
                    ::close(s.fd);   // the last send after a close()
                }
                b.release_above(Lines::Keep);   // a large record's room not kept (DESIGN 561 (2))
            }
        }

        template<>
        const HandlerTable& handler_table<SyslogState>() noexcept {
            static constexpr HandlerTable table{
                [](void* object, const record& r) {
                    syslog_handle(*static_cast<SyslogState*>(object), r);
                },
                [](void*, slog::level) -> bool {
                    return true;   // syslog has no enabled: every level
                }};
            return table;
        }

        template<>
        const HandlerTable& handler_table<JournalState>() noexcept {
            static constexpr HandlerTable table{
                [](void* object, const record& r) {
                    journal_handle(*static_cast<JournalState*>(object), r);
                },
                [](void*, slog::level) -> bool {
                    return true;   // journald has no enabled: every level
                }};
            return table;
        }
    }

    void syslog::handle(const record& r) const {
        detail::syslog_handle(*_s, r);
    }

    uint64_t syslog::dropped() const noexcept {
        return _s->dropped.load(std::memory_order_relaxed);
    }

    void syslog::close() const noexcept {
        detail::SyslogState& s = *_s;
        if (s.fd >= 0) {
            if (s.use.close()) {
                ::close(s.fd);
            }
            return;
        }
        io::writer gone;   // the writer's last word let go of after the lock
        std::lock_guard g(s.out_lock);
        if (!s.closed) {
            s.closed = true;
            gone = s.out;
            s.out = io::writer();
        }
    }

    expected<syslog, io::error> syslog::_local(const char* const* paths, size_t n, const options& o) noexcept {
        const char* used = nullptr;
        int fd = detail::unix_datagram(paths, n, used);
        if (fd < 0) {
            return unexpected(io::error(error_code(errno, std::generic_category()), "syslog", string(paths[0])));
        }
        tracked_ptr<detail::SyslogState> s = _state(o, format::rfc3164);
        s->fd = fd;
        s->socket_path = used;
        return syslog(std::move(s));
    }

    auto syslog::_state(const options& o, format automatic_as) -> tracked_ptr<detail::SyslogState> {
        tracked_ptr<detail::SyslogState> s = make_tracked<detail::SyslogState>();
        s->o = o;
        if (o.format == format::automatic) {
            s->o.format = automatic_as;
        }
        s->pid = io::pid();
        string app;
        if (!o.app_name.empty()) {
            app = o.app_name;
        } else {
            auto a = io::args();
            app = a.empty() ? string("sgcl") : string(io::path::base(a[0]));
        }
        string host;
        if (!o.hostname.empty()) {
            host = o.hostname;
        } else {
            auto h = io::hostname();
            host = h && !h->empty() ? *h : string("-");
        }
        const bool rfc3164 = s->o.format == format::rfc3164;
        s->app = detail::syslog_header_field(app.as_string_view(), rfc3164 ? 32 : 48, rfc3164);
        s->host = detail::syslog_header_field(host.as_string_view(), 255, false);
        return s;
    }

    namespace detail {
        void journal_name(Buf& b, std::string_view prefix, std::string_view key) noexcept {
            size_t n = 0;
            auto put = [&](char c) {
                if (n >= 64) {
                    return;
                }
                if (c >= 'a' && c <= 'z') {
                    c = char(c - 32);
                } else if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) {
                    c = '_';
                }
                if (n == 0 && (c == '_' || (c >= '0' && c <= '9'))) {
                    b.put('X');   // a name may not start so: X_ before it
                    ++n;
                }
                b.put(c);
                ++n;
            };
            for (char c : prefix) {
                put(c);
            }
            for (char c : key) {
                put(c);
            }
        }

        void journal_field(Buf& b, std::string_view name_prefix, std::string_view name, std::string_view value) noexcept {
            journal_name(b, name_prefix, name);
            if (value.find('\n') == std::string_view::npos) {
                b.put('=');
                b.put(value.data(), value.size());
            } else {
                b.put('\n');
                uint64_t n = value.size();
                for (int i = 0; i < 8; ++i) {
                    b.put(char(n >> (8 * i)));
                }
                b.put(value.data(), value.size());
            }
            b.put('\n');
        }

        void journal_message(Buf& b, const string& identifier, int pid, const record& r) {
            const RecordData& d = Access::data(r);
            char num[32];
            journal_field(b, {}, "MESSAGE", std::string_view(d.msg, d.msg_n));
            int n = std::snprintf(num, sizeof num, "%d", syslog_severity(d.lvl));
            journal_field(b, {}, "PRIORITY", std::string_view(num, size_t(n)));
            journal_field(b, {}, "SYSLOG_IDENTIFIER", std::string_view(identifier.data(), identifier.size()));
            n = std::snprintf(num, sizeof num, "%d", pid);
            journal_field(b, {}, "SYSLOG_PID", std::string_view(num, size_t(n)));
            if (d.has_source) {
                journal_field(b, {}, "CODE_FILE", d.where.file_name());
                n = std::snprintf(num, sizeof num, "%u", unsigned(d.where.line()));
                journal_field(b, {}, "CODE_LINE", std::string_view(num, size_t(n)));
                journal_field(b, {}, "CODE_FUNC", d.where.function_name());
            }
            journal_attrs(b, r, std::string());
        }
    }

    void journald::handle(const record& r) const {
        detail::journal_handle(*_s, r);
    }

    uint64_t journald::dropped() const noexcept {
        return _s->dropped.load(std::memory_order_relaxed);
    }

    void journald::close() const noexcept {
        if (_s->use.close()) {
            ::close(_s->fd);
        }
    }

    expected<journald, io::error> journald::_open(const char* path, const string& identifier) noexcept {
        const char* used = nullptr;
        int fd = detail::unix_datagram(&path, 1, used);
        if (fd < 0) {
            return unexpected(io::error(error_code(errno, std::generic_category()), "journald", string(path)));
        }
        tracked_ptr<detail::JournalState> s = make_tracked<detail::JournalState>();
        s->fd = fd;
        s->pid = io::pid();
        if (!identifier.empty()) {
            s->identifier = identifier;
        } else {
            auto a = io::args();
            s->identifier = a.empty() ? string("sgcl") : string(io::path::base(a[0]));
        }
        return journald(std::move(s));
    }

    namespace detail {
        int SyslogAccess::descriptor(const syslog& s) noexcept {
            return s._s->fd;
        }
    }
}

namespace sgcl::inline v1::slog {
    expected<syslog, io::error> syslog::local(const options& o) noexcept {
        static constexpr const char* Paths[] = {"/dev/log", "/var/run/syslog", "/var/run/log"};
        return _local(Paths, 3, o);
    }
}
