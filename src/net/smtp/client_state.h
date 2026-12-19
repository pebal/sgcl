//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/smtp/client.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/email.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/mta_sts.h>
#include <sgcl/net/smtp/envelope.h>
#include <sgcl/net/tls.h>
#include <sgcl/net/tls_rpt/report.h>

#include <sgcl/net/smtp/client.h>
#include <src/net/detail/secret_base64.h>
#include <src/net/smtp/detail/wire.h>
#include <atomic>
#include <mutex>
#include <unistd.h>

#include <cerrno>
#include <cstddef>
#include <string_view>
#include <system_error>

namespace sgcl::inline v1::net::smtp {
    namespace detail {
        // RFC 5321 §4.5.3.2: the least a client waits for each reply
        inline constexpr duration GreetingWait = 5 * minute;
        inline constexpr duration MailWait = 5 * minute;
        inline constexpr duration RcptWait = 5 * minute;
        inline constexpr duration DataWait = 2 * minute;
        inline constexpr duration BlockWait = 3 * minute;
        inline constexpr duration EndWait = 10 * minute;
        inline constexpr size_t MaxReplyLine = 4096;   // RFC 5321 §4.5.3.1.5 says 512; servers write more
        // What one EHLO reply may make the client keep for the session (the
        // server fills it: RULES §5 "The group rules"): its extension lines
        // (those after the first, the server's name) and their bytes. Real
        // servers send about 10 to 20 lines of a few hundred bytes in all
        // (Postfix's default about 11, Gmail's about 9, Exchange's about 15;
        // the longest line an AUTH list of about 100 bytes; from memory, no
        // capture on disk), and the IANA registry of SMTP service
        // extensions holds fewer than 64 keywords: 64 lines take a server
        // announcing all of them, 16 KiB is 256 bytes a line at that count.
        // Past either, the connect fails with net::errc::limit_exceeded (the
        // reply breaks no RFC: the bound is the client's), the reply's
        // counts in the error's path; nothing is cut silently
        inline constexpr size_t MaxEhloLines = 64;
        inline constexpr size_t MaxEhloBytes = 16384;

        SGCL_API time_point wait_until(const ClientState& s, duration rfc) noexcept;

        SGCL_API io::error broken_error(const ClientState& s) noexcept;

        // The connection's end where a reply was due
        SGCL_API io::error eof_error(const ClientState& s, const string& op) noexcept;

        // A reply, its lines read in this frame: the bytes there taken
        // without a frame of their own, the wait for more on the
        // transport's readiness (SmtpWire::try_fill)
        SGCL_API async::task<expected<smtp::reply, io::error>> read_reply(tracked_ptr<ClientState> s, duration wait, string op) noexcept;

        // Text written whole: what the socket takes at once without a
        // frame (net's start_write), a task for the rest only when it
        // would wait
        SGCL_API async::task<expected<void, io::error>> write_all(tracked_ptr<ClientState> s, string text, duration wait) noexcept;

        SGCL_API async::task<expected<smtp::reply, io::error>> command(tracked_ptr<ClientState> s, string line, duration wait, string op) noexcept;

        // A command that carries a secret (an AUTH line, an answer of AUTH
        // LOGIN, SCRAM's client-final), CRLF included, in a wiping buffer:
        // written from there, this frame awaiting the whole write, then zeroed
        // before the reply is read, a failed write included (RULES 3.17)
        SGCL_API async::task<expected<smtp::reply, io::error>> secret_command(tracked_ptr<ClientState> s, crypto::secret_bytes line, duration wait, string op) noexcept;

        // The name EHLO gives: the one set, else this host's name when it
        // is a domain, else the address of the connection as a literal
        // (RFC 5321 §4.1.4)
        SGCL_API string helo_name(const ClientState& s);

        // The name EHLO gives is a domain or an address literal: one holding
        // a control (CR and LF would write a command of their own) or a
        // space is refused (net-mail-cloud 5); checked once at the entry of
        // a call that connects, before anything is dialled, and of the name
        // made here at EHLO
        SGCL_API expected<void, io::error> hostname_checked(std::string_view name) noexcept;

        // EHLO, and HELO when the server knows no EHLO; the extensions of
        // its reply
        SGCL_API async::task<expected<void, io::error>> hello(tracked_ptr<ClientState> s) noexcept;

        SGCL_API async::task<expected<void, io::error>> starttls(tracked_ptr<ClientState> s) noexcept;

        SGCL_API bool mechanism_offered(const ClientState& s, std::string_view m);

        inline string b64(std::string_view s) {
            return encoding::base64::standard.encode(span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size()));
        }

        // A line of a secret's base64 (head, the base64, CRLF) in a wiping
        // buffer: AUTH PLAIN's and XOAUTH2's initial responses, LOGIN's
        // password, SCRAM's client-final
        inline crypto::secret_bytes b64_secret_line(std::string_view head, std::string_view secret) {
            return net::detail::base64_secret_line(head, span<const byte>(reinterpret_cast<const byte*>(secret.data()), secret.size()), "\r\n");
        }

        SGCL_API async::task<expected<void, io::error>> authenticate(tracked_ptr<ClientState> s) noexcept;

        // The URL taken apart: the address to dial, the server's name, the
        // implicit TLS, the credentials in it
        struct SmtpTarget {
            string address;
            string host;
            bool implicit_tls = false;
            string username;
            crypto::secret_text password;   // the URL's, copied into the session's options by new_state
        };

        // The errors never hold the URL: its userinfo is a password, and an
        // error's message goes to logs (net-mail-cloud 11)
        SGCL_API expected<SmtpTarget, io::error> smtp_target(const string& text);

