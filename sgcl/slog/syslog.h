//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/family.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/writer.h>
#include <sgcl/slog/detail/render.h>
#include <sgcl/slog/detail/text.h>
#include <sgcl/slog/family.h>
#include <sgcl/slog/handler.h>
#include <sgcl/slog/level.h>
#include <sgcl/slog/record.h>
#include <sgcl/io/error.h>

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <utility>

#include <fcntl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace sgcl::inline v1::slog {
    // syslog (RFC 5424, and RFC 3164 for the local daemons) and systemd's
    // journal as handlers of slog: a record is one message, its message
    // and slog's own text of its attributes after it, or the attributes
    // as RFC 5424's structured data, or as the journal's fields. The local
    // sockets are opened here with the system's calls; a remote server is
    // a connection of the program's given as an io::writer (a
    // net::connection is one: slog stands below net, whose HTTP server
    // logs through it).
    namespace detail {
        // syslog::facility, syslog::format and syslog::options, outside the
        // class: a default member initializer of a nested struct is not
        // usable in the enclosing class's default arguments
        enum class SyslogFacility : uint8_t {
            kern = 0,
            user = 1,
            mail = 2,
            daemon = 3,
            auth = 4,
            syslog = 5,
            lpr = 6,
            news = 7,
            uucp = 8,
            cron = 9,
            authpriv = 10,
            ftp = 11,
            local0 = 16,
            local1 = 17,
            local2 = 18,
            local3 = 19,
            local4 = 20,
            local5 = 21,
            local6 = 22,
            local7 = 23
        };

        enum class SyslogFormat : uint8_t {
            automatic,   // RFC 3164 for the local daemons (local), RFC 5424 for a writer
            rfc5424,     // <PRI>1 TIMESTAMP HOSTNAME APP-NAME PROCID MSGID SD MSG
            rfc3164      // <PRI>Mmm dd hh:mm:ss HOSTNAME TAG[PID]: MSG
        };

        struct SyslogOptions {
            SyslogFacility facility = SyslogFacility::user;
            string app_name;                        // empty: the program's name, the base of args()[0]
            string hostname;                        // empty: the system's; "-" when it has none
            SyslogFormat format = SyslogFormat::automatic;
            bool octet_counting = false;            // "LEN SP MSG" framing for a stream (RFC 6587, RFC 5425: TCP, TLS)
            string structured_data_id;              // non-empty: the attributes as SD-PARAMs under this SD-ID (RFC 5424 only)
        };
    }

    namespace detail {
        // The severity of a level: error and up 3, warn 4, info 6, below 7;
        // a level between named ones as the named one at or below it
        SGCL_INLINE_HOT int syslog_severity(slog::level l) noexcept {
            int v = int(l);
            return v >= int(slog::level::error) ? 3 : v >= int(slog::level::warn) ? 4 : v >= int(slog::level::info) ? 6 : 7;
        }

        // A datagram socket of the local machine marked close-on-exec: made
        // so where the system takes SOCK_CLOEXEC, else made and marked under
        // io's fork lock held shared, so that a child forked by another
        // thread in between does not keep it (final review of P27, the
        // pattern of audit io-slog 6)
        SGCL_API int cloexec_datagram() noexcept;

        // A datagram socket of the local machine, connected to the first
        // of the paths that takes it; -1 and the last error when none does
        SGCL_API int unix_datagram(const char* const* paths, size_t n, const char*& used) noexcept;

        // The state of a handler: the descriptor (local) or the writer
        // (remote, under a lock), the options, what failed. A local
        // socket whose daemon went away (syslogd or journald restarted:
        // ECONNREFUSED, ENOTCONN) is connected again, once a failed send,
        // to the path it was connected to, and the send tried again (Go's
        // log/syslog dials again on a write error; before, every record
        // after a restart was dropped: audit io-slog 16). The new socket
        // is put under the old descriptor's number with dup2, which POSIX
        // makes one step: a send of another thread meanwhile goes to the
        // old socket or the new one, never to a number closed and reused
        struct SyslogState;   // src/slog/syslog_state.h (the library's alone)

        // A handler made of a syslog binds its state (handler.h): the table
        // made by the library where the state is complete
        template<>
        SGCL_API const HandlerTable& handler_table<SyslogState>() noexcept;

        // A text of the program's records put into a syslog line: what a
        // terminal or a reader of the log acts on (the C0 and C1 controls,
        // DEL, the line and paragraph separators, the controls of
        // bidirectional text) as \xHH, escape_controls (core/detail/
        // text_checks.h). A message holding a line end no longer forges a
        // record of its own for a reader that splits at LF (an RFC 3164
        // consumer, a stream without octet counting: CWE-117, audit
        // io-slog 16); a text with nothing to escape is put as it is
        SGCL_API void syslog_text(Buf& b, std::string_view v) noexcept;

        // An SD-PARAM's value escaped (RFC 5424 6.3.3): " \ ] after a
        // backslash; its controls first written as \xHH (syslog_text), whose
        // backslash is then escaped as any other, so that a value's own
        // "\x0A" and an escaped line end read back apart
        SGCL_API void sd_escaped(Buf& b, std::string_view v) noexcept;

        // A header field of the message from the options or the system
        // (APP-NAME, HOSTNAME; RFC 3164's TAG): the bytes outside printable
        // US-ASCII (33-126: no space, no control, nothing past ASCII) as _,
        // and for a TAG also ':' '[' ']', which end it; cut at `most`; "-"
        // (RFC 5424's NILVALUE) for nothing. A program named "my app" no
        // longer shifts every later field of the header (RFC 5424 6.2.4,
        // 6.2.5: 1*255 and 1*48 PRINTUSASCII; RFC 3164 4.1.3: a TAG of at
        // most 32 characters; audit io-slog 16)
        SGCL_API string syslog_header_field(std::string_view v, size_t most, bool tag) noexcept;

        // An SD-NAME: printable US-ASCII but = space ] ", at most 32
        // characters; others written as _
        SGCL_API void sd_name(Buf& b, std::string_view prefix, std::string_view key) noexcept;

        template<class Range>
        void sd_attrs(Buf& b, const Range& as, const std::string& prefix) {
            for (const slog::attr& a : as) {
                std::string_view key(a.key().data(), a.key().size());
                slog::value v = a.value();
                if (v.type() == slog::value::kind::group) {
                    sd_attrs(b, v.as_group(), key.empty() ? prefix : prefix + std::string(key) + ".");
                    continue;
                }
                b.put(' ');
                sd_name(b, prefix, key);
                b.put('=');
                b.put('"');
                string text = v.text();
                sd_escaped(b, std::string_view(text.data(), text.size()));
                b.put('"');
            }
        }

        // The message of a record: the header of the format, the message,
        // slog's text of the attributes (or the structured data)
        SGCL_API void syslog_message(Buf& b, Lines& w, const SyslogState& s, const record& r);

        struct SyslogAccess;
    }

    class syslog {
    public:
        using families = sgcl::families<family::handler>;

        using facility = detail::SyslogFacility;
        using format = detail::SyslogFormat;
        using options = detail::SyslogOptions;

        // The system's syslog: a datagram to /dev/log (Linux), then
        // /var/run/syslog (macOS) and /var/run/log (BSD); format::automatic
        // is RFC 3164 here, the format those daemons read (Go's log/syslog
        // writes it locally too), whatever else the options say
        SGCL_API static expected<syslog, io::error> local(const options& o = {}) noexcept;

        // A remote server over a connection of the program's (a TCP or TLS
        // connection: octet_counting; a connected UDP socket: a datagram a
        // write), one message a write, under a lock of the handler's;
        // format::automatic is RFC 5424 here. An empty out is refused at the
        // call: std::invalid_argument (DESIGN 782)
        SGCL_API explicit syslog(const io::writer& out, const options& o = {});

        // The record as one message; a write that fails counted in dropped()
        SGCL_API void handle(const record& r) const;

        // The messages whose write failed
        SGCL_API uint64_t dropped() const noexcept;

        // No more messages: the local socket closed at the call (by the
        // last send in flight on another thread, when one is), the remote
        // writer let go of (the connection is the program's: it stays open);
        // a record after it is counted in dropped(), as a failed send is.
        // Every copy of the handle is the same handler, closed too; a
        // second close does nothing. Not calling it leaves the socket to
        // the collector, which closes it when no handle holds it
        SGCL_API void close() const noexcept;

        SGCL_INLINE_HOT friend bool operator==(const syslog& a, const syslog& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct detail::SyslogAccess;

        // The datagram socket at the first of the paths that takes it
        SGCL_API static expected<syslog, io::error> _local(const char* const* paths, size_t n, const options& o) noexcept;

        SGCL_INLINE_HOT explicit syslog(tracked_ptr<detail::SyslogState> s) noexcept
        : _s(std::move(s)) {
        }

        // The state, format::automatic resolved to the transport's own
        SGCL_API static tracked_ptr<detail::SyslogState> _state(const options& o, format automatic_as);

        friend struct detail::HandlerAccess;

        SGCL_INLINE_HOT const tracked_ptr<detail::SyslogState>& _handler_state() const noexcept {
            return _s;
        }

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT syslog(sgcl::detail::FromWord, const tracked_ptr<detail::SyslogState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::SyslogState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::SyslogState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::SyslogState> _s;
    };
}

namespace sgcl::inline v1::io::detail {
    // A handler made of a syslog binds its state (bind.h, slog/handler.h),
    // known before any inline code below asks
    template<>
    struct ValueHandle<slog::syslog> : slog::detail::HandlerHandle<slog::syslog> {};
}

namespace sgcl::inline v1::slog {

    namespace detail {
        // A journal field's name: upper-case letters, digits and _, not
        // starting with _ or a digit, at most 64 characters; a key's other
        // characters as _, a lower-case letter up
        SGCL_API void journal_name(Buf& b, std::string_view prefix, std::string_view key) noexcept;

        // One field: KEY=value and a newline, or, for a value with a
        // newline in it, the binary form: KEY, newline, the length in 8
        // bytes little-endian, the value, newline
        SGCL_API void journal_field(Buf& b, std::string_view name_prefix, std::string_view name, std::string_view value) noexcept;

        template<class Range>
        void journal_attrs(Buf& b, const Range& as, const std::string& prefix) {
            for (const slog::attr& a : as) {
                std::string_view key(a.key().data(), a.key().size());
                slog::value v = a.value();
                if (v.type() == slog::value::kind::group) {
                    journal_attrs(b, v.as_group(), key.empty() ? prefix : prefix + std::string(key) + "_");
                    continue;
                }
                string text = v.text();
                journal_field(b, prefix, key, std::string_view(text.data(), text.size()));
            }
        }

        // The datagram of a record in the journal's native protocol
        SGCL_API void journal_message(Buf& b, const string& identifier, int pid, const record& r);

        struct JournalState;   // src/slog/syslog_state.h (the library's alone)

        // A handler made of a journald binds its state (handler.h): the
        // table made by the library where the state is complete
        template<>
        SGCL_API const HandlerTable& handler_table<JournalState>() noexcept;
    }

    // systemd's journal in its native protocol: a datagram of fields to
    // /run/systemd/journal/socket — MESSAGE, PRIORITY, SYSLOG_IDENTIFIER,
    // SYSLOG_PID, CODE_FILE, CODE_LINE and CODE_FUNC with options::source,
    // and the attributes as fields, their names upper-cased (a group's
    // name and _ before its keys). Linux only: elsewhere open() finds no
    // socket. A record past the datagram's limit (which journald takes
    // through a memfd) is dropped and counted
    class journald {
    public:
        using families = sgcl::families<family::handler>;

        [[nodiscard]] static expected<journald, io::error> open(const string& identifier = {}) noexcept {
            return _open("/run/systemd/journal/socket", identifier);
        }

        SGCL_API void handle(const record& r) const;

        SGCL_API uint64_t dropped() const noexcept;

        // No more records: the socket closed at the call (by the last send
        // in flight on another thread, when one is); a record after it is
        // counted in dropped(), as a failed send is. Every copy of the
        // handle is closed too; a second close does nothing
        SGCL_API void close() const noexcept;

        SGCL_INLINE_HOT friend bool operator==(const journald& a, const journald& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct detail::SyslogAccess;

        SGCL_API static expected<journald, io::error> _open(const char* path, const string& identifier) noexcept;

        SGCL_INLINE_HOT explicit journald(tracked_ptr<detail::JournalState> s) noexcept
        : _s(std::move(s)) {
        }

        friend struct detail::HandlerAccess;

        SGCL_INLINE_HOT const tracked_ptr<detail::JournalState>& _handler_state() const noexcept {
            return _s;
        }

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT journald(sgcl::detail::FromWord, const tracked_ptr<detail::JournalState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::JournalState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::JournalState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::JournalState> _s;
    };
}

namespace sgcl::inline v1::io::detail {
    // A handler made of a journald binds its state (bind.h, slog/handler.h),
    // known before any inline code below asks
    template<>
    struct ValueHandle<slog::journald> : slog::detail::HandlerHandle<slog::journald> {};
}

namespace sgcl::inline v1::slog {

    namespace detail {
        // The local handlers at a socket of the program's choosing: for the
        // tests, which stand in for the daemons
        struct SyslogAccess {
            static expected<syslog, io::error> at(const char* path, const syslog::options& o) noexcept {
                return syslog::_local(&path, 1, o);
            }

            static expected<journald, io::error> journal_at(const char* path, const string& identifier) noexcept {
                return journald::_open(path, identifier);
            }

            // the local socket's descriptor (its close-on-exec flag looked at)
            SGCL_API static int descriptor(const syslog& s) noexcept;
        };
    }
}
