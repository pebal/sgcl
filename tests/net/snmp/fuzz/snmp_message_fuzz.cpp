//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::snmp's messages on any bytes (src/net/snmp/detail/message.h): the
// first byte picks the reader. What must hold:
//
// - a v2c message that reads writes back (v2c_encode) to bytes that read to
//   the same community, PDU fields and bindings, and writing those again
//   gives the same bytes (one canonical form);
// - a v3 message that reads: its auth parameters lie inside it; with fixed
//   keys (SHA-256, AES-128), a message whose MAC verifies and whose scoped
//   PDU reads is written again by v3_encode with the same fields and reads
//   back to the same PDU, and that message verifies too;
// - a single TLV's value that reads writes back to the same value.
//
// Built with libFuzzer (tests/fuzz/run.sh tests/net/snmp/fuzz/snmp_message_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/net/snmp.h>
#include <src/net/snmp/detail/message.h>

#include <cstdint>
#include <string>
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

    bool same(const sd::SnmpPdu& a, const sd::SnmpPdu& b) {
        if (a.type != b.type || a.request_id != b.request_id || a.error_status != b.error_status || a.error_index != b.error_index || a.bindings.size() != b.bindings.size()) {
            return false;
        }
        for (size_t i = 0; i < a.bindings.size(); ++i) {
            if (!(a.bindings[i] == b.bindings[i])) {
                return false;
            }
        }
        return true;
    }

    const sd::UsmKeys& keys() {
        static const sd::UsmKeys* k = [] {
            auto* x = new sd::UsmKeys;
            x->auth = snmp::auth::sha256;
            x->privacy = snmp::privacy::aes128;
            x->auth_key = crypto::secret_bytes(32);
            x->priv_key = crypto::secret_bytes(16);
            for (byte& b : x->auth_key.as_span()) {
                b = byte(0x5A);
            }
            for (byte& b : x->priv_key.as_span()) {
                b = byte(0xA5);
            }
            return x;
        }();
        return *k;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1) {
        return 0;
    }
    const uint8_t* m = data + 1;
    const size_t n = size - 1;
    switch (data[0] % 3) {
        case 0: {
            std::string community;
            sd::SnmpPdu p;
            if (!sd::v2c_decode(m, n, community, p)) {
                return 0;
            }
            const std::vector<uint8_t> once = sd::v2c_encode(community, p);
            std::string c2;
            sd::SnmpPdu p2;
            check(sd::v2c_decode(once.data(), once.size(), c2, p2));
            check(c2 == community && same(p, p2));
            check(sd::v2c_encode(c2, p2) == once);
            check(sd::message_version(m, n) == 1);
            break;
        }
        case 1: {
            sd::SnmpV3Head h;
            if (!sd::v3_parse(m, n, h)) {
                return 0;
            }
            check(h.auth_at + h.auth_n <= n && h.engine_id.size() <= sd::SnmpMaxEngineId && h.user.size() <= sd::SnmpMaxUserName);
            check(!(h.flags & sd::SnmpFlagPriv) || (h.flags & sd::SnmpFlagAuth));
            const bool authentic = sd::v3_authentic(m, n, h, keys());
            sd::SnmpV3 v;
            if (!sd::v3_scoped(h, &keys(), v)) {
                return 0;
            }
            // written again with the same fields: reads back to the same
            v.flags = uint8_t((h.flags & sd::SnmpFlagReportable) | (authentic ? (h.flags & 3) : 0));
            const std::vector<uint8_t> again = sd::v3_encode(v, &keys(), 7);
            sd::SnmpV3Head h2;
            check(sd::v3_parse(again.data(), again.size(), h2));
            check(h2.msg_id == h.msg_id && h2.engine_id == h.engine_id && h2.user == h.user && h2.boots == h.boots && h2.time == h.time);
            if (v.flags & sd::SnmpFlagAuth) {
                check(sd::v3_authentic(again.data(), again.size(), h2, keys()));
            }
            sd::SnmpV3 v2;
            check(sd::v3_scoped(h2, &keys(), v2));
            check(same(v.pdu, v2.pdu) && v2.context_engine == v.context_engine && v2.context_name == v.context_name);
            break;
        }
        default: {
            sd::BerReader r(m, n);
            sd::BerItem it;
            snmp::value v;
            if (!r.next(it) || !sd::value_read(it, v)) {
                return 0;
            }
            sd::BerWriter w;
            sd::value_write(w, v);
            const std::vector<uint8_t> b = w.take();
            sd::BerReader r2(b.data(), b.size());
            sd::BerItem it2;
            snmp::value v2;
            check(r2.next(it2) && sd::value_read(it2, v2) && v2 == v);
            (void)v.to_string();
            break;
        }
    }
    return 0;
}
