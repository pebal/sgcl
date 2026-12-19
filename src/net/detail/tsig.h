//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): TSIG (RFC 8945) — the key's
// state behind dns::tsig_key, the record's place and fields in a message,
// the MAC of a request, of an answer (the request's MAC first) and of a
// transfer's later messages (the prior MAC, the messages since, the timers),
// signing and verifying. Used by the UPDATE client (dns_update.cpp) and the
// name server's TSIG (dns_server/detail/faces.cpp, transfer.cpp).
#include <sgcl/core/detail/api.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/net/dns.h>

#include <memory>
#include <src/crypto/detail/key_gate.h>
#include <src/net/detail/dns_message.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace sgcl::inline v1::net::detail {
    inline constexpr uint16_t TsigType = 250;
    inline constexpr uint16_t TsigClassAny = 255;
    inline constexpr uint16_t TsigFudge = 300;           // RFC 8945 §10: 300 s recommended
    inline constexpr size_t TsigMaxMac = 64;

    // RFC 8945's TSIG errors (the extended RCODEs of §3)
    namespace tsig_error {
        inline constexpr uint16_t badsig = 16;
        inline constexpr uint16_t badkey = 17;
        inline constexpr uint16_t badtime = 18;
        inline constexpr uint16_t badtrunc = 22;
    }

    struct TsigKeyState {
        DnsName name;                      // lowercased wire form (the canonical form the MAC takes)
        // plain: a name (the key's name as written) (DESIGN 886)
        std::string name_text;             // as written, for to_string
        dns::tsig_algorithm algorithm = dns::tsig_algorithm::hmac_sha256;
        // plain: the key's secret, zeroed by its holder (RULES 3.17) (DESIGN 886)
        mutable std::vector<uint8_t> secret;   // read under a use of gate; zeroed and given back by close() (wipe), else when the state goes
        // The uses of secret, published per thread (every use is one
        // synchronous MAC's key setup), and the end of the key's work:
        // tsig_key::close() (DESIGN 1101)
        mutable crypto::detail::ThreadGate gate;

        SGCL_API ~TsigKeyState();

        // The secret zeroed and its block given back: by close() or the
        // last use after it, when no use reads it
        SGCL_API void wipe() const noexcept;

        // Whether close() ended the key's work (a use entered and left:
        // closed for good once it answers true)
        SGCL_API bool closed() const noexcept;
    };

    // "hmac-sha256" ...; the algorithm's name as a DNS name (lowercase), and its hash's size
    SGCL_API const char* tsig_algorithm_text(dns::tsig_algorithm a) noexcept;
    SGCL_API DnsName tsig_algorithm_name(dns::tsig_algorithm a) noexcept;
    SGCL_API size_t tsig_hash_size(dns::tsig_algorithm a) noexcept;

    // The algorithm of a name (case-insensitive: "hmac-sha256", "HMAC-SHA256.");
    // false for one not offered
    SGCL_API bool tsig_algorithm_of(std::string_view text, dns::tsig_algorithm& out) noexcept;
    SGCL_API bool tsig_algorithm_of(const DnsName& name, dns::tsig_algorithm& out) noexcept;

    // A TSIG record of a message: where it starts and its fields
    struct TsigRecord {
        size_t start = 0;                  // the record's first byte (the message without it ends here)
        DnsName key;                       // as sent
        DnsName algorithm;
        uint64_t time_signed = 0;          // 48 bits
        uint16_t fudge = 0;
        const uint8_t* mac = nullptr;
        uint16_t mac_size = 0;
        uint16_t original_id = 0;
        uint16_t error = 0;
        const uint8_t* other = nullptr;
        uint16_t other_size = 0;
    };

    enum class TsigFind : uint8_t {
        none,       // no TSIG record
        formerr,    // one that is not the last of the additional section, two of them, or one that does not read (RFC 8945 §5.2)
        found
    };

    // The message's TSIG record, read once over the sections
    SGCL_API TsigFind tsig_find(const uint8_t* m, size_t n, TsigRecord& out) noexcept;

    // The MAC (full length) of a message under the key: prior (a request's
    // MAC, or a transfer's prior MAC) with its length before it when
    // `prior_counted` (RFC 8945 §4.3.1; a transfer's later messages take it
    // without), the message's bytes [0, size) with its header's ARCOUNT less
    // `arcount_less` and its ID replaced by `id`, then the TSIG variables
    // (§4.3.3) of the record given — or only its timers when `timers_only`
    // (§5.3.1). out holds tsig_hash_size bytes
    struct TsigVariables {
        uint64_t time_signed = 0;
        uint16_t fudge = TsigFudge;
        uint16_t error = 0;
        const uint8_t* other = nullptr;
        uint16_t other_size = 0;
    };

    // False when the key is closed (tsig_key::close()): nothing written
    [[nodiscard]] SGCL_API bool tsig_mac(const TsigKeyState& k, const uint8_t* prior, size_t prior_size, bool prior_counted, const uint8_t* m, size_t size,
                                         uint16_t arcount_less, uint16_t id, const TsigVariables& v, bool timers_only, uint8_t* out) noexcept;

    // A transfer's running MAC (RFC 8945 §5.3.1: a client accepts up to 99
    // messages without a TSIG between signed ones, and the next signed one's
    // MAC covers them): started from the prior MAC (its length before it),
    // fed each unsigned message whole as it comes, finished by the signed
    // message (its header's ARCOUNT less one, its original ID) and its
    // timers. Nothing of the messages is kept. The key is read once, by the
    // constructor: a key closed by then gives a running MAC whose finish()
    // answers false; one closed later leaves the transfer's MAC its own
    inline constexpr size_t TsigMaxUnsigned = 99;

    class TsigRunningMac {
    public:
        SGCL_API TsigRunningMac(const TsigKeyState& k, const uint8_t* prior, size_t prior_size);
        SGCL_API ~TsigRunningMac();

        TsigRunningMac(const TsigRunningMac&) = delete;
        TsigRunningMac& operator=(const TsigRunningMac&) = delete;

        SGCL_API void message(const uint8_t* m, size_t size) noexcept;

        // False when the key was closed before the constructor read it: nothing written
        [[nodiscard]] SGCL_API bool finish(const uint8_t* m, size_t size, uint16_t arcount_less, uint16_t id, const TsigVariables& v, uint8_t* out) noexcept;

    private:
        struct State;
        std::unique_ptr<State> _s;
    };

    // The TSIG record appended to the message in m[0, size) (ARCOUNT one
    // more): MAC over the request MAC (when given) and the message, the
    // variables v. `mac_size` 0 writes an unsigned record (MAC Size 0: the
    // errors of §5.3.2). The MAC written into mac_out (its full size) when
    // given. False when the buffer has no room or the key is closed
    // (nothing written; TsigKeyState::closed() tells them apart)
    // `timers_only`: a transfer's later message (RFC 8945 §5.3.1): the prior
    // MAC, the message and the timers alone
    SGCL_API bool tsig_sign(uint8_t* m, size_t& size, size_t cap, const TsigKeyState& k, uint16_t original_id, const TsigVariables& v,
                            const uint8_t* request_mac, size_t request_mac_size, bool unsigned_record, uint8_t* mac_out, bool timers_only = false) noexcept;

    // An answer's TSIG checked against the key and the request's MAC
    // (RFC 8945 §5.4): the order of §5.2 (key, MAC, time, truncation)
    enum class TsigCheck : uint8_t {
        ok,             // signed by the key, MAC verified, time within the fudge
        missing,        // no TSIG record
        formerr,        // misplaced, more than one, a MAC longer than the hash or shorter than allowed (§5.2.2.1)
        badkey,         // another key's name or algorithm
        unsigned_error, // MAC Size 0: an unsigned error (BADKEY, BADSIG), not authenticated
        badsig,         // the MAC does not verify
        badtime,        // verified, but signed outside the fudge of now
        closed          // the key is closed (tsig_key::close()): nothing verified
    };

    SGCL_API TsigCheck tsig_check(const uint8_t* m, size_t n, const TsigKeyState& k, const uint8_t* request_mac, size_t request_mac_size, int64_t now,
                                  TsigRecord& t) noexcept;
}

namespace sgcl::inline v1::net::detail {
    // An unsigned TSIG record (MAC Size 0) of an error (RFC 8945 §5.3.2: BADKEY,
    // BADSIG) appended, the key's name and algorithm as the request gave them
    SGCL_API bool tsig_unsigned_error(uint8_t* m, size_t& size, size_t cap, const DnsName& key, const DnsName& algorithm, uint16_t original_id, uint16_t error,
                                      uint64_t now) noexcept;

    // A request's TSIG checked by a server (RFC 8945 §5.2, in its order: the
    // key among those given by name and algorithm, the MAC and its
    // truncation, the time). ok: `key` the key, the record in t. A key
    // closed (tsig_key::close()) is a key the server no longer knows: badkey
    enum class TsigServerCheck : uint8_t {
        none,       // no TSIG
        formerr,
        badkey,
        badsig,
        badtime,
        ok
    };

    SGCL_API TsigServerCheck tsig_server_check(const uint8_t* m, size_t n, const vector<tracked_ptr<TsigKeyState>>& keys, const vector<tracked_ptr<TsigKeyState>>& more,
                                               int64_t now, TsigRecord& t, tracked_ptr<TsigKeyState>& key) noexcept;
}
