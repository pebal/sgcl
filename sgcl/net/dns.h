//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/clock.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/io/error.h>
#include <sgcl/net/ip.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/function.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::crypto::x509 {
    class certificate;
}

namespace sgcl::inline v1::net {
    namespace detail {
        using namespace sgcl::detail;
        struct DnsAccess;
        struct DnssecValidatorState;   // src/net/detail/dnssec.h (the library's alone)
        struct TsigKeyState;           // src/net/detail/tsig.h
        struct DnsSettings;   // src/net/detail/dns_resolver.h (the library's alone)
        struct DnsName;       // src/net/detail/dns_message.h

        // The types of the records the lookups ask for (RFC 1035 §3.2.2,
        // RFC 3596, RFC 2782, RFC 6891, RFC 9460)
        namespace dns_type {
            inline constexpr uint16_t a = 1;
            inline constexpr uint16_t ns = 2;
            inline constexpr uint16_t cname = 5;
            inline constexpr uint16_t soa = 6;
            inline constexpr uint16_t ptr = 12;
            inline constexpr uint16_t mx = 15;
            inline constexpr uint16_t txt = 16;
            inline constexpr uint16_t aaaa = 28;
            inline constexpr uint16_t srv = 33;
            inline constexpr uint16_t opt = 41;
            inline constexpr uint16_t nsec = 47;
            inline constexpr uint16_t svcb = 64;    // RFC 9460
            inline constexpr uint16_t https = 65;
            inline constexpr uint16_t any = 255;
        }

        // The system's resolver (src/net/detail/system_resolver.cpp): the
        // addresses of a host on this thread, a numeric one at once; the
        // same with a caller's stop and deadline, on the blocking pool; the
        // name of an address (getnameinfo)
        SGCL_API expected<vector<ip_address>, io::error> lookup_now(std::string_view host) noexcept;

        SGCL_API async::task<expected<vector<ip_address>, io::error>> lookup_until(string host, async::stop_token stop, time_point deadline) noexcept;

        SGCL_API expected<vector<string>, io::error> resolve_name(const ip_address& address) noexcept;
    }
    // Names to addresses and back, and the records of a name.
    //
    // The addresses (lookup, reverse_lookup) go through the system's
    // resolver (getaddrinfo, getnameinfo): /etc/hosts, the search domains,
    // mDNS, the resolvers a VPN or a profile installs, and the system's
    // cache, which on macOS nothing else answers correctly. The call
    // blocks in the C library, so the async forms run it on the blocking
    // pool (spawn_blocking), bounded by config::blocking_threads; a stop of
    // the token ends the wait with ECANCELED, and the thread finishes the
    // call on its own. A numeric address is answered at once, with no pool
    // and no resolver.
    //
    // The records (lookup_mx, lookup_txt, lookup_srv, lookup_ns,
    // lookup_cname, lookup_https, lookup_svcb) go through the module's own stub resolver
    // (detail/dns_resolver.h): queries over UDP on the scheduler's sockets,
    // TCP for an answer truncated, to the servers of /etc/resolv.conf (its
    // search list, ndots, timeout, attempts, rotate) or to the one the
    // options name; the local machine's (127.0.0.1, ::1) when the file
    // names none. No cache, as in Go. A name outside ASCII is converted
    // first (txt::idna::to_ascii): dns does not guess the profile.
    struct dns {
        // A mail exchanger: its host, absolute ("mx1.example.com."), and its
        // preference, the lower the first (RFC 1035 §3.3.9, RFC 5321 §5.1).
        // A host "." is RFC 7505's null MX: the domain takes no mail
        struct mx {
            string host;
            uint16_t preference = 0;

            friend bool operator==(const mx&, const mx&) noexcept = default;
        };

        // A service's server (RFC 2782): its target, absolute, its port, its
        // priority (the lower the first) and its weight among the targets
        // of one priority. A target "." means the service is not offered
        struct srv {
            string target;
            uint16_t port = 0;
            uint16_t priority = 0;
            uint16_t weight = 0;

            friend bool operator==(const srv&, const srv&) noexcept = default;
        };

        // A SvcParam of a key svcb has no field for (RFC 9460 §14.3:
        // ohttp, tls-supported-groups, the keys of later RFCs, key65280…
        // of private use): its key and its value's bytes as they came
        struct svc_param {
            uint16_t key = 0;
            vector<byte> value;

            friend bool operator==(const svc_param&, const svc_param&) noexcept = default;
        };

        // A service binding (RFC 9460): an HTTPS or SVCB record in
        // ServiceMode, the endpoint of a service and how to reach it. Its
        // priority (the lower the first), its target, absolute (a record's
        // "." already its owner's name, §2.5.2), and its SvcParams typed:
        // the protocols (ALPN ids), whether the scheme's default protocol
        // is left out, the port (0: the scheme's), the addresses to try
        // before the target's own A and AAAA answer, the ECHConfigList of
        // Encrypted Client Hello (RFC 9848; tls::config::ech_config_list
        // takes it), DoH's URI template (RFC 9461), the keys a client must
        // understand to use the record; every other key raw. Priority 0
        // only when an alias led to a name with no records: connect to the
        // target as without a record (§2.4.2)
        struct svcb {
            uint16_t priority = 0;
            string target;
            vector<string> alpn;
            bool no_default_alpn = false;
            uint16_t port = 0;
            vector<ip_address> ipv4_hints;
            vector<ip_address> ipv6_hints;
            vector<byte> ech;
            string dohpath;
            vector<uint16_t> mandatory;
            vector<svc_param> params;

            friend bool operator==(const svcb&, const svcb&) noexcept = default;
        };

