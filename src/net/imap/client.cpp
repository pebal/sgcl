//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/imap/client.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/event.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/detail/text_checks.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/error.h>
#include <sgcl/net/imap/error.h>
#include <sgcl/net/imap/types.h>
#include <sgcl/net/sasl.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/tls.h>
#include <sgcl/time/datetime.h>
#include <src/net/detail/lent.h>
#include <src/net/imap/detail/deflate_conn.h>
#include <src/net/imap/detail/io.h>
#include <src/net/imap/detail/response.h>
#include <src/net/imap/detail/syntax.h>

#include <sgcl/net/imap/client.h>
#include <sgcl/net/url.h>
#include <src/net/detail/scram_end.h>
#include <src/net/detail/secret_base64.h>
#include <src/net/detail/secret_text.h>
#include <src/net/detail/wiping_text.h>
#include <sgcl/async/mutex.h>
#include <sgcl/async/select.h>
#include <src/net/imap/client_state.h>
#include <algorithm>
#include <limits>
#include <mutex>
#include <unordered_map>
#include <vector>
#include <src/net/detail/url_text.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::net::imap {
    namespace detail {
        void Command::mailbox(std::string_view name) {
            if (utf8) {
                astring(name);
            } else {
                astring(utf7_encode(name));
            }
        }

        void Command::criteria(std::string_view t) {
            if (t.empty()) {
                raw("ALL");
                return;
            }
            size_t i = 0;
            while (i < t.size()) {
                if (t[i] == '\0') {
                    const size_t end = t.find('\0', i + 1);
                    string(t.substr(i + 1, end - i - 1));
                    i = end + 1;
                } else {
                    const size_t next = t.find('\0', i);
                    raw(t.substr(i, next == std::string_view::npos ? std::string_view::npos : next - i));
                    i = next == std::string_view::npos ? t.size() : next;
                }
            }
        }

        io::error closed_error(const ClientImpl& c, const char* op) noexcept {
            if (!c.bye.empty()) {
                return imap_error(errc::bye, op, string(c.bye));
            }
            return io::error(io::errc::closed, op, string(c.host));
        }

        void take_untagged(ClientImpl& c, std::string_view raw, const Response& r) {
            optional<update> u;
            {
                std::lock_guard<std::mutex> g(c.state_lock);
                if (r.status != Status::none) {
                    if (r.status == Status::bye) {
                        c.bye = std::string(r.text.empty() ? std::string_view("BYE") : r.text);
                        update x;
                        x.kind = update::kind::bye;
                        x.text = str(r.text);
                        u = x;
                    } else if (iequal(r.code, "ALERT")) {
                        update x;
                        x.kind = update::kind::alert;
                        x.text = str(r.text);
                        u = x;
                    } else if (iequal(r.code, "CAPABILITY")) {
                        parse_capabilities(r.code_data, c.caps);
                    } else if (c.has_mailbox) {
                        Lexer x(r.code_data);
                        if (iequal(r.code, "UIDNEXT")) {
                            x.number32(c.mailbox.uid_next);
                            c.arrivals = 0;   // every message there now below it
                        } else if (iequal(r.code, "UIDVALIDITY")) {
                            const uint32_t was = c.mailbox.uid_validity;
                            x.number32(c.mailbox.uid_validity);
                            if (was && c.mailbox.uid_validity != was) {
                                // the UIDs numbered again: the UIDNEXT told is of the old ones (no bound until one is told)
                                c.mailbox.uid_next = 0;
                                c.arrivals = 0;
                            }
                        } else if (iequal(r.code, "HIGHESTMODSEQ")) {
                            x.number(c.mailbox.highest_modseq);
                        } else if (iequal(r.code, "UNSEEN")) {
                            x.number32(c.mailbox.first_unseen);
                        } else if (iequal(r.code, "PERMANENTFLAGS")) {
                            vector<string> f;
                            if (parse_flag_list(x, f)) {
                                c.mailbox.permanent_flags = f;
                            }
                        } else if (iequal(r.code, "NOMODSEQ")) {
                            c.mailbox.highest_modseq = 0;
                        }
                    }
                } else if (r.numbered) {
                    if (iequal(r.name, "EXISTS")) {
                        // messages come (expunges counted down before); the
                        // first EXISTS of a selection is the mailbox's count,
                        // not arrivals, whether UIDNEXT came before it or after
                        if (c.exists_told && r.number > c.mailbox.exists) {
                            c.arrivals += uint64_t(r.number) - c.mailbox.exists;
                        }
                        c.exists_told = true;
                        c.mailbox.exists = r.number;
                        update x;
                        x.kind = update::kind::exists;
                        x.number = r.number;
                        u = x;
                    } else if (iequal(r.name, "RECENT")) {
                        c.mailbox.recent = r.number;
                        update x;
                        x.kind = update::kind::recent;
                        x.number = r.number;
                        u = x;
                    } else if (iequal(r.name, "EXPUNGE")) {
                        if (c.mailbox.exists) {
                            --c.mailbox.exists;
                        }
                        update x;
                        x.kind = update::kind::expunge;
                        x.number = r.number;
                        u = x;
                    } else if (iequal(r.name, "FETCH") && (c.on_update || c.idling)) {
                        // read as an update only for someone listening (a
                        // command's own FETCH is read by the command)
                        Lexer x(raw.substr(r.data_at));
                        message m;
                        std::string scratch;
                        if (parse_fetch(x, m, scratch)) {
                            if (m.modseq > c.mailbox.highest_modseq && c.mailbox.highest_modseq) {
                                c.mailbox.highest_modseq = m.modseq;
                            }
                            update y;
                            y.kind = update::kind::fetch;
                            y.number = r.number;
                            y.uid = m.uid;
                            y.flags = m.flags;
                            y.modseq = m.modseq;
                            u = y;
                        }
                    }
                } else if (iequal(r.name, "CAPABILITY")) {
                    parse_capabilities(raw.substr(r.data_at), c.caps);
                } else if (iequal(r.name, "FLAGS")) {
                    Lexer x(raw.substr(r.data_at));
                    vector<string> f;
                    if (parse_flag_list(x, f)) {
                        c.mailbox.flags = f;
                        update y;
                        y.kind = update::kind::flags;
                        y.flags = f;
                        u = y;
                    }
                } else if (iequal(r.name, "VANISHED")) {
                    Lexer x(raw.substr(r.data_at));
                    bool earlier;
                    sequence_set s;
                    if (parse_vanished(x, earlier, s) && !earlier) {
                        // the UIDs counted in 64 bits: two ranges of 2^32 - 1
                        // summed in 32 wrapped (to 1 for "1:4294967295,1:2")
                        uint64_t n = 0;
                        for (auto [a, b] : s.ranges()) {
                            n += uint64_t(a > b ? a - b : b - a) + 1;
                        }
                        c.mailbox.exists = c.mailbox.exists > n ? uint32_t(c.mailbox.exists - n) : 0;
                        update y;
                        y.kind = update::kind::vanished;
                        y.uids = s;
                        u = y;
                    }
                } else if (iequal(r.name, "ENABLED")) {
                    std::vector<std::string> list;
                    parse_capabilities(raw.substr(r.data_at), list);
                    for (const auto& e : list) {
                        if (e == "IMAP4REV2") {
                            c.rev2 = c.utf8 = true;
                        } else if (e == "UTF8=ACCEPT") {
                            c.utf8 = true;
                        } else if (e == "QRESYNC") {
                            c.qresync = c.condstore = true;
                        } else if (e == "CONDSTORE") {
                            c.condstore = true;
                        }
                    }
                }
                if (u && c.idling) {
                    c.idle_updates.push_back(*u);
                }
            }
            if (u && c.on_update) {
                c.on_update(*u);
            }
        }

        async::task<expected<bool, io::error>> read_response(ClientImpl& c, ResponseBuffer& out) noexcept {
            constexpr uint64_t LineBytes = uint64_t(1) << 20;
            out.clear();
            uint64_t literals = 0;
            for (;;) {
                const size_t start = out.size();
                const uint64_t lines = uint64_t(start) - literals;   // the bytes of lines read so far
                if (lines >= LineBytes) {
                    co_return unexpected(imap_error(errc::too_big, "read", string("a response's lines past 1 MiB")));
                }
                auto r = co_await c.in.read_line(out, start + size_t(LineBytes - lines));
                if (!r) {
                    co_return unexpected(r.error());
                }
                if (*r == LineEnd::eof) {
                    co_return false;
                }
                if (*r == LineEnd::too_long) {
                    co_return unexpected(imap_error(lines ? errc::too_big : errc::malformed_response, "read", string(lines ? "a response's lines past 1 MiB" : "a response line past 1 MB")));
                }
                LiteralHead h = literal_at_end(std::string_view(out).substr(start));
                if (!h.found) {
                    co_return true;
                }
                literals += h.size;
                if (h.overflow || h.size > c.max_literal || literals > c.max_literal) {
                    co_return unexpected(imap_error(errc::too_big, "read", string("a literal past the client's limit")));
                }
                out += "\r\n";
                auto lit = co_await c.in.read_exact(out, size_t(h.size));
                if (!lit) {
                    co_return unexpected(lit.error());
                }
                if (!*lit) {
                    co_return false;
                }
            }
        }

        expected<Read, io::error> take(ClientImpl& c, ResponseBuffer& buf, ResponseBuffer& continuation) {
            Response r;
            if (!parse_response(buf, r)) {
                return unexpected(imap_error(errc::malformed_response, "read", str(std::string_view(buf).substr(0, 200))));
            }
            if (r.kind == Response::Kind::continuation) {
                continuation.assign(r.text);
                std::lock_guard<std::mutex> g(c.state_lock);
                ++c.continuations;
                return Read::continuation;
            }
            if (r.kind == Response::Kind::tagged) {
                std::lock_guard<std::mutex> g(c.state_lock);
                for (auto& p : c.pending) {
                    if (p->tag == r.tag && !p->done) {
                        p->done = true;
                        p->result.status = r.status;
                        p->result.code = std::string(r.code);
                        p->result.code_data = std::string(r.code_data);
                        p->result.text = std::string(r.text);
                        if (iequal(r.code, "CAPABILITY")) {
                            parse_capabilities(r.code_data, c.caps);
                        }
                        break;
                    }
                }
                return Read::tagged;
            }
            take_untagged(c, buf, r);
            std::lock_guard<std::mutex> g(c.state_lock);
            // offered first to the commands that consume as they read (a
            // FETCH), then kept, one buffer for every command that keeps it
            // (the reader's buffer moved into it: no copy)
            size_t keeping = 0;
            for (auto& p : c.pending) {
                p->took = false;
                if (!p->done) {
                    p->took = p->consume && p->consume(buf, r);
                    keeping += !p->took;
                }
            }
            if (keeping) {
                const string held = string(std::string_view(buf));   // one copy into the managed string every keeper shares
                ResponseBuffer().swap(buf);                // the reader's buffer let go, as before (it may have held a large literal)
                for (auto& p : c.pending) {
                    if (!p->done && !p->took) {
                        p->result.untagged.push_back(held);
                    }
                }
            }
            return Read::untagged;
        }

        async::task<expected<Read, io::error>> read_one(ClientImpl& c, ResponseBuffer& buf, ResponseBuffer& continuation) noexcept {
            auto got = co_await read_response(c, buf);
            if (!got) {
                c.desynced.store(true);
                c.closed.store(true);
                (void)c.conn.close();
                co_return unexpected(got.error());
            }
            if (!*got) {
                c.closed.store(true);
                co_return unexpected(closed_error(c, "read"));
            }
            co_return take(c, buf, continuation);
        }

        optional<expected<Read, io::error>> take_buffered(ClientImpl& c, ResponseBuffer& buf, ResponseBuffer& continuation) {
            const size_t n = c.in.complete_response(c.max_literal);
            if (!n) {
                return nullopt;
            }
            c.in.take_response(buf, n);
            return take(c, buf, continuation);
        }

        void deadline(ClientImpl& c) noexcept {
            c.conn.set_read_deadline(c.timeout > duration::zero() ? sgcl::clock::now() + c.timeout : time_point());
        }

        // rules-lint: ok the command, held for the call it awaits: its text counted (it may carry the server's UIDs, fetch_unseen), its literals' offsets the program's
        async::task<expected<Done, io::error>> run(tracked_ptr<ClientImpl> self, Command cmd, string op, bool tolerate_no,
                                                   function<bool(std::string_view, const Response&)> consume) noexcept {
            ClientImpl& c = *self;
            // a command with a password (LOGIN) zeroed once written, and on
            // every way out before that (RULES 3.17)
            struct WipeSecret {
                Command& cmd;

                ~WipeSecret() {
                    if (cmd.secret) {
                        net::detail::wiping_clear(cmd.text);
                    }
                }
            } const wipe{cmd};
            if (c.closed.load()) {
                co_return unexpected(closed_error(c, op.c_str()));
            }
            cmd.end();
            tracked_ptr<Pending> p = make_tracked<Pending>();
            p->tag = std::string(ClientImpl::tag_of(cmd));
            p->consume = std::move(consume);
            {
                std::lock_guard<std::mutex> g(c.state_lock);
                c.pending.push_back(p);
            }
            auto forget = [&] {
                std::lock_guard<std::mutex> g(c.state_lock);
                c.pending.erase(std::remove(c.pending.begin(), c.pending.end(), p), c.pending.end());
            };
            ResponseBuffer buf, cont;   // the server's responses across reads: counted (DESIGN 1433)
            {
                auto wg = co_await c.write_lock.scoped_lock();
                size_t at = 0;
                for (size_t w : cmd.waits) {
                    auto wr = co_await write_all(c.conn, std::string_view(cmd.text).substr(at, w - at));
                    if (!wr) {
                        forget();
                        c.closed.store(true);
                        co_return unexpected(wr.error());
                    }
                    at = w;
                    // the server's "+" (or its refusal), read by this task or
                    // by another reading for its own command meanwhile
                    auto take = [&] {
                        std::lock_guard<std::mutex> g(c.state_lock);
                        if (c.continuations) {
                            --c.continuations;
                            return true;
                        }
                        return p->done;
                    };
                    if (!take()) {
                        auto rg = co_await c.read_lock.scoped_lock();
                        deadline(c);
                        while (!take()) {
                            if (c.desynced.load()) {
                                forget();
                                co_return unexpected(closed_error(c, op.c_str()));
                            }
                            auto one = co_await read_one(c, buf, cont);
                            if (!one) {
                                forget();
                                co_return unexpected(one.error());
                            }
                        }
                    }
                    if (p->done) {
                        break;
                    }
                }
                if (!p->done) {
                    auto wr = co_await write_all(c.conn, std::string_view(cmd.text).substr(at));
                    if (!wr) {
                        forget();
                        c.closed.store(true);
                        co_return unexpected(wr.error());
                    }
                }
                if (cmd.secret) {
                    net::detail::wiping_clear(cmd.text);   // written: the password goes before the answer is read
                }
            }
            for (;;) {
                {
                    std::lock_guard<std::mutex> g(c.state_lock);
                    if (p->done) {
                        break;
                    }
                }
                auto rg = co_await c.read_lock.scoped_lock();
                deadline(c);
                while (!p->done) {
                    if (c.desynced.load()) {
                        forget();
                        co_return unexpected(closed_error(c, op.c_str()));
                    }
                    if (auto fast = take_buffered(c, buf, cont)) {
                        if (!*fast) {
                            forget();
                            co_return unexpected(fast->error());
                        }
                        continue;
                    }
                    auto one = co_await read_one(c, buf, cont);
                    if (!one) {
                        forget();
                        co_return unexpected(one.error());
                    }
                }
            }
            forget();
            Done d = std::move(p->result);
            if (d.status == Status::ok || (tolerate_no && d.status == Status::no)) {
                co_return d;
            }
            const errc e = code_of(d.code, d.status == Status::bad);
            std::string what = d.code.empty() ? d.text : "[" + d.code + (d.code_data.empty() ? "" : " " + d.code_data) + "] " + d.text;
            co_return unexpected(imap_error(e, op, str(what)));
        }

        // a FETCH's first reservation of messages: the server's count grows
        // the list only by doubling past it (IngressReserve)
        constexpr size_t FetchReserveFirst = 1024;

        uint64_t mailbox_bound(ClientImpl& c, uint64_t before) {
            std::lock_guard<std::mutex> g(c.state_lock);
            const uint64_t ceiling = std::max<uint64_t>(uint64_t(c.max_literal) / 4, 1);
            return std::min(ceiling, std::max(before, uint64_t(c.mailbox.exists)));
        }

        uint64_t mailbox_messages(ClientImpl& c, uint64_t before) {
            std::lock_guard<std::mutex> g(c.state_lock);
            return std::max(before, uint64_t(c.mailbox.exists));
        }

        uint64_t uids_that_can_exist(const sequence_set& uids, uint32_t uid_next, uint64_t arrivals) noexcept {
            if (uid_next == 0) {
                return std::numeric_limits<uint64_t>::max();
            }
            constexpr uint64_t Top = std::numeric_limits<uint32_t>::max();
            const uint64_t below = uint64_t(uid_next) - 1;   // the highest UID of the messages there when UIDNEXT was told
            uint64_t old = 0, newer = 0;   // the set's UIDs below UIDNEXT and past it (ranges that repeat counted again: a bound still)
            auto take = [&](uint64_t lo, uint64_t hi) {
                if (lo <= below) {
                    old += std::min(hi, below) - lo + 1;
                }
                if (hi > below) {
                    newer += hi - std::max(lo, below + 1) + 1;
                }
            };
            if (uids.is_saved()) {
                take(1, Top);
            }
            for (auto [a, b] : uids.ranges()) {
                if (a == last || b == last) {
                    const uint64_t x = a == last ? b : a;
                    take(x == last || x > below ? std::max<uint64_t>(below, 1) : x, Top);
                } else {
                    take(std::min(a, b), std::max(a, b));
                }
            }
            return std::min(old, below) + std::min(newer, arrivals);
        }

        uint64_t existing_uids_bound(ClientImpl& c, const sequence_set& uids) {
            uint32_t uid_next;
            uint64_t arrivals;
            {
                std::lock_guard<std::mutex> g(c.state_lock);
                uid_next = c.mailbox.uid_next;
                arrivals = c.arrivals;
            }
            return uids_that_can_exist(uids, uid_next, arrivals);
        }

        uint64_t fetch_bound(ClientImpl& c, const sequence_set& uids) {
            return std::min(request_bound(uids, mailbox_bound(c)), existing_uids_bound(c, uids));
        }

        copy_result copyuid_of(ClientImpl& c, const Done& d, const sequence_set& uids, uint64_t before) {
            copy_result out;
            // the messages copied: those named, from the selected mailbox
            // (its EXISTS), within the UIDs that can exist there (a set of
            // "*" names as many as EXISTS says: the UIDs below UIDNEXT and
            // the messages come since hold what the client knows, L3). No
            // memory budget (DESIGN 596, fix-reports-net O1): the sets are
            // kept as the server wrote them, a range in 8 bytes, never
            // expanded here, so their cost is their ranges' (each from at
            // least two bytes of the line), not their pairs' (the old two
            // vectors took max_literal_bytes, 256 MiB by default, from ~40
            // bytes of a server lying in EXISTS); these bounds only hold a
            // server to what it can have copied
            const uint64_t most = std::min(request_bound(uids, mailbox_messages(c, before)), existing_uids_bound(c, uids));
            // the source UIDs those the command named, each once (a message
            // is copied once), of those at or past UIDNEXT at most the
            // messages come since (fix-imap-m M1): a server is held to the
            // request, and for a set without "*" or "$" its pairs to the
            // UIDs it names, whatever EXISTS and UIDNEXT say. Still trusted,
            // for the "*" or "$" of a set: EXISTS and UIDNEXT, as nothing
            // else the client has counts the messages, and the sound answer
            // right after SELECT is that large (only the UIDs a server has
            // shown would bound it, and they would refuse that answer); a
            // lie there costs nothing, the sets being ranges
            const KnownUids known = known_uids(c, &uids, true);
            // one COPYUID (the tagged one, else the first untagged one that
            // reads): each further one would add up to `most` again
            if (iequal(d.code, "COPYUID")) {
                if (!parse_copyuid(d.code_data, out, most, known)) {
                    out = copy_result();
                }
            } else {
                for (const auto& held : d.untagged) {
                    const std::string_view raw = held.as_string_view();
                    Response r;
                    if (parse_response(raw, r) && r.status == Status::ok && iequal(r.code, "COPYUID")) {
                        copy_result one;
                        if (parse_copyuid(r.code_data, one, most, known)) {
                            out = one;
                            break;
                        }
                    }
                }
            }
            return out;
        }

        // A server that sent no UIDNEXT (RFC 3501 §6.3.1 requires it; older
        // ones omit it) gives nothing to hold the UIDs to: they are sparse,
        // EXISTS is no bound on them, and the count bound (bounded_numbers)
        // still holds what is expanded
        KnownUids known_uids(ClientImpl& c, const sequence_set* named, bool distinct) {
            std::lock_guard<std::mutex> g(c.state_lock);
            KnownUids k;
            k.named = named;
            k.uid_next = c.mailbox.uid_next;
            k.arrivals = c.arrivals;
            k.distinct = distinct;
            return k;
        }
    }

    auto client::capabilities() const -> vector<string> {
        detail::ClientImpl& ci = *_held();
        std::lock_guard<std::mutex> g(ci.state_lock);
        vector<string> out;
        for (const auto& c : ci.caps) {
            out.push_back(string(c));
        }
        return out;
    }

    bool client::has(string_view capability) const {
        detail::ClientImpl& c = *_held();
        std::lock_guard<std::mutex> g(c.state_lock);
        return c.has(capability);
    }

    auto client::server_id() const -> vector<pair<string, string>> {
        detail::ClientImpl& c = *_held();
        std::lock_guard<std::mutex> g(c.state_lock);
        return c.server_id;
    }

    bool client::is_tls() const {
        return _held()->tls;
    }

    bool client::is_compressed() const {
        return _held()->compressed;
    }

    auto client::close() const -> expected<void, io::error> {
        detail::ClientImpl& c = *_held();
        c.closed.store(true);
        c.desynced.store(true);   // the commands in flight stop reading, answers buffered or not
        return c.conn.close();
    }

    bool client::is_closed() const {
        detail::ClientImpl& c = *_held();
        return c.closed.load() || c.conn.is_closed();
    }

    auto client::mailbox() const -> selected {
        detail::ClientImpl& c = *_held();
        std::lock_guard<std::mutex> g(c.state_lock);
        return c.mailbox;
    }

    async::task<expected<client, io::error>> client::_co_connect(string address, net::connection transport, options o) noexcept {
        using namespace detail;
        if (o.stop.stop_requested()) {
            if (transport) {
                (void)transport.close();
            }
            co_return unexpected(io::error(std::make_error_code(std::errc::operation_canceled), "connect", net::detail::url_in_message(address)));
        }
        // the address: an imap:// or imaps:// URL, or host[:port]
        // rules-lint: ok the program's URL, held for the call it awaits
        std::string host, port_text;
        string select_after;
        bool implicit = o.security == security::tls;
        std::string_view a = address.as_string_view();
        if (istarts(a, "imap://") || istarts(a, "imaps://")) {
            auto u = net::url::parse(address);
            if (!u) {
                co_return unexpected(net::detail::net_error(net::errc::invalid_url, "connect", net::detail::unparsed_url_in_message(address)));
            }
            const bool imaps = iequal(u->scheme().as_string_view(), "imaps");
            if (imaps && o.security == security::automatic) {
                implicit = true;
            }
            host = std::string(u->hostname().as_string_view());
            if (u->host_address() && u->host_address()->is_v6()) {
                host = "[" + host + "]";
            }
            port_text = u->port() ? std::to_string(*u->port()) : (imaps || implicit ? "993" : "143");
            if (o.user.empty() && !u->username().empty()) {
                o.user = string(net::detail::url_unescape(u->username().as_string_view()));
            }
            if (o.password.empty() && !u->password().empty()) {
                o.password = net::detail::url_password_secret(u->password().as_string_view());
            }
            std::string path(u->path().as_string_view());
            if (path.size() > 1) {
                select_after = string(net::detail::url_unescape(std::string_view(path).substr(1)));
            }
        } else {
            // host:port, [v6]:port, or a host alone
            const size_t colon = a.rfind(':');
            const bool v6 = !a.empty() && a.front() == '[';
            if (colon != std::string_view::npos && (!v6 || a.find(']') < colon) && a.find(':') == colon) {
                host = std::string(a.substr(0, colon));
                port_text = std::string(a.substr(colon + 1));
            } else if (v6 && colon != std::string_view::npos && a.find(']') < colon) {
                host = std::string(a.substr(0, colon));
                port_text = std::string(a.substr(colon + 1));
            } else {
                host = std::string(a);
                port_text = implicit ? "993" : "143";
            }
            if (port_text == "993" && o.security == security::automatic) {
                implicit = true;
            }
        }
        // rules-lint: ok the program's URL, held for the call it awaits
        std::string bare_host = host;
        if (bare_host.size() > 2 && bare_host.front() == '[') {
            bare_host = bare_host.substr(1, bare_host.size() - 2);
        }
        const string target(host + ":" + port_text);
        tracked_ptr c = make_tracked<ClientImpl>();
        c->host = target.as_string_view();
        c->timeout = o.timeout;
        c->on_update = o.on_update;
        c->max_literal = o.max_literal_bytes ? o.max_literal_bytes : 1;
        const time_point connect_deadline = o.timeout > duration::zero() ? sgcl::clock::now() + o.timeout : time_point();
        if (!transport) {
            // the dial stopped by the options' token or the timeout, whichever first
            async::stop_source dial_stop;
            if (o.timeout > duration::zero()) {
                dial_stop.stop_after(o.timeout);
            }
            if (o.stop.stop_possible()) {
                async::go(_link_stop(o.stop, dial_stop));
            }
            auto t = o.dial ? co_await o.dial(target, dial_stop.token()) : co_await net::tcp::async_connect(target, dial_stop.token());
            dial_stop.request_stop();   // the link's task ends with it
            if (!t) {
                co_return unexpected(t.error());
            }
            transport = *t;
        }
        net::tls::config tls = o.tls;
        if (tls.server_name.empty()) {
            tls.server_name = string(bare_host);
        }
        if (connect_deadline != time_point()) {
            tls.handshake_timeout = std::max(duration(connect_deadline - sgcl::clock::now()), duration(std::chrono::milliseconds(1)));
        }
        if (implicit) {
            auto t = co_await net::tls::async_client(transport, tls);
            if (!t) {
                co_return unexpected(t.error());
            }
            transport = *t;
            c->tls = true;
        }
        c->conn = transport;
        c->in.reset(transport);
        transport.set_read_deadline(connect_deadline);
        auto fail = [&](io::error e) {
            (void)c->conn.close();
            return unexpected(e);
        };
        // the greeting
        ResponseBuffer buf;   // the server's greeting across reads: counted (DESIGN 1433)
        auto g = co_await read_response(*c, buf);
        if (!g || !*g) {
            co_return fail(g ? closed_error(*c, "greeting") : g.error());
        }
        Response r;
        if (!parse_response(buf, r) || r.kind != Response::Kind::untagged || r.status == Status::none) {
            co_return fail(imap_error(errc::malformed_response, "greeting", str(std::string_view(buf).substr(0, 200))));
        }
        if (r.status == Status::bye) {
            co_return fail(imap_error(errc::bye, "greeting", str(r.text)));
        }
        c->preauth = r.status == Status::preauth;
        if (c->preauth && !c->tls && o.security != security::none) {
            // PREAUTH on a cleartext connection skips STARTTLS: whoever
            // sits between can greet so and read and write the mail in
            // the clear (RFC 9051, security considerations; CVE-2020-12398). Only
            // security::none takes it
            co_return fail(imap_error(errc::starttls_unavailable, "greeting", string("PREAUTH on a connection without TLS")));
        }
        if (iequal(r.code, "CAPABILITY")) {
            parse_capabilities(r.code_data, c->caps);
        }
        client cl(c);
        if (c->caps.empty()) {
            auto cap = co_await _co_capability(c);
            if (!cap) {
                co_return fail(cap.error());
            }
        }
        // STARTTLS
        const bool want_starttls = !c->tls && !c->preauth && (o.security == security::starttls || o.security == security::automatic);
        if (want_starttls) {
            if (!c->has("STARTTLS")) {
                co_return fail(imap_error(errc::starttls_unavailable, "starttls", string(c->host)));
            }
            auto st = co_await run(c, c->command("STARTTLS"), string("STARTTLS"));
            if (!st) {
                co_return fail(st.error());
            }
            c->in.discard();   // what came behind the OK in the clear is dropped
            auto t = co_await net::tls::async_client(c->conn, tls);
            if (!t) {
                co_return fail(t.error());
            }
            c->conn = *t;
            c->in.reset(*t);
            c->tls = true;
            c->caps.clear();
            auto cap = co_await _co_capability(c);
            if (!cap) {
                co_return fail(cap.error());
            }
        }
        // the login
        if (!c->preauth && (!o.user.empty() || !o.token.empty())) {
            auto a = co_await _co_login(c, o);
            o.password.clear();   // the login is over, in success or failure: nothing of this call reads them again (no reconnect)
            o.token.clear();
            if (!a) {
                co_return fail(a.error());
            }
            if (!a->empty()) {
                parse_capabilities(*a, c->caps);
            } else {
                c->caps.clear();
                auto cap = co_await _co_capability(c);
                if (!cap) {
                    co_return fail(cap.error());
                }
            }
        }
        c->conn.set_read_deadline(time_point());
        const bool authenticated = c->preauth || !o.user.empty() || !o.token.empty();
        if (authenticated) {
            // ENABLE what the client speaks
            // rules-lint: ok short: an ENABLE list
            std::string want;
            if (c->has("IMAP4REV2")) {
                want += " IMAP4rev2";
            } else if (c->has("UTF8=ACCEPT")) {
                want += " UTF8=ACCEPT";
            }
            if (c->has("QRESYNC")) {
                want += " QRESYNC";
            } else if (c->has("CONDSTORE")) {
                want += " CONDSTORE";
            }
            if (!want.empty() && c->has("ENABLE")) {
                Command cmd = c->command("ENABLE");
                cmd.raw(want);
                auto e = co_await run(c, std::move(cmd), string("ENABLE"));
                if (!e) {
                    co_return fail(e.error());
                }
            }
            if (o.compress && c->has("COMPRESS=DEFLATE")) {
                auto z = co_await run(c, c->command("COMPRESS DEFLATE"), string("COMPRESS"));
                if (!z) {
                    co_return fail(z.error());
                }
                c->conn = deflate_connection(c->conn, c->in.pending());
                c->in.discard();
                c->in.reset(c->conn);
                c->compressed = true;
            }
        }
        if (!o.id.empty() && c->has("ID")) {
            Command cmd = c->command("ID (");
            bool first = true;
            for (const auto& [k, v] : o.id) {
                if (!first) {
                    cmd.sp();
                }
                first = false;
                cmd.string(k.as_string_view());
                cmd.sp();
                cmd.string(v.as_string_view());
            }
            cmd.raw(")");
            auto d = co_await run(c, std::move(cmd), string("ID"));
            if (d) {
                each_untagged(*d, "ID", [&](Lexer& x, const Response&) {
                    vector<pair<string, string>> got;
                    if (parse_id(x, got, c->scratch)) {
                        c->server_id = got;
                    }
                    return true;
                });
            }
        }
        if (!select_after.empty() && authenticated) {
            auto s = co_await _co_select(c, select_after, select_options());
            if (!s) {
                co_return fail(s.error());
            }
        }
        co_return cl;
    }

    auto client::_co_capability(tracked_ptr<detail::ClientImpl> c) noexcept -> async::task<expected<void, io::error>> {
        auto d = co_await detail::run(c, c->command("CAPABILITY"), string("CAPABILITY"));
        if (!d) {
            co_return unexpected(d.error());
        }
        co_return expected<void, io::error>();
    }

    auto client::_co_login(tracked_ptr<detail::ClientImpl> c, options o) noexcept -> async::task<expected<std::string, io::error>> {
            using namespace detail;
            mechanism m = o.mechanism;
            if (m == mechanism::automatic) {
                if (!o.token.empty()) {
                    m = c->has("AUTH=OAUTHBEARER") ? mechanism::oauthbearer : mechanism::xoauth2;
                } else if (auto p = sasl::detail::pick_scram([&c](const std::string& name) { return c->has("AUTH=" + name); }, net::tls::state_of(c->conn).has_value())) {
                    m = p->hash == sasl::scram_hash::sha256 ? mechanism::scram_sha256 : mechanism::scram_sha1;
                } else if (c->has("AUTH=PLAIN")) {
                    m = mechanism::plain;
                } else if (!c->has("LOGINDISABLED")) {
                    m = mechanism::login_command;
                } else if (c->has("AUTH=LOGIN")) {
                    m = mechanism::login;
                } else {
                    co_return unexpected(imap_error(errc::privacy_required, "login", string(c->host)));
                }
            }
            if (m == mechanism::login_command) {
                Command cmd = c->command("LOGIN");
                // the room for the whole line taken first (a quoted string at
                // most doubles, a literal adds its head), so that no growth
                // leaves a copy of the password in a block freed unzeroed
                cmd.secret = true;
                cmd.text.reserve(cmd.text.size() + 2 * (o.user.size() + o.password.size()) + 64);
                cmd.sp();
                cmd.astring(o.user.as_string_view());
                cmd.sp();
                cmd.astring(o.password.as_string_view());
                auto d = co_await run(c, std::move(cmd), string("LOGIN"));
                if (!d) {
                    co_return unexpected(_auth_error(d.error()));
                }
                co_return iequal(d->code, "CAPABILITY") ? d->code_data : std::string();
            }
            if (m == mechanism::scram_sha1 || m == mechanism::scram_sha256) {
                const sasl::scram_hash h = m == mechanism::scram_sha1 ? sasl::scram_hash::sha1 : sasl::scram_hash::sha256;
                auto p = sasl::detail::pick_scram([&c](const std::string& name) { return c->has("AUTH=" + name); }, net::tls::state_of(c->conn).has_value(), h);
                sasl::detail::ScramPick pick = p ? *p : sasl::detail::ScramPick{h, false, false};
                auto scram = sasl::detail::client_for(c->conn, pick, o.user, o.password.as_string_view());
                if (!scram) {
                    co_return unexpected(scram.error());
                }
                const string name = scram->mechanism();
                co_return co_await _co_authenticate(c, name.c_str(), crypto::secret_text(scram->first().as_string_view()), false, o, *scram);
            }
            // XOAUTH2 and OAUTHBEARER part their fields with ^A: a user or a
            // token holding one would write a field of its own
            if ((m == mechanism::xoauth2 || m == mechanism::oauthbearer) &&
                (o.user.as_string_view().find('\x01') != std::string_view::npos || o.token.as_string_view().find('\x01') != std::string_view::npos)) {
                co_return unexpected(io::error(std::make_error_code(std::errc::invalid_argument), "AUTHENTICATE", string("a user or a token with ^A")));
            }
            // AUTHENTICATE with the initial response where SASL-IR allows; the
            // response holds the secret, so it is joined in wiping storage
            crypto::secret_text first;
            const char* name = "PLAIN";
            const std::string_view nul("\0", 1), sep("\x01", 1);
            switch (m) {
                case mechanism::plain:
                    first = net::detail::secret_concat({nul, o.user.as_string_view(), nul, o.password.as_string_view()});
                    break;
                case mechanism::login:
                    name = "LOGIN";
                    break;
                case mechanism::xoauth2:
                    name = "XOAUTH2";
                    first = net::detail::secret_concat({"user=", o.user.as_string_view(), sep, "auth=Bearer ", o.token.as_string_view(), "\x01\x01"});
                    break;
                case mechanism::oauthbearer: {
                    name = "OAUTHBEARER";
                    // the gs2 header's authzid a saslname: "," and "=" written "=2C" and "=3D" (RFC 7628, RFC 5801);
                    // none when there is no user (a saslname is not empty)
                    const std::string gs2 = o.user.empty() ? std::string("n,,") : "n,a=" + sasl::detail::escape_name(o.user.as_string_view()) + ",";
                    const std::string_view host(c->host);
                    const size_t colon = host.rfind(':');
                    first = net::detail::secret_concat({gs2, sep, "host=", host.substr(0, colon), sep, "port=", host.substr(colon + 1), sep, "auth=Bearer ", o.token.as_string_view(), "\x01\x01"});
                    break;
                }
                default: break;
            }
            co_return co_await _co_authenticate(c, name, std::move(first), m == mechanism::login, o);
        }

    auto client::_auth_error(const io::error& e) noexcept -> io::error {
        if (e.code() == make_error_code(errc::no)) {
            return detail::imap_error(errc::authentication_failed, e.op(), e.path());
        }
        return e;
    }

    auto client::_co_authenticate(tracked_ptr<detail::ClientImpl> c, const char* name, crypto::secret_text first, bool login,
                                                                              options o, optional<sasl::scram_client> scram) noexcept -> async::task<expected<std::string, io::error>> {
            using namespace detail;
            net::detail::ScramEnded ended{scram ? &*scram : nullptr};   // SCRAM's prepared password zeroed however the exchange ends
            ClientImpl& ci = *c;
            const bool ir = !login && ci.has("SASL-IR");
            // rules-lint: ok the program's mechanism and initial response, zeroed and emptied once written: a block of the program's size, its own
            Command cmd = ci.command("AUTHENTICATE ");
            cmd.secret = true;
            struct WipeSecret {
                Command& cmd;

                ~WipeSecret() {
                    net::detail::wiping_clear(cmd.text);
                }
            } const wipe{cmd};
            cmd.raw(name);   // the caller's text: SCRAM's name lives in its frame until the command is written below
            if (ir) {
                cmd.sp();
                if (first.empty()) {
                    cmd.raw("=");
                } else {
                    // the initial response's base64 straight into the line, its
                    // room taken first: no growth leaves a copy behind; the
                    // characters from the constant-time coder (DESIGN 1582)
                    const size_t at = cmd.text.size(), n = net::detail::base64_secret_size(first.size());
                    cmd.text.reserve(at + n + 2);
                    cmd.text.resize(at + n);
                    (void)net::detail::encode_base64_secret(cmd.text.data() + at, first.as_span());
                }
            }
            cmd.end();
            // rules-lint: ok short: a tag
            const std::string tag(ClientImpl::tag_of(cmd));
            tracked_ptr<Pending> p = make_tracked<Pending>();
            p->tag = tag;
            {
                std::lock_guard<std::mutex> g(ci.state_lock);
                ci.pending.push_back(p);
            }
            auto forget = [&] {
                std::lock_guard<std::mutex> g(ci.state_lock);
                ci.pending.erase(std::remove(ci.pending.begin(), ci.pending.end(), p), ci.pending.end());
            };
            auto wg = co_await ci.write_lock.scoped_lock();
            auto rg = co_await ci.read_lock.scoped_lock();
            auto wr = co_await write_all(ci.conn, std::string_view(cmd.text));
            net::detail::wiping_clear(cmd.text);   // written (or not): the initial response goes now
            if (!wr) {
                forget();
                co_return unexpected(wr.error());
            }
            ResponseBuffer buf, cont;   // the server's responses across reads: counted (DESIGN 1433)
            int step = 0;
            int scram_round = 0;   // SCRAM: 0 the server-first awaited, 1 the server-final, 2 verified
            optional<io::error> scram_failed;
            while (!p->done) {
                deadline(ci);
                auto one = co_await read_one(ci, buf, cont);
                if (!one) {
                    forget();
                    co_return unexpected(one.error());
                }
                if (*one != Read::continuation) {
                    continue;
                }
                {
                    std::lock_guard<std::mutex> g(ci.state_lock);
                    ci.continuations = 0;
                }
                // the server's challenge: the next answer, or an empty one.
                // An answer that carries a secret (LOGIN's password, PLAIN's
                // or a token's response, SCRAM's client-final) is its base64
                // in a wiping buffer, written from there and zeroed (RULES
                // 3.17); the others ("", "*") a plain line
                // rules-lint: ok the program's SASL answer, held for the call it awaits
                std::string answer;
                crypto::secret_bytes secret_answer;
                auto secret_line = [&secret_answer](std::string_view v) {
                    secret_answer = net::detail::base64_secret_line("", span<const byte>(reinterpret_cast<const byte*>(v.data()), v.size()), "\r\n");
                };
                if (login) {
                    secret_line(step == 0 ? o.user.as_string_view() : o.password.as_string_view());
                } else if (step == 0 && !ir) {
                    secret_line(first.as_string_view());
                } else if (scram && scram_round < 2) {
                    auto text = encoding::base64::standard.decode(string(std::string_view(cont)));
                    const string message = text ? string(*text) : string();
                    if (scram_round == 0) {
                        auto f = scram->final(message);
                        if (f) {
                            secret_line(f->as_string_view());
                        } else {
                            scram_failed = f.error();
                            answer = "*";
                        }
                    } else {
                        auto v = scram->verify(message);
                        if (!v) {
                            scram_failed = v.error();
                            answer = "*";
                        }
                    }
                    ++scram_round;
                } else {
                    answer = "";   // an error challenge (XOAUTH2, OAUTHBEARER): the empty answer
                }
                ++step;
                if (step > 4) {
                    answer = "*";
                    secret_answer.resize(0);
                }
                expected<size_t, io::error> w2 = size_t(0);
                if (!secret_answer.empty()) {
                    w2 = co_await net::detail::async_lent_write(ci.conn, span<const byte>(secret_answer));   // awaited in this frame, which holds the line (pitfall 31)
                    secret_answer.resize(0);
                } else {
                    answer += "\r\n";
                    w2 = co_await write_all(ci.conn, answer);
                }
                if (!w2) {
                    forget();
                    co_return unexpected(w2.error());
                }
            }
            forget();
            if (scram_failed) {
                co_return unexpected(*scram_failed);
            }
            if (p->result.status != Status::ok) {
                const errc e = p->result.status == Status::bad ? errc::bad : code_of(p->result.code, false);
                co_return unexpected(imap_error(e == errc::no ? errc::authentication_failed : e, "AUTHENTICATE", str(p->result.text)));
            }
            if (scram && !scram->verified()) {
                // an OK without the server's signature: a server that may not know the password
                co_return unexpected(net::detail::net_error(net::errc::sasl_failed, "AUTHENTICATE", string("the server did not prove it knows the password")));
            }
            co_return iequal(p->result.code, "CAPABILITY") ? p->result.code_data : std::string();
        }

    auto client::_co_simple(tracked_ptr<detail::ClientImpl> c, string name) noexcept -> async::task<expected<void, io::error>> {
        auto d = co_await detail::run(c, c->command(name.as_string_view()), name);
        if (!d) {
            co_return unexpected(d.error());
        }
        co_return expected<void, io::error>();
    }

    auto client::_co_logout(tracked_ptr<detail::ClientImpl> c) noexcept -> async::task<expected<void, io::error>> {
        auto d = co_await detail::run(c, c->command("LOGOUT"), string("LOGOUT"));
        c->closed.store(true);
        (void)co_await c->conn.async_close();
        if (!d && d.error().code() != make_error_code(errc::bye) && !d.error().is_closed()) {
            co_return unexpected(d.error());
        }
        co_return expected<void, io::error>();
    }

    auto client::_co_enable(tracked_ptr<detail::ClientImpl> c, vector<string> caps) noexcept -> async::task<expected<vector<string>, io::error>> {
        using namespace detail;
        for (const auto& x : caps) {
            if (sgcl::detail::has_line_break_or_nul(x.as_string_view())) {
                co_return unexpected(io::error(std::make_error_code(std::errc::invalid_argument), "ENABLE", string("a capability with CR, LF or NUL")));
            }
        }
        // the last name ends the line: "{n}" there would announce a
        // literal the client never sends
        if (!caps.empty() && literal_at_end(caps.back().as_string_view()).found) {
            co_return unexpected(io::error(std::make_error_code(std::errc::invalid_argument), "ENABLE", string("a capability ending in a literal's head")));
        }
        Command cmd = c->command("ENABLE");
        for (const auto& x : caps) {
            cmd.sp();
            cmd.raw(x.as_string_view());
        }
        auto d = co_await run(c, std::move(cmd), string("ENABLE"));
        if (!d) {
            co_return unexpected(d.error());
        }
        vector<string> out;
        for (const auto& held : d->untagged) {
            const std::string_view raw = held.as_string_view();
            Response r;
            if (parse_response(raw, r) && iequal(r.name, "ENABLED")) {
                std::vector<std::string> list;
                parse_capabilities(std::string_view(raw).substr(r.data_at), list);
                for (auto& e : list) {
                    out.push_back(string(e));
                }
            }
        }
        co_return out;
    }

    auto client::_co_list(tracked_ptr<detail::ClientImpl> c, string pattern, list_options o) noexcept -> async::task<expected<vector<list_entry>, io::error>> {
        using namespace detail;
        const bool extended = c->has("LIST-EXTENDED") || c->has("IMAP4REV2");
        const bool lsub = o.subscribed && !extended;
        Command cmd = c->command(lsub ? "LSUB " : "LIST ");
        if (!lsub && (o.subscribed || o.special_use)) {
            cmd.raw("(");
            if (o.subscribed) {
                cmd.raw("SUBSCRIBED");
            }
            if (o.special_use) {
                cmd.raw(o.subscribed ? " SPECIAL-USE" : "SPECIAL-USE");
            }
            cmd.raw(") ");
        }
        if (o.reference.empty()) {
            cmd.raw("\"\"");
        } else {
            cmd.mailbox(o.reference.as_string_view());
        }
        cmd.sp();
        // the pattern: list-mailbox characters, else quoted
        // rules-lint: ok the program's pattern, held for the call it awaits
        std::string p = c->utf8 ? std::string(pattern.as_string_view()) : utf7_encode(pattern.as_string_view());
        bool plain = !p.empty();
        for (unsigned char ch : p) {
            plain &= list_char(ch);
        }
        if (plain) {
            cmd.raw(p);
        } else {
            cmd.string(p);
        }
        const bool status = o.status && (c->has("LIST-STATUS") || c->has("IMAP4REV2"));
        if (!lsub && status) {
            cmd.raw(" RETURN (STATUS (MESSAGES UIDNEXT UIDVALIDITY UNSEEN");
            if (c->has("STATUS=SIZE") || c->has("IMAP4REV2")) {
                cmd.raw(" SIZE");
            }
            if (c->condstore) {
                cmd.raw(" HIGHESTMODSEQ");
            }
            cmd.raw("))");
        }
        auto d = co_await run(c, std::move(cmd), string(lsub ? "LSUB" : "LIST"));
        if (!d) {
            co_return unexpected(d.error());
        }
        vector<list_entry> out;
        const char* name = lsub ? "LSUB" : "LIST";
        std::string scratch;
        for (const auto& held : d->untagged) {
            const std::string_view raw = held.as_string_view();
            Response r;
            if (!parse_response(raw, r) || r.status != Status::none) {
                continue;
            }
            Lexer x(std::string_view(raw).substr(r.data_at));
            x.set_lenient(true);
            if (iequal(r.name, name)) {
                list_entry e;
                if (!parse_list(x, e, c->utf8, scratch)) {
                    co_return unexpected(malformed(name));
                }
                out.push_back(e);
            } else if (iequal(r.name, "STATUS") && status) {
                string n;
                imap::status s;
                if (!parse_status(x, n, s, c->utf8, scratch)) {
                    co_return unexpected(malformed("STATUS"));
                }
                for (auto& e : out) {
                    if (e.name == n) {
                        e.status = s;
                    }
                }
            }
        }
        if (o.special_use) {
            // a server without the selection option: the special ones kept
            vector<list_entry> keep;
            for (const auto& e : out) {
                for (const char* a : {"\\All", "\\Archive", "\\Drafts", "\\Flagged", "\\Junk", "\\Sent", "\\Trash"}) {
                    if (e.has_attribute(string(a))) {
                        keep.push_back(e);
                        break;
                    }
                }
            }
            out = keep;
        }
        co_return out;
    }

    auto client::_co_status(tracked_ptr<detail::ClientImpl> c, string mailbox) noexcept -> async::task<expected<imap::status, io::error>> {
        using namespace detail;
        Command cmd = c->command("STATUS ");
        cmd.mailbox(mailbox.as_string_view());
        cmd.raw(" (MESSAGES UIDNEXT UIDVALIDITY UNSEEN");
        if (c->has("IMAP4REV2") || c->rev2) {
            cmd.raw(" DELETED SIZE");
        } else if (c->has("STATUS=SIZE")) {
            cmd.raw(" SIZE");
        }
        if (!c->rev2) {
            cmd.raw(" RECENT");
        }
        if (c->has("CONDSTORE") || c->has("QRESYNC")) {
            cmd.raw(" HIGHESTMODSEQ");
        }
        cmd.raw(")");
        auto d = co_await run(c, std::move(cmd), string("STATUS " + std::string(mailbox.as_string_view())));
        if (!d) {
            co_return unexpected(d.error());
        }
        imap::status out;
        bool found = false;
        std::string scratch;
        if (!each_untagged(*d, "STATUS", [&](Lexer& x, const Response&) {
                string n;
                imap::status s;
                if (!parse_status(x, n, s, c->utf8, scratch)) {
                    return false;
                }
                if (n == mailbox || (iequal(n.as_string_view(), "INBOX") && iequal(mailbox.as_string_view(), "INBOX"))) {
                    out = s;
                    found = true;
                }
                return true;
            })) {
            co_return unexpected(malformed("STATUS"));
        }
        if (!found) {
            co_return unexpected(malformed("STATUS"));
        }
        co_return out;
    }

    auto client::_co_mailbox_command(tracked_ptr<detail::ClientImpl> c, string name, string mailbox, string use) noexcept -> async::task<expected<void, io::error>> {
        using namespace detail;
        if (sgcl::detail::has_line_break_or_nul(use.as_string_view())) {
            co_return unexpected(io::error(std::make_error_code(std::errc::invalid_argument), "CREATE", string("a special use with CR, LF or NUL")));
        }
        Command cmd = c->command(name.as_string_view());
        cmd.sp();
        cmd.mailbox(mailbox.as_string_view());
        if (!use.empty()) {
            cmd.raw(" (USE (");
            cmd.raw(use.as_string_view());
            cmd.raw("))");
        }
        auto d = co_await run(c, std::move(cmd), string(std::string(name.as_string_view()) + " " + std::string(mailbox.as_string_view())));
        if (!d) {
            co_return unexpected(d.error());
        }
        co_return expected<void, io::error>();
    }

    auto client::_co_rename(tracked_ptr<detail::ClientImpl> c, string from, string to) noexcept -> async::task<expected<void, io::error>> {
        using namespace detail;
        Command cmd = c->command("RENAME ");
        cmd.mailbox(from.as_string_view());
        cmd.sp();
        cmd.mailbox(to.as_string_view());
        auto d = co_await run(c, std::move(cmd), string("RENAME " + std::string(from.as_string_view())));
        if (!d) {
            co_return unexpected(d.error());
        }
        co_return expected<void, io::error>();
    }

    auto client::_co_select(tracked_ptr<detail::ClientImpl> c, string mailbox, select_options o) noexcept -> async::task<expected<selected, io::error>> {
        using namespace detail;
        Command cmd = c->command(o.read_only ? "EXAMINE " : "SELECT ");
        cmd.mailbox(mailbox.as_string_view());
        const bool qr = o.uid_validity && o.modseq && c->qresync;
        if (qr) {
            cmd.raw(" (QRESYNC (");
            cmd.number(o.uid_validity);
            cmd.sp();
            cmd.number(o.modseq);
            if (!o.known_uids.empty()) {
                cmd.sp();
                cmd.raw(o.known_uids.to_string().as_string_view());
            }
            cmd.raw("))");
        } else if (c->has("CONDSTORE") && !c->condstore) {
            cmd.raw(" (CONDSTORE)");
        }
        {
            std::lock_guard<std::mutex> g(c->state_lock);
            c->mailbox = selected();
            c->mailbox.name = mailbox;
            c->has_mailbox = true;
            c->arrivals = 0;
            c->exists_told = false;
        }
        auto d = co_await run(c, std::move(cmd), string(std::string(o.read_only ? "EXAMINE " : "SELECT ") + std::string(mailbox.as_string_view())));
        if (!d) {
            std::lock_guard<std::mutex> g(c->state_lock);
            c->has_mailbox = false;
            c->mailbox = selected();
            co_return unexpected(d.error());
        }
        selected out;
        std::string scratch;
        {
            std::lock_guard<std::mutex> g(c->state_lock);
            c->mailbox.read_only = iequal(d->code, "READ-ONLY");
            out = c->mailbox;
        }
        if (qr) {
            for (const auto& held : d->untagged) {
                const std::string_view raw = held.as_string_view();
                Response r;
                if (!parse_response(raw, r) || r.status != Status::none) {
                    continue;
                }
                Lexer x(std::string_view(raw).substr(r.data_at));
                x.set_lenient(true);
                if (iequal(r.name, "VANISHED")) {
                    bool earlier;
                    sequence_set s;
                    if (parse_vanished(x, earlier, s)) {
                        for (auto [a, b] : s.ranges()) {
                            out.vanished.add(a, b);
                        }
                    }
                } else if (r.numbered && iequal(r.name, "FETCH")) {
                    message m;
                    if (parse_fetch(x, m, scratch)) {
                        m.seq = r.number;
                        out.changed.push_back(m);
                    }
                }
            }
            std::lock_guard<std::mutex> g(c->state_lock);
            c->mailbox.vanished = out.vanished;
            c->mailbox.changed = out.changed;
        }
        co_return out;
    }

    auto client::_co_unselect(tracked_ptr<detail::ClientImpl> c, bool expunge) noexcept -> async::task<expected<void, io::error>> {
        using namespace detail;
        const bool has_unselect = c->has("UNSELECT") || c->has("IMAP4REV2");
        expected<Done, io::error> d;
        if (expunge || has_unselect) {
            d = co_await run(c, c->command(expunge ? "CLOSE" : "UNSELECT"), string(expunge ? "CLOSE" : "UNSELECT"));
        } else {
            // without UNSELECT: an EXAMINE that fails leaves nothing selected
            Command cmd = c->command("EXAMINE ");
            cmd.raw("\"\"");
            d = co_await run(c, std::move(cmd), string("UNSELECT"), true);
        }
        {
            std::lock_guard<std::mutex> g(c->state_lock);
            c->has_mailbox = false;
            c->mailbox = selected();
        }
        if (!d) {
            co_return unexpected(d.error());
        }
        co_return expected<void, io::error>();
    }

    auto client::_co_fetch(tracked_ptr<detail::ClientImpl> c, sequence_set uids, fetch_options o) noexcept -> async::task<expected<vector<message>, io::error>> {
        using namespace detail;
        for (const auto& sec : o.sections) {
            if (sgcl::detail::has_line_break_or_nul(sec.as_string_view())) {
                co_return unexpected(io::error(std::make_error_code(std::errc::invalid_argument), "UID FETCH", string("a section with CR, LF or NUL")));
            }
        }
        if (uids.empty()) {
            co_return vector<message>();
        }
        Command cmd = c->command("UID FETCH ");
        cmd.raw(uids.to_string().as_string_view());
        cmd.raw(" (UID");
        if (o.flags) {
            cmd.raw(" FLAGS");
        }
        if (o.envelope) {
            cmd.raw(" ENVELOPE");
        }
        if (o.body_structure) {
            cmd.raw(" BODYSTRUCTURE");
        }
        if (o.size) {
            cmd.raw(" RFC822.SIZE");
        }
        if (o.internal_date) {
            cmd.raw(" INTERNALDATE");
        }
        if (o.modseq || o.changed_since) {
            cmd.raw(" MODSEQ");
        }
        const bool binary = o.binary && (c->has("BINARY") || c->has("IMAP4REV2"));
        for (const auto& s : o.sections) {
            cmd.raw(binary ? (o.mark_seen ? " BINARY[" : " BINARY.PEEK[") : (o.mark_seen ? " BODY[" : " BODY.PEEK["));
            cmd.raw(s.as_string_view());
            cmd.raw("]");
            if (o.partial_length) {
                cmd.raw("<");
                cmd.number(o.partial_offset);
                cmd.raw(".");
                cmd.number(o.partial_length);
                cmd.raw(">");
            }
        }
        cmd.raw(")");
        if (o.changed_since) {
            cmd.raw(" (CHANGEDSINCE ");
            cmd.number(o.changed_since);
            cmd.raw(")");
        }
        // the FETCH responses parsed as they are read (the command's
        // consumer, on the reading thread under the state lock), each raw
        // response let go at once: the command holds the messages, never
        // the responses they came in
        struct FetchCollect {
            vector<message> out;
            // plain: one FETCH's index of the messages it collects (a UID and a place a message), let go of with the command (DESIGN 886)
            std::unordered_map<uint32_t, size_t, sgcl::detail::KeyedHash> at;   // UID -> index in out, once the order breaks
            std::string scratch;   // plain: one FETCH's scratch, a line's (DESIGN 886)
            sequence_set uids;
            uint64_t bound = 0;     // the messages the command can name: its set's count, else the mailbox's (capped), within the UIDs that can exist
            uint32_t largest = 0;
            bool malformed = false;
        };
        tracked_ptr<FetchCollect> collect = make_tracked<FetchCollect>();
        collect->uids = uids;
        collect->bound = fetch_bound(*c, uids);
        // the messages of the set (a FETCH another session's change
        // pushed meanwhile names a UID outside it, or none)
        for (auto [a, b] : uids.ranges()) {
            collect->largest = std::max({collect->largest, a, b});
        }
        // the consumer holds the collection itself: it is kept by the command
        // in flight, read on whichever thread reads the responses
        auto take = [fc = collect](std::string_view raw, const Response& r) -> bool {
            if (r.status != Status::none || !r.numbered || !iequal(r.name, "FETCH")) {
                return false;
            }
            if (fc->malformed) {
                return true;
            }
            auto& out = fc->out;
            auto& at = fc->at;
            Lexer x(raw.substr(r.data_at));
            x.set_lenient(true);
            message m;
            if (!parse_fetch(x, m, fc->scratch)) {
                fc->malformed = true;
                return true;
            }
            m.seq = r.number;
            // "$" (the saved result, not kept by the client) holds any UID
            if (!m.uid || (!fc->uids.is_saved() && !fc->uids.contains(m.uid, std::max(fc->largest, m.uid)))) {
                return true;   // not of this command's set: dropped, as it was
            }
            // a message's items may come in more than one response: the
            // last message's merged at once, an earlier one's looked up
            // by its UID (responses come in the order of the numbers;
            // the table is made only once a server's order breaks it,
            // a scan of the list for each was O(n²) on a descending one)
            message* same = nullptr;
            if (!out.empty() && out.back().uid == m.uid) {
                same = &out.back();
            } else if (!out.empty() && (m.uid < out.back().uid || !at.empty())) {
                if (at.empty()) {
                    at.reserve(out.size() * 2);
                    for (size_t i = 0; i < out.size(); ++i) {
                        at.emplace(out[i].uid, i);
                    }
                }
                auto it = at.find(m.uid);
                same = it == at.end() ? nullptr : &out[it->second];
            }
            if (!same) {
                if (!at.empty()) {
                    at.emplace(m.uid, out.size());
                }
                if (out.size() == out.capacity()) {
                    // the bound is the server's EXISTS (up to max_literal_bytes / 4,
                    // and the UIDs that can exist):
                    // trusted only as far as the messages that arrived, so the
                    // first reservation is small and each next one doubles, never
                    // past the bound (IngressReserve)
                    size_t want = std::max<size_t>(FetchReserveFirst, out.size() * 2);
                    if (fc->bound > out.size()) {
                        want = size_t(std::min<uint64_t>(want, fc->bound));
                    }
                    out.reserve(want);
                }
                out.push_back(std::move(m));
                return true;
            }
            message& e = *same;
            if (!m.flags.empty()) {
                e.flags = m.flags;
            }
            for (auto& sec : m.sections) {
                e.sections.push_back(sec);
            }
            if (m.envelope) {
                e.envelope = m.envelope;
            }
            if (m.body_structure) {
                e.body_structure = m.body_structure;
            }
            if (m.internal_date) {
                e.internal_date = m.internal_date;
            }
            e.size = m.size ? m.size : e.size;
            e.modseq = m.modseq ? m.modseq : e.modseq;
            return true;
        };
        auto d = co_await run(c, std::move(cmd), string("UID FETCH"), false, take);
        if (!d) {
            co_return unexpected(d.error());
        }
        if (collect->malformed) {
            co_return unexpected(malformed("UID FETCH"));
        }
        vector<message> out = std::move(collect->out);
        co_return out;
    }

    auto client::_co_fetch_message(tracked_ptr<detail::ClientImpl> c, uint32_t uid) noexcept -> async::task<expected<string, io::error>> {
        fetch_options o;
        o.flags = false;
        o.sections = {string()};
        auto r = co_await _co_fetch(c, sequence_set(uid), o);
        if (!r) {
            co_return unexpected(r.error());
        }
        for (const auto& m : *r) {
            if (m.uid == uid) {
                co_return m.text();
            }
        }
        co_return unexpected(detail::imap_error(errc::expunged, "UID FETCH", string(std::to_string(uid))));
    }

    auto client::_co_fetch_unseen(tracked_ptr<detail::ClientImpl> c, string mailbox) noexcept -> async::task<expected<vector<message>, io::error>> {
        auto s = co_await _co_select(c, mailbox, select_options());
        if (!s) {
            co_return unexpected(s.error());
        }
        auto uids = co_await _co_search(c, string("UNSEEN"), true);
        if (!uids) {
            co_return unexpected(uids.error());
        }
        if (uids->empty()) {
            co_return vector<message>();
        }
        fetch_options o;
        o.envelope = true;
        o.internal_date = true;
        o.size = true;
        o.sections = {string()};
        co_return co_await _co_fetch(c, sequence_set(*uids), o);
    }

    void client::_put_criteria(detail::Command& cmd, std::string_view text, bool raw, const detail::ClientImpl& c) {
        if (raw) {
            cmd.raw(text);
            return;
        }
        cmd.criteria(text);
    }

    bool client::_eight_bit(std::string_view s) noexcept {
        for (unsigned char ch : s) {
            if (ch >= 0x80) {
                return true;
            }
        }
        return false;
    }

    auto client::_co_search(tracked_ptr<detail::ClientImpl> c, string keys, bool raw) noexcept -> async::task<expected<vector<uint32_t>, io::error>> {
        using namespace detail;
        if (raw && (sgcl::detail::has_line_break_or_nul(keys.as_string_view()) || literal_at_end(keys.as_string_view()).found)) {
            co_return unexpected(io::error(std::make_error_code(std::errc::invalid_argument), "UID SEARCH",
                                           string("search keys with CR, LF or NUL, or ending in a literal's head")));
        }
        const uint64_t before = mailbox_bound(*c);
        Command cmd = c->command("UID SEARCH ");
        const bool esearch = c->rev2;   // a rev2 server answers ESEARCH anyway
        if (esearch) {
            cmd.raw("RETURN (ALL) ");
        }
        if (!c->utf8 && _eight_bit(keys.as_string_view())) {
            cmd.raw("CHARSET UTF-8 ");
        }
        _put_criteria(cmd, keys.as_string_view(), raw, *c);
        // the untagged responses go to every command in flight: an ESEARCH
        // is this search's only by its TAG correlator (RFC 4731, RFC 9051
        // §7.3.4); one of another command or without a TAG is not
        // rules-lint: ok short: a tag
        const std::string tag(ClientImpl::tag_of(cmd));
        auto d = co_await run(c, std::move(cmd), string("UID SEARCH"));
        if (!d) {
            co_return unexpected(d.error());
        }
        vector<uint32_t> out;
        std::string scratch;
        bool answered = false;   // an ESEARCH of this TAG, or a SEARCH, came
        const uint64_t most = mailbox_bound(*c, before);   // for all the ESEARCH answers together
        for (const auto& held : d->untagged) {
            const std::string_view rawr = held.as_string_view();
            Response r;
            if (!parse_response(rawr, r) || r.status != Status::none) {
                continue;
            }
            Lexer x(std::string_view(rawr).substr(r.data_at));
            x.set_lenient(true);
            if (iequal(r.name, "SEARCH")) {
                uint64_t modseq = 0;
                if (!parse_numbers(x, out, modseq)) {
                    co_return unexpected(malformed("UID SEARCH"));
                }
                answered = true;
            } else if (iequal(r.name, "ESEARCH")) {
                Esearch e;
                if (!parse_esearch(x, e, scratch)) {
                    co_return unexpected(malformed("UID SEARCH"));
                }
                if (e.tag.as_string_view() != std::string_view(tag)) {
                    continue;
                }
                answered = true;
                // at most the mailbox's messages (EXISTS), counted before
                // anything is expanded ("ALL 1:4294967295"), and of the UIDs
                // at or past UIDNEXT at most the messages come since (their
                // UIDs may skip, so no ceiling past it: UIDNEXT - 1 + EXISTS
                // refused a sound answer); past these a protocol error
                // (DESIGN 564 pt 2)
                if (!e.all.empty()) {
                    if (!within_known(e.all, known_uids(*c))) {
                        co_return unexpected(malformed("UID SEARCH"));
                    }
                    if (!bounded_numbers(e.all, most > out.size() ? most - out.size() : 0, out)) {
                        co_return unexpected(malformed("UID SEARCH"));
                    }
                }
            }
        }
        // a search's answer is required: a SEARCH (RFC 3501 §6.4.4), or
        // with RETURN one ESEARCH of its TAG (a MUST of RFC 4731 §3.1; RFC
        // 9051 §6.4.4), and an ESEARCH without a TAG was caused by no
        // command (RFC 4731 §3.1, RFC 9051 §7.3.4): a search that ended OK
        // without its own answer is the server's fault, never an empty
        // result (fix-reports-net S1)
        if (!answered) {
            co_return unexpected(malformed("UID SEARCH"));
        }
        std::sort(out.begin(), out.end());
        co_return out;
    }

    auto client::_co_count(tracked_ptr<detail::ClientImpl> c, string keys) noexcept -> async::task<expected<size_t, io::error>> {
        using namespace detail;
        if (!c->has("ESEARCH") && !c->has("IMAP4REV2")) {
            auto r = co_await _co_search(c, keys, false);
            if (!r) {
                co_return unexpected(r.error());
            }
            co_return r->size();
        }
        Command cmd = c->command("UID SEARCH RETURN (COUNT) ");
        if (!c->utf8 && _eight_bit(keys.as_string_view())) {
            cmd.raw("CHARSET UTF-8 ");
        }
        cmd.criteria(keys.as_string_view());
        // rules-lint: ok short: a tag
        const std::string tag(ClientImpl::tag_of(cmd));   // as in _co_search: only the ESEARCH with this TAG is this one's
        auto d = co_await run(c, std::move(cmd), string("UID SEARCH"));
        if (!d) {
            co_return unexpected(d.error());
        }
        size_t n = 0;
        bool answered = false;
        std::string scratch;
        if (!each_untagged(*d, "ESEARCH", [&](Lexer& x, const Response&) {
                Esearch e;
                if (!parse_esearch(x, e, scratch)) {
                    return false;
                }
                if (e.tag.as_string_view() != std::string_view(tag)) {
                    return true;
                }
                n = e.count;
                answered = true;
                return true;
            })) {
            co_return unexpected(malformed("UID SEARCH"));
        }
        if (!answered) {   // as in _co_search: no ESEARCH of this TAG is a server's fault, not a count of 0
            co_return unexpected(malformed("UID SEARCH"));
        }
        co_return n;
    }

    auto client::_co_sort(tracked_ptr<detail::ClientImpl> c, vector<order> by, string keys, bool descending) noexcept -> async::task<expected<vector<uint32_t>, io::error>> {
        using namespace detail;
        if (!c->has("SORT")) {
            co_return unexpected(imap_error(errc::not_supported, "UID SORT", string(c->host)));
        }
        Command cmd = c->command("UID SORT (");
        if (by.empty()) {
            by.push_back(order::arrival);
        }
        for (size_t i = 0; i < by.size(); ++i) {
            if (i) {
                cmd.sp();
            }
            if (descending) {
                cmd.raw("REVERSE ");
            }
            static constexpr const char* names[] = {"ARRIVAL", "CC", "DATE", "FROM", "SIZE", "SUBJECT", "TO", "DISPLAYFROM", "DISPLAYTO"};
            cmd.raw(names[size_t(by[i])]);
        }
        cmd.raw(") UTF-8 ");
        cmd.criteria(keys.as_string_view());
        auto d = co_await run(c, std::move(cmd), string("UID SORT"));
        if (!d) {
            co_return unexpected(d.error());
        }
        vector<uint32_t> out;
        if (!each_untagged(*d, "SORT", [&](Lexer& x, const Response&) {
                uint64_t modseq;
                return parse_numbers(x, out, modseq);
            })) {
            co_return unexpected(malformed("UID SORT"));
        }
        co_return out;
    }

    auto client::_co_threads(tracked_ptr<detail::ClientImpl> c, string keys, threading alg) noexcept -> async::task<expected<vector<thread>, io::error>> {
        using namespace detail;
        const char* name = alg == threading::references ? "REFERENCES" : "ORDEREDSUBJECT";
        if (!c->has(std::string("THREAD=") + name)) {
            co_return unexpected(imap_error(errc::not_supported, "UID THREAD", string(c->host)));
        }
        Command cmd = c->command("UID THREAD ");
        cmd.raw(name);
        cmd.raw(" UTF-8 ");
        cmd.criteria(keys.as_string_view());
        auto d = co_await run(c, std::move(cmd), string("UID THREAD"));
        if (!d) {
            co_return unexpected(d.error());
        }
        vector<thread> out;
        bool too_deep = false;
        if (!each_untagged(*d, "THREAD", [&](Lexer& x, const Response&) { return parse_threads(x, out, &too_deep); })) {
            // a thread deeper than the client takes (MaxThreadDepth) is too big, not malformed
            co_return unexpected(too_deep ? imap_error(errc::too_big, "UID THREAD", string("a thread deeper than 1000 levels, or nested past 200"))
                                          : malformed("UID THREAD"));
        }
        co_return out;
    }

    void client::_put_flags(detail::Command& cmd, const vector<string>& flags) {
        cmd.raw("(");
        for (size_t i = 0; i < flags.size(); ++i) {
            if (i) {
                cmd.sp();
            }
            cmd.raw(flags[i].as_string_view());
        }
        cmd.raw(")");
    }

    bool client::_valid_flags(const vector<string>& flags) noexcept {
        for (const auto& f : flags) {
            std::string_view v = f.as_string_view();
            if (v.empty()) {
                return false;
            }
            size_t i = v[0] == '\\' ? 1 : 0;
            if (i == v.size()) {
                return false;
            }
            for (; i < v.size(); ++i) {
                if (!detail::atom_char((unsigned char)v[i])) {
                    return false;
                }
            }
        }
        return true;
    }

    auto client::_co_store(tracked_ptr<detail::ClientImpl> c, sequence_set uids, store_mode mode, vector<string> flags,
                                                                        uint64_t unchanged_since) noexcept -> async::task<expected<vector<uint32_t>, io::error>> {
        using namespace detail;
        if (!_valid_flags(flags)) {
            co_return unexpected(io::error(std::make_error_code(std::errc::invalid_argument), "UID STORE", string("a flag that is not an atom")));
        }
        if (uids.empty()) {
            co_return vector<uint32_t>();
        }
        const uint64_t before = mailbox_bound(*c);
        Command cmd = c->command("UID STORE ");
        cmd.raw(uids.to_string().as_string_view());
        if (unchanged_since) {
            cmd.raw(" (UNCHANGEDSINCE ");
            cmd.number(unchanged_since);
            cmd.raw(")");
        }
        cmd.raw(mode == store_mode::add ? " +FLAGS.SILENT " : mode == store_mode::remove ? " -FLAGS.SILENT " : " FLAGS.SILENT ");
        _put_flags(cmd, flags);
        auto d = co_await run(c, std::move(cmd), string("UID STORE"));
        if (!d) {
            co_return unexpected(d.error());
        }
        vector<uint32_t> modified;
        if (iequal(d->code, "MODIFIED")) {
            Lexer x(d->code_data);
            sequence_set s;
            // UIDs the command named, at most as many as the mailbox holds
            // and as can exist (below the UIDNEXT told, and of those at or
            // past it at most the messages come since), as a COPYUID's
            if (SequenceAccess::read(s, x)) {
                const uint64_t most = std::min(request_bound(uids, mailbox_bound(*c, before)), existing_uids_bound(*c, uids));
                if (!within_known(s, known_uids(*c, &uids)) || !bounded_numbers(s, most, modified)) {
                    co_return unexpected(malformed("UID STORE"));   // more UIDs than the mailbox can hold, or ones not named
                }
            }
        }
        co_return modified;
    }

    auto client::_co_store_void(tracked_ptr<detail::ClientImpl> c, sequence_set uids, store_mode mode, vector<string> flags) noexcept -> async::task<expected<void, io::error>> {
        auto r = co_await _co_store(c, std::move(uids), mode, std::move(flags), 0);
        if (!r) {
            co_return unexpected(r.error());
        }
        co_return expected<void, io::error>();
    }

    auto client::_co_copy(tracked_ptr<detail::ClientImpl> c, sequence_set uids, string mailbox, bool move) noexcept -> async::task<expected<copy_result, io::error>> {
        using namespace detail;
        if (uids.empty()) {
            co_return copy_result();
        }
        const bool has_move = c->has("MOVE") || c->has("IMAP4REV2");
        const uint64_t before = mailbox_messages(*c);   // no memory ceiling: COPYUID's sets stay ranges (DESIGN 596)
        Command cmd = c->command(move && has_move ? "UID MOVE " : "UID COPY ");
        cmd.raw(uids.to_string().as_string_view());
        cmd.sp();
        cmd.mailbox(mailbox.as_string_view());
        auto d = co_await run(c, std::move(cmd), string(std::string(move ? "UID MOVE " : "UID COPY ") + std::string(mailbox.as_string_view())));
        if (!d) {
            co_return unexpected(d.error());
        }
        copy_result out = copyuid_of(*c, *d, uids, before);
        if (move && !has_move) {
            auto s = co_await _co_store(c, uids, store_mode::add, {string("\\Deleted")}, 0);
            if (!s) {
                co_return unexpected(s.error());
            }
            auto e = co_await _co_expunge(c, uids);
            if (!e) {
                co_return unexpected(e.error());
            }
        }
        co_return out;
    }

    auto client::_co_expunge(tracked_ptr<detail::ClientImpl> c, sequence_set uids) noexcept -> async::task<expected<void, io::error>> {
        using namespace detail;
        if (uids.empty()) {
            auto d = co_await run(c, c->command("EXPUNGE"), string("EXPUNGE"));
            if (!d) {
                co_return unexpected(d.error());
            }
            co_return expected<void, io::error>();
        }
        if (!c->has("UIDPLUS") && !c->has("IMAP4REV2")) {
            co_return unexpected(imap_error(errc::not_supported, "UID EXPUNGE", string(c->host)));
        }
        Command cmd = c->command("UID EXPUNGE ");
        cmd.raw(uids.to_string().as_string_view());
        auto d = co_await run(c, std::move(cmd), string("UID EXPUNGE"));
        if (!d) {
            co_return unexpected(d.error());
        }
        co_return expected<void, io::error>();
    }

    auto client::_co_append(tracked_ptr<detail::ClientImpl> c, string mailbox, string message, vector<string> flags,
                                                                 optional<time::datetime> date) noexcept -> async::task<expected<uint32_t, io::error>> {
        using namespace detail;
        if (!_valid_flags(flags)) {
            co_return unexpected(io::error(std::make_error_code(std::errc::invalid_argument), "APPEND", string("a flag that is not an atom")));
        }
        Command cmd = c->command("APPEND ");
        cmd.mailbox(mailbox.as_string_view());
        if (!flags.empty()) {
            cmd.sp();
            _put_flags(cmd, flags);
        }
        if (date) {
            cmd.raw(" \"");
            cmd.raw(format_date_time(DateTime{date->unix_seconds(), int(date->offset().seconds() / 60)}));
            cmd.raw("\"");
        }
        cmd.sp();
        // a message with NUL as literal8 where BINARY allows it
        const bool nul = message.as_string_view().find('\0') != std::string_view::npos;
        const bool eight_headers = c->utf8 && _eight_bit(message.as_string_view());
        if (eight_headers && c->has("UTF8=ACCEPT")) {
            cmd.raw("UTF8 (");
            cmd.literal(message.as_string_view(), true);
            cmd.raw(")");
        } else {
            cmd.literal(message.as_string_view(), nul && (c->has("BINARY") || c->has("IMAP4REV2")));
        }
        auto d = co_await run(c, std::move(cmd), string("APPEND " + std::string(mailbox.as_string_view())));
        if (!d) {
            co_return unexpected(d.error());
        }
        if (iequal(d->code, "APPENDUID")) {
            uint32_t validity;
            vector<uint32_t> uids;
            if (parse_appenduid(d->code_data, validity, uids, 1) && !uids.empty()) {   // one message appended: one UID
                co_return uids.back();
            }
        }
        co_return uint32_t(0);
    }

    auto client::_idle_watch(tracked_ptr<detail::ClientImpl> c, async::stop_token stop, time_point until, async::event done,
                                         tracked_ptr<std::atomic<bool>> sent) noexcept -> async::task<void> {
        if (stop.stop_possible()) {
            co_await async::select(stop.on_stop([] {}), async::timeout(until, [] {}), done.on_set([] {}));
        } else {
            co_await async::select(async::timeout(until, [] {}), done.on_set([] {}));
        }
        if (!sent->exchange(true)) {
            // rules-lint: ok short: "DONE\r\n"
            std::string d = "DONE\r\n";
            (void)co_await detail::write_all(c->conn, d);
        }
    }

    auto client::_co_idle(tracked_ptr<detail::ClientImpl> c, async::stop_token stop, duration timeout) noexcept -> async::task<expected<vector<update>, io::error>> {
        using namespace detail;
        ClientImpl& ci = *c;
        if (!ci.has("IDLE") && !ci.has("IMAP4REV2")) {
            // no IDLE: a NOOP after the wait
            const time_point until = sgcl::clock::now() + std::min(timeout, duration(std::chrono::seconds(30)));
            if (stop.stop_possible()) {
                co_await async::select(stop.on_stop([] {}), async::timeout(until, [] {}));
            } else {
                co_await async::sleep_until(until);
            }
            {
                std::lock_guard<std::mutex> g(ci.state_lock);
                ci.idling = true;
                ci.idle_updates = vector<update>();
            }
            auto n = co_await _co_simple(c, string("NOOP"));
            std::lock_guard<std::mutex> g(ci.state_lock);
            ci.idling = false;
            if (!n) {
                co_return unexpected(n.error());
            }
            co_return ci.idle_updates;
        }
        // rules-lint: ok "A", the tag's number and " IDLE\r\n", 18 bytes at most: within the string's inline room, no block
        Command cmd = ci.command("IDLE");
        cmd.end();
        tracked_ptr<Pending> p = make_tracked<Pending>();
        p->tag = std::string(ClientImpl::tag_of(cmd));
        {
            std::lock_guard<std::mutex> g(ci.state_lock);
            ci.pending.push_back(p);
            ci.idle_updates = vector<update>();
        }
        auto forget = [&] {
            std::lock_guard<std::mutex> g(ci.state_lock);
            ci.pending.erase(std::remove(ci.pending.begin(), ci.pending.end(), p), ci.pending.end());
            ci.idling = false;
        };
        auto wg = co_await ci.write_lock.scoped_lock();
        auto rg = co_await ci.read_lock.scoped_lock();
        auto wr = co_await write_all(ci.conn, std::string_view(cmd.text));
        if (!wr) {
            forget();
            co_return unexpected(wr.error());
        }
        ResponseBuffer buf, cont;   // the server's responses across reads: counted (DESIGN 1433)
        // the server's "+ idling"
        deadline(ci);
        for (;;) {
            auto one = co_await read_one(ci, buf, cont);
            if (!one) {
                forget();
                co_return unexpected(one.error());
            }
            if (*one == Read::continuation || p->done) {
                break;
            }
        }
        {
            std::lock_guard<std::mutex> g(ci.state_lock);
            ci.continuations = 0;
        }
        if (p->done) {
            forget();
            co_return unexpected(imap_error(code_of(p->result.code, p->result.status == Status::bad), "IDLE", str(p->result.text)));
        }
        {
            std::lock_guard<std::mutex> g(ci.state_lock);
            ci.idling = true;
        }
        const time_point until = sgcl::clock::now() + timeout;
        async::event done;
        tracked_ptr<std::atomic<bool>> sent = make_tracked<std::atomic<bool>>(false);   // shared with the watch: who writes DONE
        async::go(_idle_watch(c, stop, until, done, sent));
        ci.conn.set_read_deadline(until + std::chrono::seconds(60));
        while (!p->done) {
            auto one = co_await read_one(ci, buf, cont);
            if (!one) {
                done.set();
                forget();
                co_return unexpected(one.error());
            }
            if (*one == Read::untagged) {
                bool any;
                {
                    std::lock_guard<std::mutex> g(ci.state_lock);
                    any = !ci.idle_updates.empty();
                }
                if (any && !sent->exchange(true)) {
                    // rules-lint: ok short: "DONE\r\n"
                    std::string d = "DONE\r\n";
                    auto w2 = co_await write_all(ci.conn, d);
                    if (!w2) {
                        done.set();
                        forget();
                        co_return unexpected(w2.error());
                    }
                }
            }
        }
        done.set();
        vector<update> out;
        {
            std::lock_guard<std::mutex> g(ci.state_lock);
            out = ci.idle_updates;
            ci.idle_updates = vector<update>();
        }
        forget();
        if (p->result.status != Status::ok) {
            co_return unexpected(imap_error(code_of(p->result.code, p->result.status == Status::bad), "IDLE", str(p->result.text)));
        }
        co_return out;
    }

    auto client::_co_namespaces(tracked_ptr<detail::ClientImpl> c) noexcept -> async::task<expected<imap::namespaces, io::error>> {
        using namespace detail;
        auto d = co_await run(c, c->command("NAMESPACE"), string("NAMESPACE"));
        if (!d) {
            co_return unexpected(d.error());
        }
        imap::namespaces out;
        std::string scratch;
        if (!each_untagged(*d, "NAMESPACE", [&](Lexer& x, const Response&) { return parse_namespace(x, out, scratch); })) {
            co_return unexpected(malformed("NAMESPACE"));
        }
        co_return out;
    }

    auto client::_co_quota(tracked_ptr<detail::ClientImpl> c, string mailbox) noexcept -> async::task<expected<vector<imap::quota>, io::error>> {
        using namespace detail;
        if (!c->has("QUOTA")) {
            co_return unexpected(imap_error(errc::not_supported, "GETQUOTAROOT", string(c->host)));
        }
        Command cmd = c->command("GETQUOTAROOT ");
        cmd.mailbox(mailbox.as_string_view());
        auto d = co_await run(c, std::move(cmd), string("GETQUOTAROOT"));
        if (!d) {
            co_return unexpected(d.error());
        }
        vector<imap::quota> out;
        std::string scratch;
        if (!each_untagged(*d, "QUOTA", [&](Lexer& x, const Response&) {
                imap::quota q;
                if (!parse_quota(x, q, scratch)) {
                    return false;
                }
                out.push_back(q);
                return true;
            })) {
            co_return unexpected(malformed("GETQUOTAROOT"));
        }
        co_return out;
    }

    auto client::_co_raw(tracked_ptr<detail::ClientImpl> c, string line) noexcept -> async::task<expected<vector<string>, io::error>> {
        using namespace detail;
        if (sgcl::detail::has_line_break_or_nul(line.as_string_view()) || literal_at_end(line.as_string_view()).found) {
            co_return unexpected(io::error(std::make_error_code(std::errc::invalid_argument), "command",
                                           string("a line with CR, LF or NUL, or ending in a literal's head")));
        }
        Command cmd = c->command(line.as_string_view());
        auto d = co_await run(c, std::move(cmd), line);
        if (!d) {
            co_return unexpected(d.error());
        }
        vector<string> out;
        for (const auto& held : d->untagged) {
            out.push_back(held);   // the response's string itself, no copy
        }
        co_return out;
    }
}

