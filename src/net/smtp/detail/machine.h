//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/net/ip.h>
#include <src/net/smtp/detail/wire.h>
#include <src/core/detail/counted_memory.h>
#include <src/core/detail/text_simd.h>
#include <sgcl/net/smtp/envelope.h>
#include <sgcl/net/sasl.h>
#include <src/net/detail/scram_end.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/connection_buffer.h>
#include <sgcl/core/detail/ingress_string.h>
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/encoding/base64.h>
#include <src/net/detail/secret_base64.h>
#include <src/net/detail/wiping_text.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

// The server's side of an SMTP session as a machine without I/O: bytes
// from the client fed in, the replies to write taken out, and a step that
// says what the driver must do (wait for more, run the handler on a
// message, start TLS, close). The commands of RFC 5321 with ESMTP's
// parameters (SIZE, BODY, SMTPUTF8, RET, ENVID, NOTIFY, ORCPT, AUTH=),
// pipelining (every command of the buffer answered in its turn, the
// replies written together), DATA with its dots, BDAT with LAST, AUTH
// PLAIN and LOGIN, STARTTLS with what came after it in clear text
// thrown away (CVE-2011-0411), and the limits.
namespace sgcl::inline v1::net::smtp::detail {
    struct MachineSettings {
        string hostname = string("localhost");
        uint64_t max_message_bytes = uint64_t(32) << 20;
        size_t max_recipients = 100;
        size_t max_line_bytes = 2048;
        size_t max_errors = 10;
        size_t max_junk_commands = 100;
        bool tls_offered = false;      // STARTTLS can be taken (a config is there, the session is not TLS yet)
        bool auth_offered = false;     // a callback is there
        bool allow_insecure_auth = false;
        function<bool(const string&, string_view)> auth;   // the user and the password as sent, a view read for the call (the machine zeroes its bytes after it)
        function<optional<sasl::scram_credentials>(const string&, sasl::scram_hash)> scram_credentials;   // SCRAM offered when set
        function<smtp::reply(const smtp::envelope&)> on_sender;
        function<smtp::reply(const smtp::envelope&, const string&)> on_recipient;
    };

    enum class MachineStep : uint8_t {
        more,       // wait for input (after writing out)
        message,    // a message is whole: data() and the envelope for the handler, then message_done()
        starttls,   // write out, then the handshake, then tls_started()
        close       // write out, then close
    };

    class ServerMachine {
    public:
        MachineSettings cfg;
        smtp::envelope env;    // the session's facts (client, tls) and the transaction's
        // replies to write: held by the session's frame across the write and
        // its capacity across the next read, a peer's pipelined commands'
        // replies before its authentication: counted (RULES 3.6 e, DESIGN
        // 1429)
        sgcl::detail::CountedString out;

        // The greeting
        void greet() {
            _reply("220 " + std::string(cfg.hostname.as_string_view()) + " ESMTP ready");
        }

        // The bytes a read gave; the input grows without leaving a copy of
        // what it holds where it was (an AUTH line cut by the network waits
        // there, part of it; RULES 3.17, DESIGN 975)
        void feed(std::string_view bytes) {
            net::detail::wiping_append(_in, bytes.data(), bytes.size());
        }

        // Whether a line that carried credentials was taken (and zeroed in
        // the input) since the last ask: the reader then zeroes its own copy
        // of the bytes, the block it read them into (DESIGN 975)
        bool took_secret() noexcept {
            const bool t = _secret_taken;
            _secret_taken = false;
            return t;
        }

        // The input dropped at the session's end, its bytes zeroed: what
        // was never answered (a line cut by the end) goes with nothing left
        // The session's end: what it never answered zeroed, a SCRAM exchange
        // it cut ended (the user's keys dropped now, not at the sweep)
        void discard_input() noexcept {
            net::detail::end_scram(_scram);
            _wipe_input(0, _in.size());
            _in.clear();
            _at = 0;
        }

        SGCL_INLINE_HOT size_t buffered() const noexcept {
            return _in.size() - _at;
        }

        // The bytes held, read or not: what the input's buffer comes to
        SGCL_INLINE_HOT size_t held() const noexcept {
            return _in.size();
        }

        // The bytes of the input's buffer, read or not (what a test reads to
        // see that a line with credentials left nothing in it)
        std::string_view held_bytes() const noexcept {
            return _in;
        }

        // The data of the message the step said is whole: its size, and the
        // message taken (the managed string it was read into as it came,
        // handed over without a copy; nothing of it stays with the machine)
        SGCL_INLINE_HOT size_t data_size() const noexcept {
            return _data.size();
        }

        string take_data() noexcept {
            return _data.finish();
        }

        // The room the data holds now (0 between messages: none is kept)
        SGCL_INLINE_HOT size_t data_capacity() const noexcept {
            return _data.capacity();
        }

        // What the handler answered (code 0: accepted); the transaction ends
        SGCL_API void message_done(const smtp::reply& r);

        // The handshake of STARTTLS done: the session starts again (RFC 3207
        // §4.2: the client's EHLO, nothing of before kept)
        SGCL_API void tls_started();

        // The data of the channel's bindings, set by the driver once TLS is up
        // (empty: the -PLUS mechanisms not offered)
        void set_channel(vector<byte> exporter, vector<byte> end_point) {
            _cb_exporter = std::move(exporter);
            _cb_end_point = std::move(end_point);
        }

        // A reply of the driver's own (a timeout, the shutdown): 421, then close
        void shutdown(std::string_view text) {
            _reply(std::string(text));
            _closing = true;
        }

