//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// src/net/tls/detail/impl.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/event.h>
#include <sgcl/async/timeout.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/crypto/x509_revocation.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/ip.h>
#include <src/core/detail/counted_memory.h>
#include <src/net/connection_state.h>
#include <src/net/detail/conn_lock.h>
#include <src/net/detail/thrown.h>
#include <src/net/detail/write_part.h>
#include <src/net/tls/detail/handshake.h>
#include <src/net/tls/detail/impl.h>
#include <src/net/tls/detail/key_share.h>
#include <src/net/tls/detail/messages.h>
#include <src/net/tls/detail/record.h>
#include <src/net/tls/detail/schedule.h>
#include <src/net/tls/detail/server_handshake.h>
#include <src/net/tls/detail/session.h>
#include <src/net/tls/detail/session_state.h>
#include <src/net/tls/detail/types.h>
#include <src/net/tls/error_state.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::tls::detail {
    class TlsImpl final : public net::detail::ConnImpl {
    public:
        SGCL_INLINE_HOT TlsImpl(const net::connection& transport, const ClientSettings& settings) noexcept
        : _transport(transport)
        , _b(_new_block()) {
            _record.bind(&_b->write);
            _hs = make_tracked<ClientHandshake>(settings, Entropy(), Clock());
        }

        // A client whose identities' keys live in what `keep` holds, and
        // whose NewSessionTickets go to the cache under `key` (none: the
        // tickets passed over)
        SGCL_INLINE_HOT TlsImpl(const net::connection& transport, const ClientSettings& settings, const vector<tracked_ptr<const void>>& keep,
                                const tracked_ptr<SessionCacheState>& cache, const string& key) noexcept
        : _transport(transport)
        , _b(_new_block())
        , _keep(keep)
        , _cache(cache)
        , _cache_key(key) {
            _record.bind(&_b->write);
            _hs = make_tracked<ClientHandshake>(settings, Entropy(), Clock());
        }

        // The server's side; `keep` holds what the identities' keys live in
        // (the machine signs through pointers into them). With `select`, the
        // identities are its choice for the first ClientHello, made before
        // that hello is fed to the machine
        SGCL_INLINE_HOT TlsImpl(const net::connection& transport, const ServerSettings& settings, const vector<tracked_ptr<const void>>& keep,
                                const tracked_ptr<const IdentitySelector>& select = {}) noexcept
        : _transport(transport)
        , _b(_new_block())
        , _keep(keep)
        , _select(select) {
            _record.bind(&_b->write);
            _server = make_tracked<ServerHandshake>(settings, Entropy());
        }

        SGCL_INLINE_HOT bool is_server() const noexcept {
            return (bool)_server;
        }

        // The handshake's deadline, moved on by a choice's time: what the
        // checks after the handshake (revocation) are bounded by
        time_point handshake_deadline() const noexcept {
            return _deadline;
        }

        // A listener's places of the connection, before the handshake
        // starts: shared with a choice of identities that outlives it
        void set_place(const tracked_ptr<HandshakePlace>& place) noexcept {
            _place = place;
        }

        // --- the handshake --------------------------------------------------

        // Done before the handle is given out; `deadline` bounds the whole
        // of it (the transport's deadlines are set to it, then removed),
        // a choice of identities apart: the deadline is moved on by the
        // time the choice took, which identity_for_timeout bounds instead
        // (DESIGN 1244, round 1)
        SGCL_INLINE_HOT expected<void, io::error> handshake(time_point deadline) {
            _deadline = deadline;
            _transport.set_deadline(deadline);
            auto r = _block_handshake();
            _transport.set_deadline(time_point());
            _place = tracked_ptr<HandshakePlace>();   // the listener not kept by the connection (a choice left running holds its own)
            _release_step();   // done or failed: the buffers of its flights given back
            _end_identity_use();
            if (!r) {
                _end_failed();   // its keys, the handshake's secrets, the exporter's and the resumption secret zeroed now
            }
            return r;
        }

        async::task<expected<void, io::error>> async_handshake(time_point deadline) noexcept {
            _deadline = deadline;
            _transport.set_deadline(deadline);
            auto r = co_await _co_handshake();
            _transport.set_deadline(time_point());
            _place = tracked_ptr<HandshakePlace>();   // the listener not kept by the connection (a choice left running holds its own)
            _release_step();   // done or failed: the buffers of its flights given back
            _end_identity_use();
            if (!r) {
                _end_failed();   // its keys, the handshake's secrets, the exporter's and the resumption secret zeroed now
            }
            co_return r;
        }

        // The client's result (is_server() false) and the server's
        SGCL_INLINE_HOT const ClientResult& result() const noexcept {
            return _hs->result();
        }

        SGCL_INLINE_HOT const ServerResult& server_result() const noexcept {
            return _server->result();
        }

        // A client's: its result's OCSP response and ECH retry configs given
        // back after their last reader (the revocation check, the
        // rejection's error; DESIGN 1413); a server's: nothing
        void let_go_result_bytes() noexcept {
            if (_hs) {
                _hs->let_go_result_bytes();
            }
        }

        // The exporter of the connection's keys; unavailable before the
        // handshake is done and once the connection's work has ended
        // (export_ended()), refused for arguments out of the one rule
        // (export_keying): an export is a use of the exporter's gate, so
        // the secret is not zeroed under it
        ExportAnswer export_keying_material(string_view label, span<const byte> context, span<byte> out) const noexcept {
            ExportAnswer a = ExportAnswer::unavailable;
            if (_export_gate.enter()) {
                if (_server) {
                    a = _server->established() ? _server->export_keying_material(label, context, out) : ExportAnswer::unavailable;
                } else {
                    a = _hs && _hs->established() ? _hs->export_keying_material(label, context, out) : ExportAnswer::unavailable;
                }
            }
            if (_export_gate.leave()) {
                _wipe_export();
            }
            return a;
        }

        // Whether the connection's work has ended (closed, failed either
        // way): the exporter's secret is zeroed, or about to be
        bool export_ended() const noexcept {
            return _export_gate.ended();
        }

        // The DER of the leaf the server sent: the server's own, null on a client
        const std::vector<byte>* local_leaf() const noexcept {
            return _server ? _server->local_leaf() : nullptr;
        }

        // A client whose chain is checked for revocation after the
        // handshake: the session of a TLS 1.2 handshake, which comes within
        // the handshake, is held rather than put into the cache, so that no
        // other connection resumes it (a resumed handshake checks nothing)
        // before the check passed. Set before the handshake
        SGCL_INLINE_HOT void hold_sessions12() noexcept {
            _hold12 = true;
        }

        // The held session into the cache: the check passed, or none was
        // made (a resumed handshake)
        SGCL_INLINE_HOT void release_held_session() noexcept {
            if (_held12 && _cache) {
                _cache->put(_cache_key, _held12);
            }
            _held12 = nullptr;
        }

        // The held session forgotten, its secret zeroed: the check refused
        // the chain, or the handshake failed
        SGCL_INLINE_HOT void drop_held_session() noexcept {
            if (_held12) {
                _held12->wipe();
                _held12 = nullptr;
            }
        }

        // The revocation status of the peer's chain the connection checked
        // after the handshake (tls.h, by the config), and its source;
        // nullopt: not checked
        SGCL_INLINE_HOT void set_revocation(optional<crypto::x509::revocation_status> status, uint8_t source) noexcept {
            _revocation = status;
            _revocation_source = source;
        }

        SGCL_INLINE_HOT optional<crypto::x509::revocation_status> revocation() const noexcept {
            return _revocation;
        }

        SGCL_INLINE_HOT uint8_t revocation_source() const noexcept {
            return _revocation_source;
        }

        // A fatal alert after the handshake, before the connection is given
        // out (the peer's chain refused by its revocation check): written
        // without waiting under the traffic keys, as close() writes
        // close_notify, then the transport closed
        void abort(AlertDescription d) noexcept {
            if (_closing.exchange(true)) {
                (void)_transport.close();
                return;
            }
            if (_record.try_lock()) {
                if (_flush_quiet() && !_write_closed && !_record.gone() && _b->write.installed()) {
                    const uint8_t bytes[2] = {2, uint8_t(d)};
                    _append(ContentType::alert, bytes, 2);
                    _write_closed = true;
                    (void)_flush_quiet();
                }
                _record.unlock();
            }
            _end_work();
            (void)_transport.close();
        }

        // --- the transport's operations ---------------------------------------

        expected<size_t, io::error> raw_read(span<byte> buffer) override {
            for (;;) {
                auto s = _read_step(buffer);
                if (s.kind == ReadStep::Kind::bytes) {
                    return s.n;
                }
                if (s.kind == ReadStep::Kind::failed) {
                    return fail(s.error);
                }
                if (s.kind == ReadStep::Kind::reply) {
                    // a failure of this write is the write side's (recorded
                    // there): the read goes on to its own end
                    std::lock_guard<RecordLock> g(_record);
                    (void)_queue_wants();
                    (void)_flush_block();
                    continue;
                }
                // more bytes from the transport, its raw read: this object is
                // its one user, and its own mutexes are the direction's
                auto n = _t().raw_read(_b->framer.room());
                if (!n) {
                    return fail(n);
                }
                if (auto e = _took(*n); e) {
                    return fail(*e);
                }
            }
        }

        async::task<expected<size_t, io::error>> awaited_raw_read(span<byte> buffer) noexcept override {
            for (;;) {
                auto s = _read_step(buffer);
                if (s.kind == ReadStep::Kind::bytes) {
                    co_return s.n;
                }
                if (s.kind == ReadStep::Kind::failed) {
                    co_return fail(s.error);
                }
                if (s.kind == ReadStep::Kind::reply) {
                    auto g = co_await _record.scoped_lock();
                    (void)_queue_wants();
                    while (_unsent_size()) {
                        auto w = co_await _t_await(_unsent());
                        if (!w) {
                            (void)_break(w.error());   // the write side's: the read goes on
                            break;
                        }
                        _sent(*w);
                    }
                    continue;
                }
                auto n = co_await _t().awaited_raw_read(_b->framer.room());
                if (!n) {
                    co_return fail(n);
                }
                if (auto e = _took(*n); e) {
                    co_return fail(*e);
                }
            }
        }

        // A read without waiting, for a reader that waits for readiness
        // itself (the http server's head, without a frame): the plaintext
        // held, else the records the framer holds, else one try of the
        // transport and the records it brought; nullopt when no whole record
        // is there. What the read side must write (a KeyUpdate's answer, an
        // alert) is written when the record is free, else by the next write
        //
        // The transport is tried until it would block: its readiness is
        // edge-triggered (async/reactor.h), so a wait may begin only after a
        // read that found nothing. A read that brought part of a record (a
        // record larger than the small block, the rest already in the
        // socket) and then a wait would wait for an edge that never comes
        //
        // A read that brought part of a record and was short (the transport
        // marked it: its switch on, set_wait_after_short_read) took all the
        // socket held, so the call ends there rather than with a try that
        // would answer EAGAIN; the first try of a call is always made (a
        // look, ConnImpl::look_read, comes here too) (DESIGN 1436)
        expected<optional<size_t>, io::error> try_raw_read(span<byte> buffer) override {
            bool tried = false;
            for (;;) {
                auto s = _read_step(buffer);
                if (s.kind == ReadStep::Kind::bytes) {
                    return optional<size_t>(s.n);
                }
                if (s.kind == ReadStep::Kind::failed) {
                    return fail(s.error);
                }
                if (s.kind == ReadStep::Kind::reply) {
                    _drain_try();
                    continue;
                }
                if (tried && _t().wait_after_short_read() && _t().take_short_read()) {
                    _b->framer.release();
                    return optional<size_t>();
                }
                tried = true;
                auto n = _t().try_raw_read(_b->framer.room());
                if (!n) {
                    return fail(n);
                }
                if (!*n) {
                    _b->framer.release();
                    return optional<size_t>();
                }
                if (auto e = _took(**n); e) {
                    return fail(*e);
                }
            }
        }

        // The transport's readiness: asked for only when no whole record is
        // held (try_raw_read gave nullopt)
        net::detail::Readiness raw_readable() noexcept override {
            return _t().raw_readable();
        }

        // The skip of ConnImpl::try_read: never while this connection holds
        // what a read gives without the transport (plaintext, a whole
        // record or a header the framer refuses, the end, a broken read);
        // else the transport's mark. Under the read lock, as every read
        // step (DESIGN 1436)
        bool take_short_read() noexcept override {
            const Block& b = *_b;
            if (b.plain_at < b.plain_end || _eof || _read_broken || b.framer.answers()) {
                return false;
            }
            return _t().take_short_read();
        }

        // The switch reaches the transport, whose reads mark (DESIGN 1436)
        void set_wait_after_short_read(bool on) noexcept override {
            net::detail::ConnImpl::set_wait_after_short_read(on);
            _t().set_wait_after_short_read(on);
        }

        expected<size_t, io::error> raw_write(span<const byte> data) override {
            return _block_write(data, false);
        }

        // The rest of a write a try took in part (a TLS connection over
        // this one, whose queue's tail this is): the record the try sealed
        // and kept is this data's start, not sealed again
        expected<size_t, io::error> raw_write_rest(span<const byte> data) override {
            return _block_write(data, true);
        }

        expected<size_t, io::error> _block_write(span<const byte> data, bool rest) {
            size_t done = 0;
            bool first = true;
            for (;;) {
                std::lock_guard<RecordLock> g(_record);
                if (auto e = _writable(); e) {
                    return fail(*e);
                }
                if (first) {
                    done = _rest_start(data.size(), rest);
                    first = false;
                }
                const bool over = _queue_wants();   // the read side's alert: sent, then no data
                if (!over && done < data.size()) {
                    done += _seal_record(data, done);
                }
                if (auto e = _flush_block(); e) {
                    return fail(*e);
                }
                if (over) {
                    return fail(*_write_broken);
                }
                if (done == data.size()) {
                    _trim();
                    break;
                }
            }
            _drain_try();
            return data.size();
        }

        async::task<expected<size_t, io::error>> awaited_raw_write(span<const byte> data) noexcept override {
            return _co_write(std::move(data), false);
        }

        // The rest of a write try_raw_write took in part: the record it
        // sealed and kept is this data's start, not sealed again
        async::task<expected<size_t, io::error>> awaited_raw_write_rest(span<const byte> data) noexcept override {
            return _co_write(std::move(data), true);
        }

        async::task<expected<size_t, io::error>> _co_write(span<const byte> data, bool rest) noexcept {
            size_t done = 0;
            bool first = true;
            for (;;) {
                auto g = co_await _record.scoped_lock();
                if (auto e = _writable(); e) {
                    co_return fail(*e);
                }
                if (first) {
                    done = _rest_start(data.size(), rest);
                    first = false;
                }
                const bool over = _queue_wants();
                if (!over && done < data.size()) {
                    done += _seal_record(data, done);
                }
                while (_unsent_size()) {
                    auto w = co_await _t_await(_unsent());
                    if (!w) {
                        co_return fail(_break(w.error()));
                    }
                    _sent(*w);
                }
                if (over) {
                    co_return fail(*_write_broken);
                }
                if (done == data.size()) {
                    _trim();
                    break;
                }
            }
            _drain_try();
            co_return data.size();
        }

        // A write begun without waiting (ConnImpl::start_write): records
        // sealed and given to the transport as long as it takes them whole.
        // A record it takes in part is kept, its tail sent before anything
        // else, and its plaintext counted as not taken yet: the rest of the
        // write (the same data, from there) finds it sealed and does not
        // seal it again
        expected<size_t, io::error> try_raw_write(span<const byte> data) override {
            return _try_write(data, false);
        }

        // The rest of a write a try took in part, tried again (a TLS
        // connection over this one): the record kept counts as taken once
        // its tail is out
        expected<size_t, io::error> try_raw_write_rest(span<const byte> data) override {
            return _try_write(data, true);
        }

        // A new write forgets a record kept of an earlier try before
        // anything else, even when the record mutex is busy (a try that
        // takes nothing and hands the write lock to a task of the rest,
        // which then must find nothing kept); the fields are the writes'
        // alone, which the caller's write lock orders (or, under a TLS
        // connection over this one, its record mutex)
        expected<size_t, io::error> _try_write(span<const byte> data, bool rest) {
            const size_t kept = rest && _sealed_size && data.size() >= _sealed_size ? _sealed_size : 0;
            if (!rest) {
                _drop_sealed();
            }
            if (!_record.try_lock()) {
                return size_t(0);   // a rest keeps its record for the next try
            }
            size_t taken = 0;
            optional<io::error> error = _writable();
            if (!error) {
                const bool over = _queue_wants();
                auto f = _flush_try();
                if (!f) {
                    error = f.error();
                } else if (over) {
                    error = _write_broken;
                } else if (*f) {
                    // the queue out whole: the record kept with it
                    taken = kept;
                    _drop_sealed();
                    while (taken < data.size()) {
                        size_t n = _seal_record(data, taken);
                        auto r = _flush_try();
                        if (!r) {
                            error = r.error();
                            break;
                        }
                        if (!*r) {
                            _sealed_size = n;
                            break;
                        }
                        taken += n;
                    }
                }
            }
            _trim();
            _record.unlock();
            _drain_try();
            if (error) {
                return fail(*error);
            }
            return taken;
        }

        // The pieces of a write (ConnImpl::start_write_parts): each record's
        // plaintext copied from the pieces straight into its place in the
        // queue and sealed there, so the bytes of a response's body go from
        // their blocks into the records with one copy. As try_raw_write
        // otherwise: a record taken in part is kept, its plaintext counted
        // as not taken, and the rest of the write finds it sealed
        expected<size_t, io::error> try_raw_write_parts(const net::detail::WritePart* parts, size_t n) override {
            _drop_sealed();   // a new write, before the mutex (as _try_write)
            if (!_record.try_lock()) {
                return size_t(0);
            }
            size_t total = 0;
            for (size_t i = 0; i < n; ++i) {
                total += parts[i].size();
            }
            size_t taken = 0;
            optional<io::error> error = _writable();
            if (!error) {
                const bool over = _queue_wants();
                auto f = _flush_try();
                if (!f) {
                    error = f.error();
                } else if (over) {
                    error = _write_broken;
                } else if (*f) {
                    // records sealed up to BatchBytes of them, then given
                    // to the transport in one write (a large response in two
                    // or three writes, where a write a record was five for
                    // 64 KB); the plaintext of a batch it does not take whole
                    // is counted as not taken, sealed already
                    while (taken < total) {
                        size_t k = 0;
                        do {
                            k += _seal_parts(parts, n, total, taken + k);
                        } while (taken + k < total && _unsent_size() < BatchBytes);
                        auto r = _flush_try();
                        if (!r) {
                            error = r.error();
                            break;
                        }
                        if (!*r) {
                            _sealed_from = taken;
                            _sealed_size = k;
                            break;
                        }
                        taken += k;
                    }
                }
            }
            _trim();
            _record.unlock();
            _drain_try();
            if (error) {
                return fail(*error);
            }
            return taken;
        }

        async::task<expected<size_t, io::error>> awaited_raw_write_parts(vector<net::detail::WritePart> parts, size_t from) noexcept override {
            return _co_write_parts(std::move(parts), from, false);
        }

        async::task<expected<size_t, io::error>> awaited_raw_write_parts_rest(vector<net::detail::WritePart> parts, size_t from) noexcept override {
            return _co_write_parts(std::move(parts), from, true);
        }

        async::task<expected<size_t, io::error>> _co_write_parts(vector<net::detail::WritePart> parts, size_t from, bool rest) noexcept {
            size_t total = 0;
            for (auto& p : parts) {
                total += p.size();
            }
            size_t done = from;
            bool first = true;
            for (;;) {
                auto g = co_await _record.scoped_lock();
                if (auto e = _writable(); e) {
                    co_return fail(*e);
                }
                if (first) {
                    if (rest) {
                        done += _skip_sealed_parts(from);
                    } else {
                        _drop_sealed();
                    }
                    first = false;
                }
                const bool over = _queue_wants();
                if (!over && done < total) {
                    done += _seal_parts(parts.data(), parts.size(), total, done);
                }
                while (_unsent_size()) {
                    auto w = co_await _t_await(_unsent());
                    if (!w) {
                        co_return fail(_break(w.error()));
                    }
                    _sent(*w);
                }
                if (over) {
                    co_return fail(*_write_broken);
                }
                if (done == total) {
                    _trim();
                    break;
                }
            }
            _drain_try();
            co_return total - from;
        }

        // close_notify without waiting (after the tail of a record in part
        // sent, never inside it; none when another write holds the record or
        // the socket does not take it at once), then the transport closed.
        // Nothing of the read side's state is read or written here: close()
        // runs beside a read in progress (a server closing a connection its
        // task reads); a write that fails here (the peer gone) is not
        // recorded (the transport's close ends both directions anyway), and
        // close_notify is not held back by a failure the read side recorded
        //
        // The connection's work ends here (_end_work): the keys of each
        // direction, the resumption secret and the exporter's are zeroed
        // now, or each by the use of it in progress as that use ends (a
        // write holding the record, a read opening one, an export)
        expected<void, io::error> close() noexcept override {
            if (_closing.exchange(true)) {
                return _transport.close();
            }
            if (_record.try_lock()) {
                if (_flush_quiet() && !_write_closed && !_record.gone() && _b->write.installed()) {
                    const uint8_t bytes[2] = {1, 0};
                    _append(ContentType::alert, bytes, 2);
                    _write_closed = true;
                    (void)_flush_quiet();
                }
                _record.unlock();
            }
            _end_work();
            return _transport.close();
        }

        // The same in a task: the record waited for, a tail and the
        // close_notify written, 100 ms for all of it, then the transport
        // closed
        async::task<expected<void, io::error>> async_close() noexcept override {
            if (_closing.exchange(true)) {
                co_return _transport.close();
            }
            const time_point until = sgcl::clock::now() + 100 * millisecond;
            bool locked = _record.try_lock();
            while (!locked && sgcl::clock::now() < until) {
                co_await async::sleep(millisecond);
                locked = _record.try_lock();
            }
            if (locked) {
                _queue_close_notify();
                _transport.set_write_deadline(until);
                while (_unsent_size()) {
                    auto w = co_await _t_await(_unsent());
                    if (!w) {
                        break;
                    }
                    _sent(*w);
                }
                _record.unlock();
            }
            _end_work();
            co_return _transport.close();
        }

        bool is_closed() const noexcept override {
            return _transport.is_closed();
        }

        // close_notify, then the transport's writing half ended. It runs
        // beside a read in progress (an HTTP/2 connection's writer ending its
        // half while its reader reads): a write that fails here is the write
        // side's (_write_broken), and the read goes on with what the
        // transport gives it
        expected<void, io::error> close_write() override {
            {
                std::lock_guard<RecordLock> g(_record);
                _queue_close_notify();
                if (auto e = _flush_block(); e) {
                    return fail(*e);
                }
                _write_closed = true;
                _record.end();   // the write keys zeroed as the record is let go
            }
            return _transport.close_write();
        }

        // The same in a task (connection::async_close_write): the record
        // awaited, then the close_notify (and a tail of a record before it)
        // written by awaited writes, the frame waiting, not the worker; then
        // the transport's half ended, awaited too (a transport that is TLS
        // itself writes its own). A peer that reads nothing holds it no
        // longer than the write deadline in effect, or CloseWriteBound from
        // the call without one (the deadline put back to none after); a
        // write that fails, the timeout included, is the write side's
        // (_write_broken), and the transport's half is then left open, as
        // close_write leaves it
        async::task<expected<void, io::error>> async_close_write() noexcept override {
            {
                auto g = co_await _record.scoped_lock();
                _queue_close_notify();
                const bool bounded = _unsent_size() && _transport.write_deadline() == time_point();
                if (bounded) {
                    _transport.set_write_deadline(sgcl::clock::now() + CloseWriteBound);
                }
                optional<io::error> e;
                while (_unsent_size()) {
                    auto w = co_await _t_await(_unsent());
                    if (!w) {
                        e = _break(w.error());
                        break;
                    }
                    _sent(*w);
                }
                if (bounded) {
                    _transport.set_write_deadline(time_point());
                }
                if (e) {
                    co_return fail(*e);
                }
                _write_closed = true;
                _record.end();   // the write keys zeroed as the record is let go
            }
            co_return co_await _transport.async_close_write();
        }

        void set_deadline(int dir, time_point t) noexcept override {
            net::detail::ConnectionAccess::impl(_transport).set_deadline(dir, t);
        }

        time_point deadline(int dir) const noexcept override {
            return net::detail::ConnectionAccess::impl(_transport).deadline(dir);
        }

        void set_write_piece(size_t n) noexcept override {
            net::detail::ConnectionAccess::impl(_transport).set_write_piece(n);   // the records' calls are the transport's
        }

        void set_write_idle(duration idle) noexcept override {
            net::detail::ConnectionAccess::impl(_transport).set_write_idle(idle);   // the records' writes wait on the transport
        }

        bool take_write_idle_cut() noexcept override {
            return net::detail::ConnectionAccess::impl(_transport).take_write_idle_cut();
        }

        endpoint local_endpoint() const noexcept override {
            return _transport.local_endpoint();
        }

        endpoint remote_endpoint() const noexcept override {
            return _transport.remote_endpoint();
        }

        expected<net::peer_credentials, io::error> peer_credentials() const noexcept override {
            return _transport.peer_credentials();
        }

        tracked_ptr<proxy_protocol::header> proxy_header() const noexcept override {
            return net::detail::ConnectionAccess::impl(_transport).proxy_header();
        }

        string path() const noexcept override {
            return _transport.path();
        }

        expected<void, io::error> set_no_delay(bool on) noexcept override {
            return _transport.set_no_delay(on);
        }

        expected<void, io::error> set_keep_alive(std::chrono::nanoseconds idle) noexcept override {
            return _transport.set_keep_alive(duration(idle));
        }

        string describe() const noexcept override {
            auto t = net::detail::ConnectionAccess::impl(_transport).describe();
            return string("tls ") + t;
        }

    private:
        // What the record layer keeps: unmanaged, zeroed. The read
        // direction's gate first, on the line of the read keys the reader
        // writes (their sequence number), apart from the writer's fields
        struct Block {
            WipeGate read_gate;                     // the uses of the read keys and of the resumption secret (_read_once)
            RecordProtection read, write;
            RecordFramer framer;
            HandshakeAssembler assembler;
            Epoch read_epoch = Epoch::initial;
            std::vector<uint8_t> out;               // the handshake's records to send
            std::vector<uint8_t> ticket;            // a server's NewSessionTicket, sent before its first data
            QueueBytes queue;                       // records sealed and not yet taken by the transport (under the record mutex)
            size_t queue_sent = 0;
            uint8_t* plain = nullptr;               // a record's plaintext not yet read: a large block of RecordBlocks while held
            size_t plain_at = 0, plain_end = 0;

            SGCL_INLINE_HOT ~Block() {
                crypto::detail::secure_zero(out.data(), out.size());
                if (plain) {
                    RecordBlocks::give(plain, RecordBlocks::Large, plain_end);
                }
            }
        };

        struct ReadStep {
            enum class Kind { bytes, more, reply, failed, again };
            Kind kind = Kind::more;
            size_t n = 0;
            io::error error;
        };

        // The records' lock with the gate of the write keys: a holder or a
        // waiter of the lock is a use of the keys (the gate entered before
        // the lock is waited for, left after it is let go), so the keys are
        // zeroed by end() when nobody holds or waits for the lock, else by
        // the last of them to let it go — the end of the write direction's
        // work (close, a failure of the writes, the close_notify of
        // close_write) zeroes them at once or after the write in progress,
        // never in the sweep. The forms of ConnLock (std::lock_guard,
        // try_lock/unlock, `co_await scoped_lock()`), so every holder of
        // the record goes through the gate
        class RecordLock {
        public:
            // The lock and a use, let go of at the end: the use first (a
            // claim it makes zeroes the keys while the lock is still held,
            // nobody else counted), then the lock by the ConnLock's guard
            class guard {
            public:
                SGCL_INLINE_HOT guard(RecordLock& r, net::detail::ConnLock::guard&& g) noexcept
                : _r(&r), _g(std::move(g)) {
                }

                SGCL_INLINE_HOT guard(guard&& other) noexcept
                : _r(std::exchange(other._r, nullptr)), _g(std::move(other._g)) {
                }

                guard(const guard&) = delete;
                guard& operator=(const guard&) = delete;
                guard& operator=(guard&&) = delete;

                SGCL_INLINE_HOT ~guard() {
                    if (_r) {
                        _r->_leave();
                    }
                    *static_cast<RecordLock* volatile*>(&_r) = nullptr;   // a dead frame's slot roots nothing (RULES 3.5)
                }

            private:
                RecordLock* _r;
                net::detail::ConnLock::guard _g;
            };

            class scoped_lock_op {
            public:
                SGCL_INLINE_HOT explicit scoped_lock_op(RecordLock& r) noexcept
                : _r(&r), _op(r._lock.scoped_lock()) {
                }

                scoped_lock_op(const scoped_lock_op&) = delete;
                scoped_lock_op& operator=(const scoped_lock_op&) = delete;

                // A wait that never got the lock (its frame destroyed while
                // it waited, a throw) lets go of its use here
                SGCL_INLINE_HOT ~scoped_lock_op() {
                    if (_entered) {
                        _r->_leave();
                    }
                    *static_cast<RecordLock* volatile*>(&_r) = nullptr;   // a dead frame's slot roots nothing (RULES 3.5)
                }

                SGCL_INLINE_HOT bool await_ready() {
                    _r->_enter();
                    _entered = true;
                    return _op.await_ready();
                }

                template<class P>
                SGCL_INLINE_HOT bool await_suspend(std::coroutine_handle<P> h) {
                    return _op.await_suspend(h);
                }

                SGCL_INLINE_HOT guard await_resume() noexcept {
                    _entered = false;   // the use now the guard's
                    return guard(*_r, _op.await_resume());
                }

            private:
                RecordLock* _r;   // the connection's, which the awaiting frame keeps
                net::detail::ConnLock::scoped_lock_op _op;
                bool _entered = false;
            };

            RecordLock() noexcept = default;
            RecordLock(const RecordLock&) = delete;
            RecordLock& operator=(const RecordLock&) = delete;

            // The keys the gate zeroes: the connection's write direction
            // (in its unmanaged block, which lives as long as the connection)
            void bind(RecordProtection* keys) noexcept {
                _keys = keys;
            }

            SGCL_INLINE_HOT void lock() noexcept {
                _enter();
                _lock.lock();
            }

            SGCL_INLINE_HOT bool try_lock() noexcept {
                if (::sgcl::detail::dies_in_sweep(this)) [[unlikely]] {   // a sweep's destructor on a lock that dies with it: nothing taken
                    return false;
                }
                _enter();
                if (_lock.try_lock()) {
                    return true;
                }
                _leave();
                return false;
            }

            SGCL_INLINE_HOT void unlock() noexcept {
                _lock.unlock();
                _leave();
            }

            SGCL_INLINE_HOT scoped_lock_op scoped_lock() noexcept {
                return scoped_lock_op(*this);
            }

            // The end of the write direction's work marked: the keys zeroed
            // now when nobody holds or waits for the lock, else when the
            // last one lets it go
            void end() noexcept {
                if (_gate.end()) {
                    _keys->wipe();
                }
            }

            // Whether the write keys are gone; asked by a holder (it cannot
            // change while the lock is held)
            SGCL_INLINE_HOT bool gone() const noexcept {
                return _gate.wiped();
            }

        private:
            SGCL_INLINE_HOT void _enter() noexcept {
                (void)_gate.enter();   // a holder asks gone() under the lock
            }

            SGCL_INLINE_HOT void _leave() noexcept {
                if (::sgcl::detail::dies_in_sweep(this)) [[unlikely]] {   // run by the sweep on a lock that dies with it: the block's destructor zeroes the keys
                    return;
                }
                if (_gate.leave()) {
                    _keys->wipe();
                }
            }

            net::detail::ConnLock _lock;
            WipeGate _gate;
            RecordProtection* _keys = nullptr;   // the block's write keys (bind)
        };

        // The writers' fields, written on every write, after ConnImpl's
        // pad and with a pad of their own before the fields both sides
        // read (the transport, the block): the records' lock (a write's
        // records sealed and sent in order, a reply of the read side
        // between them) and what a write leaves for the next
        RecordLock _record;
        size_t _sealed_size = 0;                // a record a try sealed and kept (its tail queued): its plaintext's bytes,
                                                // the start of the rest of that write (awaited_raw_write_rest and the like)
        size_t _sealed_from = 0;                // of a write of pieces: where in them the sealed record starts
        bool _t_kept = false;                   // the transport's last try took part of _unsent(): it may keep a record
                                                // of it (a TLS transport), so the next write to it is that try's rest
        [[maybe_unused]] unsigned char _pad_record[sgcl::config::cache_line_size] = {};
        net::connection _transport;
        // The block goes after its destructor has zeroed what it held; the
        // zeroing probe (record.h) sees its memory then, before it is freed
        // The block in counted plain memory (RULES 3.2: an unmanaged object
        // a managed object owns; DESIGN 1423): a connection let go of with
        // it, a handshake waiting for a choice that never ends among them,
        // brings its cycle as its managed state does. The block is aligned
        // to its cache lines, past what the counted allocator gives (as
        // malloc), so it is placed at the first such line of a block of
        // BlockRoom, the word before it naming where that block starts
        static constexpr size_t BlockRoom = sizeof(Block) + alignof(Block);
        static_assert(alignof(Block) % alignof(std::max_align_t) == 0 && alignof(std::max_align_t) >= sizeof(void*));

        struct BlockRelease {
            SGCL_INLINE_HOT void operator()(Block* b) const noexcept {
                b->~Block();
                ZeroingProbe::on_release(b, sizeof(Block), ZeroingProbe::connection_block);
                void* raw = *(reinterpret_cast<void**>(b) - 1);
                sgcl::detail::counted_free(raw, BlockRoom);
            }
        };

        static Block* _new_block() noexcept {
            static_assert(std::is_nothrow_default_constructible_v<Block>);
            void* raw = sgcl::detail::counted_alloc(BlockRoom);
            const uintptr_t start = reinterpret_cast<uintptr_t>(raw);
            // past `raw` by alignof(max_align_t) at least: room for the word
            char* at = static_cast<char*>(raw) + (alignof(Block) - start % alignof(Block));
            ::new (static_cast<void*>(at - sizeof(void*))) void*(raw);
            return ::new (static_cast<void*>(at)) Block();
        }

        std::unique_ptr<Block, BlockRelease> _b;   // plain: the record layer: keys (secrets their holder zeroes, RULES 3.17), the records in flight, at most a record's (16 KB), the send queue, and the handshake assembler's message (64 KiB, 256 KiB a Certificate), given back as it is done with, at a failed handshake's end (_end_failed) and at identity_for_timeout outside a listener (_co_choose; TlsHelloDropped); the block itself counted (BlockRelease) (DESIGN 886, 1413, 1423)
        // The client's machine, or the server's, each an object of its own:
        // inline, a connection carried both, the one of the other side
        // unused (a client's 808 bytes of the server's, a server's 1000 of
        // the client's)
        tracked_ptr<ClientHandshake> _hs;
        tracked_ptr<ServerHandshake> _server;
        vector<tracked_ptr<const void>> _keep;  // the identities (a server's, a client's), the ticket keys
        tracked_ptr<const IdentitySelector> _select;   // a server's choice of identities per hello, when the config has one
        time_point _deadline;                   // the handshake's deadline, moved on by a choice's time (none: time_point())
        tracked_ptr<HandshakePlace> _place;     // a listener's places of this connection, shared with a choice abandoned at the deadline (DESIGN 1244, round 1); empty outside a listener
        tracked_ptr<const void> _counted;       // the chosen identity's state whose use co_select took (DESIGN 1145): given back by _end_identity_use
        // The first ClientHello, one message (the assembler's bound, 64
        // KiB and its header), held while the identities are chosen:
        // counted (DESIGN 1413), given back as the choice ends, on every
        // path (_take_identities), and at identity_for_timeout outside a
        // listener before the wait for the choice's end (_co_choose), which
        // a choice that never ends leaves to the frame's sweep
        // (TlsHelloDropped.AHandshakeLetGoOfDuringAChoiceLeavesNoPlainMemory)
        sgcl::detail::CountedVector<byte> _hello;
        HelloInfo _hello_info;
        bool _choosing = false;                 // a hello held, the choice to make
        bool _let_go = false;                   // the transport closed at identity_for_timeout outside a listener: no alert sent (DESIGN 1244, round 2)
        bool _chosen = false;                   // the choice made (or none to make)
        tracked_ptr<SessionCacheState> _cache;  // a client's sessions, when it keeps them
        string _cache_key;
        bool _hold12 = false;                   // a 1.2 session held until the check of revocation passes
        tracked_ptr<Session> _held12;           // that session, put into the cache by release_held_session
        bool _ccs_on = false;
        std::atomic<bool> _closing = false;
        mutable WipeGate _export_gate;          // the exports against the end of the work (export_keying_material, _end_export)
        bool _eof = false;                      // close_notify, or the transport's end at a record's boundary
        bool _write_closed = false;
        // the read side's failure, written once, by it alone (and the
        // handshake's, on its one thread before the handle is given out):
        // the reads after it fail with it
        optional<io::error> _read_broken;
        // the write side's (under the record mutex): its own, or the read's
        // copied when the read's alert is taken or _read_fatal seen; the
        // writes after it fail with it
        optional<io::error> _write_broken;
        std::atomic<bool> _read_fatal = false;  // the peer's fatal alert read: stored after _read_broken
        // what the read side needs written (under the record mutex); an
        // alert is stored after _read_broken
        static constexpr uint8_t NoAlert = 0xFF;
        // async_close_write's wait for its close_notify when the program set
        // no write deadline. The record needs room for a few dozen bytes in
        // the socket's send buffer, which a peer that reads frees with its
        // next acknowledgement; a lost segment is sent again after the
        // retransmission timeout, 1 s at first and doubled each time (RFC
        // 6298 2.1 and 5.5, from memory; RFC 9293 3.8.1 defers to it): 5 s
        // covers two losses (1 s + 2 s) and the peer's own read, and ends the
        // wait of a peer that reads nothing
        static constexpr duration CloseWriteBound = 5 * second;
        std::atomic<bool> _want_key_update = false;
        std::atomic<uint8_t> _want_alert = NoAlert;
        optional<crypto::x509::revocation_status> _revocation;   // the peer's chain's, as checked after the handshake
        uint8_t _revocation_source = 0;         // RevocationSource

        // --- the handshake's two loops ----------------------------------------

        expected<void, io::error> _block_handshake() {
            if (auto e = _start(); e) {
                _drop_out();   // nothing was sent yet: no alert either
                return fail(*e);
            }
            for (;;) {
                if (!_b->out.empty()) {
                    auto w = _t_write(_pending_out());
                    _drop_out();
                    if (!w) {
                        return fail(w);
                    }
                }
                if (_read_broken) {
                    return fail(*_read_broken);
                }
                if (_established()) {
                    _b->read.accept_ccs(false);
                    return {};
                }
                auto n = _t().raw_read(_b->framer.room());
                if (!n) {
                    return fail(n);
                }
                if (*n == 0) {
                    return fail(io::error(io::errc::unexpected_eof, "handshake", describe()));
                }
                _b->framer.commit(*n);
                _handshake_records();
                if (_choosing) {
                    _take_identities(_co_choose().wait());
                }
            }
        }

        async::task<expected<void, io::error>> _co_handshake() noexcept {
            if (auto e = _start(); e) {
                _drop_out();
                co_return fail(*e);
            }
            for (;;) {
                if (!_b->out.empty()) {
                    auto w = co_await _t_await(_pending_out());
                    _drop_out();
                    if (!w) {
                        co_return fail(w);
                    }
                }
                if (_read_broken) {
                    co_return fail(*_read_broken);
                }
                if (_established()) {
                    _b->read.accept_ccs(false);
                    co_return expected<void, io::error>();
                }
                auto n = co_await _t().awaited_raw_read(_b->framer.room());
                if (!n) {
                    co_return fail(n);
                }
                if (*n == 0) {
                    co_return fail(io::error(io::errc::unexpected_eof, "handshake", describe()));
                }
                _b->framer.commit(*n);
                _handshake_records();
                if (_choosing) {
                    _take_identities(co_await _co_choose());
                }
            }
        }

        // The choice of identities for the held hello, raced against its
        // own bound, identity_for_timeout from its start (DESIGN 1244): the
        // choice is the program's task, awaited here, which the transport's
        // deadline does not reach. handshake_timeout does not run
        // meanwhile: the handshake's deadline is moved on by the time the
        // choice took (in sgcl::duration, which saturates: a deadline of
        // time_point::max() stays there; round 2), so it bounds the peer's
        // part alone. A choice past its bound ends the handshake, on_error
        // hearing of it, and runs on to its end, giving back the use it
        // took. Under a listener it holds the listener's places meanwhile
        // (round 1); outside one, nothing holds a place for it, so the
        // handshake closes the transport at the bound and returns only
        // when the choice has ended: the caller's own wait is the place
        // (smtp, imap and pop3's STARTTLS keep their session's; round 2)
        async::task<expected<SelectedIdentities, io::error>> _co_choose() noexcept {
            tracked_ptr<SelectionClaim> claim = make_tracked<SelectionClaim>();
            auto choice = (*_select)(std::move(_hello_info), claim);
            const time_point started = sgcl::clock::now();
            auto r = co_await async::with_deadline(std::move(choice), started + claim->bound);
            if (_deadline != time_point()) {
                _deadline = _deadline + duration(sgcl::clock::now() - started);
                _transport.set_deadline(_deadline);
            }
            if (r) {
                co_return std::move(*r);
            }
            if (_abandon_choice(*claim)) {
                _let_go = true;
                // the hello is never fed now: it and the assembler's copy
                // given back before the wait, which a choice that never
                // ends makes the frame's to its sweep (DESIGN 1413;
                // TlsHelloDropped.AHandshakeLetGoOfDuringAChoiceLeavesNoPlainMemory)
                sgcl::detail::CountedVector<byte>().swap(_hello);
                _b->assembler.release();
                // and the rest of what the handshake holds in plain memory:
                // the record layer's block of bytes read (the transport is
                // closed now, nothing more is read), the machine's state and
                // its settings' chains, never fed (DESIGN 1423;
                // TlsHelloDropped.AHandshakeLetGoOfDuringAChoiceLeavesNoPlainMemory)
                _b->framer.let_go();
                _server->abandon();
                _server->release_step();
                _server->let_go_settings();
                (void)_transport.close();   // the peer let go at the bound
                co_await *claim->ended;
            }
            co_return unexpected(io::error(std::make_error_code(std::errc::timed_out), "handshake", describe()));
        }

        // The choice left running: under a listener it takes a share of
        // the listener's places before the claim, so that it keeps
        // counting against max_handshakes and the address's share until it
        // ends (DESIGN 1244, round 1); outside one it is given the event it
        // sets as it ends, and true is returned: the handshake waits for
        // it (round 2). A choice found delivered holds nothing and is not
        // waited for
        bool _abandon_choice(SelectionClaim& claim) noexcept {
            if (_place) {
                _place->holders.fetch_add(1, std::memory_order_relaxed);
                claim.place = _place;
            } else {
                claim.ended = async::event();
            }
            int open = SelectionClaim::Open;
            const bool running = claim.state.compare_exchange_strong(open, SelectionClaim::Abandoned, std::memory_order_acq_rel);
            if (!running) {
                if (claim.counted) {
                    end_identity_use(claim.counted);   // delivered as the deadline passed: its use is the handshake's to give back
                }
                if (_place) {
                    _place->leave();   // the share taken back: the choice has ended
                }
            }
            net::detail::tell_error(claim.on_error, "tls", "identity_for gave no answer within identity_for_timeout");
            return running && !_place;
        }

        // The chosen identity's use given back, the handshake done or
        // failed (DESIGN 1145): a replaced identity is closed by the end
        // of the last handshake that chose it. A handshake that never ends
        // (its task dropped unfinished and swept) gives nothing back: its
        // identity is then left to its own sweep, as before
        void _end_identity_use() noexcept {
            if (_counted) {
                end_identity_use(_counted);
                _counted = nullptr;
            }
        }

        // --- the handshake without I/O ------------------------------------------

        // The first ClientHello held for the choice of identities: its server
        // name and protocols read (a hello that does not read goes to the
        // machine as it is, which refuses it with the alert it deserves)
        bool _hold_hello(span<const byte> m) noexcept {
            _chosen = true;
            // the hello answered: an ECH ClientHelloInner when it opens (its
            // name and protocols are the ones asked for), else the hello
            auto h = read_handshake(_server->hello_answered(m));
            if (!h || HandshakeType(h->type) != HandshakeType::client_hello) {
                return false;
            }
            auto ch = read_client_hello(h->body);
            if (!ch) {
                return false;
            }
            HelloInfo info;
            if (auto sn = ch->extensions.find(ExtensionType::server_name)) {
                auto host = read_server_name(*sn);
                if (!host) {
                    return false;
                }
                info.server_name = string(std::string_view(reinterpret_cast<const char*>(host->data()), host->size()));
            }
            if (auto p = ch->extensions.find(ExtensionType::application_layer_protocol_negotiation)) {
                auto offered = read_protocols(*p);
                if (!offered) {
                    return false;
                }
                for (auto name : *offered) {
                    info.alpn.push_back(string(std::string_view(reinterpret_cast<const char*>(name.data()), name.size())));
                }
            }
            _hello.assign(m.data(), m.data() + m.size());
            _hello_info = std::move(info);
            _choosing = true;
            return true;
        }

        // The program's choice made: the hello fed with the identities, or
        // the handshake over (internal_error, as Go's server answers a
        // GetCertificate that fails) with the choice's own error
        void _take_identities(expected<SelectedIdentities, io::error> r) {
            // the held hello given back as this ends, whichever way: fed to
            // the machine below, or refused with the choice's failure (it
            // went with the connection's object on that path before; DESIGN 1413)
            struct LetGoHello {
                sgcl::detail::CountedVector<byte>& hello;
                ~LetGoHello() {
                    sgcl::detail::CountedVector<byte>().swap(hello);
                }
            } let_go_hello{_hello};
            _choosing = false;
            if (r) {
                _counted = r->counted;   // given back at the handshake's end, whatever follows
            }
            if (!r || r->identities.empty()) {
                _fail_local(Alert{AlertDescription::internal_error, 0, "no identity for the hello"}, "handshake");
                if (!r) {
                    _read_broken = r.error();
                }
                if (_let_go) {
                    _drop_out();   // the transport closed at the bound: the alert has nobody to go to, the timeout is the error
                }
                return;
            }
            for (auto& k : r->keep) {
                _keep.push_back(k);
            }
            _server->set_identities(std::move(r->identities));
            _run(_server->feed(bytes_of(_hello.data(), _hello.size())));
            if (!_ccs_on) {
                _ccs_on = true;   // after the first ClientHello, to the client's Finished (§D.4)
                _b->read.accept_ccs(true);
            }
            _drain_messages();
            _handshake_records();
        }

        // The whole messages the assembler holds, fed in turn
        void _drain_messages() {
            while (!_read_broken) {
                auto m = _b->assembler.next();
                if (!m) {
                    break;
                }
                if (_select && !_chosen && _hold_hello(*m)) {
                    break;   // the identities chosen first (_take_identities feeds it)
                }
                _run(_feed_machine(*m));
                if (_server && !_ccs_on) {
                    _ccs_on = true;   // after the first ClientHello, to the client's Finished (§D.4)
                    _b->read.accept_ccs(true);
                }
                if (_established()) {
                    break;
                }
            }
        }

        // The client's first flight; nothing for a server, which waits for
        // the ClientHello (and takes a change_cipher_spec only after it)
        SGCL_INLINE_HOT optional<io::error> _start() {
            if (_server) {
                return nullopt;
            }
            _b->read.accept_ccs(true);   // from the ClientHello to the server's Finished (§D.4)
            _run(_hs->start());
            return _read_broken;
        }

        SGCL_INLINE_HOT bool _established() const noexcept {
            return _server ? _server->established() : _hs->established();
        }

        // A connection of TLS 1.3: unless the version chosen is 1.2 (the
        // server's choice; a server's machine says so from the client's
        // first hello)
        SGCL_INLINE_HOT bool _tls13() const noexcept {
            return _server ? _server->result().version != Tls12 : _hs->result().version != Tls12;
        }

        SGCL_INLINE_HOT const Step& _feed_machine(span<const byte> m) {
            return _server ? _server->feed(m) : _hs->feed(m);
        }

        SGCL_INLINE_HOT void _release_step() noexcept {
            if (_server) {
                _server->release_step();
            } else {
                _hs->release_step();
            }
        }

        SGCL_INLINE_HOT void _on_alert(const Alert& a) noexcept {
            if (_server) {
                _server->on_record_alert(a);
            } else {
                _hs->on_record_alert(a);
            }
        }

        SGCL_INLINE_HOT crypto::x509::reason _verify_reason() const noexcept {
            return _server ? _server->verify_reason() : _hs->verify_reason();
        }

        SGCL_INLINE_HOT span<const byte> _pending_out() const noexcept {
            return bytes_of(_b->out.data(), _b->out.size());
        }

        SGCL_INLINE_HOT void _drop_out() noexcept {
            crypto::detail::secure_zero(_b->out.data(), _b->out.size());
            std::vector<uint8_t>().swap(_b->out);   // the handshake's flights: nothing kept after them
        }

        // The records of one content into the handshake's output
        void _queue(RecordProtection& w, ContentType type, const uint8_t* p, size_t n) noexcept {
            size_t at = 0;
            do {
                size_t k = std::min(n - at, MaxPlaintext);
                size_t before = _b->out.size();
                _b->out.resize(before + w.sealed_size(type, k));
                w.seal(type, bytes_of(p + at, k), _b->out.data() + before);
                at += k;
            } while (at < n);
        }

        // The machine's actions during the handshake (nothing else writes)
        void _run(const Step& step) noexcept {
            for (auto& a : step.actions) {
                switch (a.kind) {
                case Action::Kind::send: {
                    auto b = step.bytes(a);
                    if (_server && _server->established() && _tls13()) {
                        // TLS 1.3's NewSessionTicket goes with the server's
                        // first write: a client that writes and closes without
                        // a read would otherwise close over a ticket unread,
                        // which its kernel answers with a reset, and a ticket
                        // of a connection that never answers is never used.
                        // (TLS 1.2's final flight — [NewSessionTicket],
                        // change_cipher_spec, Finished — comes in the step that
                        // establishes and goes at once: the client waits for it)
                        _b->ticket.assign(reinterpret_cast<const uint8_t*>(b.data()), reinterpret_cast<const uint8_t*>(b.data()) + b.size());
                        break;
                    }
                    _queue(_b->write, ContentType::handshake, reinterpret_cast<const uint8_t*>(b.data()), b.size());
                    break;
                }
                case Action::Kind::change_cipher_spec: {
                    const uint8_t one = 1;
                    _queue(_b->write, ContentType::change_cipher_spec, &one, 1);
                    break;
                }
                case Action::Kind::install_read:
                    if (a.tls12) {
                        _b->read.install12(a.cipher, a.secret);
                    } else {
                        _b->read.install(a.cipher, a.secret);
                        if (_server && a.epoch == Epoch::handshake) {
                            _b->read.accept_clear_alert();   // the client's alert in the clear (RecordProtection)
                        }
                    }
                    _b->read_epoch = a.epoch;
                    if (auto k = _b->assembler.on_key_change(); !k) {
                        _fail_local(k.error(), "handshake");
                        return;
                    }
                    break;
                case Action::Kind::install_write:
                    if (a.tls12) {
                        _b->write.install12(a.cipher, a.secret);
                    } else {
                        _b->write.install(a.cipher, a.secret);
                    }
                    break;
                case Action::Kind::skip_early_data:
                    _b->read.skip_undecryptable(a.size);   // 0-RTT refused (§4.2.10)
                    break;
                case Action::Kind::new_ticket:   // a TLS 1.2 session, at the end of its handshake
                    _keep_session(step, a);
                    break;
                case Action::Kind::update_read:
                case Action::Kind::update_write:
                case Action::Kind::established:
                    break;
                case Action::Kind::alert:
                    _fail_local(Alert{a.alert, 0, a.what}, "handshake");
                    return;
                }
            }
        }

        // The records the framer holds, up to the handshake's end (the
        // records after the server's Finished are the application's: left
        // for the first read)
        void _handshake_records() {
            while (!_read_broken && !_established() && !_choosing) {
                auto rec = _b->framer.next();
                if (!rec) {
                    _fail_local(rec.error(), "handshake");
                    return;
                }
                if (rec->empty()) {
                    return;
                }
                auto o = _b->read.open(reinterpret_cast<uint8_t*>(rec->data()), rec->size());
                if (!o) {
                    _fail_local(o.error(), "handshake");
                    return;
                }
                if (o->type != ContentType::handshake && o->type != ContentType::invalid && !_b->assembler.empty() && (_server || _hs->hello_received()) && _tls13()) {
                    // §5.1: nothing between the parts of a handshake message
                    // (a change_cipher_spec, an alert), once the version is 1.3
                    _fail_local(Alert{AlertDescription::unexpected_message, 0, "a record between the parts of a handshake message"}, "handshake");
                    return;
                }
                switch (o->type) {
                case ContentType::invalid:
                    break;
                case ContentType::change_cipher_spec:
                    // TLS 1.2's read keys; 1.3's compatibility record: nothing
                    _run(_server ? _server->change_cipher_spec() : _hs->change_cipher_spec());
                    break;
                case ContentType::handshake:
                    if (auto p = _b->assembler.push(o->fragment, _b->read_epoch); !p) {
                        _fail_local(p.error(), "handshake");
                        return;
                    }
                    _drain_messages();
                    break;
                case ContentType::alert: {
                    auto a = read_alert(o->fragment);
                    if (!a) {
                        _fail_local(a.error(), "handshake");
                        return;
                    }
                    _on_alert(*a);
                    // before the server's hello (its records still in the
                    // clear): a range of its own, a server without TLS 1.3
                    // among the senders; a client's alert in the clear after
                    // the server's keys (RecordProtection::accept_clear_alert)
                    // says so: no key authenticates it
                    if (o->clear) {
                        _read_broken = remote_error(a->description, "handshake", string::concat(describe(), ": the alert came in the clear, unauthenticated"));
                    } else {
                        _read_broken = !_server && !_hs->hello_received() ? before_hello_error(a->description, "handshake", describe())
                                                                          : remote_error(a->description, "handshake", describe());
                    }
                    break;
                }
                default:
                    _fail_local(Alert{AlertDescription::unexpected_message, 0, "application data before the handshake's end"}, "handshake");
                    return;
                }
                _b->framer.consume();
            }
        }

        // A fatal alert of this side: sent (queued with the handshake's
        // output, or by the read side under the record mutex), and the
        // connection over
        void _fail_local(const Alert& a, const char* op) noexcept {
            if (_read_broken) {
                return;
            }
            if (!_established()) {
                if (_hs && !_hs->failed()) {
                    // a failure of the records, not of the machine (whose own
                    // alert comes here through _run): the machine ends too,
                    // and after the server's hello the keys for the alert go
                    // first, as for its own
                    for (auto& k : _hs->fail(a).actions) {
                        if (k.kind == Action::Kind::change_cipher_spec) {
                            const uint8_t one = 1;
                            _queue(_b->write, ContentType::change_cipher_spec, &one, 1);
                        } else if (k.kind == Action::Kind::install_write) {
                            _b->write.install(k.cipher, k.secret);
                        }
                    }
                }
                const uint8_t bytes[2] = {uint8_t(Alert{a.description}.fatal() ? 2 : 1), uint8_t(a.description)};
                _queue(_b->write, ContentType::alert, bytes, 2);
            }
            if (_verify_reason() != crypto::x509::reason::none) {
                _read_broken = certificate_error(_verify_reason(), op, describe());
            } else if (a.what && std::string_view(a.what).starts_with(ClosedKeyPrefix)) {
                // a key of the config closed (its close(), DESIGN 1101): the closed error, which key in the path
                _read_broken = io::error(io::errc::closed, op, string::concat(describe(), ": ", std::string_view(a.what).substr(ClosedKeyPrefix.size())));
            } else if (a.what && std::string_view(a.what).starts_with("DANE:")) {
                // DANE's refusal says why in the path (no reason of crypto::x509's fits it)
                _read_broken = local_error(a.description, op, string::concat(describe(), ": ", string(a.what)));
            } else {
                _read_broken = local_error(a.description, op, describe());
            }
        }

        // --- reading, without I/O -------------------------------------------------

        SGCL_INLINE_HOT optional<io::error> _took(size_t n) noexcept {
            if (n == 0) {
                if (_b->framer.buffered() > 0) {
                    return io::error(io::errc::unexpected_eof, "read", describe());
                }
                _eof = true;   // no close_notify: the end of the stream, as the transport's
                return nullopt;
            }
            _b->framer.commit(n);
            return nullopt;
        }

        // One step of a read: bytes for the reader, a need of more from
        // the transport, something to write first, or the end
        ReadStep _read_step(span<byte> buffer) noexcept {
            for (;;) {
                auto s = _read_once(buffer);
                if (s.kind != ReadStep::Kind::again) {
                    return s;
                }
            }
        }

        ReadStep _read_once(span<byte> buffer) noexcept {
            ReadStep s;
            Block& b = *_b;
            if (b.plain_at < b.plain_end) {
                size_t n = std::min(buffer.size(), b.plain_end - b.plain_at);
                sgcl::detail::copy_bytes(buffer.data(), b.plain + b.plain_at, n);
                b.plain_at += n;
                if (b.plain_at == b.plain_end) {   // all of it read: the block back, zeroed
                    RecordBlocks::give(b.plain, RecordBlocks::Large, b.plain_end);
                    b.plain = nullptr;
                    b.plain_at = b.plain_end = 0;
                }
                s.kind = ReadStep::Kind::bytes;
                s.n = n;
                return s;
            }
            if (_read_broken) {   // its own field: a write's failure never ends a read
                _end_read();
                _end_export();
                s.kind = ReadStep::Kind::failed;
                s.error = *_read_broken;
                return s;
            }
            if (_eof) {
                _end_read();
                s.kind = ReadStep::Kind::bytes;
                s.n = 0;
                return s;
            }
            // the read keys, the machine and its resumption secret used
            // inside the read direction's gate: zeroed by the end of the
            // reading (_end_read: here, or close() beside the read) only
            // when no record is being opened
            if (!b.read_gate.enter()) {
                (void)b.read_gate.leave();   // zeroed already: no claim to make
                s.kind = ReadStep::Kind::failed;
                s.error = net::detail::closed_error("read", describe());
                return s;
            }
            s = _read_record(buffer);
            if (_read_broken || _eof) {
                (void)b.read_gate.end();   // inside: never the claim, which leave() makes
            }
            if (b.read_gate.leave()) {
                _wipe_read();
            }
            if (_read_broken) {
                _end_export();
                if (_read_fatal.load(std::memory_order_acquire)) {
                    _record.end();   // the peer's fatal alert: nothing more is written (a failure of ours sends its alert first, _queue_wants)
                }
            }
            return s;
        }

        // The record part of a read step, inside the read direction's gate
        ReadStep _read_record(span<byte> buffer) noexcept {
            ReadStep s;
            Block& b = *_b;
            auto rec = b.framer.next();
            if (!rec) {
                _read_failed(rec.error());
                s.kind = ReadStep::Kind::reply;
                return s;
            }
            if (rec->empty()) {
                return s;   // more
            }
            uint8_t* r = reinterpret_cast<uint8_t*>(rec->data());
            const size_t size = rec->size();
            // the plaintext straight into the reader's buffer when all of
            // the record's fits there, else through the unmanaged buffer
            const bool direct = size >= HeaderSize + TagSize && buffer.size() >= size - HeaderSize - TagSize && b.read.installed();
            auto o = direct ? b.read.open(r, size, reinterpret_cast<uint8_t*>(buffer.data())) : b.read.open(r, size);
            if (!o) {
                _read_failed(o.error());
                s.kind = ReadStep::Kind::reply;
                return s;
            }
            const ContentType type = o->type;
            if (type != ContentType::handshake && type != ContentType::invalid && !b.assembler.empty() && _tls13()) {
                // RFC 8446 §5.1: no other record between the parts of a
                // handshake message split over records (a NewSessionTicket,
                // a KeyUpdate); TLS 1.2 lets them interleave (RFC 5246 §6.2.1)
                if (direct) {
                    crypto::detail::secure_zero(buffer.data(), size - HeaderSize - TagSize);
                }
                b.framer.consume();
                _read_failed(Alert{AlertDescription::unexpected_message, 0, "a record between the parts of a handshake message"});
                s.kind = ReadStep::Kind::reply;
                return s;
            }
            if (type == ContentType::application_data) {
                const size_t n = o->fragment.size();
                if (direct) {
                    b.framer.consume();
                    if (n == 0) {
                        s.kind = ReadStep::Kind::again;   // an empty record: read on
                        return s;
                    }
                    s.kind = ReadStep::Kind::bytes;
                    s.n = n;
                    return s;
                }
                if (n == 0) {
                    b.framer.consume();
                    s.kind = ReadStep::Kind::again;   // an empty record: read on
                    return s;
                }
                b.plain = RecordBlocks::take(RecordBlocks::Large);
                sgcl::detail::copy_bytes(b.plain, o->fragment.data(), n);
                b.plain_at = 0;
                b.plain_end = n;
                b.framer.consume();
                s.kind = ReadStep::Kind::again;
                return s;
            }
            // control records: their bytes out of the reader's buffer
            // once taken
            if (type == ContentType::handshake) {
                auto p = b.assembler.push(o->fragment, Epoch::application);
                if (direct) {
                    crypto::detail::secure_zero(buffer.data(), size - HeaderSize - TagSize);
                }
                b.framer.consume();
                if (!p) {
                    _read_failed(p.error());
                    s.kind = ReadStep::Kind::reply;
                    return s;
                }
                while (auto m = b.assembler.next()) {
                    if (!_after_handshake(*m)) {
                        break;
                    }
                }
                s.kind = _wants() ? ReadStep::Kind::reply : ReadStep::Kind::again;
                return s;
            }
            if (type == ContentType::alert) {
                auto a = read_alert(o->fragment);
                if (direct) {
                    crypto::detail::secure_zero(buffer.data(), size - HeaderSize - TagSize);
                }
                b.framer.consume();
                if (!a) {
                    _read_failed(a.error());
                    s.kind = ReadStep::Kind::reply;
                    return s;
                }
                if (a->description == AlertDescription::close_notify) {
                    _eof = true;
                    s.kind = ReadStep::Kind::again;
                return s;
                }
                if (a->description == AlertDescription::user_canceled) {
                    s.kind = ReadStep::Kind::again;
                return s;   // a warning; the close_notify follows
                }
                // the peer's fatal alert: nothing sent back, the writes
                // after it refused (the error first, then the flag)
                _read_broken = remote_error(a->description, "read", describe());
                _read_fatal.store(true, std::memory_order_release);
                s.kind = ReadStep::Kind::again;
                return s;
            }
            b.framer.consume();   // a compatibility change_cipher_spec dropped
            s.kind = ReadStep::Kind::again;
            return s;
        }

        // A message after the handshake: a NewSessionTicket's session to
        // the cache, KeyUpdate taken (§4.6); false when it ended the
        // connection. _feed_machine throws nothing here (DESIGN 1151): after
        // the handshake either machine is connected or failed, and feed
        // answers a failed one at once and hands a connected one's message
        // to _after or _after12, both noexcept; what may throw (a chain
        // verified against the system's roots, read through io::read_file)
        // runs in the handshake's states alone
        bool _after_handshake(span<const byte> m) noexcept {
            // rules-lint: ok E7: after the handshake feed() answers a failed machine at once, a connected one by noexcept _after/_after12 (DESIGN 1151)
            bool ok = _take_after_handshake(_feed_machine(m));
            _release_step();
            return ok;
        }

        bool _take_after_handshake(const Step& step) noexcept {
            for (auto& a : step.actions) {
                switch (a.kind) {
                case Action::Kind::new_ticket:
                    _keep_session(step, a);
                    break;
                case Action::Kind::update_read:
                    _b->read.update();
                    if (auto k = _b->assembler.on_key_change(); !k) {
                        _read_failed(k.error());
                        return false;
                    }
                    break;
                case Action::Kind::send:
                    _want_key_update.store(true, std::memory_order_release);   // KeyUpdate(update_not_requested), then the write keys updated
                    break;
                case Action::Kind::alert:
                    _read_failed(Alert{a.alert, 0, a.what});
                    return false;
                default:
                    break;
                }
            }
            return true;
        }

        // A ticket's session into the cache: the ticket copied, the PSK (a
        // 1.2 session's master secret) into an unmanaged block of its own
        void _keep_session(const Step& step, const Action& a) noexcept {
            if (!_cache || !_hs) {
                return;
            }
            tracked_ptr<Session> s = make_tracked<Session>();
            s->version = a.tls12 ? Tls12 : Tls13;
            s->cipher = uint16_t(a.cipher);
            sgcl::detail::copy_bytes(s->session_id, a.session_id, a.session_id_size);
            s->session_id_size = a.session_id_size;
            s->group = a.group;
            auto ticket = step.bytes(a);
            s->ticket.assign(ticket.data(), ticket.data() + ticket.size());
            s->psk = std::make_unique<Secret>();
            std::memcpy(s->psk->bytes, a.secret.bytes, sizeof a.secret.bytes);
            s->psk->size = a.secret.size;
            s->received_ms = a.issued_ms;
            s->lifetime = a.lifetime;
            s->age_add = a.age_add;
            s->peer_certificates = _hs->result().peer_certificates;
            s->verified = _hs->result().verified;
            if (a.tls12 && _hold12) {
                drop_held_session();
                _held12 = s;   // until the check of revocation passes (release_held_session)
                return;
            }
            _cache->put(_cache_key, s);
        }

        // A failure of the read side, with the alert it sends: the error
        // first, then the alert stored (the write side that takes it reads
        // the error)
        void _read_failed(const Alert& a) noexcept {
            if (!_read_broken) {
                _read_broken = local_error(a.description, "read", describe());
                _want_alert.store(uint8_t(a.description), std::memory_order_release);
            }
        }

        // --- writing, without I/O (under the record mutex) --------------------------
        //
        // Every record sealed goes to the queue of the connection's output
        // (records in their order, ciphertext) and leaves it as the transport
        // takes it: whole in a write that waits, in part in one that tries,
        // the tail then kept for whichever write comes next.

        SGCL_INLINE_HOT net::detail::ConnImpl& _t() const noexcept {
            return net::detail::ConnectionAccess::impl(_transport);
        }

        SGCL_INLINE_HOT bool _wants() const noexcept {
            return _want_key_update.load(std::memory_order_acquire) || _want_alert.load(std::memory_order_acquire) != NoAlert;
        }

        SGCL_INLINE_HOT optional<io::error> _writable() noexcept {
            if (_write_broken) {
                return _write_broken;
            }
            if (_read_fatal.load(std::memory_order_acquire)) {   // the peer's fatal alert read: _read_broken written before
                _write_broken = _read_broken;
                _record.end();
                return _write_broken;
            }
            if (_write_closed || _record.gone()) {   // gone: the connection closed while this write waited
                return net::detail::closed_error("write", describe());
            }
            return nullopt;
        }

        SGCL_INLINE_HOT size_t _unsent_size() const noexcept {
            return _b->queue.size() - _b->queue_sent;
        }

        SGCL_INLINE_HOT span<const byte> _unsent() const noexcept {
            return bytes_of(_b->queue.data() + _b->queue_sent, _unsent_size());
        }

        SGCL_INLINE_HOT void _sent(size_t n) noexcept {
            _b->queue_sent += n;
            if (_b->queue_sent == _b->queue.size()) {
                _b->queue.clear();
                _b->queue_sent = 0;
            }
        }

        // At a write's end: a large write's room not kept for the
        // connection's life (the queue holds a small response's records)
        SGCL_INLINE_HOT void _trim() noexcept {
            if (!_unsent_size() && _b->queue.capacity() > RecordBlocks::Small) {
                // the room of a large write back to the thread, for the
                // next large write of any of its connections (a malloc
                // and a free a large response before), none kept by this one
                QueueBytes room;
                room.swap(_b->queue);
                auto& spare = _spare();
                if (room.capacity() <= SpareLimit && room.capacity() > spare.capacity()) {
                    room.clear();
                    spare.swap(room);
                }
            }
        }

        // Room for `more` bytes past what the queue holds, and for `want`
        // when it is empty (a batch of records: taken at once, not grown
        // into by doubling): the thread's spare room when it has enough
        SGCL_INLINE_HOT void _room(size_t more, size_t want = 0) noexcept {
            auto& q = _b->queue;
            if (q.empty() && q.capacity() < more) {
                want = std::max(want, more);
                auto& spare = _spare();
                if (spare.capacity() >= want) {
                    q.swap(spare);
                } else {
                    q.reserve(want);
                }
            }
        }

        static constexpr size_t SpareLimit = size_t(128) << 10;
        static constexpr size_t BatchBytes = size_t(48) << 10;   // the records of a write of pieces sealed before one write to the transport

        static QueueBytes& _spare() noexcept {
            thread_local QueueBytes spare;
            return spare;
        }

        SGCL_INLINE_HOT void _append(ContentType type, const uint8_t* p, size_t n) noexcept {
            _room(_b->write.sealed_size(type, n));
            auto& q = _b->queue;
            size_t at = q.size();
            q.resize(at + _b->write.sealed_size(type, n));
            _b->write.seal(type, bytes_of(p, n), q.data() + at);
        }

        SGCL_INLINE_HOT void _append_key_update() noexcept {
            const uint8_t ku[5] = {uint8_t(HandshakeType::key_update), 0, 0, 1, 0};
            _append(ContentType::handshake, ku, 5);
            _b->write.update();
        }

        // What the read side asked for: the KeyUpdate answer, the fatal
        // alert. True when it was the alert: the read side has failed, its
        // error (written before the alert was stored) now the writes' too,
        // and nothing may follow the alert
        bool _queue_wants() noexcept {
            const bool key_update = _want_key_update.exchange(false, std::memory_order_acq_rel);
            const uint8_t alert = _want_alert.exchange(NoAlert, std::memory_order_acq_rel);
            if (alert != NoAlert && !_write_broken) {
                _write_broken = _read_broken;
                _record.end();   // the alert the last record under the write keys
            }
            if (_write_closed || _record.gone()) {
                return alert != NoAlert;
            }
            if (!_b->ticket.empty()) {
                for (size_t at = 0; at < _b->ticket.size(); at += MaxPlaintext) {
                    _append(ContentType::handshake, _b->ticket.data() + at, std::min(MaxPlaintext, _b->ticket.size() - at));
                }
                std::vector<uint8_t>().swap(_b->ticket);
            }
            if (key_update) {
                _append_key_update();
            }
            if (alert != NoAlert) {
                const uint8_t bytes[2] = {uint8_t(Alert{AlertDescription(alert)}.fatal() ? 2 : 1), alert};
                _append(ContentType::alert, bytes, 2);
            }
            return alert != NoAlert;
        }

        SGCL_INLINE_HOT size_t _record_limit() const noexcept {
            uint16_t l = _server ? 0 : _hs->result().record_size_limit;   // a server answers no record_size_limit in v1
            return l ? std::min(MaxPlaintext, size_t(l) - 1) : MaxPlaintext;
        }

        // One record of data from `from` (a KeyUpdate first when the keys
        // near their limit, §5.5): the plaintext taken
        SGCL_INLINE_HOT size_t _seal_record(span<const byte> data, size_t from) noexcept {
            if (_b->write.needs_update()) {
                _append_key_update();
            }
            size_t n = std::min(data.size() - from, _record_limit());
            _append(ContentType::application_data, reinterpret_cast<const uint8_t*>(data.data()) + from, n);
            return n;
        }

        // One record of the pieces from byte `from` of them all: its
        // plaintext copied into its place in the queue, sealed there (a
        // KeyUpdate first when the keys near their limit, §5.5); the
        // plaintext taken
        size_t _seal_parts(const net::detail::WritePart* parts, size_t n, size_t total, size_t from) noexcept {
            if (_b->write.needs_update()) {
                _append_key_update();
            }
            const size_t k = std::min(total - from, _record_limit());
            const size_t record = _b->write.sealed_size(ContentType::application_data, k);
            _room(record, total - from > k ? BatchBytes + MaxRecord : 0);
            auto& q = _b->queue;
            const size_t at = q.size();
            q.resize(at + _b->write.sealed_size(ContentType::application_data, k));
            uint8_t* body = q.data() + at + HeaderSize;
            size_t skip = from;
            size_t w = 0;
            for (size_t i = 0; i < n && w < k; ++i) {
                const size_t size = parts[i].size();
                if (skip >= size) {
                    skip -= size;
                    continue;
                }
                const size_t take = std::min(size - skip, k - w);
                sgcl::detail::copy_bytes(body + w, parts[i].data() + skip, take);
                w += take;
                skip = 0;
            }
            _b->write.seal(ContentType::application_data, bytes_of(body, k), q.data() + at);
            return k;
        }

        // The plaintext of a write of pieces its try sealed already: its
        // record starts at `from` of the same pieces, where the try stopped
        SGCL_INLINE_HOT size_t _skip_sealed_parts(size_t from) noexcept {
            size_t n = _sealed_size && from == _sealed_from ? _sealed_size : 0;
            _drop_sealed();
            return n;
        }

        // A record of an earlier try forgotten: a new write seals all of
        // its own data (the record's tail still goes first, as queued)
        SGCL_INLINE_HOT void _drop_sealed() noexcept {
            _sealed_size = 0;
            _sealed_from = 0;
        }

        // Where a write starts in its data: for the rest of a try (the *_rest
        // entry points, whose data starts where the try stopped, by the
        // contract of ConnImpl), past the record the try sealed and kept;
        // for a new write at 0, anything kept forgotten. By the contract, not
        // by the data's address: the caller's buffer may have moved since
        // the try (a TLS connection's queue over this one grows), and a new
        // write may reuse the address of one whose rest was dropped
        SGCL_INLINE_HOT size_t _rest_start(size_t size, bool rest) noexcept {
            const size_t n = rest && _sealed_size && size >= _sealed_size ? _sealed_size : 0;
            _drop_sealed();
            return n;
        }

        // The transport's writes of _unsent(): the rest form while its last
        // try took part of it (_t_kept), so that a TLS transport does not
        // seal again the record it kept of that try
        expected<size_t, io::error> _t_try(span<const byte> d) {
            auto w = _t_kept ? _t().try_raw_write_rest(d) : _t().try_raw_write(d);
            _t_kept = w && *w < d.size();
            return w;
        }

        expected<size_t, io::error> _t_write(span<const byte> d) {
            auto w = _t_kept ? _t().raw_write_rest(d) : _t().raw_write(d);
            _t_kept = w && *w < d.size();
            return w;
        }

        // (a waiting write takes all of it or fails: nothing kept after it)
        async::task<expected<size_t, io::error>> _t_await(span<const byte> d) noexcept {
            return std::exchange(_t_kept, false) ? _t().awaited_raw_write_rest(d) : _t().awaited_raw_write(d);
        }

        // None after a failure of either side: the writes' own, the peer's
        // fatal alert, the read side's alert (taken, or still to be taken)
        SGCL_INLINE_HOT bool _queue_close_notify() noexcept {
            if (_write_closed || _write_broken || _read_fatal.load(std::memory_order_acquire) || _want_alert.load(std::memory_order_acquire) != NoAlert ||
                !_b->write.installed() || _record.gone()) {
                return false;
            }
            const uint8_t bytes[2] = {1, 0};
            _append(ContentType::alert, bytes, 2);
            _write_closed = true;
            _record.end();   // close_notify the last record under the write keys
            return true;
        }

        optional<io::error> _flush_block() {
            while (_unsent_size()) {
                auto w = _t_write(_unsent());
                if (!w) {
                    return _break(w.error());
                }
                _sent(*w);
            }
            return nullopt;
        }

        // What the transport takes now; true when nothing is left
        SGCL_INLINE_HOT expected<bool, io::error> _flush_try() {
            if (!_unsent_size()) {
                return true;
            }
            auto w = _t_try(_unsent());
            if (!w) {
                return unexpected(_break(w.error()));
            }
            _sent(*w);
            return _unsent_size() == 0;
        }

        // What the transport takes now, a failure not recorded (close());
        // true when nothing is left
        bool _flush_quiet() {
            while (_unsent_size()) {
                auto w = _t_try(_unsent());
                if (!w || *w == 0) {
                    return false;
                }
                _sent(*w);
            }
            return true;
        }

        // The read side's wants written when the record is free; a writer
        // that held it checks again after letting go, so none is left behind
        void _drain_try() {
            while (_wants() && _record.try_lock()) {
                (void)_queue_wants();
                (void)_flush_try();
                _record.unlock();
            }
        }

        // A failure of the transport's write, the write side's alone (under
        // the record mutex)
        io::error _break(const io::error& e) noexcept {
            if (!_write_broken) {
                _write_broken = e;
                _record.end();   // under the record: the keys zeroed as it is let go
                _end_export();
            }
            return e;
        }

        // --- the end of the work: the secrets zeroed (RULES 3.17) -----------------------
        //
        // Three secrets outlive the handshake: each direction's keys (with
        // its traffic secret, for KeyUpdate), the client's resumption master
        // secret (for the tickets after the handshake) and the exporter's.
        // Each has a gate of its uses (WipeGate, record.h): the write keys
        // the record's lock (RecordLock), the read keys and the resumption
        // secret the read direction's (Block::read_gate, around the opening
        // of a record in _read_once), the exporter's its own (an export).
        // The end of each is marked where the work it serves ends — the
        // write keys at close, a failure of the writes, the read side's
        // failure taken by the writes, close_notify written; the read keys
        // and the resumption secret at close, a failure of the reads, the
        // peer's close_notify or the transport's end; the exporter at close
        // or a failure either way — and the secret is zeroed then, or by the
        // use in progress as it ends. A failed handshake ends all three

        // A failed handshake (on the thread that drove it, before the
        // connection was given out): the machine's handshake secrets too
        void _end_failed() noexcept {
            if (_server) {
                _server->abandon();
            } else if (_hs) {
                _hs->abandon();
            }
            _b->assembler.release();   // a message held or in part given back now, not at the sweep (DESIGN 1413)
            _end_work();
        }

        void _end_work() noexcept {
            _record.end();
            _end_read();
            _end_export();
        }

        void _end_read() noexcept {
            if (_b->read_gate.end()) {
                _wipe_read();
            }
        }

        void _wipe_read() noexcept {
            _b->read.wipe();
            if (_hs) {
                _hs->wipe_resumption();
            }
        }

        void _end_export() const noexcept {
            if (_export_gate.end()) {
                _wipe_export();
            }
        }

        void _wipe_export() const noexcept {
            if (_server) {
                _server->wipe_exporter();
            } else if (_hs) {
                _hs->wipe_exporter();
            }
        }
    };
}
