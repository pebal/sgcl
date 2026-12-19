//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::snmp's values and its error category
#include <sgcl/core/aliases.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/snmp/error.h>
#include <sgcl/net/snmp/value.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/encoding/asn1.h>

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>

namespace sgcl::inline v1::net::snmp {
    namespace {
        using encoding::detail::Asn1Access;

        vector<byte> bytes_of(const void* p, size_t n) {
            vector<byte> b(n);
            sgcl::detail::copy_bytes(b.data(), p, n);
            return b;
        }
    }

    value value::integer(int32_t v) noexcept {
        value r;
        r._t = snmp::type::integer;
        r._n = uint64_t(int64_t(v));
        return r;
    }

    value value::octets(span<const byte> bytes) {
        value r;
        r._t = snmp::type::octet_string;
        r._b = bytes_of(bytes.data(), bytes.size());
        return r;
    }

    value value::text(string_view s) {
        value r;
        r._t = snmp::type::octet_string;
        r._b = bytes_of(s.data(), s.size());
        return r;
    }

    value value::object_id(const oid& id) {
        value r;
        r._t = snmp::type::object_identifier;
        r._b = bytes_of(Asn1Access::oid_bytes(id), Asn1Access::oid_size(id));
        return r;
    }

    value value::ip(const ip_address& a) {
        if (!a.is_v4()) {
            throw std::invalid_argument("sgcl::net::snmp::value::ip: IpAddress is IPv4 alone: " + std::string(a.to_string().as_string_view()));
        }
        value r;
        r._t = snmp::type::ip_address;
        auto b = a.bytes();
        r._b = bytes_of(b.data() + 12, 4);
        return r;
    }

    value value::counter32(uint32_t v) noexcept {
        value r;
        r._t = snmp::type::counter32;
        r._n = v;
        return r;
    }

    value value::gauge32(uint32_t v) noexcept {
        value r;
        r._t = snmp::type::gauge32;
        r._n = v;
        return r;
    }

    value value::timeticks(uint32_t hundredths) noexcept {
        value r;
        r._t = snmp::type::timeticks;
        r._n = hundredths;
        return r;
    }

    value value::counter64(uint64_t v) noexcept {
        value r;
        r._t = snmp::type::counter64;
        r._n = v;
        return r;
    }

    value value::opaque(span<const byte> bytes) {
        value r;
        r._t = snmp::type::opaque;
        r._b = bytes_of(bytes.data(), bytes.size());
        return r;
    }

    value value::exception(snmp::type t) noexcept {
        value r;
        r._t = t == snmp::type::no_such_object || t == snmp::type::no_such_instance ? t : snmp::type::end_of_mib_view;
        return r;
    }

    optional<int64_t> value::as_int() const noexcept {
        switch (_t) {
            case snmp::type::integer: return int64_t(_n);
            case snmp::type::counter32:
            case snmp::type::gauge32:
            case snmp::type::timeticks: return int64_t(_n);
            case snmp::type::counter64:
                if (_n >> 63) {
                    return nullopt;
                }
                return int64_t(_n);
            default: return nullopt;
        }
    }

    optional<uint64_t> value::as_unsigned() const noexcept {
        switch (_t) {
            case snmp::type::integer:
                if (int64_t(_n) < 0) {
                    return nullopt;
                }
                return _n;
            case snmp::type::counter32:
            case snmp::type::gauge32:
            case snmp::type::timeticks:
            case snmp::type::counter64: return _n;
            default: return nullopt;
        }
    }

    optional<string> value::as_text() const {
        if (_t != snmp::type::octet_string) {
            return nullopt;
        }
        return string(std::string_view(reinterpret_cast<const char*>(_b.data()), _b.size()));
    }

    slice<const byte> value::as_bytes() const noexcept {
        if (_t != snmp::type::octet_string && _t != snmp::type::opaque) {
            return {};
        }
        return _b.as_slice();   // the value's own vector its owner
    }

    optional<oid> value::as_oid() const noexcept {
        oid id;
        if (_t != snmp::type::object_identifier || !Asn1Access::oid_of(reinterpret_cast<const uint8_t*>(_b.data()), _b.size(), id)) {
            return nullopt;
        }
        return id;
    }

    optional<ip_address> value::as_ip() const noexcept {
        if (_t != snmp::type::ip_address || _b.size() != 4) {
            return nullopt;
        }
        const auto* p = reinterpret_cast<const uint8_t*>(_b.data());
        return ip_address::v4(p[0], p[1], p[2], p[3]);
    }