        // As much of the input as there is, in order
        MachineStep step() {
            for (;;) {
                if (_closing) {
                    return MachineStep::close;
                }
                switch (_mode) {
                    case Mode::command: {
                        std::string_view v;
                        if (!_take_line(v)) {
                            return _closing ? MachineStep::close : MachineStep::more;
                        }
                        MachineStep s;
                        if (_auth_initial(v)) [[unlikely]] {
                            s = _secret_command(v);
                        } else {
                            std::string line(v.data(), v.size());
                            _compact();
                            s = _command(line);
                        }
                        if (s != MachineStep::more) {
                            return s;
                        }
                        break;
                    }
                    case Mode::data:
                        if (!_data_lines()) {
                            return MachineStep::more;
                        }
                        if (_message_ready) {
                            _message_ready = false;
                            return MachineStep::message;
                        }
                        break;
                    case Mode::bdat:
                        if (!_bdat_bytes()) {
                            return MachineStep::more;
                        }
                        if (_message_ready) {
                            _message_ready = false;
                            return MachineStep::message;
                        }
                        break;
                    case Mode::auth_plain:
                    case Mode::auth_user:
                    case Mode::auth_pass:
                    case Mode::auth_scram: {
                        // the line in a wiping buffer and its bytes in the
                        // input zeroed: an AUTH answer carries the password
                        // (RULES 3.17); the buffer dies with this step
                        std::string_view v;
                        if (!_take_line(v)) {
                            return _closing ? MachineStep::close : MachineStep::more;
                        }
                        crypto::secret_bytes line = crypto::detail::SecretAccess::bytes(v.data(), v.size());
                        _wipe_input(size_t(v.data() - _in.data()), v.size());
                        _compact();
                        _auth_line(net::detail::secret_view(line));
                        break;
                    }
                    case Mode::skip_line: {
                        // the rest of a line past the limit
                        size_t nl = std::string_view(_in.data() + _at, _in.size() - _at).find('\n');
                        if (nl == std::string_view::npos) {
                            if (_skip_wipe) {
                                _wipe_input(_at, _in.size() - _at);
                            }
                            _at = _in.size();
                            _compact();
                            return MachineStep::more;
                        }
                        if (_skip_wipe) {
                            _wipe_input(_at, nl + 1);
                            _skip_wipe = false;
                        }
                        _at += nl + 1;
                        _mode = _after_skip;
                        break;
                    }
                }
            }
        }

    private:
        enum class Mode : uint8_t { command, data, bdat, auth_plain, auth_user, auth_pass, skip_line, auth_scram };

        // the input: lines a peer sent, pipelined, up to the limits, across
        // the session's reads and writes in the frame that holds the machine:
        // counted (RULES 3.6 e, DESIGN 1423), zeroed where it carried
        // credentials (wiping_append, _wipe_input). What was read is dropped
        // from its front past 64 KiB (_compact), so a burst of long lines
        // whose read blocks end mid-line grows it to 128 KiB, kept while a
        // line is pending (CountedFrames.AnSmtpSessionsInputIsCounted)
        sgcl::detail::CountedString _in;
        size_t _at = 0;
        Mode _mode = Mode::command;
        Mode _after_skip = Mode::command;
        bool _greeted = false;
        bool _esmtp = false;
        bool _in_mail = false;
        bool _closing = false;
        bool _skip_wipe = false;     // the line being skipped carries credentials: its bytes zeroed as they are skipped
        bool _secret_taken = false;  // a line with credentials zeroed in the input since took_secret() last asked
        bool _message_ready = false;
        bool _too_big = false;
        bool _bdat_bad = false;      // a BDAT that is answered with a refusal after its bytes
        bool _bdat_last = false;
        bool _bdat_started = false;  // a chunk of this transaction taken
        bool _binary = false;        // BODY=BINARYMIME: BDAT only
        uint64_t _bdat_left = 0;
        size_t _errors = 0;
        size_t _junk = 0;
        // the message's data, read straight into its managed string as it
        // comes (IngressString: 64 KiB past what has come at most, doubling,
        // never past max_message_bytes); finished at its end, nothing kept
        sgcl::detail::IngressString _data;
        // LOGIN's user name, across the read of its password before the
        // authentication: counted (DESIGN 1429)
        sgcl::detail::CountedString _auth_user;

        // A client's bytes in a reply: no control that could end its line
        static std::string _printable(std::string s) {
            for (char& c : s) {
                if (uint8_t(c) < 0x20 || c == 0x7F) {
                    c = '?';
                }
            }
            return s;
        }

        void _reply(const std::string& line) {
            out += line;
            out += "\r\n";
        }

        static std::string _reply_text(const smtp::reply& r) {
            std::string code = std::to_string(r.code);
            std::string out;
            auto lines = r.text.split('\n');
            size_t n = 0;
            for (auto& l : lines) {
                (void)l;
                ++n;
            }
            if (n == 0) {
                out = code;
                if (!r.enhanced.empty()) {
                    out += ' ';
                    out += r.enhanced.as_string_view();
                }
                return out;
            }
            size_t i = 0;
            for (auto& l : lines) {
                out += code;
                out += ++i < n ? '-' : ' ';
                if (!r.enhanced.empty()) {
                    out += r.enhanced.as_string_view();
                    out += ' ';
                }
                for (char c : l.as_string_view()) {
                    out += (c == '\r') ? ' ' : c;
                }
                if (i < n) {
                    out += "\r\n";
                }
            }
            return out;
        }