        // A server to ask: its address with the transport as a scheme, and
        // for TLS the name its certificate is checked for and the pins of
        // its keys. "10.0.0.1", "[::1]:5353", "udp://10.0.0.1" over UDP
        // (TCP for a truncated answer, port 53); "tcp://10.0.0.1" over TCP
        // alone; "tls://1.1.1.1", "tls://dns.google:853" DNS over TLS
        // (RFC 7858, port 853); "https://cloudflare-dns.com/dns-query" DNS
        // over HTTPS (RFC 8484). Made from its text where a server is
        // wanted: options::servers = {"tls://1.1.1.1"}
        struct server {
            string address;
            string name;            // tls, https: the name checked; empty: the address's host
            vector<string> pins;    // tls: base64 SHA-256 of a SubjectPublicKeyInfo (RFC 7858 §4.2): the leaf's, or a key of the chain verified for the name

            server() noexcept = default;

            SGCL_INLINE_HOT server(const char* text) noexcept
            : address(text) {
            }

            SGCL_INLINE_HOT server(const string& text) noexcept
            : address(text) {
            }

            friend bool operator==(const server&, const server&) noexcept = default;
        };

        // Public resolvers, in their own words: plain, over TLS, over HTTPS
        static constexpr const char* cloudflare = "1.1.1.1";
        static constexpr const char* cloudflare_tls = "tls://1.1.1.1";
        static constexpr const char* cloudflare_https = "https://cloudflare-dns.com/dns-query";
        static constexpr const char* google = "8.8.8.8";
        static constexpr const char* google_tls = "tls://8.8.8.8";
        static constexpr const char* google_https = "https://dns.google/dns-query";
        static constexpr const char* quad9 = "9.9.9.9";
        static constexpr const char* quad9_tls = "tls://9.9.9.9";
        static constexpr const char* quad9_https = "https://dns.quad9.net/dns-query";

        // The server's types (sgcl/net/dns_server.h): a record's type, a
        // response's code, how a query came, and the classes defined there
        //
        // A record's type (IANA's registry): the types a record is read and
        // written in its own presentation form for, the questions' AXFR, IXFR
        // and ANY; any other number is a type too, dns::type(65280)
        enum class type : uint16_t {
            a = 1,
            ns = 2,
            cname = 5,
            soa = 6,
            ptr = 12,
            hinfo = 13,
            mx = 15,
            txt = 16,
            rp = 17,
            aaaa = 28,
            loc = 29,
            srv = 33,
            naptr = 35,
            cert = 37,
            dname = 39,
            ds = 43,
            sshfp = 44,
            ipseckey = 45,
            rrsig = 46,
            nsec = 47,
            dnskey = 48,
            dhcid = 49,
            nsec3 = 50,
            nsec3param = 51,
            tlsa = 52,
            smimea = 53,
            cds = 59,
            cdnskey = 60,
            openpgpkey = 61,
            csync = 62,
            zonemd = 63,
            svcb = 64,
            https = 65,
            spf = 99,
            eui48 = 108,
            eui64 = 109,
            ixfr = 251,
            axfr = 252,
            any = 255,
            uri = 256,
            caa = 257
        };

        // A response's code (RFC 1035 §4.1.1, RFC 2136, RFC 6891), by dig's
        // names; drop: no response at all
        enum rcode : int {
            drop = -1,
            noerror = 0,
            formerr = 1,
            servfail = 2,
            nxdomain = 3,
            notimp = 4,
            refused = 5,
            yxdomain = 6,
            yxrrset = 7,
            nxrrset = 8,
            notauth = 9,
            notzone = 10,
            badvers = 16
        };

        // How a query came to a server
        enum class transport : uint8_t {
            udp,
            tcp,
            tls,
            https
        };

        struct record;
        struct query;
        struct answer;
        class zone;
        class blocklist;
        class name_server;

        // ------------------------------------------------------------ DNSSEC (RFC 4033, 4034, 4035, 5155, 6840, 9276)
        // What validation says of an answer (RFC 4033 §5, RFC 4035 §4.3)
        enum class security : uint8_t {
            unchecked,       // not validated (options::dnssec false, an authoritative answer)
            secure,          // a chain of signatures from a trust anchor to the records (or to the proof none exist)
            insecure,        // proved outside every signed zone: a delegation without DS proved by NSEC/NSEC3, NSEC3
                             // opt-out, only unsupported algorithms (RSA/SHA-1, RFC 8624), NSEC3 iterations past 50
                             // (RFC 9276), a negative trust anchor (RFC 7646), or a resolver that passes no DNSSEC records
            bogus,           // should have been secure and is not
            indeterminate    // the chain could not be fetched (an upstream timed out or failed)
        };

        // DNSKEY rdata (RFC 4034 §2)
        struct dnskey {
            uint16_t flags = 257;                // 256 a zone key; 257 with SEP (a key-signing key); +128 REVOKE
            uint8_t protocol = 3;
            uint8_t algorithm = 13;              // 8 RSASHA256, 10 RSASHA512, 13 ECDSAP256SHA256, 14 ECDSAP384SHA384, 15 ED25519
            vector<byte> public_key;

            // RFC 4034 Appendix B
            SGCL_API uint16_t key_tag() const noexcept;

            // The DNSKEY of a record; nullopt: not a well-formed DNSKEY
            SGCL_API static optional<dnskey> of(const record& r) noexcept;

            SGCL_API record to_record(string_view owner, uint32_t ttl) const;

            friend bool operator==(const dnskey&, const dnskey&) noexcept = default;
        };

        // DS rdata (RFC 4034 §5; digest 2 SHA-256, 4 SHA-384; 1 SHA-1 read, never made)
        struct ds {
            uint16_t key_tag = 0;
            uint8_t algorithm = 13;
            uint8_t digest_type = 2;
            vector<byte> digest;

