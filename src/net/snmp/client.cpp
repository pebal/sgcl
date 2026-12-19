//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::snmp's client: a manager's requests (RFC 3416 §4.2, RFC 3412 §7.1,
// RFC 3414 §3.1, §3.2 7b, §4)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/snmp/client.h>
#include <sgcl/net/snmp/error.h>
#include <sgcl/net/snmp/value.h>
#include <sgcl/net/socket.h>
#include <src/crypto/detail/key_gate.h>
#include <src/net/snmp/detail/ber.h>
#include <src/net/snmp/detail/client.h>
#include <sgcl/async/promise.h>
#include <sgcl/async/select.h>
#include <sgcl/crypto/random.h>
#include <sgcl/net/error.h>
#include <sgcl/time/datetime.h>
#include <src/net/snmp/detail/message.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::snmp::detail {
    namespace {
        constexpr oid UsmStats("1.3.6.1.6.3.15.1.1");
        constexpr oid UnknownContexts("1.3.6.1.6.3.12.1.5.0");
        constexpr oid UnavailableContexts("1.3.6.1.6.3.12.1.4.0");

        io::error snmp_error(errc e, const std::string& op, const string& path) noexcept {
            return io::error(snmp::make_error_code(e), string(op), path);
        }

        int64_t now_ns() noexcept {
            return time::detail::now_nanos();
        }

        // The agent's time as this engine estimates it (RFC 3414 §2.3): the last learnt and the seconds since
        uint32_t estimated_time(const SnmpClientState& s) noexcept {
            const int64_t since = (now_ns() - s.time_at) / 1000000000;
            const int64_t t = int64_t(s.time) + (since > 0 ? since : 0);
            return t > SnmpMaxInt ? uint32_t(SnmpMaxInt) : uint32_t(t);
        }

        // What a datagram was to the request
        enum class Answer { foreign, response, report, resync, discovered };

        std::vector<uint8_t> encode(SnmpClientState& s, const SnmpPdu& pdu, int32_t msg_id, bool discovery) {
            if (!s.v3) {
                return v2c_encode(std::string(s.community.as_string_view()), pdu);
            }
            SnmpV3 m;
            m.msg_id = msg_id;
            m.max_size = int32_t(SnmpMaxMessage);
            m.pdu = pdu;
            if (discovery) {
                m.flags = SnmpFlagReportable;
                return v3_encode(m, nullptr, 0);
            }
            {
                std::lock_guard<std::mutex> g(s.lock);
                m.boots = s.boots;
                m.time = estimated_time(s);
            }
            m.engine_id = s.engine_id;   // the engine and its keys: set at discovery, read-only after
            m.flags = uint8_t(SnmpFlagReportable | snmp_level(s));
            m.user = s.user;
            m.context_engine = m.engine_id;
            m.context_name = s.context;
            return v3_encode(m, &s.keys, s.salt.fetch_add(1, std::memory_order_relaxed));
        }

        Answer read_answer(SnmpClientState& s, const uint8_t* m, size_t n, int32_t request_id, const std::vector<int32_t>& ids, bool discovery, SnmpPdu& out) {
            if (!s.v3) {
                std::string community;
                if (!v2c_decode(m, n, community, out) || out.type != ber::response || out.request_id != request_id) {
                    return Answer::foreign;
                }
                return Answer::response;
            }
            SnmpV3Head h;
            if (!v3_parse(m, n, h) || std::find(ids.begin(), ids.end(), h.msg_id) == ids.end()) {
                return Answer::foreign;
            }
            if (discovery) {
                // RFC 3414 §4: the report's security parameters carry the agent's engine id, boots and time
                SnmpV3 v;
                if ((h.flags & SnmpFlagAuth) || h.engine_id.size() < 5 || !v3_scoped(h, nullptr, v) || v.pdu.type != ber::report) {
                    return Answer::foreign;
                }
                std::lock_guard<std::mutex> g(s.lock);
                s.engine_id = h.engine_id;   // discovery runs before the state is handed out (snmp_open)
                s.boots = h.boots;
                s.time = h.time;
                s.time_at = now_ns();
                return Answer::discovered;
            }
            const UsmKeys& keys = s.keys;               // set at discovery, read-only after
            const std::vector<uint8_t>& engine = s.engine_id;
            uint32_t boots = 0, time = 0;
            {
                std::lock_guard<std::mutex> g(s.lock);
                boots = s.boots;
                time = s.time;
            }
            bool authed = false;
            if (h.flags & SnmpFlagAuth) {
                // a MAC that does not verify: a forgery (or another's answer), never a report to believe
                if (keys.auth == snmp::auth::none || h.user != s.user || h.engine_id != engine || !v3_authentic(m, n, h, keys)) {
                    return Answer::foreign;
                }
                authed = true;
            }
            SnmpV3 v;
            if (!v3_scoped(h, authed ? &keys : nullptr, v)) {
                return Answer::foreign;
            }
            if (v.pdu.type == ber::report) {
                const errc e = snmp_report_error(v.pdu);
                if (e == errc::not_in_time_window) {
                    if (!authed) {
                        return Answer::foreign;   // RFC 3414 §3.2 7a: this report is authenticated; one that is not is not the agent's
                    }
                    std::lock_guard<std::mutex> g(s.lock);
                    s.boots = h.boots;
                    s.time = h.time;
                    s.time_at = now_ns();
                    out = std::move(v.pdu);
                    return Answer::resync;
                }
                out = std::move(v.pdu);
                return Answer::report;
            }
            if (v.pdu.type != ber::response || v.pdu.request_id != request_id || (h.flags & (SnmpFlagAuth | SnmpFlagPriv)) != snmp_level(s)) {
                return Answer::foreign;   // RFC 3412 §7.2 13: the response at the request's level
            }
            if (authed) {
                // RFC 3414 §3.2 7b: a newer time learnt; one more than 150 s behind the latest is out of the window
                if (h.boots == uint32_t(SnmpMaxInt) || h.boots < boots || (h.boots == boots && uint64_t(h.time) + SnmpTimeWindow < time)) {
                    return Answer::foreign;
                }
                if (h.boots > boots || h.time > time) {
                    std::lock_guard<std::mutex> g(s.lock);
                    s.boots = h.boots;
                    s.time = h.time;
                    s.time_at = now_ns();
                }
            }
            out = std::move(v.pdu);
            return Answer::response;
        }

        // One request's exchange, the same whether a task or the calling thread waits: its socket (kept from an
        // earlier request with its buffer, else a new one: one in flight per request, so that each reads its own
        // answers; a late answer of an earlier request on a reused socket is another id's, waited past), the
        // datagram of each attempt, what each datagram received does, and the socket given back
        class Exchange {
        public:
            enum class Next { wait, attempt, done };

            Exchange(SnmpClientState& s, SnmpPdu pdu, const std::string& op, bool discovery)
            : _s(s), _pdu(std::move(pdu)), _op(op), _path(s.agent), _discovery(discovery),
              _result(unexpected(net::detail::system_error(ETIMEDOUT, string(op), s.agent))) {
                _pdu.request_id = snmp_random_id();
            }

            // The socket taken; an error when none could be made, or the client is closed
            optional<io::error> open() {
                if (_s.closed.load()) {
                    return net::detail::system_error(ECANCELED, string(_op), _path);
                }
                {
                    std::lock_guard<std::mutex> g(_s.lock);
                    if (!_s.idle.empty()) {
                        _u = _s.idle.back();
                        _in = std::move(_s.idle_buffers.back());
                        _s.idle.pop_back();
                        _s.idle_buffers.pop_back();
                    }
                }
                if (!_u) {
                    auto c = net::udp::connect(_s.address);
                    if (!c) {
                        return c.error();
                    }
                    _u = *c;
                    _in = vector<byte>(SnmpMaxMessage + 1);
                }
                {
                    std::lock_guard<std::mutex> g(_s.lock);
                    _s.sockets.push_back(*_u);
                }
                if (_s.closed.load()) {
                    (void)_u->close();
                }
                return nullopt;
            }

            // The datagram of the next attempt; empty when there is none (the retries spent, an answer taken, an
            // encoding past the message size)
            vector<byte> attempt() {
                if (_finished || _attempt > _s.retries) {
                    return vector<byte>();
                }
                const int32_t msg_id = snmp_random_id();
                _ids.push_back(msg_id);
                std::vector<uint8_t> bytes;
                {
                    // the keys read under a use: a client closed meanwhile
                    // has zeroed them, and its request ends as cancelled
                    const crypto::detail::KeyUse<SnmpClientState> use(_s);
                    if (!use) {
                        _result = unexpected(net::detail::system_error(ECANCELED, string(_op), _path));
                        _finished = true;
                        return vector<byte>();
                    }
                    bytes = encode(_s, _pdu, msg_id, _discovery);
                }
                if (bytes.size() > SnmpMaxMessage) {
                    _result = unexpected(net::detail::system_error(EMSGSIZE, string(_op), _path));
                    _finished = true;
                    return vector<byte>();
                }
                ++_attempt;
                return snmp_owned(bytes);
            }

            // A send's failure ends the exchange
            void send_failed(const io::error& e) {
                _result = unexpected(_u->is_closed() ? net::detail::system_error(ECANCELED, string(_op), _path) : e);
                _finished = true;
            }

            // What a receive gave does: wait for the next datagram, send the next attempt, or the end
            Next received(const expected<size_t, io::error>& r) {
                if (!r) {
                    if (_u->is_closed()) {
                        _result = unexpected(net::detail::system_error(ECANCELED, string(_op), _path));
                        _finished = true;
                        return Next::done;
                    }
                    if (r.error().is_timeout()) {
                        return Next::attempt;
                    }
                    return Next::wait;   // an ICMP error of an earlier datagram: the answer may still come
                }
                SnmpPdu answer;
                Answer a;
                {
                    // verified and decrypted under a use of the keys, as attempt() encodes
                    const crypto::detail::KeyUse<SnmpClientState> use(_s);
                    if (!use) {
                        _result = unexpected(net::detail::system_error(ECANCELED, string(_op), _path));
                        _finished = true;
                        return Next::done;
                    }
                    a = read_answer(_s, reinterpret_cast<const uint8_t*>(_in.data()), *r, _pdu.request_id, _ids, _discovery, answer);
                }
                if (a == Answer::foreign) {
                    return Next::wait;
                }
                if (a == Answer::resync) {
                    if (_resynced) {
                        _result = unexpected(snmp_error(errc::not_in_time_window, _op, _path));
                        _finished = true;
                        return Next::done;
                    }
                    _resynced = true;
                    --_attempt;   // sent again at once with the time learnt, not counted
                    return Next::attempt;
                }
                if (a == Answer::report) {
                    _result = unexpected(snmp_error(snmp_report_error(answer), _op, _path));
                } else {
                    _result = std::move(answer);
                }
                _finished = true;
                return Next::done;
            }

            // The socket given back (kept for the next request unless it was closed, a stop came, or enough
            // are kept) and the outcome
            expected<SnmpPdu, io::error> close(bool stopped) {
                {
                    std::lock_guard<std::mutex> g(_s.lock);
                    for (size_t i = 0; i < _s.sockets.size(); ++i) {
                        if (_s.sockets[i] == *_u) {
                            _s.sockets.erase(_s.sockets.begin() + long(i));
                            break;
                        }
                    }
                    if (!_s.closed.load() && !stopped && !_u->is_closed() && _s.idle.size() < SnmpIdleSockets) {
                        _s.idle.push_back(*_u);
                        _s.idle_buffers.push_back(std::move(_in));
                    } else {
                        (void)_u->close();
                    }
                }
                if (stopped) {
                    return unexpected(net::detail::system_error(ECANCELED, string(_op), _path));
                }
                return std::move(_result);
            }

            const net::udp::socket& socket() const noexcept {
                return *_u;
            }

            slice<byte> buffer() noexcept {
                return _in.as_slice();
            }

            duration timeout() const noexcept {
                return _s.timeout;
            }

        private:
            SnmpClientState& _s;
            SnmpPdu _pdu;
            const std::string& _op;
            string _path;
            bool _discovery = false;
            optional<net::udp::socket> _u;
            vector<byte> _in;
            std::vector<int32_t> _ids;
            int _attempt = 0;
            bool _resynced = false;
            bool _finished = false;
            expected<SnmpPdu, io::error> _result;
        };

        // rules-lint: ok short: an op's name
        async::task<expected<SnmpPdu, io::error>> exchange(tracked_ptr<SnmpClientState> s, SnmpPdu pdu, std::string op, bool discovery) noexcept {
            // rules-lint: ok the program's own PDU; the waits end at options::timeout an attempt (1 s by default; sgcl/net/snmp/client.h)
            Exchange x(*s, std::move(pdu), op, discovery);
            if (auto e = x.open()) {
                co_return unexpected(*e);
            }
            // a stop closes the socket, which ends the wait
            tracked_ptr<async::promise<bool>> done = make_tracked<async::promise<bool>>();
            tracked_ptr<std::atomic<bool>> stopped = make_tracked<std::atomic<bool>>(false);
            async::task<> closer;
            if (s->stop.stop_possible()) {
                closer = async::spawn([](net::udp::socket u, async::stop_token stop, tracked_ptr<async::promise<bool>> done, tracked_ptr<std::atomic<bool>> stopped) -> async::task<> {
                    bool now = false;
                    co_await async::select(stop.on_stop([&] { now = true; }), done->on_done([] {}));
                    if (now) {
                        stopped->store(true);
                        (void)u.close();
                    }
                }(x.socket(), s->stop, done, stopped));
            }
            for (vector<byte> d = x.attempt(); !d.empty(); d = x.attempt()) {
                auto w = co_await x.socket().async_send(d.as_slice());
                if (!w) {
                    x.send_failed(w.error());
                    break;
                }
                x.socket().set_read_deadline(sgcl::clock::now() + x.timeout());
                Exchange::Next next = Exchange::Next::wait;
                while (next == Exchange::Next::wait) {
                    next = x.received(co_await x.socket().async_receive(x.buffer()));
                }
                if (next == Exchange::Next::done) {
                    break;
                }
            }
            done->set_value(true);
            if (s->stop.stop_possible()) {
                co_await closer;   // past this, nothing closes the socket on its own
            }
            co_return x.close(stopped->load());
        }

        // The same on the calling thread, its socket's calls blocking (no task, no hand-off to a worker): for a
        // client without a stop token (a stop is watched by a task of the exchange's)
        expected<SnmpPdu, io::error> exchange_now(SnmpClientState& s, SnmpPdu pdu, const std::string& op) {
            Exchange x(s, std::move(pdu), op, false);
            if (auto e = x.open()) {
                return unexpected(*e);
            }
            for (vector<byte> d = x.attempt(); !d.empty(); d = x.attempt()) {
                auto w = x.socket().send(d.as_slice());
                if (!w) {
                    x.send_failed(w.error());
                    break;
                }
                x.socket().set_read_deadline(sgcl::clock::now() + x.timeout());
                Exchange::Next next = Exchange::Next::wait;
                while (next == Exchange::Next::wait) {
                    next = x.received(x.socket().receive(x.buffer()));
                }
                if (next == Exchange::Next::done) {
                    break;
                }
            }
            return x.close(false);
        }

        optional<io::error> check_names(const vector<oid>& names, const std::string& op, const string& path) {
            if (names.empty() || names.size() > SnmpMaxBindings) {
                return net::detail::system_error(EINVAL, string(op), path);
            }
            for (const oid& n : names) {
                if (!n) {
                    return net::detail::system_error(EINVAL, string(op), path);
                }
            }
            return nullopt;
        }

        // A Response's error-status as the error: its code, the failing binding's index and name in the path
        optional<io::error> status_error(const SnmpPdu& p, const std::string& op, const string& agent) {
            if (p.error_status == 0) {
                return nullopt;
            }
            const errc e = p.error_status >= 1 && p.error_status <= 18 ? errc(p.error_status) : errc::gen_err;
            std::string where(agent.as_string_view());
            if (p.error_index >= 1) {
                where += " binding " + std::to_string(p.error_index);
                if (size_t(p.error_index) <= p.bindings.size()) {
                    where += " (" + std::string(p.bindings[size_t(p.error_index) - 1].name.to_string().as_string_view()) + ")";
                }
            }
            return snmp_error(e, op, string(where));
        }

        SnmpPdu request(uint8_t type, const vector<oid>& names) {
            SnmpPdu p;
            p.type = type;
            p.bindings.reserve(names.size());
            for (const oid& n : names) {
                p.bindings.push_back(variable{n, value()});
            }
            return p;
        }

        // A request's PDU, or why it is not one
        expected<SnmpPdu, io::error> request_pdu(const SnmpClientState& s, uint8_t type, const vector<oid>& names, int non_repeaters, int max_repetitions, const std::string& op) {
            if (auto bad = check_names(names, op, s.agent)) {
                return unexpected(*bad);
            }
            SnmpPdu p = request(type, names);
            if (type == ber::get_bulk) {
                p.error_status = std::clamp(non_repeaters, 0, int(names.size()));
                p.error_index = std::clamp(max_repetitions, 0, int(SnmpMaxBindings));
            }
            return p;
        }

        // A request's answer checked: its error-status, and its bindings against the names asked
        expected<vector<variable>, io::error> request_answer(const SnmpClientState& s, uint8_t type, const vector<oid>& names, int non_repeaters, int max_repetitions,
                                                             const std::string& op, expected<SnmpPdu, io::error>&& r) {
            if (!r) {
                return unexpected(r.error());
            }
            if (auto e = status_error(*r, op, s.agent)) {
                return unexpected(*e);
            }
            bool ok = true;
            if (type == ber::get || type == ber::get_next) {
                ok = r->bindings.size() == names.size();
                for (size_t i = 0; ok && type == ber::get && i < names.size(); ++i) {
                    ok = r->bindings[i].name == names[i];
                }
            } else {
                const size_t n = size_t(std::clamp(non_repeaters, 0, int(names.size())));
                ok = r->bindings.size() <= n + size_t(std::max(max_repetitions, 0)) * (names.size() - n);
            }
            if (!ok) {
                return unexpected(snmp_error(errc::malformed, op, s.agent));
            }
            return std::move(r->bindings);
        }

        // rules-lint: ok short: an op's name
        async::task<expected<vector<variable>, io::error>> co_request(tracked_ptr<SnmpClientState> s, uint8_t type, vector<oid> names, int non_repeaters, int max_repetitions, std::string op) noexcept {
            auto p = request_pdu(*s, type, names, non_repeaters, max_repetitions, op);
            if (!p) {
                co_return unexpected(p.error());
            }
            auto r = co_await exchange(s, std::move(*p), op, false);
            co_return request_answer(*s, type, names, non_repeaters, max_repetitions, op, std::move(r));
        }

        // The same on the calling thread (a client without a stop token; else the task's way, waited for)
        expected<vector<variable>, io::error> request_now(const tracked_ptr<SnmpClientState>& s, uint8_t type, const vector<oid>& names, int non_repeaters, int max_repetitions,
                                                          const char* op) {
            if (s->stop.stop_possible()) {
                return co_request(s, type, names, non_repeaters, max_repetitions, op).wait();
            }
            const std::string o(op);
            auto p = request_pdu(*s, type, names, non_repeaters, max_repetitions, o);
            if (!p) {
                return unexpected(p.error());
            }
            return request_answer(*s, type, names, non_repeaters, max_repetitions, o, exchange_now(*s, std::move(*p), o));
        }

        // A SET's PDU of the values, or why it is not one
        expected<SnmpPdu, io::error> set_pdu(const SnmpClientState& s, const vector<variable>& values, const std::string& op) {
            if (!s.v3) {
                return unexpected(io::error(snmp::make_error_code(errc::v2c_read_only), string(op), s.agent));
            }
            if (values.empty() || values.size() > SnmpMaxBindings) {
                return unexpected(net::detail::system_error(EINVAL, string(op), s.agent));
            }
            SnmpPdu p;
            p.type = ber::set;
            for (const variable& v : values) {
                if (!v.name || v.value.is_exception()) {
                    return unexpected(net::detail::system_error(EINVAL, string(op), s.agent));
                }
                p.bindings.push_back(v);
            }
            return p;
        }

        expected<vector<variable>, io::error> set_answer(const SnmpClientState& s, const std::string& op, expected<SnmpPdu, io::error>&& r) {
            if (!r) {
                return unexpected(r.error());
            }
            if (auto e = status_error(*r, op, s.agent)) {
                return unexpected(*e);
            }
            return std::move(r->bindings);
        }

        async::task<expected<void, io::error>> co_walk(tracked_ptr<SnmpClientState> s, oid root, function<bool(const variable&)> f) noexcept {
            // rules-lint: ok short: an op's name
            const std::string op = "snmp walk";
            if (!root) {
                co_return unexpected(net::detail::system_error(EINVAL, string(op), s->agent));
            }
            oid last = root;
            bool any = false;
            for (;;) {
                vector<oid> from;
                from.push_back(last);
                auto r = co_await co_request(s, ber::get_bulk, std::move(from), 0, s->max_repetitions, op);
                if (!r) {
                    co_return unexpected(r.error());
                }
                if (r->empty()) {
                    break;
                }
                for (const variable& v : *r) {
                    if (v.value.type() == snmp::type::end_of_mib_view || !v.name.starts_with(root) || v.name == root) {
                        goto end;
                    }
                    if (v.name <= last) {
                        co_return unexpected(snmp_error(errc::not_increasing, op, string(std::string(s->agent.as_string_view()) + " (" + std::string(v.name.to_string().as_string_view()) + " after " + std::string(last.to_string().as_string_view()) + ")")));
                    }
                    any = true;
                    if (!f(v)) {
                        co_return expected<void, io::error>();
                    }
                    last = v.name;
                }
            }
        end:
            if (!any) {
                // the root itself, an instance with nothing under it (snmpwalk's way)
                vector<oid> one;
                one.push_back(root);
                auto r = co_await co_request(s, ber::get, std::move(one), 0, 0, op);
                if (r && !r->empty() && !(*r)[0].value.is_exception()) {
                    (void)f((*r)[0]);
                }
            }
            co_return expected<void, io::error>();
        }
    }

    uint8_t snmp_level(const SnmpClientState& s) noexcept {
        if (s.auth == snmp::auth::none) {
            return 0;
        }
        return uint8_t(SnmpFlagAuth | (s.privacy != snmp::privacy::none ? SnmpFlagPriv : 0));
    }

    optional<io::error> snmp_user_keys(SnmpClientState& s, const snmp::user& u, const char* op) {
        if (u.auth == snmp::auth::none && u.privacy != snmp::privacy::none) {
            return net::detail::system_error(EINVAL, string(op), string("privacy needs authentication (user " + std::string(u.name.as_string_view()) + ")"));
        }
        if (u.name.size() > SnmpMaxUserName) {
            return net::detail::system_error(EINVAL, string(op), string("a user name past 32 bytes"));
        }
        s.user = std::string(u.name.as_string_view());
        s.auth = u.auth;
        s.privacy = u.privacy;
        // the passwords read where they lie (secret_text), only for Ku; nothing of them kept
        if (u.auth != snmp::auth::none && !usm_password_key(u.auth, u.auth_password.as_string_view(), s.auth_ku)) {
            return snmp_error(errc::weak_password, op, string("the authentication password of " + s.user));
        }
        if (u.privacy != snmp::privacy::none && !usm_password_key(u.auth, u.privacy_password.as_string_view(), s.priv_ku)) {
            return snmp_error(errc::weak_password, op, string("the privacy password of " + s.user));
        }
        return nullopt;
    }

    namespace {
        // The discovery's end: the keys localized to the engine it found
        // (done), then Ku of the passwords zeroed, done or failed: nothing
        // reads them after it (RULES 3.17). A plain function: no secret in a
        // coroutine's frame
        void snmp_localized(SnmpClientState& s, bool done) {
            std::lock_guard<std::mutex> g(s.lock);
            if (done) {
                s.keys.auth = s.auth;
                s.keys.privacy = s.privacy;
                if (s.auth != snmp::auth::none) {
                    s.keys.auth_key = usm_localize(s.auth, s.auth_ku, s.engine_id.data(), s.engine_id.size());
                }
                if (s.privacy != snmp::privacy::none) {
                    s.keys.priv_key = usm_priv_key(s.auth, s.privacy, s.priv_ku, s.engine_id.data(), s.engine_id.size());
                }
            }
            s.auth_ku = crypto::secret_bytes();
            s.priv_ku = crypto::secret_bytes();
        }
    }

    async::task<expected<void, io::error>> snmp_discover(tracked_ptr<SnmpClientState> s) noexcept {
        SnmpPdu p;
        p.type = ber::get;
        auto r = co_await exchange(s, std::move(p), "snmp discovery", true);
        if (!r) {
            snmp_localized(*s, false);
            co_return unexpected(r.error());
        }
        snmp_localized(*s, true);
        co_return expected<void, io::error>();
    }

    async::task<expected<SnmpPdu, io::error>> snmp_exchange(tracked_ptr<SnmpClientState> s, SnmpPdu pdu, std::string op) noexcept {
        return exchange(std::move(s), std::move(pdu), std::move(op), false);
    }

    int32_t snmp_random_id() noexcept {
        uint8_t b[4];
        crypto::random::fill(span<byte>(reinterpret_cast<byte*>(b), 4));
        const int32_t v = int32_t((uint32_t(b[0]) << 24 | uint32_t(b[1]) << 16 | uint32_t(b[2]) << 8 | b[3]) & 0x7FFFFFFFu);
        return v ? v : 1;
    }

    errc snmp_report_error(const SnmpPdu& p) noexcept {
        if (p.bindings.empty()) {
            return errc::gen_err;
        }
        const oid& n = p.bindings[0].name;
        if (n.starts_with(UsmStats) && n.size() == UsmStats.size() + 2) {
            switch (n.arc(UsmStats.size()).value_or(0)) {
                case 1: return errc::unsupported_security_level;
                case 2: return errc::not_in_time_window;
                case 3: return errc::unknown_user;
                case 4: return errc::unknown_engine_id;
                case 5: return errc::wrong_digest;
                case 6: return errc::decryption_error;
            }
        }
        if (n == UnknownContexts || n == UnavailableContexts) {
            return errc::unknown_context;
        }
        return errc::gen_err;
    }

    // rules-lint: ok short: an op's name
    async::task<expected<tracked_ptr<SnmpClientState>, io::error>> snmp_open(string target, uint16_t port, options o, std::string op) noexcept {
        tracked_ptr<SnmpClientState> s = make_tracked<SnmpClientState>();
        s->agent = target;
        // rules-lint: ok the program's target, held for the call it awaits
        std::string address(target.as_string_view());
        if (auto hp = net::detail::split_host_port(address); !hp || hp->host.empty() || hp->port.empty()) {
            address += ":" + std::to_string(port);
        }
        auto hp = net::detail::split_host_port(address);
        if (hp && net::ip_address::parse(string(hp->host)).has_value()) {
            s->address = string(address);
        } else {
            auto c = co_await net::udp::async_connect(string(address));
            if (!c) {
                co_return unexpected(c.error());
            }
            s->address = c->remote_endpoint().to_string();
            (void)c->close();
        }
        s->v3 = !o.user.name.empty();
        s->community = o.community;
        s->context = std::string(o.context.as_string_view());
        s->max_repetitions = std::clamp(o.max_repetitions, 1, int(SnmpMaxBindings));
        s->timeout = o.timeout > duration::zero() ? o.timeout : 1 * second;
        s->retries = std::clamp(o.retries, 0, 100);
        s->stop = o.stop;
        uint64_t salt = 0;
        crypto::random::fill(span<byte>(reinterpret_cast<byte*>(&salt), sizeof salt));
        s->salt.store(salt);
        if (s->v3) {
            if (auto bad = snmp_user_keys(*s, o.user, op.c_str())) {
                snmp_localized(*s, false);   // a Ku made before the other was refused, zeroed now
                co_return unexpected(*bad);
            }
            if (auto d = co_await snmp_discover(s); !d) {
                co_return unexpected(d.error());
            }
        }
        co_return s;
    }

    vector<byte> snmp_owned(const std::vector<uint8_t>& b) {
        vector<byte> v(b.size());
        sgcl::detail::copy_bytes(v.data(), b.data(), b.size());
        return v;
    }
}

