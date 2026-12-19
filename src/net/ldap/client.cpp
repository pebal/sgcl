//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/ldap/client.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/deque.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/error.h>
#include <sgcl/net/ldap/error.h>
#include <sgcl/net/ldap/types.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/tls.h>
#include <src/core/detail/counted_memory.h>

#include <sgcl/net/ldap/client.h>
#include <sgcl/net/url.h>
#include <src/net/detail/secret_text.h>
#include <src/net/detail/url_text.h>
#include <sgcl/async/mutex.h>
#include <sgcl/async/select.h>
#include <src/net/ldap/detail/filter.h>
#include <src/net/ldap/detail/protocol.h>
#include <sgcl/encoding/asn1.h>
#include <sgcl/core/detail/connection_buffer.h>
#include <src/net/connection_state.h>
#include <src/net/ldap/client_state.h>
#include <src/net/detail/lent.h>
#include <src/async/wake_walk.h>
#include <algorithm>
#include <atomic>
#include <mutex>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::net::ldap {
    namespace detail {
        void ldap_let_go_buffer(LdapClientState& s) noexcept {
            if (s.end && !s.reading && !s.handover) {
                sgcl::detail::CountedString().swap(s.buf);
            }
        }

        io::error ldap_ended(LdapClientState& s) {
            std::lock_guard g(s.lock);
            return s.end ? *s.end : io::error(io::errc::closed, "ldap", s.server);
        }

        void ldap_end(LdapClientState& s, io::error e) {
            map<int32_t, tracked_ptr<LdapPending>> waiting;
            deque<tracked_ptr<LdapHeld>> held;
            {
                std::lock_guard g(s.lock);
                if (!s.end) {
                    s.end = e;
                }
                waiting = std::move(s.pending);
                s.pending = map<int32_t, tracked_ptr<LdapPending>>();
                held = std::move(s.held);
                s.held = deque<tracked_ptr<LdapHeld>>();
                s.abandon_after = vector<int32_t>();
                s.binding = false;   // no bind answers any more: nothing waits for one
                ldap_let_go_buffer(s);   // a reader or a StartTLS holding it gives it back as it lets go
            }
            s.closed.store(true);
            // Every waiter woken, then the first error rethrown (DESIGN 1119,
            // 1130): a wake that cannot start the workers (close() on a
            // program thread) has queued its task, and the waiters after it
            // are off the state, so they are woken here or never
            async::detail::WakeWalk walk;
            for (auto& [id, p] : waiting) {
                walk([&p] { p->done.set_value(false); });
            }
            for (auto& h : held) {   // never given a turn: nothing of them sent
                walk([&h] { h->turn.set_value(false); });
            }
            (void)s.conn.close();
            walk.rethrow();
        }

        bool ldap_final(const asn1& op) noexcept {
            if (op.cls() != asn1::tag_class::application) {
                return true;
            }
            uint32_t t = op.tag();
            return t != op::search_entry && t != op::search_reference && t != op::intermediate_response;
        }

        int32_t ldap_next_id(LdapClientState& s) noexcept {
            do {
                s.next_id = s.next_id <= 0 || s.next_id == INT32_MAX ? 1 : s.next_id + 1;
            } while (s.pending.find(s.next_id) != s.pending.end());
            return s.next_id;
        }

        int32_t ldap_register(LdapClientState& s, const tracked_ptr<LdapPending>& p, bool bind, bool handover, tracked_ptr<LdapHeld>& held) {
            std::lock_guard g(s.lock);
            if (s.end || (s.handover && !handover)) {   // StartTLS registers under the handover it took (_co_start_tls)
                p->done.set_value(false);
                return s.end ? LdapEnded : LdapStartingTls;
            }
            // RFC 4511 §4.2.1: "After sending a BindRequest, clients MUST NOT
            // send further LDAP PDUs until receiving the BindResponse." A bind
            // goes out once nothing is in flight (the server would complete or
            // abandon it first) and no AbandonRequest is being written; every
            // call waits while a bind is in flight; and nothing passes a call
            // held before it, so a bind is the next PDU once its turn comes
            // (DESIGN 1055)
            if (!s.held.empty() || s.binding || s.unbinding || (bind && (!s.pending.empty() || s.writing))) {
                held = make_tracked<LdapHeld>();
                held->pending = p;
                held->bind = bind;
                s.held.push_back(held);
                return LdapHeldBack;
            }
            int32_t id = ldap_next_id(s);
            s.pending.insert({id, p});
            s.binding = bind;
            return id;
        }

        void ldap_admit(LdapClientState& s, vector<tracked_ptr<LdapHeld>>& woken) {
            while (!s.held.empty() && !s.binding && !s.unbinding) {
                const tracked_ptr<LdapHeld>& h = s.held.front();
                if (!h->pending) {
                    // an UnbindRequest (RFC 4511 §4.3), the session's last PDU: the
                    // calls behind it stay held, never sent, until its ldap_end
                    // answers them closed (DESIGN 1055); after the AbandonRequests
                    // being written
                    if (s.writing) {
                        break;
                    }
                    s.unbinding = true;
                    h->id = ldap_next_id(s);
                } else {
                    if (h->bind && (!s.pending.empty() || s.writing)) {
                        break;
                    }
                    h->id = ldap_next_id(s);
                    s.pending.insert({h->id, h->pending});
                    s.binding = h->bind;
                }
                h->admitted = true;
                woken.push_back(h);
                s.held.pop_front();
            }
        }

        void ldap_wake(vector<tracked_ptr<LdapHeld>>& woken) {
            for (auto& h : woken) {
                h->turn.set_value(true);
            }
            woken.clear();
        }

        // The bytes lent to the write: the caller awaits it
        async::task<expected<void, io::error>> ldap_write(tracked_ptr<LdapClientState> s, span<const byte> bytes) noexcept {
            if (s->closed.load()) {
                co_return unexpected(ldap_ended(*s));
            }
            auto guard = co_await s->write_lock.scoped_lock();
            if (s->timeout > duration::zero()) {
                s->conn.set_write_deadline(sgcl::clock::now() + s->timeout);
            }
            auto st = net::detail::ConnectionAccess::impl(s->conn).start_lent_write(bytes);
            expected<size_t, io::error> w = std::move(st.done);
            if (st.rest) {
                w = co_await std::move(*st.rest);
            }
            if (!w) {
                co_return net::detail::fail(w);
            }
            co_return expected<void, io::error>();
        }

        // An AbandonRequest (RFC 4511 §4.11) under message id `id`, naming the operation `of`
        static vector<byte> ldap_abandon(int32_t id, int32_t of) {
            asn1 which = asn1::integer(of);
            auto c = which.content();
            return ldap_message(id, ldap_prim(asn1::tag_class::application, op::abandon_request, std::string_view(reinterpret_cast<const char*>(c.data()), c.size())));
        }

        // The BindResponse in (RFC 4511 §4.2.1): the AbandonRequests of the
        // operations given up meanwhile go out, and the calls held behind
        // the bind, a bind among them once those are written (DESIGN 1055)
        static async::task<> ldap_after_bind(tracked_ptr<LdapClientState> s) noexcept {
            vector<tracked_ptr<LdapHeld>> woken;
            vector<byte> abandons;
            {
                std::lock_guard g(s->lock);
                s->binding = false;
                if (!s->end) {
                    for (int32_t of : s->abandon_after) {
                        const vector<byte> one = ldap_abandon(ldap_next_id(*s), of);
                        abandons.insert(abandons.end(), one.begin(), one.end());
                    }
                }
                s->abandon_after = vector<int32_t>();
                if (!abandons.empty()) {
                    ++s->writing;
                }
                ldap_admit(*s, woken);
            }
            ldap_wake(woken);
            if (!abandons.empty()) {
                (void)co_await ldap_write(s, span<const byte>(abandons.data(), abandons.size()));
                {
                    std::lock_guard g(s->lock);
                    --s->writing;
                    ldap_admit(*s, woken);
                }
                ldap_wake(woken);
            }
        }

        void ldap_pass_reading(const tracked_ptr<LdapClientState>& s) {
            {
                std::lock_guard g(s->lock);
                if (s->reading || s->handover || s->end || s->pending.empty()) {
                    return;
                }
                s->reading = true;
            }
            async::go(ldap_read_task(s));
        }

        async::task<expected<tracked_ptr<LdapPending>, io::error>> ldap_exchange(tracked_ptr<LdapClientState> s, asn1 operation, vector<asn1> controls,
                                                                                      bool handover, size_t cap, size_t byte_cap, crypto::secret_bytes secret) noexcept {
            tracked_ptr<LdapPending> own;
            int32_t id = 0;
            time_point deadline;
            bool lead = !operation && secret.empty();   // the reader task: s->reading set by ldap_pass_reading
            // a BindRequest (every bind is one message, sent from wiping storage): it cannot be abandoned
            const bool bind = operation ? operation.tag() == op::bind_request : !secret.empty();
            if (operation || !secret.empty()) {
                own = make_tracked<LdapPending>();
                own->cap = cap;
                own->byte_cap = byte_cap;
                own->single = !operation || ldap_single(operation.tag());   // no operation: a bind's request in wiping storage
                own->keep_none = operation && operation.tag() == op::extended_request;
                deadline = s->timeout > duration::zero() ? sgcl::clock::now() + s->timeout : time_point();   // from the call, a held one's too
                tracked_ptr<LdapHeld> held;
                id = ldap_register(*s, own, bind, handover, held);
                if (id == LdapHeldBack) {
                    // held back (DESIGN 1055): its turn waited for, its timeout running
                    bool expired = false;
                    if (s->timeout > duration::zero()) {
                        co_await async::select(held->turn.on_done([] {}), async::timeout(deadline - sgcl::clock::now(), [&] { expired = true; }));
                    } else {
                        (void)co_await held->turn;
                    }
                    if (held->turn.done() && !held->turn.result()) {   // the session ended meanwhile
                        co_return unexpected(ldap_ended(*s));
                    }
                    if (expired || !held->turn.done()) {
                        // its timeout before its turn, nothing of it sent: off the list,
                        // or out of pending where its turn came at the same time
                        const error_code timed_out(ETIMEDOUT, std::system_category());
                        if (bind) {
                            // as a bind at its timeout (below), the session ends with it
                            // (DESIGN 1055: its timeout runs from the call)
                            io::error e(timed_out, "ldap bind", s->server);
                            ldap_end(*s, e);
                            co_return unexpected(ldap_ended(*s));
                        }
                        vector<tracked_ptr<LdapHeld>> woken;
                        bool ended;
                        {
                            std::lock_guard g(s->lock);
                            ended = bool(s->end);
                            if (held->admitted) {
                                s->pending.erase(held->id);
                            } else if (auto at = std::find(s->held.begin(), s->held.end(), held); at != s->held.end()) {
                                s->held.erase(at);
                            }
                            ldap_admit(*s, woken);
                        }
                        ldap_wake(woken);
                        if (ended) {
                            co_return unexpected(ldap_ended(*s));
                        }
                        co_return unexpected(io::error(timed_out, "ldap", s->server));
                    }
                    id = held->id;
                }
                if (id <= 0) {
                    co_return unexpected(id == LdapStartingTls ? ldap_error(result{1, string(), string("StartTLS in progress"), {}}, "ldap") : ldap_ended(*s));
                }
                // the request written here when the lock is free and the socket
                // takes it (net's start_write, no frame), by ldap_write otherwise
                // a bind's message in wiping storage, its request's bytes
                // zeroed as it is made; both dropped once written
                vector<byte> plain;
                crypto::secret_bytes message;
                if (secret.empty()) {
                    plain = ldap_message(id, operation, controls);
                } else {
                    message = ldap_secret_message(id, secret.as_span());
                    secret = crypto::secret_bytes();
                }
                const span<const byte> bytes = !message.empty() ? span<const byte>(message) : span<const byte>(plain.data(), plain.size());
                expected<void, io::error> written;
                if (!s->closed.load() && s->write_lock.try_lock()) {
                    if (s->timeout > duration::zero()) {
                        s->conn.set_write_deadline(deadline);
                    }
                    auto st = net::detail::ConnectionAccess::impl(s->conn).start_lent_write(bytes);
                    expected<size_t, io::error> w = std::move(st.done);
                    if (st.rest) {
                        w = co_await std::move(*st.rest);
                    }
                    s->write_lock.unlock();
                    if (!w) {
                        written = net::detail::fail(w);
                    }
                } else {
                    written = co_await ldap_write(s, bytes);
                }
                message = crypto::secret_bytes();   // written: the request leaves the frame (zeroed)
                plain = vector<byte>();
                if (!written) {
                    ldap_end(*s, written.error());
                    co_return unexpected(written.error());
                }
                std::lock_guard g(s->lock);
                if (!own->done.done() && !s->reading) {
                    s->reading = lead = true;
                }
            }
            bool late = false;
            if (lead) {
                io::error end(io::errc::closed, "ldap", s->server);
                auto& impl = net::detail::ConnectionAccess::impl(s->conn);
                s->conn.set_read_deadline(deadline);
                sgcl::detail::CountedString& buf = s->buf;
                size_t at = 0;
                LdapPump outcome = LdapPump::ended;
                vector<tracked_ptr<LdapHeld>> woken;   // calls held back whose turn an operation's end gave (DESIGN 1055)
                for (;;) {
                    size_t total = 0;
                    int f = ldap_frame(std::string_view(buf).substr(at), total);
                    if (f < 0 || (f > 0 && total > LdapMessageCap)) {
                        end = ldap_error(errc::malformed, "ldap", string("a message that is no BER element"));
                        break;
                    }
                    if (f == 0 || buf.size() - at < total) {
                        sgcl::detail::consume_buffer(buf, at);   // read out: the room past BufferKeep given back
                        at = 0;
                        if (!own) {
                            std::lock_guard g(s->lock);
                            if (s->pending.empty()) {
                                s->reading = false;   // an operation that starts now reads itself
                                ldap_let_go_buffer(*s);
                                co_return expected<tracked_ptr<LdapPending>, io::error>(tracked_ptr<LdapPending>());
                            }
                        }
                        expected<size_t, io::error> r = size_t(0);
                        for (;;) {   // the bytes there now without a wait (net's try_read), the readiness waited for
                            bool slow = false;
                            auto t = impl.try_read(span<byte>(s->block->data(), s->block->size()), slow);
                            if (slow) {
                                r = co_await net::detail::async_lent_read(s->conn, span<byte>(s->block->data(), s->block->size()));
                                break;
                            }
                            if (!t) {
                                r = net::detail::fail(t);
                                break;
                            }
                            if (*t) {
                                r = **t;
                                break;
                            }
                            if (auto ready = co_await impl.raw_readable(); !ready) {
                                r = net::detail::fail(ready);
                                break;
                            }
                        }
                        if (!r && own && r.error().is_timeout() && !s->closed.load()) {
                            std::lock_guard g(s->lock);
                            s->reading = false;
                            ldap_let_go_buffer(*s);
                            outcome = LdapPump::timeout;
                            break;
                        }
                        if (!r) {
                            end = r.error();
                            break;
                        }
                        if (*r == 0) {
                            end = io::error(io::errc::unexpected_eof, "ldap", s->server);
                            break;
                        }
                        buf.append(reinterpret_cast<const char*>(s->block->data()), *r);
                        continue;
                    }
                    const uint8_t* m0 = reinterpret_cast<const uint8_t*>(buf.data() + at);
                    if (!ldap_definite(m0, total)) {
                        end = ldap_error(errc::malformed, "ldap", string("an LDAPMessage of an indefinite length or an element past its parent"));
                        break;
                    }
                    vector<byte> bytes(reinterpret_cast<const byte*>(m0), reinterpret_cast<const byte*>(m0) + total);
                    at += total;
                    auto m = asn1::parse(bytes, asn1::ber);
                    if (!m || !m->is(asn1::type::sequence) || m->size() < 2) {
                        end = ldap_error(errc::malformed, "ldap", string("an LDAPMessage that does not read"));
                        break;
                    }
                    auto id = (*m)[0].as_int();
                    asn1 operation = (*m)[1];
                    if (!id || operation.cls() != asn1::tag_class::application) {
                        end = ldap_error(errc::malformed, "ldap", string("an LDAPMessage that does not read"));
                        break;
                    }
                    vector<asn1> controls;
                    if (m->size() > 2 && (*m)[2].is_context(0)) {
                        for (auto c : (*m)[2]) {
                            controls.push_back(c);
                        }
                    }
                    if (*id == 0) {
                        // an unsolicited notification: the Notice of Disconnection ends the session
                        if (operation.tag() == op::extended_response) {
                            result r;
                            ldap_read_result(operation, r);
                            end = ldap_error(r.code ? r : result{52, string(), string("notice of disconnection"), {}}, "ldap");
                            break;
                        }
                        continue;
                    }
                    tracked_ptr<LdapPending> p;
                    bool last = ldap_final(operation);
                    bool refused = false;
                    {
                        std::lock_guard g(s->lock);
                        auto it = s->pending.find(int32_t(*id));
                        if (it != s->pending.end()) {   // an id no longer waited for (a timeout, an abandon): dropped
                            p = it->second;
                            if (last) {
                                p->messages.push_back(operation);
                                p->controls.push_back(controls);
                            } else if (p->single) {
                                refused = true;   // a second message to an operation answered by one: nothing kept (DESIGN 1017)
                            } else if ((!p->cap || p->count < p->cap) && (!p->byte_cap || total <= p->byte_cap - p->bytes)) {
                                ++p->count;
                                p->bytes += total;
                                if (!p->keep_none) {
                                    p->messages.push_back(operation);
                                    p->controls.push_back(controls);
                                }
                            } else {
                                // past a search's max_entries or max_bytes: dropped, the search truncated (net-msg 27);
                                // past an extended operation's bound: it ends here (DESIGN 1017)
                                p->overflow = true;
                                last = p->keep_none;
                            }
                            if (last) {
                                s->pending.erase(it);
                                if (!s->held.empty()) {
                                    ldap_admit(*s, woken);
                                }
                            }
                        }
                    }
                    if (!woken.empty()) {
                        ldap_wake(woken);
                    }
                    if (refused) {
                        end = ldap_error(errc::malformed, "ldap", string("an entry, a reference or an intermediate response to an operation answered by one message"));
                        break;
                    }
                    if (p && last) {
                        if (p == own) {
                            sgcl::detail::consume_buffer(buf, at);
                            std::lock_guard g(s->lock);
                            s->reading = false;
                            ldap_let_go_buffer(*s);
                            p->done.set_value(true);
                            outcome = LdapPump::done;
                            break;
                        }
                        p->done.set_value(true);
                    }
                }
                if (outcome == LdapPump::ended) {
                    {
                        std::lock_guard g(s->lock);
                        s->reading = false;
                    }
                    ldap_end(*s, end);   // the buffer given back there (ldap_let_go_buffer)
                }

                if (!own) {
                    co_return expected<tracked_ptr<LdapPending>, io::error>(tracked_ptr<LdapPending>());
                }
                if (!handover) {
                    ldap_pass_reading(s);
                }
                late = outcome == LdapPump::timeout;
            } else if (!own->done.done()) {
                // someone reads: the last message waited for
                if (s->timeout > duration::zero()) {
                    co_await async::select(own->done.on_done([] {}), async::timeout(deadline - sgcl::clock::now(), [&] { late = true; }));
                } else {
                    (void)co_await own->done;
                }
            }
            // cut: answered by the reader past an extended operation's bound, no last message kept
            // (whatever the timeout did meanwhile: nothing below may read its messages)
            const bool cut = own->done.done() && own->done.result() && own->keep_none && own->overflow;
            if ((late && !own->done.done()) || cut) {
                if (handover || bind) {
                    {   // never a cut one, which the reader took off already
                        std::lock_guard g(s->lock);
                        s->pending.erase(id);
                    }
                    // StartTLS or a bind leaving its wait before its response (past the bound, StartTLS
                    // alone; or the timeout: the wait's early ends that would leave the session open,
                    // close() and the connection's end ending it anyway; no call taking a stop token here):
                    // "Abandon, Bind, Unbind, and StartTLS operations cannot be abandoned." (RFC 4511
                    // §4.11); "The client MUST NOT send any LDAP PDUs at this LDAP message layer following
                    // this request until it receives a StartTLS Extended response" (§4.14.1); "After
                    // sending a BindRequest, clients MUST NOT send further LDAP PDUs until receiving the
                    // BindResponse." (§4.2.1): no AbandonRequest; the session, its layer (StartTLS) or its
                    // authorization state (a bind) unknown, ends with that end's error, every later call
                    // answering it, never a later request in the clear (DESIGN 1017)
                    const error_code timed_out(ETIMEDOUT, std::system_category());
                    io::error e = cut        ? ldap_error(errc::limit_exceeded, "ldap start_tls", string("more intermediate responses than StartTLS takes"))
                                  : handover ? io::error(timed_out, "ldap start_tls", s->server)
                                             : io::error(timed_out, "ldap bind", s->server);
                    ldap_end(*s, e);
                    co_return unexpected(std::move(e));
                }
                // AbandonRequest (RFC 4511 §4.11): the server may stop the operation
                // (its later messages, under an id no longer waited for, dropped).
                // The operation ends here: a bind held behind it goes now, and while
                // a bind is in flight the AbandonRequest waits for its BindResponse
                // (§4.2.1; DESIGN 1055); one written now holds back a bind until it
                // is out
                vector<tracked_ptr<LdapHeld>> woken;
                int32_t abandon_id = 0;
                {
                    std::lock_guard g(s->lock);
                    if (!cut) {   // a cut one the reader took off already
                        s->pending.erase(id);
                    }
                    ldap_admit(*s, woken);
                    if (s->binding) {
                        s->abandon_after.push_back(id);
                    } else if (!s->end && !s->unbinding) {   // after an UnbindRequest nothing more (RFC 4511 §4.3)
                        ++s->writing;
                        abandon_id = ldap_next_id(*s);
                    }
                }
                ldap_wake(woken);
                if (abandon_id) {
                    const vector<byte> abandon = ldap_abandon(abandon_id, id);
                    (void)co_await ldap_write(s, span<const byte>(abandon.data(), abandon.size()));
                    {
                        std::lock_guard g(s->lock);
                        --s->writing;
                        ldap_admit(*s, woken);
                    }
                    ldap_wake(woken);
                }
                if (cut) {   // past an extended operation's intermediate responses (DESIGN 1017)
                    co_return unexpected(ldap_error(errc::limit_exceeded, "ldap", string("more intermediate responses than an extended operation takes")));
                }
                co_return unexpected(io::error(error_code(ETIMEDOUT, std::system_category()), "ldap", s->server));
            }
            // The answer read only once it is in, never waited for here (a
            // worker's thread). Every branch above has it in but one: the
            // reader whose read ended while another ldap_end (close(),
            // unbind, a failed write, on another thread) had taken the
            // waiting operations, this one among them, and not answered
            // them yet; its answer can only be false then, the end kept in
            // s->end before the taking (DESIGN 936)
            if (!own->done.done() || !own->done.result()) {
                co_return unexpected(ldap_ended(*s));
            }
            if (bind) {
                co_await ldap_after_bind(s);
            }
            co_return own;
        }

        expected<result, io::error> ldap_outcome(const LdapPending& p, uint32_t want, const char* op, bool compare) {
            const asn1& last = p.messages[p.messages.size() - 1];
            result r;
            if (last.tag() != want || !ldap_read_result(last, r)) {
                return unexpected(ldap_error(errc::malformed, string::concat("ldap ", op), string("an unexpected response")));
            }
            if (r.code != 0 && !(compare && (r.code == 5 || r.code == 6)) && !(want == op::bind_response && r.code == 14)) {
                return unexpected(ldap_error(r, string::concat("ldap ", op)));
            }
            return r;
        }
    }

    auto client::async_bind(string dn, crypto::secret_text password) const -> async::task<expected<void, io::error>> {
        const tracked_ptr<detail::LdapClientState>& st = _state();   // an empty handle: logic_error here
        if (!dn.empty() && password.empty()) {
            // an unauthenticated bind (RFC 4513 §5.1.2): a server takes it as anonymous, a program
            // that forgot the password would go on unnoticed
            return _co_fail(detail::ldap_error(result{49, string(), string("a DN without a password (an unauthenticated bind)"), {}}, "ldap bind"));
        }
        if (dn.empty() && !password.empty()) {
            // a password without a DN: not the anonymous bind of RFC 4513 §5.1.1 (both empty),
            // yet some servers take it as one, and a program whose DN came out empty would seem
            // authenticated (net-msg 24)
            return _co_fail(detail::ldap_error(result{49, string(), string("a password without a DN (an anonymous bind)"), {}}, "ldap bind"));
        }
        // the request in wiping storage sized once; the password's own
        // storage zeroed when this returns (RULES 3.17)
        return _co_bind(st, detail::ldap_bind_simple(dn.as_string_view(), password.as_string_view()), "bind");
    }

    auto client::async_bind_plain(string user, crypto::secret_text password, string authz) const -> async::task<expected<void, io::error>> {
        const tracked_ptr<detail::LdapClientState>& st = _state();   // an empty handle: logic_error here
        // the PLAIN message (RFC 4616 §2) in wiping storage of this call; the
        // password and the message are zeroed when it returns, the request's
        // bytes being the one copy left
        const std::string_view nul("\0", 1);
        crypto::secret_text cred = net::detail::secret_concat({authz.as_string_view(), nul, user.as_string_view(), nul, password.as_string_view()});
        return _co_bind(st, detail::ldap_bind_sasl("PLAIN", cred.as_string_view(), true), "bind");
    }

    auto client::async_bind_external(string authz) const -> async::task<expected<void, io::error>> {
        const tracked_ptr<detail::LdapClientState>& st = _state();   // an empty handle: logic_error here
        return _co_bind(st, detail::ldap_bind_sasl("EXTERNAL", authz.as_string_view(), !authz.empty()), "bind");
    }

    auto client::async_search(string base, string filter, vector<string> attributes) const -> async::task<expected<search_result, io::error>> {
        const tracked_ptr<detail::LdapClientState>& st = _state();   // an empty handle: logic_error here
        search_request r;
        r.base = std::move(base);
        r.filter = std::move(filter);
        r.attributes = std::move(attributes);
        return _co_search(st, std::move(r));
    }

    auto client::async_modify(string dn, vector<modification> changes) const -> async::task<expected<void, io::error>> {
        const tracked_ptr<detail::LdapClientState>& st = _state();   // an empty handle: logic_error here
        vector<detail::asn1> list;
        for (auto& c : changes) {
            vector<detail::asn1> vals;
            for (auto& v : c.values) {
                vals.push_back(detail::ldap_str(v.as_string_view()));
            }
            list.push_back(detail::asn1::sequence({detail::asn1::enumerated(int(c.op)),
                                                   detail::asn1::sequence({detail::ldap_str(c.attribute.as_string_view()),
                                                                           detail::ldap_cons(detail::asn1::tag_class::universal, 17, vals)})}));
        }
        return _co_simple(st, detail::ldap_app(detail::op::modify_request, vector<detail::asn1>{detail::ldap_str(dn.as_string_view()), detail::asn1::sequence(list)}),
                          detail::op::modify_response, "modify");
    }

    auto client::async_rename(string dn, string new_rdn, bool delete_old_rdn, string new_superior) const -> async::task<expected<void, io::error>> {
        const tracked_ptr<detail::LdapClientState>& st = _state();   // an empty handle: logic_error here
        vector<detail::asn1> parts{detail::ldap_str(dn.as_string_view()), detail::ldap_str(new_rdn.as_string_view()), detail::asn1::boolean(delete_old_rdn)};
        if (!new_superior.empty()) {
            parts.push_back(detail::ldap_prim(detail::asn1::tag_class::context_specific, 0, new_superior.as_string_view()));
        }
        return _co_simple(st, detail::ldap_app(detail::op::moddn_request, parts), detail::op::moddn_response, "rename");
    }

    auto client::close() const -> expected<void, io::error> {
        const tracked_ptr<detail::LdapClientState>& st = _state();   // an empty handle: logic_error here
        auto r = st->conn.close();
        detail::ldap_end(*st, io::error(io::errc::closed, "ldap", st->server));
        return r;
    }

    bool client::is_tls() const {
        const tracked_ptr<detail::LdapClientState>& st = _state();   // an empty handle: logic_error here
        return st->tls;
    }

    async::task<expected<client, io::error>> client::_co_connect(string url, net::connection transport, options o) noexcept {
        using namespace detail;
        // rules-lint: ok the program's DN, held for the call it awaits
        std::string host, dn;
        crypto::secret_text password;   // the URL's, for the bind below; zeroed when this call ends
        uint16_t port = 389;
        bool implicit = o.security == security::tls;
        if (!transport) {
            std::string_view u = url.as_string_view();
            if (u.find("://") != std::string_view::npos) {
                // a URL: its scheme, case-insensitive (RFC 3986 3.1), ldap or
                // ldaps; any other refused before a dial (DESIGN 1017)
                auto parsed = net::url::parse(url);
                if (!parsed) {
                    co_return unexpected(net::detail::net_error(net::errc::invalid_url, "ldap", net::detail::unparsed_url_in_message(url)));
                }
                const string scheme = parsed->scheme();
                const bool ldaps = ldap_iequal(scheme.as_string_view(), "ldaps");
                if (!ldaps && !ldap_iequal(scheme.as_string_view(), "ldap")) {
                    co_return unexpected(net::detail::net_error(net::errc::unsupported_scheme, "ldap", net::detail::url_in_message(*parsed)));
                }
                if (parsed->hostname().empty()) {
                    co_return unexpected(net::detail::net_error(net::errc::invalid_url, "ldap", net::detail::url_in_message(*parsed)));
                }
                implicit |= ldaps && o.security == security::automatic;
                host = std::string(parsed->hostname().as_string_view());
                if (parsed->host_address() && parsed->host_address()->is_v6()) {
                    host = "[" + host + "]";
                }
                port = parsed->port() ? *parsed->port() : (implicit ? 636 : 389);
                dn = net::detail::url_unescape(parsed->username().as_string_view());
                password = net::detail::url_password_secret(parsed->password().as_string_view());
            } else if (u.find('@') != std::string_view::npos) {
                // "host[:port]" has no userinfo: a text with one is no address
                // (and never dialed, its credentials put into a dial's error)
                co_return unexpected(net::detail::net_error(net::errc::invalid_address, "ldap", net::detail::url_in_message(url)));
            } else {
                size_t colon = u.rfind(':');
                bool v6 = !u.empty() && u.front() == '[';
                if (colon != std::string_view::npos && ((v6 && u.find(']') < colon) || (!v6 && u.find(':') == colon))) {
                    host = std::string(u.substr(0, colon));
                    int p = 0;
                    for (char c : u.substr(colon + 1)) {
                        p = c >= '0' && c <= '9' && p < 65536 ? p * 10 + (c - '0') : 70000;
                    }
                    if (p == 0 || p > 65535) {
                        co_return unexpected(net::detail::net_error(net::errc::invalid_address, "ldap", net::detail::url_in_message(url)));
                    }
                    port = uint16_t(p);
                } else {
                    host = std::string(u);
                    port = implicit ? 636 : 389;
                }
                implicit |= port == 636 && o.security == security::automatic;
                // a host is never cut where the system would read it (a NUL)
                // nor runs into a path: a control byte, a space, '/', '?', '#'
                // or '\\' makes the text no address, never dialed (DESIGN 1017, 1040)
                for (char ch : host) {
                    if (uint8_t(ch) <= 0x20 || ch == '/' || ch == '?' || ch == '#' || ch == '\\') {
                        co_return unexpected(net::detail::net_error(net::errc::invalid_address, "ldap", net::detail::url_in_message(url)));
                    }
                }
            }
            if (host.empty()) {
                co_return unexpected(net::detail::net_error(net::errc::invalid_address, "ldap", net::detail::url_in_message(url)));
            }
            async::stop_source dial_stop;
            if (o.timeout > duration::zero()) {
                dial_stop.stop_after(o.timeout);
            }
            if (o.stop.stop_possible()) {
                async::go(_link_stop(o.stop, dial_stop));
            }
            auto t = co_await net::tcp::async_connect(string(host + ":" + std::to_string(port)), dial_stop.token());
            dial_stop.request_stop();
            if (!t) {
                co_return unexpected(t.error());
            }
            transport = *t;
        }
        tracked_ptr s = make_tracked<LdapClientState>();
        s->server = transport.remote_endpoint().to_string();
        s->timeout = o.timeout;
        net::tls::config tls = o.tls;
        if (tls.server_name.empty()) {
            std::string bare = host.size() > 2 && host.front() == '[' ? host.substr(1, host.size() - 2) : host;
            tls.server_name = string(bare);
        }
        if (o.timeout > duration::zero()) {
            tls.handshake_timeout = o.timeout;
        }
        if (implicit) {
            auto tt = co_await net::tls::async_client(transport, tls);
            if (!tt) {
                (void)transport.close();
                co_return unexpected(tt.error());
            }
            transport = *tt;
            s->tls = true;
        }
        s->conn = transport;
        client c(s);
        if (!s->tls && (o.security == security::starttls || o.security == security::automatic)) {
            if (auto st = co_await _co_start_tls(s, tls); !st) {
                (void)c.close();
                co_return unexpected(st.error());
            }
        }
        if (!dn.empty() || !password.empty()) {
            if (auto b = co_await c.async_bind(string(dn), std::move(password)); !b) {
                (void)c.close();
                co_return unexpected(b.error());
            }
        }
        co_return c;
    }

    auto client::_co_bind(tracked_ptr<detail::LdapClientState> s, crypto::secret_bytes request, const char* op) noexcept -> async::task<expected<void, io::error>> {
        // the request moved on: this frame keeps none of it (a move wipes
        // the inline bytes it leaves), the exchange zeroes it once written
        auto p = co_await detail::ldap_exchange(s, detail::asn1(), {}, false, 0, 0, std::move(request));
        if (!p) {
            co_return unexpected(p.error());
        }
        auto r = detail::ldap_outcome(**p, detail::op::bind_response, op);
        if (!r) {
            co_return unexpected(r.error());
        }
        if (r->code == 14) {
            co_return unexpected(detail::ldap_error(*r, string::concat("ldap ", op)));   // a SASL step this client does not take
        }
        co_return expected<void, io::error>();
    }

    auto client::_co_simple(tracked_ptr<detail::LdapClientState> s, detail::asn1 request, uint32_t response, const char* op) noexcept -> async::task<expected<void, io::error>> {
        auto p = co_await detail::ldap_exchange(s, request, {});
        if (!p) {
            co_return unexpected(p.error());
        }
        auto r = detail::ldap_outcome(**p, response, op);
        if (!r) {
            co_return unexpected(r.error());
        }
        co_return expected<void, io::error>();
    }

    auto client::_co_compare(tracked_ptr<detail::LdapClientState> s, string dn, string attribute, string value) noexcept -> async::task<expected<bool, io::error>> {
        using namespace detail;
        auto p = co_await ldap_exchange(s, ldap_app(op::compare_request, vector<asn1>{ldap_str(dn.as_string_view()), asn1::sequence({ldap_str(attribute.as_string_view()), ldap_str(value.as_string_view())})}), {});
        if (!p) {
            co_return unexpected(p.error());
        }
        auto r = ldap_outcome(**p, op::compare_response, "compare", true);
        if (!r) {
            co_return unexpected(r.error());
        }
        co_return r->code == 6;
    }

    auto client::_co_extended(tracked_ptr<detail::LdapClientState> s, string oid, vector<byte> value, const char* op,
                                                                                     bool handover) noexcept -> async::task<expected<pair<string, vector<byte>>, io::error>> {
        using namespace detail;
        vector<asn1> parts{ldap_prim(asn1::tag_class::context_specific, 0, oid.as_string_view())};
        if (!value.empty()) {
            parts.push_back(ldap_prim(asn1::tag_class::context_specific, 1, std::string_view(reinterpret_cast<const char*>(value.data()), value.size())));
        }
        auto p = co_await ldap_exchange(s, ldap_app(op::extended_request, parts), {}, handover, LdapIntermediateCap, LdapIntermediateByteCap);
        if (!p) {
            co_return unexpected(p.error());
        }
        auto r = ldap_outcome(**p, op::extended_response, op);
        if (!r) {
            co_return unexpected(r.error());
        }
        const asn1& last = (*p)->messages[(*p)->messages.size() - 1];
        pair<string, vector<byte>> out;
        for (auto e : last) {
            if (e.is_context(10)) {
                auto c = e.content();
                out.first = string(std::string_view(reinterpret_cast<const char*>(c.data()), c.size()));
            } else if (e.is_context(11)) {
                auto c = e.content();
                out.second = vector<byte>(c.begin(), c.end());
            }
        }
        co_return out;
    }

    auto client::_co_who_am_i(tracked_ptr<detail::LdapClientState> s) noexcept -> async::task<expected<string, io::error>> {
        auto r = co_await _co_extended(s, string(detail::OidWhoAmI), vector<byte>(), "who_am_i");
        if (!r) {
            co_return unexpected(r.error());
        }
        co_return string(std::string_view(reinterpret_cast<const char*>(r->second.data()), r->second.size()));
    }

    auto client::_co_start_tls(tracked_ptr<detail::LdapClientState> s, net::tls::config c) noexcept -> async::task<expected<void, io::error>> {
        using namespace detail;
        if (s->tls) {
            co_return unexpected(ldap_error(result{1, string(), string("TLS already in place"), {}}, "ldap start_tls"));
        }
        {
            // the check and the claim of the connection under one hold of the
            // lock: from the claim every other call is refused ("StartTLS in
            // progress"), so none registers before StartTLS and leads the read
            // past its response (DESIGN 1055; on d74d41f7f two holds)
            std::lock_guard g(s->lock);
            if (s->end) {
                co_return unexpected(*s->end);
            }
            if (!s->pending.empty() || s->reading || s->handover || s->binding || s->unbinding || s->writing || !s->held.empty()) {
                co_return unexpected(ldap_error(result{1, string(), string("operations in flight"), {}}, "ldap start_tls"));
            }
            s->handover = true;
        }
        // the exchange reads for itself and stops after the response:
        // what came past it is in s->buf, the connection StartTLS's
        auto r = co_await _co_extended(s, string(OidStartTls), vector<byte>(), "start_tls", true);
        auto release = [&] {
            std::lock_guard g(s->lock);
            s->handover = false;
            ldap_let_go_buffer(*s);   // an end that came during the handover
        };
        if (!r) {
            release();
            ldap_pass_reading(s);
            co_return unexpected(r.error());
        }
        if (!s->buf.empty()) {
            release();
            ldap_end(*s, ldap_error(errc::malformed, "ldap start_tls", string("data after the response")));
            co_return unexpected(ldap_ended(*s));
        }
        if (c.server_name.empty()) {
            c.server_name = string(s->server.as_string_view().substr(0, s->server.as_string_view().rfind(':')));
        }
        s->conn.set_deadline(time_point());
        auto t = co_await net::tls::async_client(s->conn, c);
        if (!t) {
            release();
            ldap_end(*s, t.error());
            co_return unexpected(t.error());
        }
        s->conn = *t;
        s->tls = true;
        release();
        co_return expected<void, io::error>();
    }

    auto client::_co_search(tracked_ptr<detail::LdapClientState> s, search_request q) noexcept -> async::task<expected<search_result, io::error>> {
        using namespace detail;
        asn1 filter = ldap_filter(q.filter.as_string_view());
        if (!filter) {
            co_return unexpected(ldap_error(errc::invalid_filter, "ldap search", q.filter));
        }
        vector<asn1> attrs;
        for (auto& a : q.attributes) {
            attrs.push_back(ldap_str(a.as_string_view()));
        }
        // one search without pages: its size limit max_entries at most, so that the
        // server stops there (its result 4 the result's truncated)
        size_t size_limit = q.size_limit;
        if (!q.page_size && q.max_entries && (size_limit == 0 || size_limit > q.max_entries)) {
            size_limit = q.max_entries;
        }
        if (size_limit > size_t(INT32_MAX)) {
            size_limit = 0;   // past RFC 4511's maxInt: no limit asked of the server (the client's cap stays)
        }
        asn1 request = ldap_app(op::search_request,
                                vector<asn1>{ldap_str(q.base.as_string_view()), asn1::enumerated(int(q.scope)), asn1::enumerated(int(q.deref)),
                                             asn1::integer(int64_t(size_limit)), asn1::integer(int64_t(q.time_limit.milliseconds() / 1000)),
                                             asn1::boolean(q.types_only), filter, asn1::sequence(attrs)});
        search_result out;
        // the server's paging cookie and the page before's count and DNs,
        // across the next page's exchange: counted (RULES 3.6 e, DESIGN 1433)
        sgcl::detail::CountedString cookie;
        size_t kept = 0;       // the entries and references kept, for max_entries
        size_t kept_bytes = 0; // their messages' bytes, for max_bytes
        size_t empty = 0;      // pages in a row that brought nothing
        size_t pages = 0;      // pages asked for (LdapMaxPages)
        sgcl::detail::CountedString last_page; // the count, first and last DN of the page before: a cookie repeated with the same page ends the search
        bool abandon = false;  // stopped before the last page: the server's paged search ended by the client
        for (;;) {
            size_t cap = 0;
            if (q.max_entries) {
                if (kept >= q.max_entries) {   // a further page past max_entries: not asked for
                    out.truncated = true;
                    abandon = true;
                    break;
                }
                cap = q.max_entries - kept;
            }
            size_t byte_cap = 0;
            if (q.max_bytes) {
                if (kept_bytes >= q.max_bytes) {   // a further page past max_bytes: not asked for
                    out.truncated = true;
                    abandon = true;
                    break;
                }
                byte_cap = q.max_bytes - kept_bytes;
            }
            vector<asn1> controls;
            if (q.page_size) {
                controls.push_back(ldap_control(OidPagedResults, false, asn1::sequence({asn1::integer(q.page_size), ldap_str(std::string_view(cookie))})));
            }
            auto p = co_await ldap_exchange(s, request, controls, false, cap, byte_cap);
            if (!p) {
                co_return unexpected(p.error());
            }
            auto& msgs = (*p)->messages;
            kept += msgs.size() - 1;
            kept_bytes += (*p)->bytes;
            const size_t page_from = out.entries.size();
            for (size_t i = 0; i + 1 < msgs.size(); ++i) {
                if (msgs[i].tag() == op::search_entry) {
                    entry e;
                    if (!ldap_read_entry(msgs[i], e)) {
                        co_return unexpected(ldap_error(errc::malformed, "ldap search", string("an entry that does not read")));
                    }
                    out.entries.push_back(std::move(e));
                } else if (msgs[i].tag() == op::search_reference) {
                    for (auto u : msgs[i]) {
                        out.referrals.push_back(string(ldap_text(u)));
                    }
                }
            }
            auto r = ldap_outcome(**p, op::search_done, "search");
            if (!r) {
                auto limit = result_of(r.error());
                if (!limit || (limit->code != 3 && limit->code != 4)) {
                    co_return unexpected(r.error());
                }
                out.truncated = true;   // the entries until the limit: the search ends there
                break;
            }
            sgcl::detail::CountedString previous = std::move(cookie);
            cookie.clear();
            if (q.page_size) {
                auto& last_controls = (*p)->controls[(*p)->controls.size() - 1];
                for (auto& c : last_controls) {
                    if (ldap_text(c[0]) == OidPagedResults) {
                        asn1 value = c[c.size() - 1];
                        auto bytes = value.as_bytes();
                        if (bytes && ldap_definite(reinterpret_cast<const uint8_t*>(bytes->data()), bytes->size())) {
                            auto inner = asn1::parse(*bytes, asn1::ber);
                            if (inner && inner->is(asn1::type::sequence)) {
                                cookie.assign(ldap_text((*inner)[1]));
                            }
                        }
                    }
                }
            }
            if ((*p)->overflow) {   // max_entries or max_bytes reached: the rest dropped (net-msg 27, DESIGN 1017)
                out.truncated = true;
                abandon = true;
                break;
            }
            if (cookie.empty()) {
                break;
            }
            sgcl::detail::CountedString this_page(std::to_string(msgs.size()));
            if (out.entries.size() > page_from) {
                this_page += '\0';
                this_page += out.entries[page_from].dn.as_string_view();
                this_page += '\0';
                this_page += out.entries.back().dn.as_string_view();
            }
            // the same cookie handing out the same page again (DESIGN 547): no progress,
            // the search ends; past LdapMaxPages pages it ends whatever it brings
            if ((cookie == previous && this_page == last_page) || ++pages >= LdapMaxPages) {
                out.truncated = true;
                abandon = true;
                break;
            }
            last_page = std::move(this_page);
            empty = msgs.size() == 1 ? empty + 1 : 0;
            if (empty && (cookie == previous || empty >= LdapMaxEmptyPages)) {
                // pages that bring nothing: the same cookie again (no progress), or too
                // many in a row; the search ends there (net-msg 27). A cookie repeated
                // with entries is a server's own (389 Directory Server and Samba keep one
                // per search), so that alone does not stop it
                out.truncated = true;
                abandon = true;
                break;
            }
        }
        if (abandon && q.page_size && !cookie.empty()) {
            // the server's paged search ended (RFC 2696 §3: a page size of 0 with the
            // last cookie); its answer waited for (the timeout at most) and dropped,
            // one message kept of whatever a server sends instead
            vector<asn1> controls;
            controls.push_back(ldap_control(OidPagedResults, false, asn1::sequence({asn1::integer(0), ldap_str(std::string_view(cookie))})));
            (void)co_await ldap_exchange(s, request, controls, false, 1);
        }
        co_return out;
    }

    auto client::_co_unbind(tracked_ptr<detail::LdapClientState> s) noexcept -> async::task<expected<void, io::error>> {
        using namespace detail;
        if (s->closed.load()) {
            co_return unexpected(ldap_ended(*s));
        }
        int32_t id = 0;
        tracked_ptr<LdapHeld> held;
        {
            std::lock_guard g(s->lock);
            if (s->end) {
                // ended (closed is stored after ldap_end's lock): nothing to wait for
            } else if (s->handover) {
                // RFC 4511 §4.14.1: no PDU after StartTLS's request before its
                // response; refused as every call is meanwhile, close() quits
                // (DESIGN 1055)
                co_return unexpected(ldap_error(result{1, string(), string("StartTLS in progress"), {}}, "ldap"));
            } else if (s->binding || s->writing || s->unbinding) {
                // RFC 4511 §4.2.1: no PDU while a bind awaits its response; the
                // UnbindRequest waits for it (and for the AbandonRequests being
                // written), before the calls held, which it leaves unsent; a
                // second unbind waits for the first one's end (DESIGN 1055)
                held = make_tracked<LdapHeld>();
                s->held.push_front(held);
            } else {
                s->unbinding = true;   // what comes after it is held, never sent
                id = ldap_next_id(*s);
            }
        }
        if (held) {
            // no timeout of its own: the bind in flight was called before it, so
            // the bind's timeout ends the session sooner, and an AbandonRequest's
            // write ends at its write deadline; the turn comes with the
            // BindResponse or the write's end, or false with the session's end
            if (!co_await held->turn) {
                co_return unexpected(ldap_ended(*s));
            }
            id = held->id;
        } else if (!id) {
            co_return unexpected(ldap_ended(*s));
        }
        const vector<byte> unbind = ldap_message(id, ldap_prim(asn1::tag_class::application, op::unbind_request, std::string_view()));
        auto w = co_await ldap_write(s, span<const byte>(unbind.data(), unbind.size()));
        ldap_end(*s, io::error(io::errc::closed, "ldap", s->server));
        co_return w;
    }

    namespace {
        // A character a DN's attribute value escapes wherever it stands (RFC 4514 §2.4, and '=')
        bool dn_special(char c) noexcept {
            return c == '\0' || c == '"' || c == '+' || c == ',' || c == ';' || c == '<' || c == '=' || c == '>' || c == '\\';
        }

        // A character a filter's value escapes (RFC 4515 §3)
        bool filter_special(char c) noexcept {
            return c == '*' || c == '(' || c == ')' || c == '\\' || c == '\0';
        }
    }

    string dn_escape(const string& value) {
        std::string_view v = value.as_string_view();
        if (std::none_of(v.begin(), v.end(), dn_special) && (v.empty() || (v.front() != '#' && v.front() != ' ' && v.back() != ' '))) {
            return value;   // nothing to escape: the same object (DESIGN 990)
        }
        std::string out;
        out.reserve(v.size() + 2);
        for (size_t i = 0; i < v.size(); ++i) {
            char c = v[i];
            if (c == '\0') {
                out += "\\00";
                continue;
            }
            if (dn_special(c) || (i == 0 && (c == '#' || c == ' ')) || (i + 1 == v.size() && c == ' ')) {
                out += '\\';
            }
            out += c;
        }
        return string(out);
    }

    string filter_escape(const string& value) {
        static constexpr char hex[] = "0123456789abcdef";
        std::string_view v = value.as_string_view();
        if (std::none_of(v.begin(), v.end(), filter_special)) {
            return value;   // nothing to escape: the same object
        }
        std::string out;
        for (char c : v) {
            if (filter_special(c)) {
                out += '\\';
                out += hex[uint8_t(c) >> 4];
                out += hex[uint8_t(c) & 15];
            } else {
                out += c;
            }
        }
        return string(out);
    }
}

