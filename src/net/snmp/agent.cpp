//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::snmp's agent: an authoritative SNMPv3 engine (RFC 3412 §7.2, RFC
// 3414 §3.2, §4) answering GET, GETNEXT, GETBULK and SET (RFC 3416 §4.2)
// from the program's MIB
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/snmp/agent.h>
#include <sgcl/net/snmp/error.h>
#include <sgcl/net/snmp/notification.h>
#include <sgcl/net/snmp/value.h>
#include <sgcl/net/socket.h>
#include <src/crypto/detail/key_gate.h>
#include <src/net/snmp/detail/agent.h>
#include <src/net/snmp/detail/ber.h>
#include <src/net/snmp/detail/client.h>
#include <src/net/snmp/detail/message.h>
#include <src/net/snmp/detail/notification.h>
#include <src/net/detail/thrown.h>
#include <src/net/detail/run_hostname.h>   // the host name the run gives (DESIGN 1461)
#include <sgcl/crypto/random.h>
#include <sgcl/net/error.h>
#include <sgcl/time/datetime.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <iterator>
#include <mutex>
#include <shared_mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unistd.h>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::snmp::detail {
    namespace {
        constexpr oid SysDescr("1.3.6.1.2.1.1.1.0");
        constexpr oid SysObjectId("1.3.6.1.2.1.1.2.0");
        constexpr oid SysUpTime("1.3.6.1.2.1.1.3.0");
        constexpr oid SysContact("1.3.6.1.2.1.1.4.0");
        constexpr oid SysName("1.3.6.1.2.1.1.5.0");
        constexpr oid SysLocation("1.3.6.1.2.1.1.6.0");
        constexpr oid EngineId("1.3.6.1.6.3.10.2.1.1.0");
        constexpr oid EngineBoots("1.3.6.1.6.3.10.2.1.2.0");
        constexpr oid EngineTime("1.3.6.1.6.3.10.2.1.3.0");
        constexpr oid EngineMaxSize("1.3.6.1.6.3.10.2.1.4.0");
        constexpr oid UsmUnsupported("1.3.6.1.6.3.15.1.1.1.0");
        constexpr oid UsmNotInTime("1.3.6.1.6.3.15.1.1.2.0");
        constexpr oid UsmUnknownUsers("1.3.6.1.6.3.15.1.1.3.0");
        constexpr oid UsmUnknownEngines("1.3.6.1.6.3.15.1.1.4.0");
        constexpr oid UsmWrongDigests("1.3.6.1.6.3.15.1.1.5.0");
        constexpr oid UsmDecryption("1.3.6.1.6.3.15.1.1.6.0");
        constexpr oid UnknownContexts("1.3.6.1.6.3.12.1.5.0");

        int64_t now_ns() noexcept {
            return time::detail::now_nanos();
        }

        // Two names of one parent (all arcs but the last equal): an object's instances
        bool siblings(const oid& a, const oid& b) noexcept {
            const size_t n = a.size();
            if (n < 2 || b.size() != n) {
                return false;
            }
            for (size_t i = 0; i + 1 < n; ++i) {
                if (a.arc(i) != b.arc(i)) {
                    return false;
                }
            }
            return true;
        }

        // The reading of the MIB for one request: the handlers taken once, every call counted
        struct Mib {
            SnmpAgentState& st;
            const SnmpAgentSettings& cfg;
            string user;
            vector<pair<oid, handler>> handlers;
            size_t work = 0;

            Mib(SnmpAgentState& s, const SnmpAgentSettings& c, const std::string& u)
            : st(s), cfg(c), user(std::string_view(u)) {
                std::shared_lock<std::shared_mutex> g(st.mib_lock);
                for (const auto& [k, h] : st.handlers) {
                    handlers.push_back(pair<oid, handler>(k, h));
                }
            }

            bool over() const noexcept {
                return work > SnmpAgentWork;
            }

            bool may(const oid& n, access a) {
                if (!cfg.authorize) {
                    return a == access::read;
                }
                ++work;
                return cfg.authorize(user, n, a);
            }

            const handler* handler_of(const oid& n) const noexcept {
                for (const auto& [k, h] : handlers) {
                    if (n.starts_with(k)) {
                        return &h;
                    }
                }
                return nullptr;
            }

            value of(const SnmpMibEntry& e) {
                if (e.get) {
                    ++work;
                    return e.get();
                }
                return e.fixed;
            }

            // GET of one name (RFC 3416 §4.2.1): noSuchObject for a name the user may not read or of no object,
            // noSuchInstance for an object's missing instance
            value get(const oid& n) {
                if (!may(n, access::read)) {
                    return value::exception(snmp::type::no_such_object);
                }
                if (const handler* h = handler_of(n)) {
                    if (!h->get) {
                        return value::exception(snmp::type::no_such_instance);
                    }
                    ++work;
                    auto v = h->get(n);
                    return v ? *v : value::exception(snmp::type::no_such_instance);
                }
                SnmpMibEntry e;
                bool found = false, sibling = false;
                {
                    std::shared_lock<std::shared_mutex> g(st.mib_lock);
                    auto it = st.mib.lower_bound(n);
                    if (it != st.mib.end() && it->first == n) {
                        e = it->second;
                        found = true;
                    } else {
                        sibling = (it != st.mib.end() && siblings(it->first, n)) || (it != st.mib.begin() && siblings(std::prev(it)->first, n));
                    }
                }
                if (found) {
                    return of(e);
                }
                return value::exception(sibling ? snmp::type::no_such_instance : snmp::type::no_such_object);
            }

            // GETNEXT of one name (RFC 3416 §4.2.2): the first readable variable after it; nullopt: none
            // (endOfMibView), or the work spent
            optional<variable> next(const oid& after) {
                oid at = after;
                while (!over()) {
                    optional<pair<oid, SnmpMibEntry>> fixed;
                    {
                        std::shared_lock<std::shared_mutex> g(st.mib_lock);
                        auto it = st.mib.upper_bound(at);
                        if (it != st.mib.end()) {
                            fixed = pair<oid, SnmpMibEntry>(it->first, it->second);
                        }
                    }
                    optional<variable> best;
                    for (const auto& [k, h] : handlers) {
                        if ((at >= k && !at.starts_with(k)) || !h.next) {
                            continue;   // a subtree wholly before `at`
                        }
                        if (fixed && fixed->first < k) {
                            continue;   // a fixed name comes first
                        }
                        ++work;
                        auto c = h.next(at);
                        if (c && c->name > at && c->name.starts_with(k) && (!best || c->name < best->name)) {
                            best = std::move(c);
                        }
                    }
                    if (fixed && (!best || fixed->first < best->name)) {
                        best = variable{fixed->first, value()};
                        if (!may(best->name, access::read)) {
                            at = best->name;
                            continue;
                        }
                        best->value = of(fixed->second);
                        return best;
                    }
                    if (!best) {
                        return nullopt;
                    }
                    if (!may(best->name, access::read)) {
                        at = best->name;
                        continue;
                    }
                    return best;
                }
                return nullopt;
            }
        };

        SnmpPdu error_response(const SnmpPdu& req, errc e, size_t index) {
            SnmpPdu r;
            r.type = ber::response;
            r.request_id = req.request_id;
            r.error_status = int32_t(e);
            r.error_index = int32_t(index);
            r.bindings = req.bindings;
            return r;
        }

        // A Report of a counter (RFC 3412 §7.1 3)
        std::vector<uint8_t> report(const SnmpAgentState& st, const SnmpAgentSettings& cfg, const SnmpV3Head& h, int32_t request_id, const oid& counter, uint32_t count,
                                    uint8_t level, const UsmKeys* keys) {
            SnmpV3 m;
            m.msg_id = h.msg_id;
            m.max_size = int32_t(SnmpMaxMessage);
            m.flags = level;
            m.engine_id = cfg.engine_id;
            m.boots = cfg.boots;
            m.time = snmp_agent_time(st);
            m.user = h.user;
            m.context_engine = cfg.engine_id;
            m.pdu.type = ber::report;
            m.pdu.request_id = request_id;
            m.pdu.bindings.push_back(variable{counter, value::counter32(count)});
            return v3_encode(m, keys, 0);
        }

        uint32_t bump(std::atomic<uint32_t>& c) noexcept {
            return c.fetch_add(1, std::memory_order_relaxed) + 1;
        }
    }

    uint32_t snmp_agent_time(const SnmpAgentState& st) noexcept {
        const int64_t start = st.start_ns.load(std::memory_order_relaxed);
        if (start == 0) {
            return 0;
        }
        const int64_t s = (now_ns() - start) / 1000000000;
        return s < 0 ? 0 : s > SnmpMaxInt ? uint32_t(SnmpMaxInt) : uint32_t(s);
    }

    SnmpPdu snmp_agent_process(SnmpAgentState& st, const SnmpAgentSettings& cfg, const std::string& user, const SnmpPdu& req, size_t max_bindings) {
        Mib mib(st, cfg, user);
        SnmpPdu r;
        r.type = ber::response;
        r.request_id = req.request_id;
        const size_t count = req.bindings.size();
        switch (req.type) {
            case ber::get:
                for (const variable& v : req.bindings) {
                    r.bindings.push_back(variable{v.name, mib.get(v.name)});
                }
                break;
            case ber::get_next:
                for (const variable& v : req.bindings) {
                    auto n = mib.next(v.name);
                    r.bindings.push_back(n ? *n : variable{v.name, value::exception(snmp::type::end_of_mib_view)});
                }
                break;
            case ber::get_bulk: {
                // RFC 3416 §4.2.3: the first N names once, the rest M times each, row by row
                const size_t n = size_t(std::clamp<int64_t>(req.error_status, 0, int64_t(count)));
                const size_t m = req.error_index < 0 ? 0 : size_t(req.error_index);
                for (size_t i = 0; i < n && r.bindings.size() < max_bindings; ++i) {
                    auto x = mib.next(req.bindings[i].name);
                    r.bindings.push_back(x ? *x : variable{req.bindings[i].name, value::exception(snmp::type::end_of_mib_view)});
                }
                vector<oid> last;
                for (size_t i = n; i < count; ++i) {
                    last.push_back(req.bindings[i].name);
                }
                for (size_t rep = 0; rep < m && !last.empty() && r.bindings.size() < max_bindings && !mib.over(); ++rep) {
                    bool all_ended = true;
                    for (size_t i = 0; i < last.size() && r.bindings.size() < max_bindings; ++i) {
                        auto x = mib.next(last[i]);
                        if (x) {
                            all_ended = false;
                            last[i] = x->name;
                            r.bindings.push_back(*x);
                        } else {
                            r.bindings.push_back(variable{last[i], value::exception(snmp::type::end_of_mib_view)});
                        }
                    }
                    if (all_ended) {
                        break;   // every repeater past the end: nothing more to say
                    }
                }
                break;
            }
            case ber::set: {
                // RFC 3416 §4.2.5: every binding checked first, then each committed
                vector<const handler*> targets;
                for (size_t i = 0; i < count; ++i) {
                    const variable& v = req.bindings[i];
                    if (v.value.is_exception()) {
                        return error_response(req, errc::wrong_type, i + 1);
                    }
                    if (!mib.may(v.name, access::write)) {
                        return error_response(req, errc::no_access, i + 1);
                    }
                    const handler* h = mib.handler_of(v.name);
                    if (!h || !h->set) {
                        bool exists = false;
                        {
                            std::shared_lock<std::shared_mutex> g(st.mib_lock);
                            exists = st.mib.contains(v.name);
                        }
                        return error_response(req, exists || h ? errc::not_writable : errc::no_creation, i + 1);
                    }
                    if (h->check) {
                        ++mib.work;
                        if (auto e = h->check(v.name, v.value)) {
                            return error_response(req, *e, i + 1);
                        }
                    }
                    targets.push_back(h);
                }
                for (size_t i = 0; i < count; ++i) {
                    ++mib.work;
                    if (auto e = targets[i]->set(req.bindings[i].name, req.bindings[i].value)) {
                        (void)e;
                        return error_response(req, errc::commit_failed, i + 1);
                    }
                }
                r.bindings = req.bindings;
                break;
            }
            default:
                return error_response(req, errc::gen_err, 0);
        }
        if (mib.over()) {
            return error_response(req, errc::gen_err, 0);
        }
        return r;
    }

    bool snmp_agent_answer(SnmpAgentState& st, const SnmpAgentSettings& cfg, const uint8_t* in, size_t n, std::vector<uint8_t>& out) {
        const int version = message_version(in, n);
        if (version != 3) {
            if (version >= 0) {
                bump(st.stats.unknown_models);   // SNMPv1 and SNMPv2c: not answered (DESIGN 538)
            } else {
                bump(st.stats.invalid);
            }
            return false;
        }
        SnmpV3Head h;
        if (!v3_parse(in, n, h)) {
            bump(st.stats.invalid);
            return false;
        }
        const bool reportable = h.flags & SnmpFlagReportable;
        const uint8_t level = h.flags & (SnmpFlagAuth | SnmpFlagPriv);
        // a request's id for a report: readable in a plaintext scoped PDU alone
        auto plain_id = [&]() -> int32_t {
            SnmpV3 v;
            return !h.encrypted && v3_scoped(h, nullptr, v) ? v.pdu.request_id : 0;
        };
        // RFC 3414 §3.2 3: another engine's id (discovery: an empty one)
        if (h.engine_id != cfg.engine_id) {
            const uint32_t c = bump(st.stats.unknown_engine_ids);
            if (!reportable) {
                return false;
            }
            out = report(st, cfg, h, plain_id(), UsmUnknownEngines, c, 0, nullptr);
            return true;
        }
        const SnmpAgentUser* u = nullptr;
        for (const auto& x : cfg.users) {
            if (x.name == h.user) {
                u = &x;
                break;
            }
        }
        if (!u) {
            const uint32_t c = bump(st.stats.unknown_users);
            if (reportable) {
                out = report(st, cfg, h, plain_id(), UsmUnknownUsers, c, 0, nullptr);
            }
            return reportable;
        }
        // the user's own level alone (no VACM tables to grant a lower one)
        if (level != u->level) {
            const uint32_t c = bump(st.stats.unsupported_levels);
            if (reportable) {
                out = report(st, cfg, h, plain_id(), UsmUnsupported, c, 0, nullptr);
            }
            return reportable;
        }
        if (level & SnmpFlagAuth) {
            if (!v3_authentic(in, n, h, u->keys)) {
                const uint32_t c = bump(st.stats.wrong_digests);
                if (reportable) {
                    out = report(st, cfg, h, 0, UsmWrongDigests, c, 0, nullptr);
                }
                return reportable;
            }
            // RFC 3414 §3.2 7a: boots equal, time within 150 s; the report authenticated, the time in it
            const uint32_t now = snmp_agent_time(st);
            const int64_t skew = int64_t(h.time) - int64_t(now);
            if (cfg.boots >= uint32_t(SnmpMaxInt) || h.boots != cfg.boots || skew > int64_t(SnmpTimeWindow) || skew < -int64_t(SnmpTimeWindow)) {
                const uint32_t c = bump(st.stats.not_in_time);
                if (reportable) {
                    out = report(st, cfg, h, 0, UsmNotInTime, c, SnmpFlagAuth, &u->keys);
                }
                return reportable;
            }
        }
        SnmpV3 req;
        if (!v3_scoped(h, (level & SnmpFlagPriv) ? &u->keys : nullptr, req)) {
            if (h.encrypted) {
                const uint32_t c = bump(st.stats.decryption_errors);
                if (reportable) {
                    out = report(st, cfg, h, 0, UsmDecryption, c, SnmpFlagAuth, &u->keys);
                }
                return reportable;
            }
            bump(st.stats.invalid);
            return false;
        }
        if (req.pdu.type != ber::get && req.pdu.type != ber::get_next && req.pdu.type != ber::get_bulk && req.pdu.type != ber::set) {
            return false;   // a Response, Report, Trap, Inform: not an agent's
        }
        if (!req.context_engine.empty() && req.context_engine != cfg.engine_id) {
            bump(st.stats.invalid);
            return false;
        }
        if (!req.context_name.empty()) {
            const uint32_t c = bump(st.stats.unknown_contexts);
            if (reportable) {
                out = report(st, cfg, h, req.pdu.request_id, UnknownContexts, c, level, &u->keys);
            }
            return reportable;
        }
        // the answer within the smaller of the two engines' message sizes (RFC 3412 §7.1 a, RFC 3416 §4.2.1)
        const size_t limit = std::min<size_t>(size_t(h.max_size), cfg.max_size);
        SnmpV3 m;
        m.msg_id = h.msg_id;
        m.max_size = int32_t(cfg.max_size);
        m.flags = level;
        m.engine_id = cfg.engine_id;
        m.boots = cfg.boots;
        m.time = snmp_agent_time(st);
        m.user = h.user;
        m.context_engine = cfg.engine_id;
        m.pdu = snmp_agent_process(st, cfg, h.user, req.pdu, limit / 4);
        const UsmKeys* keys = level ? &u->keys : nullptr;
        const uint64_t salt = st.salt.fetch_add(1, std::memory_order_relaxed);
        out = v3_encode(m, keys, salt);
        if (out.size() > limit) {
            if (req.pdu.type == ber::get_bulk && !m.pdu.bindings.empty() && m.pdu.error_status == 0) {
                // GETBULK: the bindings cut to what fits (RFC 3416 §4.2.3), the largest count found by halving
                SnmpPdu all = m.pdu;
                size_t lo = 0, hi = all.bindings.size();
                while (lo < hi) {
                    const size_t mid = (lo + hi + 1) / 2;
                    m.pdu.bindings.clear();
                    for (size_t i = 0; i < mid; ++i) {
                        m.pdu.bindings.push_back(all.bindings[i]);
                    }
                    if (v3_encode(m, keys, salt).size() <= limit) {
                        lo = mid;
                    } else {
                        hi = mid - 1;
                    }
                }
                m.pdu.bindings.clear();
                for (size_t i = 0; i < lo; ++i) {
                    m.pdu.bindings.push_back(all.bindings[i]);
                }
            } else {
                m.pdu = SnmpPdu();
                m.pdu.type = ber::response;
                m.pdu.request_id = req.pdu.request_id;
                m.pdu.error_status = int32_t(errc::too_big);
            }
            out = v3_encode(m, keys, salt);
        }
        st.answered.fetch_add(1, std::memory_order_relaxed);
        return true;
    }

    expected<tracked_ptr<SnmpAgentSettings>, io::error> snmp_agent_settings(const vector<snmp::user>& users, const function<bool(const string&, const oid&, access)>& authorize,
                                                                         const std::vector<uint8_t>& engine_id, uint32_t boots, size_t max_size) {
        tracked_ptr<SnmpAgentSettings> cfg = make_tracked<SnmpAgentSettings>();
        if (engine_id.size() < 5 || engine_id.size() > SnmpMaxEngineId) {
            return unexpected(net::detail::system_error(EINVAL, "snmp serve", "an engine id of 5 to 32 bytes"));
        }
        cfg->engine_id = engine_id;
        cfg->boots = boots;
        cfg->max_size = std::clamp<size_t>(max_size, 484, SnmpMaxMessage);
        cfg->authorize = authorize;
        for (const snmp::user& u : users) {
            SnmpClientState keys;   // the password checks and Ku of a client's, reused
            if (auto bad = snmp_user_keys(keys, u, "snmp serve")) {
                return unexpected(*bad);
            }
            SnmpAgentUser a;
            a.name = keys.user;
            a.level = snmp_level(keys);
            a.keys.auth = u.auth;
            a.keys.privacy = u.privacy;
            if (u.auth != snmp::auth::none) {
                a.keys.auth_key = usm_localize(u.auth, keys.auth_ku, engine_id.data(), engine_id.size());
            }
            if (u.privacy != snmp::privacy::none) {
                a.keys.priv_key = usm_priv_key(u.auth, u.privacy, keys.priv_ku, engine_id.data(), engine_id.size());
            }
            cfg->users.push_back(std::move(a));
        }
        return cfg;
    }

    namespace {
        // A callable of the program threw inside a peer's unit: on_error
        // told "<what><peer>" with the exception's text (DESIGN 1244). Out
        // of line, called from the coroutine's catch: the peer's text is
        // built in a buffer of this call's own stack, which a coroutine
        // frame would otherwise keep the address of across its suspensions
        // (DESIGN 823, tools/coro_stack_spill.py)
        SGCL_NOINLINE void snmp_report_thrown(const SnmpAgentSettings& cfg, std::string_view what, const endpoint& peer, const std::exception_ptr& e) {
            net::detail::tell_error(cfg.on_error, "snmp", net::detail::thrown_text(string::concat(what, peer.to_string()), e));
        }

        // One datagram answered under a use of the serve's keys (a plain
        // function: no key in the coroutine's frame); false, unanswered, once
        // the serve's keys are zeroed
        SGCL_NOINLINE bool answer_under_use(SnmpAgentState& st, SnmpAgentSettings& cfg, const uint8_t* in, size_t n, std::vector<uint8_t>& out) {
            const crypto::detail::KeyUse<SnmpAgentSettings> use(cfg);
            if (!use) {
                return false;
            }
            return snmp_agent_answer(st, cfg, in, n, out);
        }

        // A serve's end: its settings out of the agent's list and their keys
        // zeroed (RULES 3.17: the serve's work with them ends here)
        SGCL_NOINLINE void serve_ended(SnmpAgentState& st, const tracked_ptr<SnmpAgentSettings>& cfg) noexcept {
            {
                std::lock_guard<std::mutex> g(st.lock);
                for (size_t i = 0; i < st.serves.size(); ++i) {
                    if (st.serves[i] == cfg) {
                        st.serves.erase(st.serves.begin() + long(i));
                        break;
                    }
                }
            }
            crypto::detail::close_keys(*cfg);
        }

        async::task<expected<void, io::error>> serve_socket(tracked_ptr<SnmpAgentState> st, tracked_ptr<SnmpAgentSettings> cfg, net::udp::socket u) noexcept {
            {
                std::lock_guard<std::mutex> g(st->lock);
                st->sockets.push_back(u);
                st->serving = cfg;
                st->serves.push_back(cfg);
            }
            int64_t zero = 0;
            st->start_ns.compare_exchange_strong(zero, now_ns());
            if (st->closed.load()) {
                (void)u.close();
                crypto::detail::close_keys(*cfg);   // a close() that ran before the push did not see these settings
            }
            vector<byte> in(SnmpMaxMessage + 1);
            // rules-lint: ok a datagram's answer, at most SnmpMaxMessage; the suspensions are sends to a UDP socket, which no peer holds open
            std::vector<uint8_t> out;
            for (;;) {
                auto d = co_await u.async_receive_from(in.as_slice());
                if (!d) {
                    if (st->closed.load()) {
                        serve_ended(*st, cfg);
                        co_return unexpected(net::detail::net_error(net::errc::server_closed, "snmp serve", u.local_endpoint().to_string()));
                    }
                    if (u.is_closed()) {
                        serve_ended(*st, cfg);
                        co_return unexpected(d.error());
                    }
                    continue;
                }
                if (d->truncated) {
                    bump(st->stats.invalid);
                    continue;
                }
                out.clear();
                bool answered = false;
                try {
                    answered = answer_under_use(*st, *cfg, reinterpret_cast<const uint8_t*>(in.data()), d->size, out);
                } catch (...) {
                    // a hook of the program's that throws (a handler's get,
                    // next, check or set, a value's function, authorize):
                    // that request goes unanswered and on_error is told; the
                    // serve goes on with the next datagram (DESIGN 1244)
                    snmp_report_thrown(*cfg, "a hook on a request of ", d->from, std::current_exception());
                    answered = false;
                }
                if (!answered) {
                    continue;
                }
                (void)co_await u.async_send_to(snmp_owned(out).as_slice(), d->from);
            }
        }

        std::string host_name() {
            char buf[256] = {};
            if (net::detail::run_hostname(buf, sizeof(buf) - 1) != 0) {
                return {};
            }
            return std::string(buf);
        }
    }
}