namespace sgcl::inline v1::net::snmp {
    expected<client, io::error> client::connect(const string& agent, const options& o) {
        return async_connect(agent, o).wait();
    }

    async::task<expected<client, io::error>> client::async_connect(string agent, options o) noexcept {
        auto s = co_await detail::snmp_open(std::move(agent), 161, std::move(o), "snmp connect");
        if (!s) {
            co_return unexpected(s.error());
        }
        co_return client(*s);
    }

    const tracked_ptr<detail::SnmpClientState>& client::_state() const {
        return io::detail::held(_s, "net::snmp::client");
    }

    expected<value, io::error> client::get(const oid& name) const {
        const tracked_ptr<detail::SnmpClientState>& state = _state();   // an empty handle: logic_error here
        vector<oid> one;
        one.push_back(name);
        auto r = detail::request_now(state, detail::ber::get, one, 0, 0, "snmp get");
        if (!r) {
            return unexpected(r.error());
        }
        return (*r)[0].value;
    }

    expected<vector<variable>, io::error> client::get(const vector<oid>& names) const {
        const tracked_ptr<detail::SnmpClientState>& state = _state();   // an empty handle: logic_error here
        return detail::request_now(state, detail::ber::get, names, 0, 0, "snmp get");
    }

    expected<vector<variable>, io::error> client::get_next(const vector<oid>& names) const {
        const tracked_ptr<detail::SnmpClientState>& state = _state();   // an empty handle: logic_error here
        return detail::request_now(state, detail::ber::get_next, names, 0, 0, "snmp getnext");
    }