            // The parent's record of the key at the owner; digest 2 or 4 (invalid_argument otherwise)
            SGCL_API static ds of(string_view owner, const dnskey& key, uint8_t digest_type = 2);

            SGCL_API static optional<ds> of(const record& r) noexcept;

            SGCL_API record to_record(string_view owner, uint32_t ttl) const;

            friend bool operator==(const ds&, const ds&) noexcept = default;
        };

        // A DNSSEC validator (RFC 4035 §5): the trust anchors, the DNSKEY and
        // DS sets validated so far (kept until their TTL or their signatures'
        // expiry, whichever comes first, cache_size zones at most), and how it
        // fetches the sets it lacks. A handle of one word: copies share the
        // cache; safe from many tasks. The module's resolver uses the
        // process's (the root's anchors) unless options::validator names one
        class validator {
        public:
            // The sets it lacks asked through a resolver of the program's: the
            // response message to (name, type), as it came, asked with DO and CD set
            using fetch_function = function<async::task<expected<vector<byte>, io::error>>(const string& name, dns::type type)>;

            struct options;   // below, after dns::options
            struct result;

            // The root's anchors (KSK-2017 20326, KSK-2024 38696), its own
            // cache, resolv.conf's servers
            SGCL_API validator();

            // invalid_argument: an anchor neither DS nor DNSKEY, or one that does not read
            SGCL_API explicit validator(const options& o);

            // A response message (wire form) validated against its own
            // question's chain: the answer section must hold the chain alone
            // (the qname, its CNAME and DNAME steps, the records of the type
            // at the end; any other RRset makes it bogus), each RRset verified
            // with its signer's keys, wildcard expansions with the NSEC/NSEC3
            // proof of the next closer name, an NXDOMAIN's or NODATA's denial
            // by the zone that holds the name, a referral's DS (an NS above
            // the qname) or its proved absence. RRsets of the authority and
            // additional sections that prove none of it are not looked at. A
            // message that does not read is bogus. A cache that holds the
            // chain's keys decides on this thread, without a task.
            // `validate(...)` on this thread, `co_await async_validate(...)` in a task
            SGCL_API result validate(span<const byte> response) const;

            SGCL_API async::task<result> async_validate(vector<byte> response, async::stop_token stop = {}) const noexcept;

            // The keys kept dropped (a program's rollover, tests)
            SGCL_API void clear() const noexcept;

            SGCL_INLINE_HOT explicit operator bool() const noexcept {
                return (bool)_s;
            }

            SGCL_INLINE_HOT friend bool operator==(const validator& a, const validator& b) noexcept {
                return a._s == b._s;
            }

        private:
            friend struct net::detail::DnsAccess;

            friend struct sgcl::detail::HandleWord;

            SGCL_INLINE_HOT explicit validator(tracked_ptr<net::detail::DnssecValidatorState> s) noexcept
            : _s(std::move(s)) {
            }

            SGCL_INLINE_HOT validator(sgcl::detail::FromWord, const tracked_ptr<net::detail::DnssecValidatorState>& w) noexcept
            : _s(w) {
            }

            SGCL_INLINE_HOT tracked_ptr<net::detail::DnssecValidatorState>& _handle_word() noexcept {
                return _s;
            }

            SGCL_INLINE_HOT const tracked_ptr<net::detail::DnssecValidatorState>& _handle_word() const noexcept {
                return _s;
            }

            tracked_ptr<net::detail::DnssecValidatorState> _s;
        };

        // How a lookup goes through the module's own resolver: the servers
        // to ask in place of /etc/resolv.conf's, in order; the wait for one
        // answer of one server, and the rounds over the servers (zero is
        // the file's: 5 s, 2 rounds by default); whether TLS may go
        // unauthenticated and fall back to clear text (RFC 8310's
        // opportunistic profile; strict by default); DoH by GET in place
        // of POST; the roots a TLS server's chain must lead to, as PEM
        // (empty: the system's)
        struct options {
            vector<dns::server> servers;
            duration timeout = {};
            int attempts = 0;
            bool opportunistic = false;
            bool https_get = false;
            string roots_pem;
            // DNSSEC: the answers validated from the trust anchors up (DO and CD
            // set, RFC 4035 §4.9.3); bogus: net::errc::dnssec_bogus (the reason
            // in the error's path), indeterminate: the fetch's own error
            bool dnssec = false;
            optional<dns::validator> validator;   // the anchors and the keys' cache; none: the process's
        };


        // ------------------------------------------------------------ DANE (RFC 6698, RFC 7671; the names of RFC 7218)
        enum class tlsa_usage : uint8_t { pkix_ta = 0, pkix_ee = 1, dane_ta = 2, dane_ee = 3 };
        enum class tlsa_selector : uint8_t { cert = 0, spki = 1 };
        enum class tlsa_matching : uint8_t { full = 0, sha256 = 1, sha512 = 2 };

        // A TLSA record: what a server's certificate chain must match
        struct tlsa {
            tlsa_usage usage = tlsa_usage::dane_ee;
            tlsa_selector selector = tlsa_selector::spki;
            tlsa_matching matching = tlsa_matching::sha256;
            vector<byte> data;

            // The record of a certificate: "3 1 1" of a leaf by default (what
            // `openssl x509 -pubkey | sha256` and ldns-dane create give)
            SGCL_API static tlsa of(const crypto::x509::certificate& c, tlsa_usage u = tlsa_usage::dane_ee,
                                    tlsa_selector s = tlsa_selector::spki, tlsa_matching m = tlsa_matching::sha256);