namespace sgcl::inline v1::net::snmp {
    agent::agent()
    : _s(make_tracked<detail::SnmpAgentState>()) {
        _s->made_engine_id = detail::snmp_random_engine_id();
        uint64_t salt = 0;
        crypto::random::fill(span<byte>(reinterpret_cast<byte*>(&salt), sizeof salt));
        _s->salt.store(salt);
        tracked_ptr<detail::SnmpAgentState> st = _s;
        // SNMPv2-MIB's system group (RFC 3418), the snmpEngine group (RFC 3411), usmStats (RFC 3414)
        set(detail::SysDescr, value::text("SGCL"));
        set(detail::SysObjectId, value::object_id(oid("0.0")));
        set(detail::SysUpTime, function<value()>([st] {
            const int64_t start = st->start_ns.load(std::memory_order_relaxed);
            const int64_t t = start ? (time::detail::now_nanos() - start) / 10000000 : 0;
            return value::timeticks(uint32_t(t));
        }));
        set(detail::SysContact, value::text(""));
        set(detail::SysName, value::text(detail::host_name()));
        set(detail::SysLocation, value::text(""));
        auto serving = [st] {
            std::lock_guard<std::mutex> g(st->lock);
            return st->serving;
        };
        set(detail::EngineId, function<value()>([st, serving] {
            auto cfg = serving();
            const std::vector<uint8_t>& id = cfg ? cfg->engine_id : st->made_engine_id;
            return value::octets(span<const byte>(reinterpret_cast<const byte*>(id.data()), id.size()));
        }));
        set(detail::EngineBoots, function<value()>([serving] {
            auto cfg = serving();
            return value::integer(int32_t(cfg ? cfg->boots : 0));
        }));
        set(detail::EngineTime, function<value()>([st] {
            return value::integer(int32_t(detail::snmp_agent_time(*st)));
        }));
        set(detail::EngineMaxSize, function<value()>([serving] {
            auto cfg = serving();
            return value::integer(int32_t(cfg ? cfg->max_size : 1472));
        }));
        auto counter = [this, st](const oid& name, std::atomic<uint32_t> detail::SnmpAgentStats::*c) {
            set(name, function<value()>([st, c] {
                return value::counter32((st->stats.*c).load(std::memory_order_relaxed));
            }));
        };
        counter(detail::UsmUnsupported, &detail::SnmpAgentStats::unsupported_levels);
        counter(detail::UsmNotInTime, &detail::SnmpAgentStats::not_in_time);
        counter(detail::UsmUnknownUsers, &detail::SnmpAgentStats::unknown_users);
        counter(detail::UsmUnknownEngines, &detail::SnmpAgentStats::unknown_engine_ids);
        counter(detail::UsmWrongDigests, &detail::SnmpAgentStats::wrong_digests);
        counter(detail::UsmDecryption, &detail::SnmpAgentStats::decryption_errors);
        counter(detail::UnknownContexts, &detail::SnmpAgentStats::unknown_contexts);
    }