        void _compact() {
            if (_at == _in.size()) {
                sgcl::detail::clear_buffer(_in);   // what a long pipelined burst grew it to not kept
                _at = 0;
            } else if (_at > 65536 && _at * 2 > _in.size()) {
                net::detail::wiping_drop_front(_in, _at);   // nothing of a pipelined line left behind the move
                _at = 0;
            }
        }

        // An AUTH command with an initial response (RFC 4954 §4, "AUTH
        // mechanism initial-response"): the verb _command splits off is AUTH
        // and its argument has the space _auth cuts the response at. The
        // response carries the credentials (PLAIN's password); a line
        // without one carries none and is copied as every command is
        static bool _auth_initial(std::string_view line) noexcept {
            return line.size() > 5 && (uint8_t(line[0]) | 0x20) == 'a' && line[4] == ' ' &&
                   smtp_iequal(line.substr(0, 4), "AUTH") && line.find(' ', 5) != std::string_view::npos;
        }

        // Such a command taken as an answer is (RULES 3.17): the line in a
        // wiping buffer, its bytes in the input zeroed before _compact(); the
        // buffer dies (zeroed) when the command has been answered
        SGCL_NOINLINE MachineStep _secret_command(std::string_view v) {
            crypto::secret_bytes line = crypto::detail::SecretAccess::bytes(v.data(), v.size());
            _wipe_input(size_t(v.data() - _in.data()), v.size());
            _compact();
            return _command(net::detail::secret_view(line));
        }

        // A line that carries credentials: an AUTH answer, or an AUTH
        // command with an initial response
        bool _secret_line(std::string_view line) const noexcept {
            return _mode == Mode::auth_plain || _mode == Mode::auth_user || _mode == Mode::auth_pass || _mode == Mode::auth_scram || _auth_initial(line);
        }

        // Bytes of the input zeroed in place (RULES 3.17), the reader told
        // to zero its block (took_secret)
        void _wipe_input(size_t from, size_t n) noexcept {
            crypto::detail::secure_zero(_in.data() + from, n);
            _secret_taken = true;
        }

        // The next line of the input without its end, taken (the input
        // advanced past it); the view lives until _compact(), which the
        // caller runs once it has copied the line. A line past the limit is
        // skipped, its bytes zeroed when it carries credentials (a refused
        // AUTH answer or AUTH line holds the password as an answered one does)
        bool _take_line(std::string_view& line) {
            for (;;) {
                std::string_view v(_in.data() + _at, _in.size() - _at);
                size_t nl = v.find('\n');
                if (nl == std::string_view::npos) {
                    if (v.size() > cfg.max_line_bytes + 1) {   // the line and the CR of its end
                        _skip_wipe = _secret_line(v);
                        if (_skip_wipe) {
                            _wipe_input(_at, v.size());
                        }
                        _error("500 5.5.2 Line too long");
                        _after_skip = _mode;
                        _mode = Mode::skip_line;
                        _at = _in.size();
                        _compact();
                    }
                    return false;
                }
                size_t end = nl;
                if (end && v[end - 1] == '\r') {
                    --end;
                }
                if (end > cfg.max_line_bytes) {
                    if (_secret_line(v.substr(0, end))) {
                        _wipe_input(_at, nl + 1);
                    }
                    _at += nl + 1;
                    _error("500 5.5.2 Line too long");
                    if (_closing) {
                        return false;
                    }
                    continue;   // the next line, if one waits: a loop, not a call a line (DESIGN 545, 1213)
                }
                line = v.substr(0, end);
                _at += nl + 1;
                return true;
            }
        }

        void _error(const std::string& line) {
            _reply(line);
            if (++_errors >= cfg.max_errors) {
                _reply("421 4.7.0 Too many errors, closing");
                _closing = true;
            }
        }

        void _junk_command() {
            if (++_junk > cfg.max_junk_commands) {
                _reply("421 4.7.0 Too many commands without a message, closing");
                _closing = true;
            }
        }

        void _end_transaction() {
            _in_mail = false;
            _too_big = false;
            _binary = false;
            _bdat_started = false;
            _data.reset();   // nothing of the message kept for the connection (DESIGN 561)
            string helo = env.helo, user = env.user;
            endpoint client = env.client;
            bool tls = env.tls;
            env = smtp::envelope();
            env.helo = helo;
            env.user = user;
            env.client = client;
            env.tls = tls;
        }

        // "FROM:<a@b> SIZE=1" after the verb: the path and the parameters;
        // false when it is not one. The source route of RFC 5321 §4.1.2's
        // obsolete form taken off; "MAIL FROM: <a@b>" (a space) taken too.
        static bool _path(std::string_view arg, std::string_view prefix, std::string& path, std::string_view& params) {
            if (!smtp_istarts(arg, prefix)) {
                return false;
            }
            arg.remove_prefix(prefix.size());
            while (!arg.empty() && arg.front() == ' ') {
                arg.remove_prefix(1);
            }
            if (arg.empty() || arg.front() != '<') {
                return false;
            }
            // the closing '>' outside a quoted local part
            size_t i = 1;
            bool quoted = false;
            for (; i < arg.size(); ++i) {
                char c = arg[i];
                if (quoted && c == '\\') {
                    ++i;
                    continue;
                }
                if (c == '"') {
                    quoted = !quoted;
                } else if (c == '>' && !quoted) {
                    break;
                }
            }
            if (i >= arg.size()) {
                return false;
            }
            std::string_view p = arg.substr(1, i - 1);
            if (!p.empty() && p.front() == '@') {
                size_t colon = p.find(':');
                if (colon == std::string_view::npos) {
                    return false;
                }
                p.remove_prefix(colon + 1);
            }
            path.assign(p);
            params = arg.substr(i + 1);
            if (!params.empty() && params.front() != ' ') {
                return false;
            }
            while (!params.empty() && params.front() == ' ') {
                params.remove_prefix(1);
            }
            return true;
        }