namespace sgcl::inline v1::net::ldap {
    auto client::async_add(entry e) const -> async::task<expected<void, io::error>> {
        const tracked_ptr<detail::LdapClientState>& st = _state();   // an empty handle: logic_error here
        return _co_simple(st, detail::ldap_app(detail::op::add_request, vector<detail::asn1>{detail::ldap_str(e.dn.as_string_view()), detail::ldap_attributes(e.attributes)}),
                          detail::op::add_response, "add");
    }

    auto client::_link_stop(async::stop_token from, async::stop_source to) noexcept -> async::task<void> {
        auto t = to.token();
        co_await async::select(from.on_stop([&] { to.request_stop(); }), t.on_stop([] {}));
    }
}

namespace sgcl::inline v1::net::ldap {
    auto client::_co_fail(io::error e) noexcept -> async::task<expected<void, io::error>> {
        co_return unexpected(std::move(e));
    }
}

namespace sgcl::inline v1::net::ldap {
    async::task<expected<void, io::error>> client::async_remove(string dn) const {
        const tracked_ptr<detail::LdapClientState>& st = _state();   // an empty handle: logic_error here
        return _co_simple(st, detail::ldap_prim(detail::asn1::tag_class::application, detail::op::del_request, dn.as_string_view()), detail::op::del_response, "remove");
    }
}
