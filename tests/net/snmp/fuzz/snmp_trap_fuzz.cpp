//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::snmp::trap_receiver's reading of any datagram (src/net/snmp/detail/
// notification.h): a receiver of community "public" and a v3 user
// (SHA-1, AES-128). What must hold:
//
// - a notification taken came from a v2c message of the community or a v3
//   message of the user; its trap OID is set, sysUpTime.0 and
//   snmpTrapOID.0 not among its variables' count (the PDU's bindings less
//   two);
// - a v3 trap at an authenticated level is taken only when its MAC
//   verifies under the user's keys localized to its sender's engine;
// - an answer (an inform's Response, a Report) is a message that reads, of
//   the version and msgID (v3) or request id (v2c) of the datagram;
// - the senders kept stay within SnmpReceiverEngines.
//
// Built with libFuzzer (tests/fuzz/run.sh tests/net/snmp/fuzz/snmp_trap_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/net/snmp.h>
#include <src/net/snmp/detail/client.h>
#include <src/net/snmp/detail/notification.h>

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

    sd::SnmpReceiverState& state() {
        static root_ptr<sd::SnmpReceiverState>* s = [] {
            tracked_ptr<sd::SnmpReceiverState> st = make_tracked<sd::SnmpReceiverState>(16);
            st->communities = {"public"};
            st->engine_id = {0x80, 0, 0, 0, 5, 3, 3, 3, 3, 3, 3, 3, 3};
            st->start_ns = 1;
            sd::SnmpClientState keys;
            sd::snmp_user_keys(keys, snmp::user{.name = "tuser", .auth = snmp::auth::sha1, .auth_password = "authpass123", .privacy = snmp::privacy::aes128,
                                                .privacy_password = "privpass123"},
                               "fuzz");
            sd::SnmpReceiverUser u;
            u.name = "tuser";
            u.auth = snmp::auth::sha1;
            u.privacy = snmp::privacy::aes128;
            u.auth_ku = keys.auth_ku.clone();
            u.priv_ku = keys.priv_ku.clone();
            u.own.auth = u.auth;
            u.own.privacy = u.privacy;
            u.own.auth_key = sd::usm_localize(u.auth, u.auth_ku, st->engine_id.data(), st->engine_id.size());
            u.own.priv_key = sd::usm_priv_key(u.auth, u.privacy, u.priv_ku, st->engine_id.data(), st->engine_id.size());
            st->users.push_back(std::move(u));
            return new root_ptr<sd::SnmpReceiverState>(st);
        }();
        return *s->ptr();
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    sd::SnmpReceiverState& st = state();
    snmp::notification n;
    std::vector<uint8_t> reply;
    const bool taken = sd::snmp_receive(st, data, size, net::endpoint(), n, reply);
    const int version = sd::message_version(data, size);
    if (taken) {
        check(version == 1 || version == 3);
        check(bool(n.trap));
        if (version == 1) {
            std::string community;
            sd::SnmpPdu p;
            check(sd::v2c_decode(data, size, community, p) && community == "public");
            check(n.variables.size() + 2 == p.bindings.size());
        } else {
            sd::SnmpV3Head h;
            check(sd::v3_parse(data, size, h) && h.user == "tuser");
            if ((h.flags & sd::SnmpFlagAuth) && !(h.flags & sd::SnmpFlagReportable)) {
                const auto& u = st.users[0];
                sd::UsmKeys k;
                k.auth = u.auth;
                k.auth_key = sd::usm_localize(u.auth, u.auth_ku, h.engine_id.data(), h.engine_id.size());
                check(sd::v3_authentic(data, size, h, k));
            }
        }
    }
    if (!reply.empty()) {
        check(sd::message_version(reply.data(), reply.size()) == version);
        if (version == 3) {
            sd::SnmpV3Head req, h;
            check(sd::v3_parse(data, size, req) && sd::v3_parse(reply.data(), reply.size(), h) && h.msg_id == req.msg_id);
        } else {
            std::string c1, c2;
            sd::SnmpPdu p1, p2;
            check(sd::v2c_decode(data, size, c1, p1) && sd::v2c_decode(reply.data(), reply.size(), c2, p2) && p1.request_id == p2.request_id);
        }
    }
    std::lock_guard<std::mutex> g(st.lock);
    check(st.senders.size() <= sd::SnmpReceiverEngines);
    return 0;
}