namespace sgcl::inline v1::net::imap {
    namespace detail {
        void Command::literal(std::string_view s, bool eight) {
            const bool nonsync = plus || (minus && s.size() <= 4096);
            put_literal(text, s, nonsync, eight);
            if (!nonsync) {
                waits.push_back(text.size() - s.size());
            }
        }

        void Command::astring(std::string_view s) {
            switch (form_of(s, utf8, true)) {
                case StringForm::atom: raw(s); break;
                case StringForm::quoted: put_quoted(text, s); break;
                case StringForm::literal: literal(s); break;
            }
        }

        void Command::string(std::string_view s) {
            if (form_of(s, utf8, false) == StringForm::literal) {
                literal(s);
            } else {
                put_quoted(text, s);
            }
        }

        uint64_t request_bound(const sequence_set& uids, uint64_t mailbox) noexcept {
            // "$" names the result a search saved, which the client does
            // not keep: as "*", the mailbox's bound (its ranges, none,
            // counted 0 and refused every answer)
            uint64_t n = 0;
            return !uids.is_saved() && count_numbers(uids, n) ? std::min(n, mailbox) : mailbox;
        }

        std::string sasl_base64(std::string_view s) {
            return std::string(encoding::base64::standard.encode(s).as_string_view());
        }
    }