        // A mailbox of a path: local@domain, or the "Postmaster" of RCPT
        static bool _mailbox(std::string_view a, bool allow_postmaster) {
            if (allow_postmaster && smtp_iequal(a, "postmaster")) {
                return true;
            }
            size_t at = a.rfind('@');
            if (at == std::string_view::npos || at == 0 || at + 1 == a.size()) {
                return false;
            }
            for (char c : a) {
                uint8_t u = uint8_t(c);
                if (u < 0x20 || u == 0x7F || c == ' ' || c == '<' || c == '>') {
                    if (c == ' ' && a.front() == '"') {
                        continue;
                    }
                    return false;
                }
            }
            return true;
        }

        MachineStep _command(std::string_view line) {
            size_t sp = line.find(' ');
            std::string verb = smtp_uppered(line.substr(0, sp));
            std::string_view arg = sp == std::string_view::npos ? std::string_view() : line.substr(sp + 1);
            if (verb == "EHLO" || verb == "HELO") {
                while (!arg.empty() && arg.back() == ' ') {
                    arg.remove_suffix(1);
                }
                if (arg.empty()) {
                    _error("501 5.5.4 " + verb + " needs a domain or an address");
                    return MachineStep::more;
                }
                _end_transaction();
                env.helo = string(arg);
                _greeted = true;
                _esmtp = verb == "EHLO";
                _junk_command();
                if (!_esmtp) {
                    _reply("250 " + std::string(cfg.hostname.as_string_view()));
                    return MachineStep::more;
                }
                std::string r = "250-" + std::string(cfg.hostname.as_string_view()) + " greets " + std::string(arg.substr(0, 255));
                for (char& c : r) {
                    if (uint8_t(c) < 0x20) {
                        c = ' ';
                    }
                }
                r += "\r\n250-PIPELINING\r\n250-SIZE " + std::to_string(cfg.max_message_bytes);
                r += "\r\n250-8BITMIME\r\n250-SMTPUTF8\r\n250-ENHANCEDSTATUSCODES\r\n250-CHUNKING\r\n250-BINARYMIME\r\n250-DSN";
                if (cfg.tls_offered && !env.tls) {
                    r += "\r\n250-STARTTLS";
                }
                if (_auth_allowed()) {
                    r += "\r\n250-AUTH";
                    if (cfg.scram_credentials) {
                        r += !_cb_exporter.empty() ? " SCRAM-SHA-256-PLUS SCRAM-SHA-256 SCRAM-SHA-1-PLUS SCRAM-SHA-1" : " SCRAM-SHA-256 SCRAM-SHA-1";
                    }
                    if (cfg.auth) {
                        r += " PLAIN LOGIN";
                    }
                }
                r += "\r\n250 HELP";
                _reply(r);
                return MachineStep::more;
            }
            if (verb == "NOOP") {
                _reply("250 2.0.0 OK");
                _junk_command();
                return MachineStep::more;
            }
            if (verb == "QUIT") {
                _reply("221 2.0.0 Bye");
                _closing = true;
                return MachineStep::close;
            }
            if (verb == "RSET") {
                if (!arg.empty()) {
                    _error("501 5.5.4 RSET takes no argument");
                    return MachineStep::more;
                }
                _end_transaction();
                _reply("250 2.0.0 OK");
                _junk_command();
                return MachineStep::more;
            }
            if (verb == "VRFY") {
                _reply("252 2.5.2 Cannot VRFY the user, but will accept the message and attempt delivery");
                _junk_command();
                return MachineStep::more;
            }
            if (verb == "EXPN") {
                _error("502 5.5.1 EXPN not implemented");
                return MachineStep::more;
            }
            if (verb == "HELP") {
                _reply("214 2.0.0 See RFC 5321");
                _junk_command();
                return MachineStep::more;
            }
            if (verb == "STARTTLS") {
                if (!cfg.tls_offered || env.tls) {
                    _error("502 5.5.1 STARTTLS not offered");
                    return MachineStep::more;
                }
                if (!arg.empty()) {
                    _error("501 5.5.4 STARTTLS takes no argument");
                    return MachineStep::more;
                }
                if (!_greeted) {
                    _error("503 5.5.1 EHLO first");
                    return MachineStep::more;
                }
                _reply("220 2.0.0 Ready to start TLS");
                // what came pipelined after STARTTLS in clear text is not a
                // command of the encrypted session (CVE-2011-0411): dropped,
                // zeroed (a password among it is gone)
                _wipe_input(0, _in.size());
                _in.clear();
                _at = 0;
                return MachineStep::starttls;
            }
            if (verb == "AUTH") {
                _auth(arg);
                return MachineStep::more;
            }
            if (verb == "MAIL") {
                _mail(arg);
                return MachineStep::more;
            }
            if (verb == "RCPT") {
                _rcpt(arg);
                return MachineStep::more;
            }
            if (verb == "DATA") {
                if (!arg.empty()) {
                    _error("501 5.5.4 DATA takes no argument");
                    return MachineStep::more;
                }
                if (!_in_mail) {
                    _error("503 5.5.1 MAIL first");
                    return MachineStep::more;
                }
                if (env.to.empty()) {
                    _error("554 5.5.1 No valid recipients");
                    return MachineStep::more;
                }
                if (_binary || _bdat_started) {
                    _error("503 5.5.1 BODY=BINARYMIME or BDAT taken: no DATA");
                    return MachineStep::more;
                }
                _reply("354 Start mail input; end with <CRLF>.<CRLF>");
                _mode = Mode::data;
                _data.reset();
                _too_big = false;
                _bare_line_break = false;
                _data_line_start = true;
                return MachineStep::more;
            }
            if (verb == "BDAT") {
                // BDAT size [LAST]
                std::string_view a = arg;
                uint64_t n = 0;
                size_t digits = 0;
                while (digits < a.size() && a[digits] >= '0' && a[digits] <= '9' && digits < 19) {
                    n = n * 10 + uint64_t(a[digits] - '0');
                    ++digits;
                }
                std::string_view rest = a.substr(digits);
                bool last = false;
                if (smtp_iequal(rest, " LAST")) {
                    last = true;
                } else if (!rest.empty() || digits == 0) {
                    _error("501 5.5.4 BDAT takes a size and LAST");
                    return MachineStep::more;   // the bytes cannot be counted: they read as commands
                }
                _bdat_left = n;
                _bdat_last = last;
                _bdat_bad = false;
                if (!_in_mail) {
                    _bdat_bad = true;
                } else if (env.to.empty()) {
                    _bdat_bad = true;
                }
                _mode = Mode::bdat;
                return MachineStep::more;
            }
            if (line.empty()) {
                _error("500 5.5.2 Empty command");
                return MachineStep::more;
            }
            _error("500 5.5.1 Command not recognized");
            return MachineStep::more;
        }