    expected<vector<variable>, io::error> client::get_bulk(const vector<oid>& names, int non_repeaters, int max_repetitions) const {
        const tracked_ptr<detail::SnmpClientState>& state = _state();   // an empty handle: logic_error here
        return detail::request_now(state, detail::ber::get_bulk, names, non_repeaters, max_repetitions, "snmp getbulk");
    }

    expected<vector<variable>, io::error> client::walk(const oid& root) const {
        return async_walk(root).wait();
    }

    expected<void, io::error> client::walk(const oid& root, const function<bool(const variable&)>& f) const {
        return async_walk(root, f).wait();
    }

    expected<vector<variable>, io::error> client::set(const vector<variable>& values) const {
        const tracked_ptr<detail::SnmpClientState>& state = _state();   // an empty handle: logic_error here
        if (state->stop.stop_possible()) {
            return async_set(values).wait();
        }
        const std::string op = "snmp set";
        auto p = detail::set_pdu(*state, values, op);
        if (!p) {
            return unexpected(p.error());
        }
        return detail::set_answer(*state, op, detail::exchange_now(*state, std::move(*p), op));
    }

    async::task<expected<value, io::error>> client::async_get(oid name) const {
        const tracked_ptr<detail::SnmpClientState>& state = _state();   // an empty handle: logic_error here
        return [](tracked_ptr<detail::SnmpClientState> s, oid name) -> async::task<expected<value, io::error>> {
            vector<oid> one;
            one.push_back(name);
            auto r = co_await detail::co_request(s, detail::ber::get, std::move(one), 0, 0, "snmp get");
            if (!r) {
                co_return unexpected(r.error());
            }
            co_return (*r)[0].value;
        }(state, name);
    }