    async::task<expected<client, io::error>> client::async_connect(string address) noexcept {
        return _co_connect(std::move(address), net::connection(), options());
    }

    async::task<expected<client, io::error>> client::async_connect(string address, options o) noexcept {
        return _co_connect(std::move(address), net::connection(), std::move(o));
    }

    async::task<expected<client, io::error>> client::async_connect(net::connection transport, options o) {
        string address = transport.remote_endpoint().to_string();   // an empty transport: the logic_error at the call, before the task (DESIGN 782)
        return _co_connect(std::move(address), std::move(transport), std::move(o));
    }

    auto client::list(const string& pattern) const -> expected<vector<list_entry>, io::error> {
        return async_list(pattern, list_options()).wait();
    }

    auto client::async_list(string pattern) const -> async::task<expected<vector<list_entry>, io::error>> {
        return _co_list(_held(), std::move(pattern), list_options());
    }

    auto client::create(const string& mailbox, const string& use) const -> expected<void, io::error> {
        return async_create(mailbox, use).wait();
    }

    auto client::async_create(string mailbox, string use) const -> async::task<expected<void, io::error>> {
        return _co_mailbox_command(_held(), string("CREATE"), std::move(mailbox), std::move(use));
    }

    auto client::examine(const string& mailbox) const -> expected<selected, io::error> {
        select_options o;
        o.read_only = true;
        return async_select(mailbox, o).wait();
    }