            // Whether the certificate matches the record's selector and matching
            // type (the usage is the chain check's, tls::config::dane)
            SGCL_API bool matches(const crypto::x509::certificate& c) const noexcept;

            SGCL_API static optional<tlsa> of(const record& r) noexcept;

            SGCL_API record to_record(string_view owner, uint32_t ttl) const;

            friend bool operator==(const tlsa&, const tlsa&) noexcept = default;
        };

        // ------------------------------------------------------------ TSIG (RFC 8945) and UPDATE (RFC 2136)
        // TSIG's MAC algorithms (RFC 8945 §6): HMAC-SHA256 mandatory; SHA-1 for
        // servers that have nothing else; HMAC-MD5 and GSS-TSIG not offered
        enum class tsig_algorithm : uint8_t { hmac_sha256, hmac_sha384, hmac_sha512, hmac_sha224, hmac_sha1 };

        // A TSIG key (RFC 8945): its name, algorithm and shared secret, as
        // `tsig-keygen` and the servers' configurations give it. A handle of
        // one word, the secret outside the managed heap; copies share it.
        // close() ends the key's work: the secret zeroed for every copy
        class tsig_key {
        public:
            struct fields {
                string name;                                            // "update-key." (a domain name)
                tsig_algorithm algorithm = tsig_algorithm::hmac_sha256;
                crypto::secret_bytes secret;                            // the key's bytes (base64-decoded)
            };

            // No key: every operation but operator bool and == throws std::logic_error
            tsig_key() noexcept = default;

            // invalid_argument: no name (or one that does not read, or holds a byte outside visible ASCII,
            // '"' or '\\'), an empty secret
            SGCL_API explicit tsig_key(fields f);

            // BIND's clause `key "update-key." { algorithm hmac-sha256; secret "base64"; };`
            // (tsig-keygen, named.conf, nsupdate -k) or nsupdate -y's
            // "[hmac-sha256:]update-key.:base64"; net::errc::invalid_tsig_key otherwise
            SGCL_API static expected<tsig_key, io::error> parse(string_view text);

            // parse(text).value() (DESIGN 234). The text holds the secret: it
            // is read where it lies, never copied into a string (RULES 3.17)
            SGCL_API explicit tsig_key(string_view text);

            // A char array is read up to its first NUL or its end, never past
            // (RULES 4, DESIGN 980): the better match for an array, which never
            // decays into the view's strlen
            template<size_t N>
            SGCL_INLINE_HOT explicit tsig_key(const char (&text)[N])
            : tsig_key(sgcl::detail::array_text<char, std::char_traits<char>>(text)) {
            }

            // A null pointer is no text (a string_view would take it, C++20)
            tsig_key(std::nullptr_t) = delete;

            // A new key of 32 random bytes (64 for SHA-384 and SHA-512): tsig-keygen
            SGCL_API static tsig_key generate(const string& name, tsig_algorithm a = tsig_algorithm::hmac_sha256);

            SGCL_API string name() const;
            SGCL_API tsig_algorithm algorithm() const;

            // BIND's clause, secret included (for a server's configuration):
            // a secret_text, its bytes zeroed when it goes (RULES 3.17), read
            // through as_string_view(); std::logic_error after close()
            SGCL_API crypto::secret_text to_string() const;

            // The end of the key's work (RULES 3.17): its secret zeroed and
            // freed at once, or by the last use running on another thread
            // when it ends, for this handle and every copy (a client's
            // update_options, a name server's keys); a second call, or one
            // on an empty key, does nothing. Then an update signed by it
            // answers io::errc::closed, a name server answers a request
            // signed by it BADKEY, and to_string() throws std::logic_error;
            // name(), algorithm(), operator bool and == answer as before
            SGCL_API void close() noexcept;

            SGCL_INLINE_HOT explicit operator bool() const noexcept {
                return (bool)_s;
            }

            // The same key object
            SGCL_INLINE_HOT friend bool operator==(const tsig_key& a, const tsig_key& b) noexcept {
                return a._s == b._s;
            }

        private:
            friend struct net::detail::DnsAccess;
            friend struct sgcl::detail::HandleWord;

            SGCL_INLINE_HOT tsig_key(sgcl::detail::FromWord, const tracked_ptr<net::detail::TsigKeyState>& w) noexcept
            : _s(w) {
            }

            SGCL_INLINE_HOT tracked_ptr<net::detail::TsigKeyState>& _handle_word() noexcept {
                return _s;
            }

            SGCL_INLINE_HOT const tracked_ptr<net::detail::TsigKeyState>& _handle_word() const noexcept {
                return _s;
            }

            // The state, or std::logic_error for an empty key
            SGCL_API const net::detail::TsigKeyState& _state() const;

            tracked_ptr<net::detail::TsigKeyState> _s;
        };

        // A dynamic update (RFC 2136 §2): the zone, the prerequisites, the
        // changes, in the message's order; set them by name
        struct update;

        // Where and how an update is sent
        struct update_options {
            net::dns::server server;           // the primary; empty: the MNAME of the zone's SOA (RFC 2136 §4)
            optional<net::dns::tsig_key> key;  // the update signed, the answer's TSIG required and verified; none: unsigned
            duration timeout = 10 * second;    // the whole exchange (the SOA lookup included)
            net::dns::options dns;             // the resolver of the SOA and of the primary's name
        };

        // The addresses of the host in the resolver's order; a host with
        // none is net::errc::host_not_found, a failure of the resolver an
        // EAI_* code in net::lookup_category()
        // `dns::lookup(...)` on this thread, `co_await dns::async_lookup(...)` in a task;
        // the stop ends a task's wait. The thread's form takes none: the
        // system's resolver cannot be interrupted, so the call goes on to
        // its end
        SGCL_API static expected<vector<ip_address>, io::error> lookup(string_view host) noexcept;