    async::task<expected<vector<variable>, io::error>> client::async_get(vector<oid> names) const {
        const tracked_ptr<detail::SnmpClientState>& state = _state();   // an empty handle: logic_error here
        return detail::co_request(state, detail::ber::get, std::move(names), 0, 0, "snmp get");
    }

    async::task<expected<vector<variable>, io::error>> client::async_get_next(vector<oid> names) const {
        const tracked_ptr<detail::SnmpClientState>& state = _state();   // an empty handle: logic_error here
        return detail::co_request(state, detail::ber::get_next, std::move(names), 0, 0, "snmp getnext");
    }

    async::task<expected<vector<variable>, io::error>> client::async_get_bulk(vector<oid> names, int non_repeaters, int max_repetitions) const {
        const tracked_ptr<detail::SnmpClientState>& state = _state();   // an empty handle: logic_error here
        return detail::co_request(state, detail::ber::get_bulk, std::move(names), non_repeaters, max_repetitions, "snmp getbulk");
    }

    async::task<expected<vector<variable>, io::error>> client::async_walk(oid root) const {
        const tracked_ptr<detail::SnmpClientState>& state = _state();   // an empty handle: logic_error here
        return [](tracked_ptr<detail::SnmpClientState> s, oid root) -> async::task<expected<vector<variable>, io::error>> {
            vector<variable> all;
            auto r = co_await detail::co_walk(s, root, [&all](const variable& v) {
                all.push_back(v);
                return true;
            });
            if (!r) {
                co_return unexpected(r.error());
            }
            co_return all;
        }(state, root);
    }

