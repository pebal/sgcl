//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): DNSSEC validation (RFC 4033,
// 4034, 4035, 5155, 6840, 6672's DNAME, 9276's NSEC3 limit) behind
// dns::validator, the stub resolver's options::dnssec and the name server's
// `validate`. Written from the RFCs.
//
// The shape: a response is read into RRsets (their data uncompressed, their
// RRSIGs beside them); the question's chain is found in the answer section
// (the qname, its CNAME and DNAME steps, the records of the type at the
// end; any other RRset there makes the response bogus), and only the chain's
// RRsets and the proofs of its end (the SOA and NSEC/NSEC3 of the zone that
// holds the name) are verified, each with the keys of its signer's zone; the
// keys come from a chain of trust walked down from the closest trust anchor
// one label at a time (a DS question per label: a DS validated and the
// child's DNSKEY set matched to it, or an NSEC/NSEC3 proof that the name is
// no zone cut, an unsigned cut, or no name at all). A warm cache decides on
// the calling thread without a coroutine (dnssec_validate_now). Everything
// is a loop with a budget — fetches, signature checks, CNAME hops, NSEC3
// hashing — never recursion on the data, and no lock is held across a fetch
// (concurrent fetches of one zone's keys join one another through a
// singleflight).
#include <sgcl/async/coroutine.h>
#include <sgcl/async/singleflight.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/error.h>
#include <sgcl/net/dns.h>
#include <src/net/detail/dns_message.h>
#include <src/net/detail/dns_resolver.h>
#include <src/net/dns_server/detail/rdata.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::detail {
    // ------------------------------------------------------------ limits
    inline constexpr size_t DnssecMaxSigsPerRrset = 8;       // RRSIGs of one RRset tried (KeyTrap, CVE-2023-50387)
    inline constexpr size_t DnssecMaxKeysPerSig = 4;         // keys of one key tag and algorithm tried for one RRSIG
    inline constexpr size_t DnssecMaxVerifications = 256;    // signature checks of one validation (all its passes), in units of
                                                             // a key's cost (DnssecKey::cost: one ~ an RSA-2048, e = 65537,
                                                             // or an Ed25519 check)
    inline constexpr size_t DnssecMaxRsaBits = 4096;         // RFC 3110 §2, RFC 5702 §2: larger RSA moduli are no DNSSEC keys
    inline constexpr size_t DnssecMaxRounds = 512;           // chains fetched for one validation, one a round (each bounded itself)
    inline constexpr size_t DnssecMaxFetches = 64;           // DS and DNSKEY questions of one validation
    inline constexpr size_t DnssecMaxHops = 16;              // CNAME and DNAME steps of one answer
    inline constexpr uint16_t DnssecMaxNsec3Iterations = 50; // RFC 9276 §3.2: past it, insecure
    inline constexpr size_t DnssecMaxNsec3Hashes = 256;      // NSEC3 names hashed in one validation
    inline constexpr uint32_t DnssecStripMemory = 600;       // seconds a resolver that strips DNSSEC is remembered

    // RFC 8914's codes
    namespace dnssec_ede {
        inline constexpr uint16_t unsupported_algorithm = 1;
        inline constexpr uint16_t unsupported_digest = 2;
        inline constexpr uint16_t bogus = 6;
        inline constexpr uint16_t expired = 7;
        inline constexpr uint16_t not_yet_valid = 8;
        inline constexpr uint16_t dnskey_missing = 9;
        inline constexpr uint16_t rrsigs_missing = 10;
        inline constexpr uint16_t no_zone_key = 11;
        inline constexpr uint16_t nsec_missing = 12;
        inline constexpr uint16_t network_error = 23;
    }

    // ------------------------------------------------------------ a response read
    struct DnssecRrsig {
        uint16_t covered = 0;
        uint8_t algorithm = 0;
        uint8_t labels = 0;
        uint32_t original_ttl = 0;
        uint32_t expiration = 0;
        uint32_t inception = 0;
        uint16_t key_tag = 0;
        DnsName signer;                    // lowercased
        DnsBytes fields;                   // the RRSIG's rdata up to the signature, the signer canonical (RFC 4034 §3.1.8.1)
        DnsBytes signature;
    };

    struct DnssecRrset {
        DnsName owner;                     // lowercased
        uint16_t type = 0;
        uint16_t klass = DnsClassIn;
        uint32_t ttl = 0;
        uint8_t section = 0;               // 1 answer, 2 authority, 3 additional
        std::vector<DnsBytes> rdatas;      // uncompressed, as sent
        std::vector<DnssecRrsig> sigs;
    };

    struct DnssecMessage {
        DnsName qname;                     // lowercased
        uint16_t qtype = 0;
        int rcode = 0;
        std::vector<DnssecRrset> sets;
    };

    // The message read: its question, its RRsets by section (an OPT and a
    // TSIG left out); false with the reason for one that does not read
    SGCL_API bool dnssec_parse(const uint8_t* m, size_t n, DnssecMessage& out, std::string& why);

    // ------------------------------------------------------------ keys and signatures
    // RFC 4034 Appendix B
    SGCL_API uint16_t dnssec_key_tag(const uint8_t* rdata, size_t n) noexcept;

    // The algorithms verified (8, 10, 13, 14, 15) and the DS digests made (2, 4; 1 read)
    SGCL_API bool dnssec_algorithm_supported(uint8_t a) noexcept;
    SGCL_API bool dnssec_digest_supported(uint8_t d) noexcept;

    // DS digest of a DNSKEY (RFC 4034 §5.1.4): digest(owner | DNSKEY rdata); false for an unknown digest type
    SGCL_API bool dnssec_ds_digest(const DnsName& lower_owner, const uint8_t* dnskey, size_t n, uint8_t digest_type, DnsBytes& out);

    // A zone key ready to verify with
    struct DnssecKey {
        uint16_t tag = 0;
        uint8_t algorithm = 0;
        uint8_t cost = 1;                        // one check's share of DnssecMaxVerifications: RSA by its modulus
                                                 // (1 up to 2048 bits, 3 up to 3072, 4 up to 4096) times its exponent
                                                 // (ceil((bits + ones) / 19): e = 65537 1, 2^31 - 1 4), P-384 2, others 1
        uint16_t flags = 0;
        DnsBytes rdata;
        // the crypto module's public key, by algorithm, in plain memory of one owner (the key: a zone's, which
        // the collector frees with it); null: unsupported or malformed. Unmanaged (RULES 3.2): the public keys of
        // the crypto module are plain types that keep std::vectors of their own (rsa's words), so a managed copy
        // would still hold plain memory; a few hundred bytes a key, as many keys as a zone's DNSKEY set
        std::unique_ptr<const void, void (*)(const void*) noexcept> verifier{nullptr, +[](const void*) noexcept {}};
    };

    // The key of a DNSKEY's rdata (its verifier made when the algorithm is supported and the key reads)
    SGCL_API DnssecKey dnssec_key(const uint8_t* rdata, size_t n);

    enum class DnssecSig : uint8_t {
        ok,
        bad,
        expired,
        not_yet_valid,
        unsupported
    };

    // One RRSIG over its RRset checked with one key: the time window (RFC 4034
    // §3.1.5's serial arithmetic against now), the signed data of §3.1.8.1
    // (wildcard owners from the labels field, the records in canonical order,
    // duplicates once), the signature
    SGCL_API DnssecSig dnssec_verify(const DnssecRrset& set, const DnssecRrsig& sig, const DnssecKey& key, int64_t now);

    // The same with the RRset's records in canonical form kept by the caller across the RRSIGs and keys of one
    // RRset: filled at the first check that gets past the time window (empty before)
    SGCL_API DnssecSig dnssec_verify(const DnssecRrset& set, const DnssecRrsig& sig, const DnssecKey& key, int64_t now, std::vector<DnsBytes>& canonical);

    // The labels of a name (the root none)
    SGCL_API uint8_t dnssec_labels(const DnsName& n) noexcept;

    // ------------------------------------------------------------ NSEC and NSEC3
    // NSEC3's hash (RFC 5155 §5): SHA-1 iterated with the salt
    SGCL_API void nsec3_hash(const DnsName& lower, const uint8_t* salt, size_t salt_size, uint16_t iterations, uint8_t out[20]) noexcept;

    // The work the process's validations did so far (tests: a budget counted, not timed): signature checks that
    // reached the public-key operation, in units of the keys' cost, and NSEC3 names hashed
    struct DnssecWork {
        uint64_t check_units = 0;
        uint64_t hashes = 0;
    };

    SGCL_API DnssecWork dnssec_work() noexcept;

    // Whether the type bitmap holds the type
    SGCL_API bool dnssec_bitmap_has(const uint8_t* bitmap, size_t n, uint16_t type) noexcept;

    // ------------------------------------------------------------ the validator's state
    // A zone's keys as validated: a managed object, immutable once made, shared by the validator's cache and the
    // validations that reached it (plain data: it reaches nothing)
    struct DnssecZone {
        DnsName zone;
        bool insecure = false;
        // plain: the reason a zone is insecure, one line (DESIGN 886)
        std::string reason;                // insecure: why
        // plain: a secure zone's DNSKEYs, one RRset's (DESIGN 886)
        std::vector<DnssecKey> keys;       // secure: the zone's DNSKEYs (zone-key bit set, not revoked)
        int64_t expires = 0;               // seconds since 1970: past it, fetched again
    };

    struct DnssecZoneSlot {
        tracked_ptr<const DnssecZone> zone;   // null: free
        bool referenced = false;              // found since the hand last passed
    };

    struct DnssecAnchor {
        DnsName zone;                      // lowercased
        std::vector<std::pair<DnsBytes, uint8_t>> ds;        // DS rdatas (the digest type beside)
        std::vector<DnsBytes> keys;                           // DNSKEY rdatas
    };

    // A question the validator asks (DO and CD set): the response's bytes
    using DnssecFetch = function<async::task<expected<vector<byte>, io::error>>(const DnsName& name, uint16_t type)>;

    struct DnssecValidatorState {
        std::mutex m;
        std::vector<DnssecAnchor> anchors;   // plain: the trust anchors, the program's configuration (the root's two by default) (DESIGN 886)
        // plain: the names the program marks insecure, its configuration (DESIGN 886)
        std::vector<DnsName> negative;     // lowercased
        size_t cache_size = 4096;
        // the zones validated (or proved insecure): the index by the zone's lowercased wire name, a peer's names
        // (the keyed hash, RFC pitfall 23), to a slot's number, plain data; the zones in the slots, the library's
        // vector (a slot holds its zone by a tracked word: never in a std container, RULES 3.1); a slot freed by
        // an expiry is reused first. When full, the one out is chosen CLOCK-style: a hit sets its slot's bit (no
        // move, no tracked word stored), the hand passes the slots that have it, clearing it, and takes the first
        // without (DESIGN 666 addendum: an approximation of least recently used, each slot's bit cleared at most
        // once a turn of the hand)
        std::unordered_map<std::string, uint32_t, sgcl::detail::KeyedHash, std::equal_to<>> cache;   // plain: the zones' cache, at most cache_size (4096 by default) entries, CLOCK-replaced (DESIGN 666, 886)
        vector<DnssecZoneSlot> slots;
        std::vector<uint32_t> free_slots;   // plain: the cache's free slots, at most cache_size (DESIGN 886)
        size_t hand = 0;
        // how its own fetches go: the program's function, or the module's resolver with these settings
        dns::validator::fetch_function program_fetch;
        DnsSettings settings;
        bool own_settings = false;
        // resolvers that pass no DNSSEC records (decision 6 of net-dnssec-dane.md): until when, by the first server
        std::unordered_map<std::string, int64_t, sgcl::detail::KeyedHash, std::equal_to<>> stripping;   // plain: the resolvers seen stripping DNSSEC records, one entry a configured server (DESIGN 886)
        async::singleflight flights;

        // The zone kept for the name and not expired, into `into` (left as it is when there is none): false when
        // there is none. An out-parameter, so that a miss makes no pointer (a walk over a name's suffixes misses
        // more often than it hits)
        SGCL_API bool find(const DnsName& lower, int64_t now, tracked_ptr<const DnssecZone>& into);
        // The labels (from..to, counted from the root) of the first suffix of `owner` that is a zone kept and not
        // expired (a cut known); 0: none. One lock, no copy of a name
        SGCL_API uint8_t cut_between(const DnsName& owner, uint8_t from, uint8_t to, int64_t now);
        SGCL_API void put(tracked_ptr<const DnssecZone> z);
        SGCL_API void clear() noexcept;
    };

    // The root's anchors (KSK-2017 20326, KSK-2024 38696), as IANA publishes them
    SGCL_API void dnssec_root_anchors(DnssecValidatorState& st);

    // The process's validator (the root's anchors, resolv.conf's servers)
    SGCL_API const tracked_ptr<DnssecValidatorState>& dnssec_process_validator();

    // The fetch of a state when the caller gives none: the program's function, or the module's resolver
    SGCL_API DnssecFetch dnssec_state_fetch(const tracked_ptr<DnssecValidatorState>& st);

    // The module's resolver with these settings as a fetch (DO and CD set, the answer's bytes kept, no validation of its own)
    SGCL_API DnssecFetch dnssec_settings_fetch(DnsSettings s);

    // One validation from the cache, on this thread: the verdict, or nullopt when a chain must be fetched first;
    // then `rest` (when given) holds the validation as it stands — its checks, chains and budgets — for
    // dnssec_validate_rest to go on with: one budget of signature checks and hashes for the whole validation
    struct DnssecRun;
    SGCL_API optional<dns::validator::result> dnssec_validate_now(const tracked_ptr<DnssecValidatorState>& st, const uint8_t* response, size_t size, int64_t now,
                                                                  std::string_view stub_server, tracked_ptr<DnssecRun>* rest = nullptr);

    // The rest of a validation dnssec_validate_now could not finish: the chains it lacks fetched (`coalesce`:
    // joined with concurrent validations; false for a program's fetch, which may validate through this validator)
    SGCL_API async::task<dns::validator::result> dnssec_validate_rest(tracked_ptr<DnssecRun> run, DnssecFetch fetch, bool coalesce, async::stop_token stop) noexcept;

    // One validation: the response against its question; `fetch` asks what
    // is missing; `now` seconds since 1970; `stub_server` (the module's
    // resolver alone, its first server's text): a resolver that strips
    // DNSSEC makes the answers through it insecure, not bogus, remembered
    // for DnssecStripMemory seconds; empty: no such allowance
    // `coalesce`: concurrent validations join one another's fetches of a
    // zone's keys; false for a program's fetch, which may itself validate
    // through this validator (joining would then wait on itself)
    SGCL_API async::task<dns::validator::result> dnssec_validate(tracked_ptr<DnssecValidatorState> st, vector<byte> response, DnssecFetch fetch, int64_t now,
                                                                 string stub_server, bool coalesce, async::stop_token stop) noexcept;
}
