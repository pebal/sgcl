//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/http/detail/wire.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/checked.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/io/detail/gathered.h>
#include <sgcl/io/error.h>
#include <sgcl/net/error.h>
#include <src/net/http/detail/h2/error.h>
#include <src/net/http/detail/parser.h>
#include <src/net/http/detail/wire.h>
#include <src/net/http/detail/wire_state.h>
#include <sgcl/core/detail/ingress_string.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::net::http::detail {
    constinit std::atomic<void (*)(const Wire&, span<const byte>)> resize_test_hook = {nullptr};

    namespace {
        // stop_read's read deadline: long past (time_point() would remove it)
        constexpr time_point StoppedDeadline = time_point(time_point::duration(1));
    }

    constinit NoBody no_body;

    auto Body::read_text() noexcept -> async::task<expected<string, io::error>> {
        if (_framing.kind == Framing::length && _read_total == 0 && !_done && !_failed && _framing.length) {
            if (_limit && _framing.length > _limit) {
                co_return fail(_too_large());
            }
            const size_t n = static_cast<size_t>(_framing.length);
            if (_memory) {
                // a body in memory: its string made of it at once
                string text(std::string_view(reinterpret_cast<const char*>(_memory->bytes.data()), n));
                _remaining = 0;
                _read_total = n;
                _done = true;
                _finish(true);
                co_return text;
            }
            if (!_h2 && !_before && _wire->buffered() >= n) {
                // the whole body in the wire's buffer already (a small
                // request's, come with its head): taken without a read
                string text(_wire->view().substr(0, n));
                if (_wipe) [[unlikely]] {
                    _wire->consume_wiping(n);   // the program reads a secret body as text: its choice, the buffer still wiped
                } else {
                    _wire->consume(n);
                }
                _remaining = 0;
                _read_total = n;
                _done = true;
                _finish(true);
                co_return text;
            }
        }
        if (_declared()) {
            // read straight into the string's own object, its room grown
            // as the bytes come (IngressString: the declared length or
            // what has come plus 64 KiB, doubling, never past the length)
            const size_t n = static_cast<size_t>(_framing.length);
            sgcl::detail::IngressString text;
            text.begin(n, _arrived());
            while (text.missing()) {
                size_t room = 0;
                char* at = text.room(room);
                auto r = co_await _checked_read(span<byte>(reinterpret_cast<byte*>(at), room));   // lent: the frame's `text` holds the room
                if (!r) {
                    co_return fail(r);
                }
                if (*r == 0) {
                    break;
                }
                text.added(*r);
            }
            if (_h2 && !_done && !_failed) {
                auto end = co_await _h2->wait_end();
                if (!end) {
                    co_return fail(_fail(end.error()));
                }
                _done = true;
                _finish(true);
            }
            co_return text.finish();
        }
        io::detail::Gathered all;
        _first_room(all);
        for (;;) {
            auto r = co_await _checked_read(all.room());   // lent: the frame's `all` holds the room
            if (!r) {
                co_return fail(r);
            }
            if (*r == 0) {
                co_return all.take_text();
            }
            all.added(*r);
        }
    }

    auto Body::read_everything() noexcept -> async::task<expected<vector<byte>, io::error>> {
        if (_framing.kind == Framing::length && _read_total == 0 && !_done && !_failed && _limit && _framing.length > _limit) {
            co_return fail(_too_large());
        }
        if (_declared()) {
            // read straight into the vector, its room grown as the bytes
            // come (IngressReserve: the declared length or what has come
            // plus 64 KiB, doubling, never past the length); a step's
            // bytes copied once into the next, the old room left to the
            // collector
            const size_t n = static_cast<size_t>(_framing.length);
            sgcl::detail::IngressReserve reserve{.declared = n, .arrived = _arrived()};
            vector<byte> all;
            all.reserve(reserve.initial());   // exactly: a step's room is IngressReserve's, never the vector's own doubling
            sgcl::detail::VectorOverwrite::resize(all, reserve.initial());
            size_t got = 0;
            while (got < n) {
                if (got == all.size()) {
                    const size_t next = reserve.next(got);
                    all.reserve(next);
                    sgcl::detail::VectorOverwrite::resize(all, next);
                }
                auto r = co_await async_read(all.as_slice(got, all.size() - got));
                if (!r) {
                    co_return fail(r);
                }
                if (*r == 0) {
                    break;
                }
                got += *r;
            }
            all.resize(got);
            // HTTP/2: the length is met, but the stream may end later,
            // with trailers (HEADERS and END_STREAM after the DATA):
            // everything is its end, the trailers readable after it
            if (_h2 && !_done && !_failed) {
                auto end = co_await _h2->wait_end();
                if (!end) {
                    co_return fail(_fail(end.error()));
                }
                _done = true;
                _finish(true);
            }
            co_return all;
        }
        io::detail::Gathered all;
        _first_room(all);
        for (;;) {
            auto r = co_await _checked_read(all.room());   // lent: the frame's `all` holds the room
            if (!r) {
                co_return fail(r);
            }
            if (*r == 0) {
                co_return all.take();
            }
            all.added(*r);
        }
    }

    void Body::set_wipe() noexcept {
        _wipe = true;
        if (_wire) {
            _wire->wipe = true;   // for the connection's life (DESIGN 1608)
        }
    }

    auto Body::read_secret() noexcept -> async::task<expected<crypto::secret_bytes, io::error>> {
        if (_framing.kind == Framing::length && _read_total == 0 && !_done && !_failed && _limit && _framing.length > _limit) {
            co_return fail(_too_large());
        }
        const bool declared = _declared();
        const sgcl::detail::IngressReserve reserve{.declared = declared ? _framing.length : uint64_t(-1), .arrived = _arrived()};
        crypto::secret_bytes room(declared ? reserve.initial() : std::max<size_t>(1024, _arrived()));
        size_t got = 0;
        for (;;) {
            if (got == room.size()) {
                if (declared && got == _framing.length) {
                    break;   // the length met
                }
                crypto::secret_bytes bigger(declared ? reserve.next(got) : room.size() * 2);
                sgcl::detail::copy_bytes(bigger.as_span().data(), room.as_span().data(), got);
                room = std::move(bigger);   // the old block zeroed as it goes
            }
            auto r = co_await _checked_read(span<byte>(room.as_span().data() + got, room.size() - got));   // lent: the frame's `room` holds it
            if (!r) {
                co_return fail(r);
            }
            if (*r == 0) {
                break;
            }
            got += *r;
        }
        if (_h2 && declared && !_done && !_failed) {
            auto end = co_await _h2->wait_end();   // the length met: trailers may still come (read_everything)
            if (!end) {
                co_return fail(_fail(end.error()));
            }
            _done = true;
            _finish(true);
        }
        room.resize(got);   // a shrink zeroes what it drops
        co_return room;
    }

    auto Body::discard(uint64_t most) noexcept -> async::task<bool> {
        if (_h2) {
            co_return _h2_discard();
        }
        if (_memory) {
            co_return discard_buffered();
        }
        uint64_t dropped = 0;
        // the call before the first read (a 100 Continue) is never made
        // for bytes that are dropped: the response has gone (the server
        // ends a connection whose 100 was not sent instead of draining it)
        _before = {};
        while (!_done && !_failed) {
            if (!_wire->buffered()) {
                _arm();
                auto r = co_await _wire->fill();
                if (!r) {
                    (void)_fail(r.error());
                    break;
                }
                if (*r == 0) {
                    if (_framing.kind != Framing::until_close) {
                        (void)_fail(io::error(io::errc::unexpected_eof, "read", "body"));
                        break;
                    }
                    _done = true;
                }
            }
            auto n = _drop_buffered();
            if (!n) {
                (void)_fail(n.error());
                break;
            }
            _read_total += *n;
            if (_limit && _read_total > _limit) {
                _error_status = 413;
                (void)_fail(net::detail::net_error(net::errc::body_too_large, "read", "body"));
                break;
            }
            if (_done) {
                _finish(true);
                break;
            }
            dropped += *n;
            if (dropped > most) {
                break;
            }
        }
        co_return _done && !_failed;
    }

    bool Body::discard_buffered() {
        if (_h2) {
            return _h2_discard();
        }
        if (_memory) {
            if (!_done && !_failed) {
                _read_total += _remaining;
                _remaining = 0;
                _done = true;
                _finish(true);
            }
            return _done && !_failed;
        }
        while (!_done && !_failed && _wire->buffered()) {
            if (_framing.kind == Framing::chunked) {
                auto s = _chunked_step(size_t(-1));
                if (s.error) {
                    return false;
                }
                _wipe_chunk(s);
            } else if (_framing.kind == Framing::length) {
                size_t n = size_t(std::min<uint64_t>(_remaining, _wire->buffered()));
                _consume(n);
                _remaining -= n;
                if (_remaining == 0) {
                    _done = true;
                }
            } else {
                return false;
            }
        }
        if (_done) {
            _finish(true);
        }
        return _done;
    }

    bool Body::_h2_discard() {
        if (_done) {
            return !_failed;
        }
        if (_h2->drop_buffered()) {
            _done = true;
            _finish(true);
            return true;
        }
        _h2->owner->reset(_h2->id, h2::ErrorCode::cancel);
        _finish(false);
        return false;
    }

    auto Body::_read(span<byte> out) noexcept -> async::task<expected<size_t, io::error>> {
        if (_memory) {
            const size_t at = size_t(_framing.length - _remaining);
            const size_t n = size_t(std::min<uint64_t>(_remaining, out.size()));
            sgcl::detail::copy_bytes(out.data(), _memory->bytes.data() + at, n);
            _remaining -= n;
            if (_remaining == 0) {
                _done = true;
            }
            co_return n;
        }
        if (_h2) {
            auto r = co_await _h2->read(out);
            if (r && (*r == 0 || _h2->ended())) {
                _done = true;   // the last bytes read: the end known without another read
            }
            co_return r;
        }
        switch (_framing.kind) {
            case Framing::none:
                _done = true;
                co_return size_t(0);
            case Framing::length: {
                size_t want = size_t(std::min<uint64_t>(_remaining, out.size()));
                if (_wipe && _wire->buffered()) [[unlikely]] {
                    const size_t n = _wire->take_wiping(out.first(want));   // a secret body's: zeroed where it lay (DESIGN 1608)
                    _remaining -= n;
                    if (_remaining == 0) {
                        _done = true;
                    }
                    co_return n;
                }
                _arm();
                auto r = co_await _wire->read_lent(out.first(want));
                if (!r) {
                    co_return fail(r);
                }
                if (*r == 0) {
                    co_return fail(io::error(io::errc::unexpected_eof, "read", "body"));
                }
                _remaining -= *r;
                if (_remaining == 0) {
                    _done = true;
                }
                co_return *r;
            }
            case Framing::until_close: {
                if (_wipe && _wire->buffered()) [[unlikely]] {
                    co_return _wire->take_wiping(out);
                }
                _arm();
                auto r = co_await _wire->read_lent(out);
                if (r && *r == 0) {
                    _done = true;
                }
                co_return r;
            }
            case Framing::chunked: {
                for (;;) {
                    if (_wire->buffered()) {
                        auto s = _chunked_step(out.size());
                        if (s.error) {
                            co_return fail(_framing_error());
                        }
                        if (s.data_size) {
                            sgcl::detail::copy_bytes(out.data(), s.data, s.data_size);
                            _wipe_chunk(s);
                            co_return s.data_size;
                        }
                        if (_done) {
                            co_return size_t(0);
                        }
                        if (_wire->buffered()) {
                            continue;
                        }
                    }
                    if (_chunked && _chunked->data_left()) {
                        // the rest of a chunk's data, the buffer empty:
                        // read straight into out, as much as it takes
                        const size_t want = size_t(std::min<uint64_t>(_chunked->data_left(), out.size()));
                        _arm();
                        auto r = co_await _wire->read_lent(out.first(want));
                        if (!r) {
                            co_return fail(r);
                        }
                        if (*r == 0) {
                            co_return fail(io::error(io::errc::unexpected_eof, "read", "body"));
                        }
                        _chunked->data_taken(*r);
                        co_return *r;
                    }
                    _arm();
                    auto r = co_await _wire->fill();
                    if (!r) {
                        co_return fail(r);
                    }
                    if (*r == 0) {
                        co_return fail(io::error(io::errc::unexpected_eof, "read", "body"));
                    }
                }
            }
        }
        co_return size_t(0);
    }

    bool Body::_declared() const noexcept {
        return _framing.kind == Framing::length && _read_total == 0 && !_done && !_failed && _framing.length;
    }

    size_t Body::_arrived() const noexcept {
        return _memory ? size_t(_remaining) : _h2 ? _h2->buffered() : _wire->buffered();
    }

    void Body::_arm() noexcept {
        if (_idle > duration::zero() && !_wire->buffered()) {
            const time_point by = sgcl::clock::now() + _idle;
            _wire->connection().set_read_deadline(_cap != time_point() && _cap < by ? _cap : by);
            _wire->idle_armed = true;
            _wire->idle_cap = _cap;
        }
        // a stop's deadline kept: its flag stored before its deadline, read
        // here after this read's own (both sequentially consistent), so a
        // stop beside an arming is seen by one side or the other
        if (_claim.load(std::memory_order_seq_cst) & Stopped) [[unlikely]] {
            _wire->connection().set_read_deadline(StoppedDeadline);
        }
    }

    // A stop and the end claim on one word: a stop that comes first is seen
    // by the end, which is then unclean (the connection closed, not pooled,
    // so that the stop's deadline, set after its claim, reaches no other
    // request); an end that comes first is seen by the stop, which then
    // touches nothing (package 1412, round 4: the review's R3-F1)
    void Body::stop_read() {
        if (_memory) {
            return;   // read from memory: nothing waits
        }
        if (_claim.fetch_or(Stopped, std::memory_order_seq_cst) & Ended) {
            return;   // ended: its connection given back, nothing waits
        }
        _stop();
    }

    void Body::_stop() {
        if (_memory) {
            return;
        }
        if (_h2) {
            _h2->stop_reading();
            return;
        }
        _wire->connection().set_read_deadline(StoppedDeadline);
    }

    // One claim on the word decides who gives the body up: close() when no
    // user runs (GivingUp with Closed), else the last user to leave
    // (_last_user_gives_up); a user that enters after it sees Closed and
    // touches nothing. Beside a user, the stop only (Stopped with Closed),
    // and only while the body has not ended
    void Body::close() {
        uint32_t v = _claim.load(std::memory_order_relaxed);
        uint32_t next = 0;
        do {
            if (v & Closed) {
                return;   // closed before
            }
            if ((v & Readers) == 0) {
                next = v | Closed | GivingUp;
            } else if (v & Ended) {
                next = v | Closed;
            } else {
                next = v | Closed | Stopped;
            }
        } while (!_claim.compare_exchange_weak(v, next, std::memory_order_seq_cst, std::memory_order_relaxed));
        if ((v & Readers) == 0) {
            _give_up();
        } else if (!(v & Ended)) {
            _stop();
        }
    }

    void Body::_give_up() {
        if (!discard_buffered()) {
            abandon();
        }
    }

    void Body::_last_user_gives_up() {
        uint32_t v = _claim.load(std::memory_order_seq_cst);
        while ((v & (Readers | Closed | GivingUp)) == Closed) {
            if (_claim.compare_exchange_weak(v, v | GivingUp, std::memory_order_seq_cst, std::memory_order_seq_cst)) {
                _give_up();
                return;
            }
        }
    }

    auto Body::_stop_error(const io::error& e) const -> io::error {
        return (_claim.load(std::memory_order_seq_cst) & Closed) ? _closed_error() : e;
    }

    auto Body::_drop_buffered() noexcept -> expected<size_t, io::error> {
        size_t n = 0;
        while (!_done && _wire->buffered()) {
            if (_framing.kind == Framing::chunked) {
                size_t was = _wire->buffered();
                auto s = _chunked_step(size_t(-1));
                if (s.error) {
                    return fail(_framing_error());
                }
                _wipe_chunk(s);
                n += s.data_size;
                if (_wire->buffered() == was) {
                    break;   // a step that takes nothing waits for more bytes
                }
            } else {
                size_t k = _wire->buffered();
                if (_framing.kind == Framing::length) {
                    k = size_t(std::min<uint64_t>(_remaining, k));
                    _remaining -= k;
                    if (_remaining == 0) {
                        _done = true;
                    }
                }
                _consume(k);
                n += k;
            }
        }
        return n;
    }

    auto Body::_chunked_step(size_t room) noexcept -> Chunk {
        if (!_chunked) {
            _chunked.emplace();
        }
        auto v = _wire->view();
        auto s = _chunked->step(v, room);
        Chunk c;
        if (s.error) {
            _error_status = 400;
            c.error = s.error;
            return c;
        }
        c.data = reinterpret_cast<const byte*>(v.data() + s.data_at);
        c.data_size = s.data_size;
        _wire->consume(s.consumed);
        if (s.done) {
            _done = true;
        }
        return c;
    }

    auto Body::_framing_error() noexcept -> io::error {
        if (_response) {
            return net::detail::net_error(net::errc::malformed_response, "read", "body");
        }
        return io::error(error_code(EPROTO, std::system_category()), "read", "body");
    }

    void Body::_consume(size_t n) noexcept {
        if (_wipe) [[unlikely]] {
            _wire->consume_wiping(n);
        } else {
            _wire->consume(n);
        }
    }

    void Body::_wipe_chunk(const Chunk& c) noexcept {
        if (_wipe && c.data_size) [[unlikely]] {
            crypto::detail::secure_zero(const_cast<byte*>(c.data), c.data_size);   // the wire's own buffer, consumed past it (DESIGN 1608)
        }
    }

    void Body::_finish(bool clean) {
        if (_wipe && !clean && _wire) [[unlikely]] {
            _wire->drop_wiping();   // given up: what came of it zeroed; the connection is never pooled then (DESIGN 1608)
        }
        if (_idle > duration::zero()) {
            _idle = duration::zero();
            _wire->disarm_idle();   // the body's idle deadline taken back (a body read whole from the buffer armed none)
        }
        // the end claimed once: a read's end and a close() beside it never
        // both take the callback (before round 4 of package 1412 both
        // moved it, and one called it empty: std::bad_function_call)
        const uint32_t was = _claim.fetch_or(Ended, std::memory_order_seq_cst);
        if (was & Ended) {
            return;
        }
        if (_on_end) {
            auto f = std::move(_on_end);
            _on_end = {};
            f(clean && !(was & Stopped));
        }
    }
}