    void agent::set(const oid& name, const value& v) const {
        if (!name) {
            throw std::invalid_argument("sgcl::net::snmp::agent::set: a name of no arcs");
        }
        std::unique_lock<std::shared_mutex> g(_s->mib_lock);
        for (const auto& [k, h] : _s->handlers) {
            if (name.starts_with(k)) {
                throw std::invalid_argument("sgcl::net::snmp::agent::set: " + std::string(name.to_string().as_string_view()) + " lies in a handled subtree");
            }
        }
        _s->mib.insert_or_assign(name, detail::SnmpMibEntry{v, function<value()>()});
    }

    void agent::set(const oid& name, const function<value()>& get) const {
        if (!name || !get) {
            throw std::invalid_argument("sgcl::net::snmp::agent::set: a name of no arcs, or no getter");
        }
        std::unique_lock<std::shared_mutex> g(_s->mib_lock);
        for (const auto& [k, h] : _s->handlers) {
            if (name.starts_with(k)) {
                throw std::invalid_argument("sgcl::net::snmp::agent::set: " + std::string(name.to_string().as_string_view()) + " lies in a handled subtree");
            }
        }
        _s->mib.insert_or_assign(name, detail::SnmpMibEntry{value(), get});
    }

    void agent::handle(const oid& subtree, const handler& h) const {
        if (!subtree) {
            throw std::invalid_argument("sgcl::net::snmp::agent::handle: a subtree of no arcs");
        }
        std::unique_lock<std::shared_mutex> g(_s->mib_lock);
        // the names under it go, and handlers of subtrees within it
        for (auto it = _s->mib.lower_bound(subtree); it != _s->mib.end() && it->first.starts_with(subtree);) {
            it = _s->mib.erase(it);
        }
        for (auto it = _s->handlers.lower_bound(subtree); it != _s->handlers.end() && it->first.starts_with(subtree);) {
            it = _s->handlers.erase(it);
        }
        for (const auto& [k, x] : _s->handlers) {
            if (subtree.starts_with(k)) {
                throw std::invalid_argument("sgcl::net::snmp::agent::handle: " + std::string(subtree.to_string().as_string_view()) + " lies in a handled subtree");
            }
        }
        _s->handlers.insert_or_assign(subtree, h);
    }