        SGCL_API static async::task<expected<vector<ip_address>, io::error>> async_lookup(const string& host, async::stop_token stop = {}) noexcept;

        // The addresses through the module's own resolver, its A and AAAA
        // records asked at once (the IPv4 addresses first): the servers of
        // the options, over UDP, TLS or HTTPS; a name under .local by
        // multicast DNS (RFC 6762)
        SGCL_API static expected<vector<ip_address>, io::error> lookup(const string& host, const options& o);

        SGCL_API static async::task<expected<vector<ip_address>, io::error>> async_lookup(const string& host, const options& o, async::stop_token stop = {}) noexcept;

        // The names of the address (getnameinfo: one, the system's); an
        // address with none is net::errc::host_not_found
        // `dns::reverse_lookup(...)` on this thread, `co_await dns::async_reverse_lookup(...)` in a task;
        // the stop ends a task's wait (the thread's form takes none, as lookup)
        SGCL_API static expected<vector<string>, io::error> reverse_lookup(const ip_address& address) noexcept;

        SGCL_API static async::task<expected<vector<string>, io::error>> async_reverse_lookup(const ip_address& address, async::stop_token stop = {}) noexcept;

        // The names of the address through the module's own resolver: its
        // PTR records (in-addr.arpa, ip6.arpa; RFC 1035 §3.5, RFC 3596
        // §2.5), absolute, in the answer's order
        SGCL_API static expected<vector<string>, io::error> reverse_lookup(const ip_address& address, const options& o);

        SGCL_API static async::task<expected<vector<string>, io::error>> async_reverse_lookup(const ip_address& address, const options& o, async::stop_token stop = {}) noexcept;

        // The mail exchangers of the domain, by preference, the ones of one
        // preference in a random order (RFC 5321 §5.1): Go's LookupMX
        // `dns::lookup_mx(...)` on this thread, `co_await dns::async_lookup_mx(...)` in a task
        SGCL_API static expected<vector<mx>, io::error> lookup_mx(const string& name);

        SGCL_API static expected<vector<mx>, io::error> lookup_mx(const string& name, const options& o);

        SGCL_API static async::task<expected<vector<mx>, io::error>> async_lookup_mx(const string& name, async::stop_token stop = {}) noexcept;

        SGCL_API static async::task<expected<vector<mx>, io::error>> async_lookup_mx(const string& name, const options& o, async::stop_token stop = {}) noexcept;

        // The TXT records of the name, in the answer's order, each the
        // bytes of its strings joined: Go's LookupTXT
        // `dns::lookup_txt(...)` on this thread, `co_await dns::async_lookup_txt(...)` in a task
        SGCL_API static expected<vector<string>, io::error> lookup_txt(const string& name);

        SGCL_API static expected<vector<string>, io::error> lookup_txt(const string& name, const options& o);

        SGCL_API static async::task<expected<vector<string>, io::error>> async_lookup_txt(const string& name, async::stop_token stop = {}) noexcept;

        SGCL_API static async::task<expected<vector<string>, io::error>> async_lookup_txt(const string& name, const options& o, async::stop_token stop = {}) noexcept;

        // The servers of _service._proto.name in RFC 2782's order (by
        // priority, by weight at random within one): Go's LookupSRV; with
        // service and proto both empty, of the name itself
        // `dns::lookup_srv(...)` on this thread, `co_await dns::async_lookup_srv(...)` in a task
        SGCL_API static expected<vector<srv>, io::error> lookup_srv(string_view service, string_view proto, const string& name);

        SGCL_API static expected<vector<srv>, io::error> lookup_srv(string_view service, string_view proto, const string& name, const options& o);

        SGCL_API static async::task<expected<vector<srv>, io::error>> async_lookup_srv(string_view service, string_view proto, const string& name, async::stop_token stop = {}) noexcept;

        SGCL_API static async::task<expected<vector<srv>, io::error>> async_lookup_srv(string_view service, string_view proto, const string& name, const options& o, async::stop_token stop = {}) noexcept;

        // The name servers of the domain, absolute, in the answer's order:
        // Go's LookupNS
        // `dns::lookup_ns(...)` on this thread, `co_await dns::async_lookup_ns(...)` in a task
        SGCL_API static expected<vector<string>, io::error> lookup_ns(const string& name);

        SGCL_API static expected<vector<string>, io::error> lookup_ns(const string& name, const options& o);

        SGCL_API static async::task<expected<vector<string>, io::error>> async_lookup_ns(const string& name, async::stop_token stop = {}) noexcept;

        SGCL_API static async::task<expected<vector<string>, io::error>> async_lookup_ns(const string& name, const options& o, async::stop_token stop = {}) noexcept;

        // The canonical name, absolute: the end of the CNAME chain from the
        // name, or the name itself when it is no alias (Go's LookupCNAME)
        // `dns::lookup_cname(...)` on this thread, `co_await dns::async_lookup_cname(...)` in a task
        SGCL_API static expected<string, io::error> lookup_cname(const string& name);

        SGCL_API static expected<string, io::error> lookup_cname(const string& name, const options& o);

        SGCL_API static async::task<expected<string, io::error>> async_lookup_cname(const string& name, async::stop_token stop = {}) noexcept;

        SGCL_API static async::task<expected<string, io::error>> async_lookup_cname(const string& name, const options& o, async::stop_token stop = {}) noexcept;