    string value::to_string() const {
        auto hex = [&](const char* label) {
            static constexpr char digits[] = "0123456789ABCDEF";
            std::string s = label;
            const auto* p = reinterpret_cast<const uint8_t*>(_b.data());
            for (size_t i = 0; i < _b.size(); ++i) {
                s += i ? " " : "";
                s += digits[p[i] >> 4];
                s += digits[p[i] & 15];
            }
            return string(s);
        };
        switch (_t) {
            case snmp::type::integer: return string("INTEGER: " + std::to_string(int64_t(_n)));
            case snmp::type::octet_string: {
                const auto* p = reinterpret_cast<const uint8_t*>(_b.data());
                for (size_t i = 0; i < _b.size(); ++i) {
                    if ((p[i] < 0x20 || p[i] > 0x7E) && p[i] != '\t' && p[i] != '\n' && p[i] != '\r') {
                        return hex("Hex-STRING: ");
                    }
                }
                return string("STRING: \"" + std::string(reinterpret_cast<const char*>(p), _b.size()) + "\"");
            }
            case snmp::type::null: return string("NULL");
            case snmp::type::object_identifier: {
                auto id = as_oid();
                return string("OID: " + std::string(id ? id->to_string().as_string_view() : std::string_view()));
            }
            case snmp::type::ip_address: return string("IpAddress: " + std::string(as_ip() ? as_ip()->to_string().as_string_view() : std::string_view()));
            case snmp::type::counter32: return string("Counter32: " + std::to_string(_n));
            case snmp::type::gauge32: return string("Gauge32: " + std::to_string(_n));
            case snmp::type::timeticks: {
                // net-snmp's form: "(4711) 0:00:47.11", "(8640000) 1 day, 0:00:00.00"
                const uint64_t t = _n;
                const uint64_t days = t / 8640000, h = t / 360000 % 24, m = t / 6000 % 60, s = t / 100 % 60, c = t % 100;
                auto two = [](uint64_t v) {
                    return (v < 10 ? "0" : "") + std::to_string(v);
                };
                std::string out = "Timeticks: (" + std::to_string(t) + ") ";
                if (days) {
                    out += std::to_string(days) + (days == 1 ? " day, " : " days, ");
                }
                out += std::to_string(h) + ":" + two(m) + ":" + two(s) + "." + two(c);
                return string(out);
            }
            case snmp::type::opaque: return hex("OPAQUE: ");
            case snmp::type::counter64: return string("Counter64: " + std::to_string(_n));
            case snmp::type::no_such_object: return string("No Such Object available on this agent at this OID");
            case snmp::type::no_such_instance: return string("No Such Instance currently exists at this OID");
            case snmp::type::end_of_mib_view: return string("No more variables left in this MIB View (It is past the end of the MIB tree)");
        }
        return string();
    }

    bool operator==(const value& a, const value& b) noexcept {
        if (a._t != b._t || a._n != b._n || a._b.size() != b._b.size()) {
            return false;
        }
        for (size_t i = 0; i < a._b.size(); ++i) {
            if (a._b[i] != b._b[i]) {
                return false;
            }
        }
        return true;
    }

    // ------------------------------------------------------------ errors
    std::string detail::SnmpCategory::message(int c) const noexcept {
        switch (static_cast<errc>(c)) {
            case errc::too_big: return "tooBig: the answer would not fit in a message";
            case errc::no_such_name: return "noSuchName";
            case errc::bad_value: return "badValue";
            case errc::read_only: return "readOnly";
            case errc::gen_err: return "genErr: the agent failed";
            case errc::no_access: return "noAccess: the user may not reach the name";
            case errc::wrong_type: return "wrongType";
            case errc::wrong_length: return "wrongLength";
            case errc::wrong_encoding: return "wrongEncoding";
            case errc::wrong_value: return "wrongValue";
            case errc::no_creation: return "noCreation: no such variable, nor can it be made";
            case errc::inconsistent_value: return "inconsistentValue";
            case errc::resource_unavailable: return "resourceUnavailable";
            case errc::commit_failed: return "commitFailed";
            case errc::undo_failed: return "undoFailed";
            case errc::authorization_error: return "authorizationError";
            case errc::not_writable: return "notWritable";
            case errc::inconsistent_name: return "inconsistentName";
            case errc::unknown_user: return "the agent does not know the user (usmStatsUnknownUserNames)";
            case errc::wrong_digest: return "the message's authentication failed (usmStatsWrongDigests): a wrong password or protocol";
            case errc::not_in_time_window: return "the message is outside the agent's time window (usmStatsNotInTimeWindows)";
            case errc::decryption_error: return "the agent could not decrypt the message (usmStatsDecryptionErrors): a wrong privacy password or protocol";
            case errc::unsupported_security_level: return "the user does not have this security level (usmStatsUnsupportedSecLevels)";
            case errc::unknown_engine_id: return "the agent does not know the engine id (usmStatsUnknownEngineIDs)";
            case errc::unknown_context: return "the agent does not know the context (snmpUnknownContexts)";
            case errc::malformed: return "malformed SNMP message";
            case errc::not_increasing: return "the agent answered a name not after the one asked";
            case errc::v2c_read_only: return "SET over SNMPv2c is refused";
            case errc::weak_password: return "a password of fewer than 8 characters";
        }
        return "unknown snmp error";
    }

    const std::error_category& category() noexcept {
        static const detail::SnmpCategory c;
        return c;
    }
}