    void agent::remove(const oid& name) const {
        std::unique_lock<std::shared_mutex> g(_s->mib_lock);
        _s->handlers.erase(name);
        for (auto it = _s->mib.lower_bound(name); it != _s->mib.end() && it->first.starts_with(name);) {
            it = _s->mib.erase(it);
        }
    }

    expected<void, io::error> agent::serve(const string& address) const {
        return async_serve(address).wait();
    }

    expected<void, io::error> agent::serve(const udp::socket& u) const {
        return async_serve(u).wait();
    }

    async::task<expected<void, io::error>> agent::async_serve(const string& address) const noexcept {
        auto cfg = detail::snmp_agent_settings(users, authorize, engine_id.empty() ? _s->made_engine_id : std::vector<uint8_t>(reinterpret_cast<const uint8_t*>(engine_id.data()), reinterpret_cast<const uint8_t*>(engine_id.data()) + engine_id.size()), engine_boots, max_message_size);
        if (cfg) {
            (*cfg)->on_error = on_error;
        }
        return [](tracked_ptr<detail::SnmpAgentState> st, expected<tracked_ptr<detail::SnmpAgentSettings>, io::error> cfg, string address) -> async::task<expected<void, io::error>> {
            if (!cfg) {
                co_return unexpected(cfg.error());
            }
            auto u = co_await net::udp::async_bind(address);
            if (!u) {
                co_return unexpected(u.error());
            }
            co_return co_await detail::serve_socket(st, *cfg, *u);
        }(_s, std::move(cfg), address);
    }

