//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::snmp::agent's answer to any datagram (src/net/snmp/detail/agent.h):
// an agent of fixed names, a getter and a handled table, users at the
// three levels, a 1472-byte message size. The first byte: whether the
// rest is taken as it is, or as the scoped PDU of a well-formed request
// (noAuthNoPriv, or authenticated and encrypted with the user's keys) so
// that the PDU's processing is reached. What must hold:
//
// - an answer is a v3 message that reads, of the request's msgID, of this
//   engine's id, not reportable, of at most the smaller of the two
//   message sizes; at an authenticated level its MAC verifies under the
//   user's keys and its scoped PDU decrypts; its PDU is a Response or a
//   Report;
// - a Response answers the request's id; one without an error has no more
//   bindings than the request asks (GET, GETNEXT, SET: as many);
// - nothing answers a message that is not v3.
//
// Built with libFuzzer (tests/fuzz/run.sh tests/net/snmp/fuzz/snmp_agent_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/net/snmp.h>
#include <src/net/snmp/detail/agent.h>

#include <cstdint>
#include <vector>

namespace {
    using namespace sgcl;
    namespace sd = sgcl::net::snmp::detail;
    namespace snmp = sgcl::net::snmp;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    struct World {
        root_ptr<sd::SnmpAgentState> state;
        root_ptr<sd::SnmpAgentSettings> settings;
    };

    const World& world() {
        static const World* w = [] {
            snmp::agent a;
            a.users = {snmp::user{.name = "none"}, snmp::user{.name = "auth", .auth = snmp::auth::sha1, .auth_password = "authpass123"},
                       snmp::user{.name = "priv", .auth = snmp::auth::sha256, .auth_password = "authpass123", .privacy = snmp::privacy::aes128, .privacy_password = "privpass123"}};
            a.authorize = [](const string& user, const snmp::oid& n, snmp::access x) {
                return x == snmp::access::read ? !n.starts_with(snmp::oid("1.3.6.1.4.1.9.9")) : user.as_string_view() == "priv";
            };
            for (uint64_t i = 0; i < 20; ++i) {
                a.set(snmp::oid({1, 3, 6, 1, 4, 1, 9, i, 0}), snmp::value::integer(int32_t(i)));
            }
            a.set(snmp::oid("1.3.6.1.4.1.9.30.0"), function<snmp::value()>([] { return snmp::value::text("got"); }));
            snmp::handler h;
            h.get = [](const snmp::oid& n) -> optional<snmp::value> {
                return n.size() == 10 && n.arc(9).value_or(0) <= 50 ? optional<snmp::value>(snmp::value::counter32(uint32_t(n.arc(9).value_or(0)))) : nullopt;
            };
            h.next = [](const snmp::oid& after) -> optional<snmp::variable> {
                const snmp::oid col("1.3.6.1.4.1.10.1.1");
                uint64_t i = after.starts_with(col) && after.size() > col.size() ? after.arc(9).value_or(99) + 1 : (after < col ? 1 : 99);
                if (i > 50) {
                    return nullopt;
                }
                return snmp::variable{snmp::oid({1, 3, 6, 1, 4, 1, 10, 1, 1, i}), snmp::value::counter32(uint32_t(i))};
            };
            h.check = [](const snmp::oid&, const snmp::value& v) -> optional<snmp::errc> {
                return v.type() == snmp::type::counter32 ? nullopt : optional<snmp::errc>(snmp::errc::wrong_type);
            };
            h.set = [](const snmp::oid&, const snmp::value&) -> optional<snmp::errc> {
                return nullopt;
            };
            a.handle(snmp::oid("1.3.6.1.4.1.10"), h);
            const std::vector<uint8_t> engine = {0x80, 0, 0, 0, 5, 7, 7, 7, 7, 7, 7, 7, 7};
            auto cfg = sd::snmp_agent_settings(a.users, a.authorize, engine, 1, 1472);
            return new World{root_ptr<sd::SnmpAgentState>(sd::SnmpAgentAccess::state(a)), root_ptr<sd::SnmpAgentSettings>(*cfg)};
        }();
        return *w;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1) {
        return 0;
    }
    const World& w = world();
    sd::SnmpAgentState& st = *w.state.ptr();
    const sd::SnmpAgentSettings& cfg = *w.settings.ptr();
    std::vector<uint8_t> in(data + 1, data + size);
    const sd::UsmKeys* keys = nullptr;
    int32_t request_id = 0;
    uint8_t request_type = 0;
    size_t request_bindings = 0;
    if (data[0] & 1) {
        // the rest as a PDU, wrapped in a request of a user
        sd::BerReader r(in.data(), in.size());
        sd::BerItem it;
        sd::SnmpPdu p;
        if (!r.next(it) || !sd::pdu_read(it, p)) {
            return 0;
        }
        request_id = p.request_id;
        request_type = p.type;
        request_bindings = p.bindings.size();
        const size_t u = (data[0] >> 1) % 3;
        sd::SnmpV3 m;
        m.msg_id = 4242;
        m.max_size = (data[0] & 8) ? 484 : 65507;
        m.flags = uint8_t(sd::SnmpFlagReportable | (u == 1 ? 1 : u == 2 ? 3 : 0));
        m.engine_id = cfg.engine_id;
        m.boots = 1;
        m.user = cfg.users[u].name;
        m.pdu = p;
        keys = u ? &cfg.users[u].keys : nullptr;
        in = sd::v3_encode(m, keys, 1);
    }
    std::vector<uint8_t> out;
    const bool answered = sd::snmp_agent_answer(st, cfg, in.data(), in.size(), out);
    if (!answered) {
        return 0;
    }
    check(sd::message_version(in.data(), in.size()) == 3);
    sd::SnmpV3Head req, h;
    check(sd::v3_parse(in.data(), in.size(), req));
    check(sd::v3_parse(out.data(), out.size(), h));
    check(h.msg_id == req.msg_id && h.engine_id == cfg.engine_id && !(h.flags & sd::SnmpFlagReportable));
    check(out.size() <= std::min<size_t>(size_t(req.max_size), cfg.max_size) || out.size() <= 484);
    const sd::UsmKeys* reply_keys = nullptr;
    if (h.flags & sd::SnmpFlagAuth) {
        const sd::SnmpAgentUser* u = nullptr;
        for (const auto& x : cfg.users) {
            if (x.name == h.user) {
                u = &x;
            }
        }
        check(u != nullptr && sd::v3_authentic(out.data(), out.size(), h, u->keys));
        reply_keys = &u->keys;
    }
    sd::SnmpV3 v;
    check(sd::v3_scoped(h, reply_keys, v));
    check(v.pdu.type == sd::ber::response || v.pdu.type == sd::ber::report);
    if (keys && v.pdu.type == sd::ber::response) {
        check(v.pdu.request_id == request_id);
        if (v.pdu.error_status == 0 && request_type != sd::ber::get_bulk) {
            check(v.pdu.bindings.size() == request_bindings);
        }
    }
    return 0;
}
