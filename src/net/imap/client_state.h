//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/imap/client.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/imap/error.h>
#include <sgcl/net/imap/types.h>

#include <sgcl/net/imap/client.h>
#include <sgcl/async/mutex.h>
#include <src/core/detail/counted_memory.h>
#include <src/net/imap/detail/io.h>
#include <src/net/imap/detail/response.h>
#include <src/net/imap/detail/syntax.h>
#include <mutex>
#include <vector>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace sgcl::inline v1::net::imap {
    namespace detail {
        // A command as it goes out: its bytes, and the offsets after each
        // synchronizing literal's head where the writing waits for "+".
        // The text is counted: run() holds it across the write lock's wait,
        // the write and the answer's, and it may carry what the server sent
        // in an earlier answer (fetch_unseen's UIDs; RULES 3.6 e, DESIGN 1433)
        struct Command {
            sgcl::detail::CountedString text;
            std::vector<size_t> waits;
            bool plus = false;
            bool minus = false;
            bool utf8 = false;
            bool secret = false;   // LOGIN, AUTHENTICATE: text zeroed once written, on every way out of run (RULES 3.17)

            void raw(std::string_view s) {
                text.append(s.data(), s.size());
            }

            void sp() {
                text += ' ';
            }

            void number(uint64_t n) {
                put_number(text, n);
            }

            SGCL_API void literal(std::string_view s, bool eight = false);

            SGCL_API void astring(std::string_view s);

            SGCL_API void string(std::string_view s);

            SGCL_API void mailbox(std::string_view name);

            // The criteria's text, its string arguments written as this
            // connection allows them
            SGCL_API void criteria(std::string_view t);

            void end() {
                text += "\r\n";
            }
        };

        // A command's answer: its tagged response, and the untagged ones
        // that came while it ran
        // (each untagged response one immutable string, shared by every
        // command in flight that took it: never a copy per command)
        struct Done {
            Status status = Status::none;
            std::string code;
            std::string code_data;
            std::string text;
            vector<string> untagged;
        };

        // A command in flight: a managed object, shared by its command's
        // frame and the client's list of commands in flight (which any
        // task reading for its own command walks). `consume`, when set, is
        // offered each untagged response as it is read (under the client's
        // state lock, on the thread that reads): one it takes (true) is not
        // kept for the command, so a FETCH parses its messages as they come
        // and holds no raw response (its closure holds the command's
        // collection by a tracked_ptr)
        struct Pending {
            std::string tag;   // plain: a name (the command's tag) (DESIGN 886)
            bool done = false;
            Done result;   // plain: the command's tagged reply, one line (DESIGN 886)
            function<bool(std::string_view raw, const Response& r)> consume;
            bool took = false;   // the response being given out taken by consume (take's own)
        };

        struct ClientImpl;   // src/net/imap/client_state.h (the library's alone)

        SGCL_API io::error closed_error(const ClientImpl& c, const char* op) noexcept;

        // An untagged response taken in: the state of the selected mailbox,
        // the capabilities, the server's goodbye; an update for the
        // program when it is one
        SGCL_API void take_untagged(ClientImpl& c, std::string_view raw, const Response& r);

        // One response whole: its lines and literals, the last CRLF off;
        // false at the end of the stream. A line is at most 1 MiB, the
        // literals of one response together at most max_literal, and the
        // lines of one response together at most 1 MiB past them: a
        // response of lines each ending in an empty literal ("{0}") cannot
        // grow without an end
        //
        // `out` is a command's buffer of the server's responses, the frame's
        // memory across the reads: counted (RULES 3.6 e; DESIGN 1433)
        using ResponseBuffer = sgcl::detail::CountedString;

        SGCL_API async::task<expected<bool, io::error>> read_response(ClientImpl& c, ResponseBuffer& out) noexcept;

        // A response read and taken: a tagged one completes its command
        // (this one's or another's), an untagged one goes to every command
        // in flight and to the state; a continuation is returned to the
        // caller (a command writing a literal, AUTHENTICATE, IDLE)
        enum class Read : uint8_t { tagged, untagged, continuation };

        // A response whole in buf taken in: the tagged answer of its command,
        // an untagged one to the commands in flight and the state, a
        // continuation counted for the writer waiting for one
        SGCL_API expected<Read, io::error> take(ClientImpl& c, ResponseBuffer& buf, ResponseBuffer& continuation);

        // A response read and taken (see take). A failed read leaves the
        // stream inside a response (a literal past the limit not read):
        // the connection is closed, so that no command in flight reads its
        // rest as responses of its own
        SGCL_API async::task<expected<Read, io::error>> read_one(ClientImpl& c, ResponseBuffer& buf, ResponseBuffer& continuation) noexcept;

        // The next response when the buffer holds it whole, taken without a
        // wait (and without a frame of a coroutine: a FETCH of a thousand
        // messages is a thousand responses); nullopt when it must be read
        SGCL_API optional<expected<Read, io::error>> take_buffered(ClientImpl& c, ResponseBuffer& buf, ResponseBuffer& continuation);

        SGCL_API void deadline(ClientImpl& c) noexcept;

        // A command run: written (waiting for "+" before each synchronizing
        // literal), its responses read until its tagged answer; a NO or BAD
        // is the error of its code, op naming the command
        SGCL_API async::task<expected<Done, io::error>> run(tracked_ptr<ClientImpl> self, Command cmd, string op, bool tolerate_no = false,
                                                            function<bool(std::string_view, const Response&)> consume = {}) noexcept;

        // The untagged responses of a kind among those a command collected,
        // with their data
        template<class F>
        inline bool each_untagged(const Done& d, std::string_view name, F f) {
            for (const auto& held : d.untagged) {
                const std::string_view raw = held.as_string_view();
                Response r;
                if (!parse_response(raw, r) || r.status != Status::none || !iequal(r.name, name)) {
                    continue;
                }
                Lexer x(std::string_view(raw).substr(r.data_at));
                x.set_lenient(true);
                if (!f(x, r)) {
                    return false;
                }
            }
            return true;
        }

        inline io::error malformed(const char* op) noexcept {
            return imap_error(errc::malformed_response, op);
        }

        // The most numbers a server's answer about the selected mailbox
        // may name (the UIDs of a MODIFIED, an ESEARCH ALL, a COPYUID):
        // each names a message of the mailbox, so at most its messages
        // (EXISTS), taken as the command found them (before) and as its
        // responses left them (DESIGN 564 pt 2: UIDNEXT is no bound of a
        // count, a server sends it too). A set past that is malformed,
        // found before it is expanded. Never past the options'
        // max_literal_bytes / 4 (the memory one response may take, four
        // bytes a UID), which the server cannot raise.
        SGCL_API uint64_t mailbox_bound(ClientImpl& c, uint64_t before = 0);

        // The messages of the selected mailbox (EXISTS), as the command
        // found them (before) and as its responses left them, with no
        // memory ceiling: the bound of what a COPYUID's sets, kept as
        // ranges and never expanded by the client (DESIGN 596), may name
        SGCL_API uint64_t mailbox_messages(ClientImpl& c, uint64_t before = 0);

        // The most messages of the selected mailbox a set of UIDs can name
        // (a COPYUID's source: messages that exist, named by the command):
        // what the client knows of the UIDs, not the server's count
        // (EXISTS). The messages there when UIDNEXT was told have UIDs
        // below it (RFC 9051 §2.3.1.1: UIDs ascend, UIDNEXT the next one),
        // those come since (`arrivals`, EXISTS grown) UIDs at or past it,
        // unknown: the set's UIDs below UIDNEXT, and of those past it at
        // most the arrivals. "*" is the highest UID: a range from x to it
        // names the messages from x up, or the last message alone when x
        // is past it (counted from the last UID below UIDNEXT); "$" as
        // "1:*". No UIDNEXT told (uid_next 0): no bound, UINT64_MAX
        SGCL_API uint64_t uids_that_can_exist(const sequence_set& uids, uint32_t uid_next, uint64_t arrivals) noexcept;

        // The same for the selected mailbox as the client knows it now
        SGCL_API uint64_t existing_uids_bound(ClientImpl& c, const sequence_set& uids);

        // The most messages a UID FETCH of `uids` can return, where the
        // first reservations of its list stop: the set's count, the
        // mailbox's (EXISTS, capped by the budget) and the UIDs that can
        // exist (a "*" names no more than the client knows of the UIDs)
        SGCL_API uint64_t fetch_bound(ClientImpl& c, const sequence_set& uids);

        // A UID COPY's or MOVE's answer taken: its COPYUID (the tagged one,
        // else the first untagged one that reads), its sets kept as ranges
        // (DESIGN 596), the pairs at most the UIDs the command named
        // (`uids`, the mailbox's EXISTS `before` it) and the UIDs that can
        // exist; an empty result for none or one past those
        SGCL_API copy_result copyuid_of(ClientImpl& c, const Done& d, const sequence_set& uids, uint64_t before);

        // What the client knows of the selected mailbox's UIDs now (the
        // UIDNEXT told, the messages come since), for a set the server sent
        // about the command's `named` set (null: a search's, any UID)
        SGCL_API KnownUids known_uids(ClientImpl& c, const sequence_set* named = nullptr, bool distinct = false);

        // The most numbers an answer about the UIDs a command named may
        // hold (MODIFIED, COPYUID: a part of those UIDs): their count when
        // the set has no "*" and is not "$", and never past the mailbox's
        // bound
        SGCL_API uint64_t request_bound(const sequence_set& uids, uint64_t mailbox) noexcept;

        SGCL_API std::string sasl_base64(std::string_view s);
    }
}