        bool _auth_allowed() const noexcept {
            return cfg.auth_offered && (env.tls || cfg.allow_insecure_auth);
        }

        void _mail(std::string_view arg) {
            if (!_greeted) {
                _error("503 5.5.1 EHLO or HELO first");
                return;
            }
            if (_in_mail) {
                _error("503 5.5.1 A transaction is open: RSET first");
                return;
            }
            std::string path;
            std::string_view params;
            if (!_path(arg, "FROM:", path, params)) {
                _error("501 5.5.4 Syntax: MAIL FROM:<address>");
                return;
            }
            if (!path.empty() && !_mailbox(path, false)) {
                _error("553 5.1.7 Bad sender address syntax");
                return;
            }
            smtp::envelope e = env;
            e.from = string(path);
            e.to = vector<string>();
            // the parameters
            while (!params.empty()) {
                size_t sp = params.find(' ');
                std::string_view p = params.substr(0, sp);
                params = sp == std::string_view::npos ? std::string_view() : params.substr(sp + 1);
                if (p.empty()) {
                    continue;
                }
                size_t eq = p.find('=');
                std::string key = smtp_uppered(p.substr(0, eq));
                std::string_view value = eq == std::string_view::npos ? std::string_view() : p.substr(eq + 1);
                if (!_esmtp) {
                    _error("555 5.5.4 Parameters need EHLO");
                    return;
                }
                if (key == "SIZE") {
                    uint64_t n = 0;
                    if (value.empty() || value.size() > 19) {
                        _error("501 5.5.4 Bad SIZE");
                        return;
                    }
                    for (char c : value) {
                        if (c < '0' || c > '9') {
                            _error("501 5.5.4 Bad SIZE");
                            return;
                        }
                        n = n * 10 + uint64_t(c - '0');
                    }
                    if (cfg.max_message_bytes && n > cfg.max_message_bytes) {
                        _error("552 5.3.4 Message size exceeds the limit");
                        return;
                    }
                    e.size = n;
                } else if (key == "BODY") {
                    std::string b = smtp_uppered(value);
                    if (b != "7BIT" && b != "8BITMIME" && b != "BINARYMIME") {
                        _error("501 5.5.4 Bad BODY");
                        return;
                    }
                    e.body = string(b);
                } else if (key == "SMTPUTF8" && value.empty()) {
                    e.smtputf8 = true;
                } else if (key == "RET") {
                    std::string r = smtp_uppered(value);
                    if (r != "FULL" && r != "HDRS") {
                        _error("501 5.5.4 Bad RET");
                        return;
                    }
                    e.ret = string(r);
                } else if (key == "ENVID" && !value.empty() && value.size() <= 100) {
                    e.envid = string(xtext_decode(value));
                } else if (key == "AUTH") {
                    // RFC 4954 §5: the identity of the submitter, taken and not used
                } else {
                    _error("555 5.5.4 Unknown MAIL parameter " + _printable(key.substr(0, 32)));
                    return;
                }
            }
            if (!smtp_ascii(path) && !e.smtputf8) {
                _error("553 5.6.7 An address past ASCII needs SMTPUTF8");
                return;
            }
            if (cfg.on_sender) {
                smtp::reply r = cfg.on_sender(e);
                if (r.code != 0 && !r.positive()) {
                    _reply(_reply_text(r));
                    return;
                }
                env = std::move(e);
                _in_mail = true;
                _binary = env.body == "BINARYMIME";
                _junk = 0;
                _reply(r.code ? _reply_text(r) : std::string("250 2.1.0 Sender OK"));
                return;
            }
            env = std::move(e);
            _in_mail = true;
            _binary = env.body == "BINARYMIME";
            _junk = 0;
            _reply("250 2.1.0 Sender OK");
        }