        // The HTTPS records of the name (RFC 9460 §9): the service bindings
        // of https://name, by priority, those of one priority in a random
        // order (§2.4.1); AliasMode followed to the records of its target.
        // The name for another port than 443 is "_8443._https.name" (§9.1)
        // `dns::lookup_https(...)` on this thread, `co_await dns::async_lookup_https(...)` in a task
        SGCL_API static expected<vector<svcb>, io::error> lookup_https(const string& name);

        SGCL_API static expected<vector<svcb>, io::error> lookup_https(const string& name, const options& o);

        SGCL_API static async::task<expected<vector<svcb>, io::error>> async_lookup_https(const string& name, async::stop_token stop = {}) noexcept;

        SGCL_API static async::task<expected<vector<svcb>, io::error>> async_lookup_https(const string& name, const options& o, async::stop_token stop = {}) noexcept;

        // The SVCB records of the name, as a service's protocol names it
        // ("_dns.resolver.arpa" of RFC 9462, "_8443._foo.api.example.com"
        // of RFC 9460 §2.3): as lookup_https, of type SVCB
        // `dns::lookup_svcb(...)` on this thread, `co_await dns::async_lookup_svcb(...)` in a task
        SGCL_API static expected<vector<svcb>, io::error> lookup_svcb(const string& name);

        SGCL_API static expected<vector<svcb>, io::error> lookup_svcb(const string& name, const options& o);

        SGCL_API static async::task<expected<vector<svcb>, io::error>> async_lookup_svcb(const string& name, async::stop_token stop = {}) noexcept;

        SGCL_API static async::task<expected<vector<svcb>, io::error>> async_lookup_svcb(const string& name, const options& o, async::stop_token stop = {}) noexcept;

        // Any question, answered as the server answered it (miekg/dns's
        // Exchange through a resolver; Go's resolver has none): NXDOMAIN and
        // NODATA are answers (their rcode, no records), not errors; the errors
        // are the transport's, SERVFAIL (server_failure), and with
        // options::dnssec bogus (dnssec_bogus). RRSIG, NSEC and NSEC3 records
        // are left out of the sections unless the type asked is one of them.
        // With options::dnssec the security speaks of the answer section (the
        // question's chain) and of the denial's proof; other records of the
        // authority and additional sections are not validated.
        // `dns::ask(...)` on this thread, `co_await dns::async_ask(...)` in a task
        SGCL_API static expected<answer, io::error> ask(const string& name, dns::type t);

        SGCL_API static expected<answer, io::error> ask(const string& name, dns::type t, const options& o);

        SGCL_API static async::task<expected<answer, io::error>> async_ask(string name, dns::type t, async::stop_token stop = {}) noexcept;

        SGCL_API static async::task<expected<answer, io::error>> async_ask(string name, dns::type t, options o, async::stop_token stop = {}) noexcept;

        // The TLSA records of a service, "_<port>._<protocol>.<host>" (RFC 6698
        // §3), always validated: the records when DNSSEC secures them; an
        // empty list when the name is provably without them or outside every
        // signed zone (insecure: no DANE, RFC 7672 §2.2); dnssec_bogus for
        // bogus (the client must not connect, RFC 7671 §4); the fetch's error
        // for indeterminate. Only the records at the end of the service
        // name's own chain; records of unknown usage, selector or matching
        // are dropped (RFC 7671 §4.1). The protocol "tcp" unless given
        // `dns::lookup_tlsa(...)` on this thread, `co_await dns::async_lookup_tlsa(...)` in a task
        SGCL_API static expected<vector<tlsa>, io::error> lookup_tlsa(const string& host, uint16_t port);

        SGCL_API static expected<vector<tlsa>, io::error> lookup_tlsa(const string& host, uint16_t port, const options& o);

        SGCL_API static expected<vector<tlsa>, io::error> lookup_tlsa(const string& host, uint16_t port, const string& protocol, const options& o);

        SGCL_API static async::task<expected<vector<tlsa>, io::error>> async_lookup_tlsa(string host, uint16_t port, async::stop_token stop = {}) noexcept;

        SGCL_API static async::task<expected<vector<tlsa>, io::error>> async_lookup_tlsa(string host, uint16_t port, options o, async::stop_token stop = {}) noexcept;

        SGCL_API static async::task<expected<vector<tlsa>, io::error>> async_lookup_tlsa(string host, uint16_t port, string protocol, options o,
                                                                                         async::stop_token stop = {}) noexcept;

        // The update sent to the zone's primary, over UDP (TCP when it is
        // larger than 512 bytes or the answer is truncated; "tcp://" and
        // "tls://" servers as named), and its answer: NOERROR, or an error —
        // a failed prerequisite (YXDOMAIN, YXRRSET, NXDOMAIN, NXRRSET:
        // net::errc::dns_prerequisite_failed, the rcode's name in the path),
        // REFUSED, NOTAUTH or NOTZONE (dns_refused, the rcode's name in the
        // path), SERVFAIL (server_failure), a TSIG the server refused
        // (BADSIG, BADKEY, BADTIME) or an answer whose TSIG does not verify
        // (tsig_failed). Over UDP an answer that does not verify is waited
        // past (RFC 8945 §5.4): a spoofed one cannot end the exchange.
        // invalid_argument: a prerequisite both with and without data for one
        // name and type, a record that does not read. An options' key that is
        // an empty tsig_key: std::invalid_argument at the call, an async
        // form's before its task is made
        // `dns::send_update(...)` on this thread, `co_await dns::async_send_update(...)` in a task
        SGCL_API static expected<void, io::error> send_update(const update& u);

        SGCL_API static expected<void, io::error> send_update(const update& u, const update_options& o);

        SGCL_API static async::task<expected<void, io::error>> async_send_update(update u, async::stop_token stop = {}) noexcept;