namespace sgcl::inline v1::net::imap {
    namespace detail {
        struct ClientImpl {
            net::connection conn;
            Reader in{size_t(64) << 10};   // plain: the connection's read block, 64 KB, and a literal at most max_literal while it is read (DESIGN 886)
            std::vector<std::string> caps;   // plain: the server's capabilities, one line's (DESIGN 886)
            std::string host;   // plain: a name (the server's host) (DESIGN 886)
            bool utf8 = false;
            bool rev2 = false;
            bool condstore = false;
            bool qresync = false;
            bool tls = false;
            bool compressed = false;
            bool preauth = false;
            std::atomic<uint32_t> tags{0};
            async::mutex write_lock;
            async::mutex read_lock;
            std::mutex state_lock;
            vector<tracked_ptr<Pending>> pending;
            // the selected mailbox, as the untagged responses keep it
            selected mailbox;
            bool has_mailbox = false;
            // the messages come since the server last told UIDNEXT (EXISTS
            // grown since): theirs the only UIDs at or past it
            // (uids_that_can_exist); 8 bytes a client, none a message
            uint64_t arrivals = 0;
            bool exists_told = false;   // the selection's first EXISTS taken (the count, not arrivals)
            // what the server pushed: to the callback, and to an IDLE's list
            function<void(const update&)> on_update;
            vector<update> idle_updates;
            bool idling = false;
            std::atomic<bool> closed{false};
            std::atomic<bool> desynced{false};   // a read failed inside a response: what follows is not responses
            size_t continuations = 0;       // "+" read and not yet taken by the writer waiting for one
            std::string bye;   // plain: the server's BYE line (DESIGN 886)
            vector<pair<string, string>> server_id;
            duration timeout = std::chrono::seconds(30);
            size_t max_literal = size_t(256) << 20;
            std::string scratch;   // plain: a scratch line's (DESIGN 886)

            bool has(std::string_view cap) const noexcept {
                for (const auto& c : caps) {
                    if (iequal(c, cap)) {
                        return true;
                    }
                }
                return false;
            }

            bool has_prefix(std::string_view prefix) const noexcept {
                for (const auto& c : caps) {
                    if (istarts(c, prefix)) {
                        return true;
                    }
                }
                return false;
            }

            Command command(std::string_view name) {
                Command c;
                c.plus = has("LITERAL+");
                c.minus = has("LITERAL-") || has("IMAP4REV2") || rev2;
                c.utf8 = utf8;
                const uint32_t n = tags.fetch_add(1) + 1;
                c.text = "A";
                put_number(c.text, n);
                c.text += ' ';
                c.text.append(name.data(), name.size());
                return c;
            }

            static std::string_view tag_of(const Command& c) noexcept {
                return std::string_view(c.text).substr(0, c.text.find(' '));
            }
        };
    }
}