        void _rcpt(std::string_view arg) {
            if (!_in_mail) {
                _error("503 5.5.1 MAIL first");
                return;
            }
            std::string path;
            std::string_view params;
            if (!_path(arg, "TO:", path, params)) {
                _error("501 5.5.4 Syntax: RCPT TO:<address>");
                return;
            }
            if (path.empty() || !_mailbox(path, true)) {
                _error("553 5.1.3 Bad recipient address syntax");
                return;
            }
            if (!smtp_ascii(path) && !env.smtputf8) {
                _error("553 5.6.7 An address past ASCII needs SMTPUTF8");
                return;
            }
            if (env.to.size() >= cfg.max_recipients) {
                _reply("452 4.5.3 Too many recipients");
                return;
            }
            std::string notify, orcpt;
            while (!params.empty()) {
                size_t sp = params.find(' ');
                std::string_view p = params.substr(0, sp);
                params = sp == std::string_view::npos ? std::string_view() : params.substr(sp + 1);
                if (p.empty()) {
                    continue;
                }
                size_t eq = p.find('=');
                std::string key = smtp_uppered(p.substr(0, eq));
                std::string_view value = eq == std::string_view::npos ? std::string_view() : p.substr(eq + 1);
                if (key == "NOTIFY" && !value.empty()) {
                    notify = smtp_uppered(value);
                    bool ok = notify == "NEVER";
                    if (!ok) {
                        ok = true;
                        std::string_view n = notify;
                        while (!n.empty()) {
                            size_t c = n.find(',');
                            std::string_view w = n.substr(0, c);
                            ok &= w == "SUCCESS" || w == "FAILURE" || w == "DELAY";
                            n = c == std::string_view::npos ? std::string_view() : n.substr(c + 1);
                        }
                    }
                    if (!ok) {
                        _error("501 5.5.4 Bad NOTIFY");
                        return;
                    }
                } else if (key == "ORCPT" && value.find(';') != std::string_view::npos) {
                    size_t semi = value.find(';');
                    orcpt = std::string(value.substr(0, semi + 1)) + xtext_decode(value.substr(semi + 1));
                } else {
                    _error("555 5.5.4 Unknown RCPT parameter " + _printable(key.substr(0, 32)));
                    return;
                }
            }
            string rcpt(path);
            if (cfg.on_recipient) {
                smtp::reply r = cfg.on_recipient(env, rcpt);
                if (r.code != 0 && !r.positive()) {
                    _reply(_reply_text(r));
                    return;
                }
                if (r.code) {
                    _add_rcpt(rcpt, notify, orcpt);
                    _reply(_reply_text(r));
                    return;
                }
            }
            _add_rcpt(rcpt, notify, orcpt);
            _reply("250 2.1.5 Recipient OK");
        }

        void _add_rcpt(const string& rcpt, const std::string& notify, const std::string& orcpt) {
            const size_t i = env.to.size();
            env.to.push_back(rcpt);
            if (!notify.empty() || !env.notify.empty()) {
                env.notify.resize(i);
                env.notify.push_back(string(notify));
            }
            if (!orcpt.empty() || !env.orcpt.empty()) {
                env.orcpt.resize(i);
                env.orcpt.push_back(string(orcpt));
            }
        }

        // DATA's lines up to the lone '.': the dots of RFC 5321 §4.5.2 taken
        // off, line breaks kept as CRLF; past the limit the bytes read and
        // dropped, the message refused at its end (RFC 1870 §6.3); true
        // when the end came. The end is CRLF "." CRLF only (RFC 5321
        // §4.1.1.4): a line that ends in a bare LF is data, and so is the
        // line after it, so "\n.\n" or "\r\n.\n" never ends the message —
        // a relay that passes bare LFs on cannot make one message two (SMTP
        // smuggling, CVE-2023-51764 and its kin). A message holding a bare
        // LF is read to its end and refused there, 550 5.6.11 (RFC 5321
        // §2.3.8: CR and LF only as CRLF). A bare CR ends no line here and
        // stays in the data as it came (the module's client sends it as
        // CRLF)
        bool _data_lines() {
            for (;;) {
                std::string_view v(_in.data() + _at, _in.size() - _at);
                if (_data_line_start && !v.empty() && v[0] != '.') {
                    // the whole CRLF lines from here that do not begin with
                    // a dot go into the data as they came, in one piece: the
                    // line ends of 64 bytes at a time in one mask; a line
                    // with a dot or a bare LF, or one not ended yet, is left
                    // to the line by line below
                    const char* const p = v.data();
                    const char* const end = p + v.size();
                    auto lf = sgcl::detail::text_simd::block_scanner(p, end, sgcl::detail::text_simd::small_set('\n'));
                    const char* done = p;
                    for (;;) {
                        const char* q = lf.next();
                        if (q == end || q == done || q[-1] != '\r') {
                            break;
                        }
                        done = q + 1;
                        if (done == end || *done == '.') {
                            break;
                        }
                    }
                    if (done != p) {
                        _put(std::string_view(p, size_t(done - p)));
                        _at += size_t(done - p);
                        v.remove_prefix(size_t(done - p));
                    }
                }
                size_t nl = v.find('\n');
                if (nl == std::string_view::npos) {
                    // a line not ended yet: what of it cannot be the end is
                    // taken now, a CR at its end kept for the LF it may be
                    // half of. Every return for more input compacts the
                    // buffer, so that it is never kept for a message's whole
                    // length (feeds that each ended at a CR kept back or at
                    // a dot at a line's start kept all of it)
                    if (v.empty()) {
                        _compact();
                        return false;
                    }
                    size_t skip = 0;
                    if (_data_line_start) {
                        if (v[0] == '.') {
                            if (v.size() < 2 || (v[1] == '\r' && v.size() < 3)) {
                                _compact();
                                return false;   // ".", ".\r": the end, perhaps
                            }
                            skip = 1;
                        }
                    }
                    size_t take = v.size() - (v.back() == '\r' ? 1 : 0);
                    if (take > skip) {
                        _put(v.substr(skip, take - skip));
                        _at += take;
                        _data_line_start = false;
                    }
                    _compact();
                    return false;
                }
                std::string_view line = v.substr(0, nl);
                const bool crlf = !line.empty() && line.back() == '\r';
                if (crlf) {
                    line.remove_suffix(1);
                }
                _at += nl + 1;
                if (_data_line_start && crlf && line == ".") {
                    _compact();
                    _mode = Mode::command;
                    _data_line_start = true;
                    if (_too_big) {
                        _reply("552 5.3.4 Message size exceeds the limit");
                        _end_transaction();
                        return true;
                    }
                    if (_bare_line_break) {
                        _reply("550 5.6.11 Bare LF in the message: lines end with CRLF only");
                        _end_transaction();
                        return true;
                    }
                    _message_ready = true;
                    return true;
                }
                if (_data_line_start && !line.empty() && line.front() == '.') {
                    line.remove_prefix(1);
                }
                _put(line);
                _put("\r\n");
                _bare_line_break |= !crlf;
                _data_line_start = crlf;
            }
        }