        SGCL_API static async::task<expected<void, io::error>> async_send_update(update u, update_options o, async::stop_token stop = {});

    private:
        friend struct net::detail::DnsAccess;

        // A name under .local the system's resolver does not know (a Linux
        // without nss-mdns) asked again by the module's multicast DNS; on
        // macOS mDNSResponder answers those itself, and is left alone
        SGCL_INLINE_HOT static bool _local_fallback(std::string_view host, const expected<vector<ip_address>, io::error>& r) noexcept {
#if defined(__APPLE__)
            (void)host;
            (void)r;
            return false;
#else
            std::string_view v = host;
            if (!v.empty() && v.back() == '.') {
                v.remove_suffix(1);
            }
            return !r && r.error().code() == errc::host_not_found && v.size() > 6 && v.ends_with(".local");
#endif
        }

        // the two halves of the operations above: a thread's and a task's
        SGCL_INLINE_HOT static expected<vector<ip_address>, io::error> _block_lookup(std::string_view host) noexcept {
            auto r = net::detail::lookup_now(host);
            if (_local_fallback(host, r)) {
                // wait() rethrows only std::system_error here: _co_lookup_ip's body (dns.cpp) answers through its result but for the starts of the workers and the reactor (DESIGN 1151)
                try {   // the workers' start refused (rule 5 of async): the lookup's failure, never the program's end through the noexcept (DESIGN 1130)
                    return _co_lookup_ip(string(host), options(), async::stop_token()).wait();
                } catch (const std::system_error& e) {
                    return unexpected(io::error(e.code(), "lookup", string(host)));
                }
            }
            return r;
        }

#if defined(__APPLE__)
        SGCL_API static async::task<expected<vector<ip_address>, io::error>> _co_lookup(const string& host, async::stop_token stop) noexcept;
#else
        SGCL_API static async::task<expected<vector<ip_address>, io::error>> _co_lookup(string host, async::stop_token stop) noexcept;
#endif

        SGCL_API static expected<vector<string>, io::error> _block_reverse_lookup(const ip_address& address) noexcept;

        // a coroutine, as lookup_until: the pool's job starts when the task
        // first runs, never at the call
        SGCL_API static async::task<expected<vector<string>, io::error>> _co_reverse_lookup(ip_address address, async::stop_token stop) noexcept;

        // The records' halves: the settings made of the options, the
        // resolver's answer made the public type
        SGCL_API static expected<net::detail::DnsSettings, io::error> _settings(const options& o) noexcept;

        // The name of an address's PTR: the four bytes of IPv4 backwards
        // under in-addr.arpa, the 32 nibbles of IPv6 under ip6.arpa
        SGCL_API static string _reverse_name(const ip_address& address) noexcept;

        SGCL_API static string _srv_name(std::string_view service, std::string_view proto, const string& name) noexcept;

        SGCL_API static async::task<expected<vector<mx>, io::error>> _co_lookup_mx(string name, options o, async::stop_token stop) noexcept;

        SGCL_API static async::task<expected<vector<srv>, io::error>> _co_lookup_srv(string name, options o, async::stop_token stop) noexcept;

        // TXT's texts, NS's hosts; `multicast` and `deadline` as
        // DnsSettings has them (the checks of mail: neither .local by
        // multicast DNS nor past the check's budget)
        SGCL_API static async::task<expected<vector<string>, io::error>> _co_lookup_texts(string name, uint16_t type, options o, async::stop_token stop,
                                                                                 bool multicast = true, time_point deadline = {}) noexcept;

        // A and AAAA at once, the second spawned beside the first; the
        // addresses of both, IPv4's first, or the error of both (NODATA
        // of both: no such host, as getaddrinfo has it)
        SGCL_API static async::task<expected<vector<ip_address>, io::error>> _co_lookup_ip(string host, options o, async::stop_token stop) noexcept;

        // A ServiceMode record typed: its priority, its target ("." its
        // owner's name), its SvcParams (p, n), checked by the resolver
        SGCL_API static svcb _svcb_of(uint16_t priority, const string& target, const net::detail::DnsName& owner, const uint8_t* p, size_t n) noexcept;

        // SVCB and HTTPS: an AliasMode record (one in an RRset is enough:
        // its ServiceMode records are then ignored, RFC 9460 §2.4.2)
        // followed to its target, at most DnsMaxHops of them; the
        // ServiceMode records of the name reached, ordered
        SGCL_API static async::task<expected<vector<svcb>, io::error>> _co_lookup_svcb(string name, uint16_t type, options o, async::stop_token stop) noexcept;

        // asked as A: a recursive server follows the chain to its end in
        // one answer, and a name that exists is its own canonical name
        SGCL_API static async::task<expected<string, io::error>> _co_lookup_cname(string name, options o, async::stop_token stop) noexcept;
    };

    // A resource record in the words of a master file: its owner's name, its
    // type, its TTL in seconds, and its data in the presentation form of the
    // type's RFC ("192.0.2.1", "10 mx1.example.com.", "\"v=spf1 -all\"").
    // Class IN, the only class a zone holds. A name ending in a dot is
    // absolute; one without is relative to the zone's origin where a zone
    // takes the record, and to the root elsewhere; "@" is the origin. A value
    // of fields, checked where it is used: a zone refuses a bad one with the
    // record and the reason
    struct dns::record {
        string name;
        dns::type type = dns::type::a;
        uint32_t ttl = 3600;
        string data;

        // A master-file line, "www.example.com. 300 IN A 192.0.2.1": the TTL
        // and the class in either order and each optional (TTL 3600, class
        // IN), names relative to the root; net::errc::malformed_zone with the
        // reason
        SGCL_API static expected<record, io::error> parse(string_view line);