    auto client::async_examine(string mailbox) const -> async::task<expected<selected, io::error>> {
        select_options o;
        o.read_only = true;
        return _co_select(_held(), std::move(mailbox), std::move(o));
    }

    auto client::append(const string& mailbox, const string& message, const vector<string>& flags,
                                         const optional<time::datetime>& date) const -> expected<uint32_t, io::error> {
        return async_append(mailbox, message, flags, date).wait();
    }

    auto client::async_append(string mailbox, string message, vector<string> flags,
                                                            optional<time::datetime> date) const -> async::task<expected<uint32_t, io::error>> {
        return _co_append(_held(), std::move(mailbox), std::move(message), std::move(flags), std::move(date));
    }

    auto client::quota(const string& mailbox) const -> expected<vector<imap::quota>, io::error> {
        return async_quota(mailbox).wait();
    }

    auto client::async_quota(string mailbox) const -> async::task<expected<vector<imap::quota>, io::error>> {
        return _co_quota(_held(), std::move(mailbox));
    }

    auto client::fetch_unseen(const string& mailbox) const -> expected<vector<message>, io::error> {
        return async_fetch_unseen(mailbox).wait();
    }

    auto client::async_fetch_unseen(string mailbox) const -> async::task<expected<vector<message>, io::error>> {
        return _co_fetch_unseen(_held(), std::move(mailbox));
    }

    auto client::_link_stop(async::stop_token from, async::stop_source to) noexcept -> async::task<void> {
        co_await async::select(from.on_stop([] {}), to.token().on_stop([] {}));
        to.request_stop();
    }
}