        bool _data_line_start = true;
        bool _bare_line_break = false;   // a bare LF in this DATA: refused at its end

        void _put(std::string_view s) {
            if (_too_big) {
                return;
            }
            if (cfg.max_message_bytes && _data.size() + s.size() > cfg.max_message_bytes) {
                _too_big = true;
                _data.reset();   // the rest of the message is not kept: neither its room
                return;
            }
            if (s.empty()) {
                return;
            }
            if (!_data.capacity()) {
                // the first bytes: the room for the largest message taken,
                // trusted only as far as what has come (a string holds at
                // most 4 GiB - 1)
                constexpr uint64_t StringMax = 0xFFFFFFFFu;
                const uint64_t most = cfg.max_message_bytes && cfg.max_message_bytes < StringMax ? cfg.max_message_bytes : StringMax;
                _data.begin(size_t(most), s.size());
            }
            if (s.size() > _data.missing()) {
                _too_big = true;   // past what a string holds
                _data.reset();
                return;
            }
            _data.append(s.data(), s.size());
        }

        bool _bdat_bytes() {
            size_t k = size_t(std::min<uint64_t>(_bdat_left, _in.size() - _at));
            if (!_bdat_bad) {
                _put(std::string_view(_in.data() + _at, k));
            }
            _at += k;
            _bdat_left -= k;
            _compact();
            if (_bdat_left) {
                return false;
            }
            _mode = Mode::command;
            if (_bdat_bad) {
                if (!_in_mail) {
                    _error("503 5.5.1 MAIL first");
                } else {
                    _error("554 5.5.1 No valid recipients");
                }
                return true;
            }
            _bdat_started = true;
            if (!_bdat_last) {
                _reply("250 2.0.0 Chunk received");
                return true;
            }
            if (_too_big) {
                _reply("552 5.3.4 Message size exceeds the limit");
                _end_transaction();
                return true;
            }
            _message_ready = true;
            return true;
        }

        void _auth(std::string_view arg) {
            if (!_auth_allowed()) {
                _error(cfg.auth_offered ? "538 5.7.11 Encryption required for requested authentication mechanism" : "502 5.5.1 AUTH not offered");
                return;
            }
            if (!_greeted || !_esmtp) {
                _error("503 5.5.1 EHLO first");
                return;
            }
            if (!env.user.empty()) {
                _error("503 5.5.1 Already authenticated");
                return;
            }
            if (_in_mail) {
                _error("503 5.5.1 AUTH not inside a transaction");
                return;
            }
            size_t sp = arg.find(' ');
            std::string mech = smtp_uppered(arg.substr(0, sp));
            std::string_view initial = sp == std::string_view::npos ? std::string_view() : arg.substr(sp + 1);
            const bool plus = mech.size() > 5 && mech.substr(mech.size() - 5) == "-PLUS";
            const std::string base = plus ? mech.substr(0, mech.size() - 5) : mech;
            if (cfg.scram_credentials && (base == "SCRAM-SHA-256" || base == "SCRAM-SHA-1") && (!plus || !_cb_exporter.empty())) {
                const sasl::scram_hash h = base == "SCRAM-SHA-1" ? sasl::scram_hash::sha1 : sasl::scram_hash::sha256;
                auto lookup = cfg.scram_credentials;
                sasl::scram_server::options o;
                o.tls_exporter = _cb_exporter;
                o.tls_server_end_point = _cb_end_point;
                o.plus_offered = !_cb_exporter.empty();
                _scram.emplace(h, [lookup, h](const string& user) {
                    return lookup(user, h);
                }, o);
                _scram_plus = plus;
                _scram_round = 0;
                _mode = Mode::auth_scram;
                if (initial.empty()) {
                    _reply("334 ");
                    return;
                }
                _scram_line(initial);
                return;
            }
            if (!cfg.auth && (mech == "PLAIN" || mech == "LOGIN")) {
                _error("504 5.5.4 Unrecognized authentication mechanism");
                return;
            }
            if (mech == "PLAIN") {
                if (initial.empty()) {
                    _reply("334 ");
                    _mode = Mode::auth_plain;
                    return;
                }
                _plain(initial);
            } else if (mech == "LOGIN") {
                if (!initial.empty()) {
                    auto u = _b64(initial);
                    if (!u) {
                        _error("501 5.5.2 Cannot decode the response");
                        return;
                    }
                    _auth_user.assign(u->data(), u->size());
                    _reply("334 UGFzc3dvcmQ6");
                    _mode = Mode::auth_pass;
                    return;
                }
                _reply("334 VXNlcm5hbWU6");
                _mode = Mode::auth_user;
            } else {
                _error("504 5.5.4 Unrecognized authentication mechanism");
            }
        }