        // The line, its name and data in their canonical presentation:
        // "www.example.com.\t300\tIN\tA\t192.0.2.1"; data that does not
        // read for its type is written as it is
        SGCL_API string to_string() const;

        friend bool operator==(const record&, const record&) noexcept = default;
    };

    // An answer as a hook of a name_server sees and gives it, and as dns::ask
    // returns it: the rcode and the three sections (names absolute; one
    // without a final dot is taken as absolute too), and what DNSSEC
    // validation said of it (unchecked unless validated)
    struct dns::answer {
        dns::rcode rcode = dns::noerror;
        vector<record> answers;
        vector<record> authority;
        vector<record> additional;
        dns::security security = dns::security::unchecked;
        string security_reason;                          // insecure, bogus, indeterminate: why
    };

    // What a validator is made with
    struct dns::validator::options {
        vector<record> trust_anchors;            // DS or DNSKEY records; empty: the root's (KSK-2017 20326, KSK-2024 38696)
        vector<string> negative_trust_anchors;   // domains taken as insecure, their subtrees with them (RFC 7646)
        net::dns::options dns;                   // the servers its own fetches go to
        fetch_function fetch;                    // in place of `dns`: the program's resolver and its cache
        size_t cache_size = 4096;                // zones whose keys are kept at most (least recently used out)
    };

    // The result of one validation
    struct dns::validator::result {
        dns::security security = dns::security::bogus;
        string reason;                           // insecure, bogus, indeterminate: why ("RRSIG of example.com. A expired
                                                 // 2026-10-01T00:00:00Z")
        uint16_t ede = 0;                        // bogus, indeterminate: RFC 8914's code (6 DNSSEC Bogus, 7 Signature
                                                 // Expired, 8 Not Yet Valid, 9 DNSKEY Missing, 10 RRSIGs Missing, 12 NSEC
                                                 // Missing, 1 Unsupported DNSKEY Algorithm...); 0 none
        uint32_t ttl_cap = 0;                    // secure: the most the records may be cached for (RFC 4035 §5.3.3: the
                                                 // RRSIGs' original TTLs and the time to their expiry); 0 none
    };

    // A dynamic update (RFC 2136 §2): the zone, the prerequisites, the
    // changes. The order of the fields is the message's; set them by name. A
    // record with empty data means the RRset (class ANY on the wire), one with
    // data that record (class NONE in a removal); the TTL of a removal or a
    // prerequisite is ignored
    struct dns::update {
        string zone;                       // the zone's name; empty: the zone of the first name, found by its SOA
        vector<record> rrsets_exist;       // §2.4.1 (data empty: the RRset of the type exists) and §2.4.2 (with
                                           // data: the RRset is exactly these records)
        vector<string> names_in_use;       // §2.4.4: the name has some record
        vector<record> rrsets_not_exist;   // §2.4.3: no RRset of the name and type (data ignored)
        vector<string> names_not_in_use;   // §2.4.5: the name has no record
        vector<record> remove;             // §2.5.2-2.5.4: data empty: the RRset of the type (type any: every RRset
                                           // of the name); with data: that record
        vector<record> add;                // §2.5.1: added to their RRsets (TTL as given)
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::dns::mx) == 16);
    static_assert(alignof(sgcl::net::dns::mx) == 8);
    static_assert(sizeof(sgcl::net::dns::srv) == 16);
    static_assert(alignof(sgcl::net::dns::srv) == 8);
    static_assert(sizeof(sgcl::net::dns::svc_param) == 32);
    static_assert(alignof(sgcl::net::dns::svc_param) == 8);
    static_assert(sizeof(sgcl::net::dns::svcb) == 176);
    static_assert(alignof(sgcl::net::dns::svcb) == 8);
    static_assert(sizeof(sgcl::net::dns::server) == 40);
    static_assert(alignof(sgcl::net::dns::server) == 8);
    static_assert(sizeof(sgcl::net::dns::options) == 72);
    static_assert(alignof(sgcl::net::dns::options) == 8);
    static_assert(sizeof(sgcl::net::dns::record) == 24);
    static_assert(alignof(sgcl::net::dns::record) == 8);
    static_assert(sizeof(sgcl::net::dns::answer) == 96);
    static_assert(alignof(sgcl::net::dns::answer) == 8);
    static_assert(sizeof(sgcl::net::dns::dnskey) == 32);
    static_assert(alignof(sgcl::net::dns::dnskey) == 8);
    static_assert(sizeof(sgcl::net::dns::ds) == 32);
    static_assert(alignof(sgcl::net::dns::ds) == 8);
    static_assert(sizeof(sgcl::net::dns::validator) == 8);
    static_assert(alignof(sgcl::net::dns::validator) == 8);
    static_assert(sizeof(sgcl::net::dns::validator::options) == 160);
    static_assert(alignof(sgcl::net::dns::validator::options) == 8);
    static_assert(sizeof(sgcl::net::dns::validator::result) == 24);
    static_assert(alignof(sgcl::net::dns::validator::result) == 8);
    static_assert(sizeof(sgcl::net::dns::tlsa) == 32);
    static_assert(alignof(sgcl::net::dns::tlsa) == 8);
    static_assert(sizeof(sgcl::net::dns::tsig_key) == 8);
    static_assert(alignof(sgcl::net::dns::tsig_key) == 8);
    static_assert(sizeof(sgcl::net::dns::update) == 152);
    static_assert(alignof(sgcl::net::dns::update) == 8);
    static_assert(sizeof(sgcl::net::dns::update_options) == 136);
    static_assert(alignof(sgcl::net::dns::update_options) == 8);
}
#endif
// ABI layout end
