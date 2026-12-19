//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A server the test writes by hand, message by message (DESIGN 1017): what a
// server may send that the test server of server.h never does (entries to a
// remove, intermediate responses without end). The bytes are BER as RFC 4511
// writes LDAPMessage (§4.1.1): SEQUENCE { INTEGER messageID, protocolOp },
// each protocolOp an [APPLICATION n] (constructed: 0x60 | n; 0x40 | n
// primitive), lengths in the short form below 128 and the long form above
// (X.690 §8.1.3).
#pragma once

#include <tests/net/ldap/server.h>
#include <sgcl/net/socket.h>

#include <poll.h>

#include <cstdint>
#include <string>

namespace ldap_test {
    namespace ldap = sgcl::net::ldap;

    // A length in BER: short below 128, long (0x80 | k, then k bytes) above
    inline std::string ber_length(size_t n) {
        if (n < 128) {
            return std::string(1, char(n));
        }
        std::string bytes;
        for (size_t v = n; v; v >>= 8) {
            bytes.insert(bytes.begin(), char(v & 0xFF));
        }
        return char(0x80 | bytes.size()) + bytes;
    }

    inline std::string tlv(uint8_t tag, const std::string& content) {
        return char(tag) + ber_length(content.size()) + content;
    }

    // A non-negative INTEGER's content, its fewest bytes (X.690 §8.3.2)
    inline std::string integer_content(uint32_t v) {
        std::string bytes;
        do {
            bytes.insert(bytes.begin(), char(v & 0xFF));
            v >>= 8;
        } while (v);
        if (uint8_t(bytes[0]) & 0x80) {
            bytes.insert(bytes.begin(), '\0');
        }
        return bytes;
    }

    inline std::string message(int32_t id, const std::string& op) {
        return tlv(0x30, tlv(0x02, integer_content(uint32_t(id))) + op);
    }

    // LDAPResult (§4.1.9): resultCode, matchedDN "", diagnosticMessage ""
    inline std::string result_content(uint8_t code) {
        return tlv(0x0A, std::string(1, char(code))) + tlv(0x04, "") + tlv(0x04, "");
    }

    // An answer that ends an operation: [APPLICATION tag] LDAPResult
    inline std::string final_op(uint32_t tag, uint8_t code = 0) {
        return tlv(uint8_t(0x60 | tag), result_content(code));
    }

    // SearchResultEntry (§4.5.2): objectName of `dn_size` bytes, no attributes
    inline std::string entry_op(size_t dn_size) {
        return tlv(0x60 | 4, tlv(0x04, std::string(dn_size, 'a')) + tlv(0x30, ""));
    }

    // SearchResultReference (§4.5.3): one URI
    inline std::string reference_op() {
        return tlv(0x60 | 19, tlv(0x04, "ldap://other.example.com/"));
    }

    // IntermediateResponse (§4.13): no name, a responseValue [1] of
    // `value_size` bytes when given
    inline std::string intermediate_op(size_t value_size = 0, bool with_value = false) {
        return tlv(0x60 | 25, with_value ? tlv(0x81, std::string(value_size, 'v')) : std::string());
    }

    // ExtendedResponse (§4.12): success, responseValue [11] `value`
    inline std::string extended_op(const std::string& value) {
        return tlv(0x60 | 24, result_content(0) + tlv(0x8B, value));
    }

    // One LDAPMessage read from the client: its id and its protocolOp's tag
    // (the request), or id 0 when the connection ended
    struct Request {
        int32_t id = 0;
        uint32_t tag = 0;
        std::string op;   // the protocolOp's content (an AbandonRequest's: the id it names)
    };

    // The server's side of one connection, read message by message: a read
    // waits at most the hang net (tests/common/eventually.h, 30 s times a
    // sanitizer's slowdown), past which the test fails, never hangs
    struct Wire {
        net::connection served;
        std::string pending;   // bytes read past the last request

        Request read() {
            for (;;) {
                size_t total = 0;
                int f = ld::ldap_frame(pending, total);
                if (f < 0) {
                    return {};
                }
                if (f > 0 && pending.size() >= total) {
                    vector<byte> bytes(reinterpret_cast<const byte*>(pending.data()), reinterpret_cast<const byte*>(pending.data()) + total);
                    pending.erase(0, total);
                    auto m = asn1::parse(bytes, asn1::ber);
                    if (!m || m->size() < 2) {
                        return {};
                    }
                    auto c = (*m)[1].content();
                    return {int32_t((*m)[0].as_int().value_or(0)), (*m)[1].tag(), std::string(reinterpret_cast<const char*>(c.data()), c.size())};
                }
                byte block[4096];
                served.set_read_deadline(sgcl::clock::now() + duration(test_wait::hang_net()));
                auto r = served.read(span<byte>(block, sizeof block));
                if (!r && r.error().is_timeout()) {
                    ADD_FAILURE() << "the client sent nothing and kept the connection within the hang net";
                    return {};
                }
                if (!r || *r == 0) {
                    return {};
                }
                pending.append(reinterpret_cast<const char*>(block), *r);
            }
        }

        // The bytes written whole; false once the client has gone (a write
        // into a closed connection)
        bool write(const std::string& bytes) {
            return bool(served.write(span<const byte>(reinterpret_cast<const byte*>(bytes.data()), bytes.size())));
        }

        // Whether the client has sent something the test has not read yet
        // (or has closed the connection): a look without a wait
        bool has_bytes() {
            if (!pending.empty()) {
                return true;
            }
            pollfd p{served.fd(), POLLIN, 0};
            return ::poll(&p, 1, 0) > 0;
        }
    };

    // A client of `timeout` on one connection the test answers by hand
    struct Peer : Wire {
        net::listener listener;
        ldap::client client;

        explicit Peer(duration timeout = std::chrono::seconds(30)) {
            listener = net::tcp::listen("127.0.0.1:0").value();
            ldap::client::options o;
            o.security = ldap::security::none;
            o.timeout = timeout;
            auto url = sgcl::string("ldap://127.0.0.1:" + std::to_string(listener.local_endpoint().port()));
            auto connecting = async::spawn(ldap::client::async_connect(url, o));
            served = listener.accept().value();
            client = connecting.wait().value();
        }

        ~Peer() {
            if (client) {
                (void)client.close();
            }
            (void)served.close();
            (void)listener.close();
        }
    };
}