    async::task<expected<void, io::error>> client::async_walk(oid root, function<bool(const variable&)> f) const {
        const tracked_ptr<detail::SnmpClientState>& state = _state();   // an empty handle: logic_error here
        return detail::co_walk(state, root, std::move(f));
    }

    async::task<expected<vector<variable>, io::error>> client::async_set(vector<variable> values) const {
        const tracked_ptr<detail::SnmpClientState>& state = _state();   // an empty handle: logic_error here
        return [](tracked_ptr<detail::SnmpClientState> s, vector<variable> values) -> async::task<expected<vector<variable>, io::error>> {
            // rules-lint: ok short: an op's name
            const std::string op = "snmp set";
            auto p = detail::set_pdu(*s, values, op);
            if (!p) {
                co_return unexpected(p.error());
            }
            auto r = co_await detail::snmp_exchange(s, std::move(*p), op);
            co_return detail::set_answer(*s, op, std::move(r));
        }(state, std::move(values));
    }

    expected<void, io::error> client::close() const {
        const tracked_ptr<detail::SnmpClientState>& state = _state();   // an empty handle: logic_error here
        state->closed.store(true);
        // the localized keys zeroed: at once, or by the last request's use
        // running beside this (RULES 3.17, DESIGN 1101's form)
        crypto::detail::close_keys(*state);
        vector<net::udp::socket> all;
        {
            std::lock_guard<std::mutex> g(state->lock);
            all = state->sockets;
            for (auto& u : state->idle) {
                all.push_back(u);
            }
            state->idle.clear();
            state->idle_buffers.clear();
        }
        for (auto& u : all) {
            (void)u.close();
        }
        return {};
    }

    string client::agent() const {
        const tracked_ptr<detail::SnmpClientState>& state = _state();   // an empty handle: logic_error here
        return state->agent;
    }

    vector<byte> client::engine_id() const {
        const tracked_ptr<detail::SnmpClientState>& state = _state();   // an empty handle: logic_error here
        std::lock_guard<std::mutex> g(state->lock);
        return detail::snmp_owned(state->engine_id);
    }
}