        SGCL_API async::task<expected<tracked_ptr<ClientState>, io::error>> start(tracked_ptr<ClientState> s, net::connection conn) noexcept;

        // A session opened: the connection (TLS from the start for
        // smtps://), the greeting, EHLO, STARTTLS when there is one to
        // take, AUTH when there are credentials
        SGCL_API async::task<expected<tracked_ptr<ClientState>, io::error>> open(tracked_ptr<ClientState> s, SmtpTarget t) noexcept;

        // The session over a connection made: the greeting, EHLO, STARTTLS
        // when there is one to take, AUTH when there are credentials
        SGCL_API async::task<expected<tracked_ptr<ClientState>, io::error>> start(tracked_ptr<ClientState> s, net::connection conn) noexcept;

        SGCL_API tracked_ptr<ClientState> new_state(const SmtpTarget& t, const smtp::options& o);

        // The envelope of a message: From (Sender when there is one) for
        // the reverse path, To, Cc and Bcc for the recipients, each once
        SGCL_API smtp::envelope envelope_of(const encoding::email& m);

        // The envelope of a message to send: refused, before anything goes
        // out, when the message names no sender (neither Sender nor From)
        // and the options do not take the null path <>
        SGCL_API expected<smtp::envelope, io::error> sending_envelope(const encoding::email& m, const smtp::options& o);

        SGCL_API string per_recipient(const vector<string>& v, size_t i) noexcept;

        // What an envelope must be before anything of it is written: a
        // recipient at least, every path without what would end or change a
        // command (smtp_path_ok), and the parameters of DSN as RFC 3461 has
        // them, so that nothing of the program's strings writes into a
        // command (net-mail-cloud 5): RET FULL or HDRS, NOTIFY NEVER or a
        // list of SUCCESS, FAILURE and DELAY, ORCPT's addr-type an atom (its
        // address goes as xtext); checked whether the server offers DSN or
        // not. EINVAL with what was refused, its controls escaped
        SGCL_API expected<void, io::error> envelope_checked(const smtp::envelope& e) noexcept;

        // The message written for this server: 8bit where it says
        // 8BITMIME, UTF-8 in the head where SMTPUTF8 is needed and offered,
        // no Bcc
        SGCL_API string message_text(const ClientState& s, const encoding::email& m, const smtp::envelope& e);

        // A message no line of 998 holds (a word that long in a field
        // written as it is, which email::to_string refuses): EINVAL, as the
        // other messages send refuses, nothing sent
        inline io::error unwritable(const char* what) {
            return io::error(error_code(EINVAL, std::system_category()), "smtp DATA", string(what));
        }
    }
    namespace detail {
        // What TLS-RPT calls a reason a chain did not verify for (RFC 8460
        // §4.3.2.1)
        SGCL_API tls_rpt::result_type tls_failure_of(crypto::x509::reason r) noexcept;

        // What a session with an exchanger tells TLS-RPT (RFC 8460 §4.3):
        // the failure of an open that failed in TLS or for want of it; none
        // for a failure that is not TLS's (a refused connection, a reply)
        SGCL_API optional<tls_rpt::result_type> tls_failure_of(const io::error& e) noexcept;

        // An exchanger's chain checked as an authenticated session checks
        // it (the roots of c; c's server name, else the exchanger's, an
        // address by its bytes), after a session taken without that check
        // (RFC 7435's opportunistic TLS): what TLS-RPT is told and why; none
        // when it verifies or when the session holds no chain
        SGCL_API optional<pair<tls_rpt::result_type, string>> chain_failure(const ClientState& s, const string& host, const net::tls::config& c);

        // A session recorded: the exchanger, its greeting's name, both ends
        SGCL_API void record_session(const smtp::options& o, tls_rpt::session base, const string& host, const ClientState* s, optional<tls_rpt::result_type> failure, const string& reason);

        // The MTA-STS policy of a domain for a delivery (RFC 8461 §5.1):
        // through the options' cache or the process's, the fetch with the
        // options' TLS roots; a policy of mode none is none. What failed on
        // the way while a record was there is recorded for TLS-RPT
        SGCL_API async::task<optional<mta_sts::policy>> delivery_policy(string domain, smtp::options o);

        // One domain's recipients to its exchangers: the MX records in
        // order of preference (the domain itself when it has none, RFC
        // 5321 §5.1), the next on a failure to connect or a temporary
        // refusal of the session; STARTTLS when offered. The domain's
        // MTA-STS policy applied: under enforce the hosts that match none
        // of its patterns passed over and the others taken only over
        // STARTTLS with a certificate verified for their names; every
        // session recorded for TLS-RPT when the options ask
        SGCL_API async::task<expected<smtp::receipt, io::error>> deliver_domain(string domain, smtp::envelope e, string data, smtp::options o) noexcept;
    }
}

namespace sgcl::inline v1::net::smtp {
    namespace detail {
        struct ClientState {
            tracked_ptr<SmtpWire> wire;
            smtp::options o;
            string server;        // "host:port", for the errors
            string server_name;   // the host, for TLS
            string greeting;
            vector<pair<string, string>> ext;   // EHLO's keywords (upper case) and their parameters
            bool esmtp = false;
            bool tls = false;
            std::atomic<bool> broken = {false};   // written by a stop from another thread too
            std::mutex lock;      // the connection's word against a stop from another thread
            bool stopped = false;
            net::endpoint local;  // the connection's ends, for a TLS report
            net::endpoint remote;
        };
    }
}