    async::task<expected<void, io::error>> agent::async_serve(const udp::socket& u) const {
        io::detail::held(u, "net::udp::socket");   // an empty socket: its logic_error at the call, before a task (DESIGN 1100)
        auto cfg = detail::snmp_agent_settings(users, authorize, engine_id.empty() ? _s->made_engine_id : std::vector<uint8_t>(reinterpret_cast<const uint8_t*>(engine_id.data()), reinterpret_cast<const uint8_t*>(engine_id.data()) + engine_id.size()), engine_boots, max_message_size);
        if (cfg) {
            (*cfg)->on_error = on_error;
        }
        return [](tracked_ptr<detail::SnmpAgentState> st, expected<tracked_ptr<detail::SnmpAgentSettings>, io::error> cfg, net::udp::socket u) -> async::task<expected<void, io::error>> {
            if (!cfg) {
                co_return unexpected(cfg.error());
            }
            co_return co_await detail::serve_socket(st, *cfg, u);
        }(_s, std::move(cfg), u);
    }

    void agent::close() const {
        _s->closed.store(true);
        vector<net::udp::socket> all;
        vector<tracked_ptr<detail::SnmpAgentSettings>> serves;
        {
            std::lock_guard<std::mutex> g(_s->lock);
            all = _s->sockets;
            serves = _s->serves;
        }
        for (auto& u : all) {
            (void)u.close();
        }
        // the serves' localized keys zeroed: at once, or by the answer
        // running beside this (RULES 3.17, DESIGN 1101's form)
        for (auto& cfg : serves) {
            crypto::detail::close_keys(*cfg);
        }
    }

    expected<void, io::error> agent::notify(const string& target, const oid& trap, const vector<variable>& variables, const notify_options& o) const {
        return async_notify(target, trap, variables, o).wait();
    }

    async::task<expected<void, io::error>> agent::async_notify(string target, oid trap, vector<variable> variables, notify_options o) const noexcept {
        std::vector<uint8_t> id = engine_id.empty() ? _s->made_engine_id : std::vector<uint8_t>(reinterpret_cast<const uint8_t*>(engine_id.data()), reinterpret_cast<const uint8_t*>(engine_id.data()) + engine_id.size());
        int64_t start = _s->start_ns.load();
        return detail::snmp_notify_from(std::move(target), trap, std::move(variables), std::move(o), std::move(id), engine_boots, start ? start : detail::snmp_process_start());
    }

    uint64_t agent::answered() const noexcept {
        return _s->answered.load(std::memory_order_relaxed);
    }

    vector<byte> agent::serving_engine_id() const {
        if (!engine_id.empty()) {
            return engine_id;
        }
        return detail::snmp_owned(_s->made_engine_id);
    }
}
