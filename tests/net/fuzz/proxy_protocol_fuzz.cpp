//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::proxy_protocol's reader of a header on any bytes (libFuzzer's own
// buffer, its end the input's). What must hold: the scan of the front and
// the parse agree on where the header ends, a header read takes no more
// than the bytes, and what to_bytes writes of it reads back the same (the
// version, the command, the addresses, the TLVs) in as many bytes as it
// wrote, in both versions; a refusal is malformed_proxy_header or the end
// of the bytes. Built with libFuzzer (tests/fuzz/run.sh
// tests/net/fuzz/proxy_protocol_fuzz.cpp) or replayed by the library's own
// driver (tests/fuzz/driver.cpp).
#include <sgcl/net/proxy_protocol.h>

#include <cstdint>

namespace {
    using namespace sgcl;
    namespace pp = sgcl::net::proxy_protocol;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    bool same(const pp::header& a, const pp::header& b, bool tlvs) {
        if (a.command != b.command || a.source != b.source || a.destination != b.destination) {
            return false;
        }
        if (!tlvs) {
            return true;
        }
        if (a.tlvs.size() != b.tlvs.size()) {
            return false;
        }
        for (size_t i = 0; i < a.tlvs.size(); ++i) {
            if (a.tlvs[i].type != b.tlvs[i].type || a.tlvs[i].value.size() != b.tlvs[i].value.size()) {
                return false;
            }
            for (size_t k = 0; k < a.tlvs[i].value.size(); ++k) {
                if (a.tlvs[i].value[k] != b.tlvs[i].value[k]) {
                    return false;
                }
            }
        }
        return true;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    auto r = pp::detail::parse(data, size);
    auto s = pp::detail::scan(data, size);
    if (!r) {
        auto c = r.error().code();
        check(c == make_error_code(net::errc::malformed_proxy_header) || c == make_error_code(io::errc::unexpected_eof));
        return 0;
    }
    check(s.kind == pp::detail::Scan::complete && s.size == r->second && r->second <= size);
    const pp::header& h = r->first;
    check(h.version == (data[0] == 'P' ? pp::version::v1 : pp::version::v2));
    check(h.version == pp::version::v2 || h.tlvs.empty());
    check(h.source.is_valid() == h.destination.is_valid());
    for (bool crc : {false, true}) {
        auto w = h.to_bytes(crc);
        auto back = pp::header::parse(span<const byte>(w.data(), w.size()));
        check(back.has_value() && back->second == w.size() && back->first.version == h.version);
        const bool addressed = h.command == pp::command::proxy && h.source.is_valid();
        pp::header want = h;
        if (!addressed) {
            want.source = net::endpoint();
            want.destination = net::endpoint();
        }
        if (h.version == pp::version::v1 && !addressed) {
            want.command = pp::command::local;
        }
        check(same(back->first, want, h.version == pp::version::v2));
    }
    return 0;
}