        static optional<std::string> _b64(std::string_view s) {
            if (s == "=") {
                return std::string();
            }
            auto d = encoding::base64::standard.decode(s);   // read where it lies: decode takes a view (DESIGN 970)
            if (!d) {
                return nullopt;
            }
            return std::string(reinterpret_cast<const char*>(d->data()), d->size());
        }

        // The decoded answer into a wiping buffer: "=" is an empty one
        static bool _b64_secret(std::string_view s, crypto::secret_bytes& out) {
            if (s == "=") {
                out.resize(0);
                return true;
            }
            return net::detail::decode_base64_secret(s, out);
        }

        // password: a view of a wiping buffer of the caller's, which dies
        // (zeroed) when the caller returns, after the hook has answered
        void _check(std::string_view user, std::string_view password) {
            _mode = Mode::command;
            if (cfg.auth && cfg.auth(string(user), password)) {
                env.user = string(user);
                _reply("235 2.7.0 Authentication successful");
                return;
            }
            _error("535 5.7.8 Authentication credentials invalid");
        }

        void _plain(std::string_view b64) {
            crypto::secret_bytes t;   // the answer holds the password: zeroed when this call returns
            if (!_b64_secret(b64, t)) {
                _mode = Mode::command;
                _error("501 5.5.2 Cannot decode the response");
                return;
            }
            // authzid NUL authcid NUL passwd (RFC 4616 §2)
            const std::string_view r = net::detail::secret_view(t);
            size_t z1 = r.find('\0');
            size_t z2 = z1 == std::string_view::npos ? std::string_view::npos : r.find('\0', z1 + 1);
            if (z2 == std::string_view::npos) {
                _mode = Mode::command;
                _error("501 5.5.2 Malformed PLAIN response");
                return;
            }
            const std::string_view authz = r.substr(0, z1);
            const std::string user(r.substr(z1 + 1, z2 - z1 - 1));
            const std::string_view pass = r.substr(z2 + 1);
            if (!authz.empty() && authz != user) {
                _mode = Mode::command;
                _error("535 5.7.8 Authorization identity not allowed");
                return;
            }
            _check(user, pass);
        }

        // A line of a SCRAM exchange: the client-first, the client-final,
        // the empty answer to the server-final
        void _scram_line(std::string_view line) {
            auto fail = [this](const char* reply) {
                _mode = Mode::command;
                net::detail::end_scram(_scram);
                _error(reply);
            };
            // decoded into a wiping buffer, never a string: the client-final
            // carries the proof (RULES 3.17, DESIGN 975); zeroed when this returns
            crypto::secret_bytes decoded;
            if (!_b64_secret(line, decoded)) {
                fail("501 5.5.2 Cannot decode the response");
                return;
            }
            const std::string_view t = net::detail::secret_view(decoded);
            if (_scram_round == 0) {
                if (_scram_plus != t.starts_with("p=")) {
                    fail("535 5.7.8 Authentication credentials invalid");
                    return;
                }
                auto sf = _scram->first(t);   // first() reads a view
                if (!sf) {
                    fail("535 5.7.8 Authentication credentials invalid");
                    return;
                }
                // rules-lint: ok K6: SCRAM's server-first, sent on the wire
                _reply("334 " + std::string(encoding::base64::standard.encode(sf->as_span()).as_string_view()));
                _scram_round = 1;
                return;
            }
            if (_scram_round == 1) {
                auto v = _scram->final(t);
                if (!v) {
                    fail("535 5.7.8 Authentication credentials invalid");
                    return;
                }
                if (!_scram->authzid().empty() && _scram->authzid() != _scram->user()) {
                    fail("535 5.7.8 Authorization identity not allowed");
                    return;
                }
                // rules-lint: ok K6: SCRAM's server-final, sent on the wire
                _reply("334 " + std::string(encoding::base64::standard.encode(v->as_span()).as_string_view()));
                _scram_round = 2;
                return;
            }
            if (!t.empty()) {
                fail("501 5.5.2 An empty answer to the server's signature expected");
                return;
            }
            _mode = Mode::command;
            env.user = _scram->user();
            net::detail::end_scram(_scram);
            _reply("235 2.7.0 Authentication successful");
        }

        optional<sasl::scram_server> _scram;
        bool _scram_plus = false;
        int _scram_round = 0;
        vector<byte> _cb_exporter;
        vector<byte> _cb_end_point;

        void _auth_line(std::string_view line) {
            if (line == "*") {
                _mode = Mode::command;
                net::detail::end_scram(_scram);   // a SCRAM exchange cancelled: the user's keys dropped now
                _error("501 5.0.0 Authentication cancelled");
                return;
            }
            if (_mode == Mode::auth_scram) {
                _scram_line(line);
            } else if (_mode == Mode::auth_plain) {
                _plain(line);
            } else if (_mode == Mode::auth_user) {
                auto u = _b64(line);
                if (!u) {
                    _mode = Mode::command;
                    _error("501 5.5.2 Cannot decode the response");
                    return;
                }
                _auth_user.assign(u->data(), u->size());
                _reply("334 UGFzc3dvcmQ6");
                _mode = Mode::auth_pass;
            } else {
                crypto::secret_bytes p;   // LOGIN's password: zeroed when this call returns
                if (!_b64_secret(line, p)) {
                    _mode = Mode::command;
                    _error("501 5.5.2 Cannot decode the response");
                    return;
                }
                _check(_auth_user, net::detail::secret_view(p));
                _auth_user.clear();
            }
        }
    };
}
