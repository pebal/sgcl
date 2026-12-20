//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/net/dns.h>

#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/error.h>
#include <sgcl/net/ip.h>
#include <src/net/detail/dns_message.h>
#include <src/net/detail/resolv_conf.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/url.h>
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/select.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/array.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/crypto/detail/drbg.h>

#include <array>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// The stub resolver under net::dns's records (RFC 1035 §7, RFC 5452):
// a query of one name and one type to the servers of /etc/resolv.conf, or
// to the one a caller names, over UDP with the scheduler's sockets, over
// TCP when the answer comes truncated (TC, RFC 7766) or when use-vc says
// so.
//
// An exchange over UDP is a socket of its own, connected to the server,
// so that the kernel picks a random source port and drops a datagram from
// anyone else; the query's id is 16 random bits; an answer is taken only
// when it is a response with that id and echoes the question (its name,
// its type, class IN), anything else is ignored and the wait goes on to
// its deadline (RFC 5452 §9.1). A query carries an OPT record of RFC 6891
// with a UDP payload of 1232 bytes; a datagram longer than that is cut by
// the receive and taken as truncated.
//
// The servers are asked in their order (from the next one per lookup,
// with `rotate`), `attempts` rounds over them, each query waited for
// `timeout`. NXDOMAIN and NODATA are answers: the next server is not
// asked. SERVFAIL, REFUSED and the other codes, an answer that does not
// read, a lame referral (no answer, neither AA nor RA), a timeout and a
// socket's error are the server's failure, and the next one is asked.
//
// The names of the search list are tried as resolv.conf(5) has it: the
// name as given first when it has at least ndots dots, last otherwise,
// alone when it ends with a dot. The first name that answers wins; when
// none does, the error is the one the name as given came to.
//
// A CNAME is followed in the answer, from the question's name to the end
// of the chain, at most eight in all; when the chain's end has no record
// of the type in the answer, the end is asked again (a server that did
// not follow the chain itself), within the same eight.
namespace sgcl::inline v1::net::detail {
    SGCL_INLINE_HOT uint16_t dns_random16() noexcept {
        unsigned char b[2];
        crypto::detail::drbg_fill(b, 2);
        return uint16_t(b[0] << 8 | b[1]);
    }

    // A uniform number in [0, n] for SRV's and MX's shuffles
    SGCL_INLINE_HOT uint32_t dns_random_upto(uint32_t n) noexcept {
        unsigned char b[8];
        crypto::detail::drbg_fill(b, 8);
        uint64_t v = 0;
        for (unsigned char c : b) {
            v = v << 8 | c;
        }
        return uint32_t(v % (uint64_t(n) + 1));
    }

    // How a server is asked: UDP with TCP for a truncated answer, TCP
    // alone, TLS (RFC 7858), HTTPS (RFC 8484)
    enum class DnsTransport : uint8_t {
        udp,
        tcp,
        tls,
        https
    };

    // One server of a lookup, as dns::server's text was read
    struct DnsServerSpec {
        DnsTransport transport = DnsTransport::udp;
        endpoint address;                               // udp, tcp; tls when its host is an address
        string host;                                    // tls: the host as written (a name or an address); https: the URL
        uint16_t port = 0;                              // tls
        string name;                                    // tls, https: the name the certificate is checked for; empty: the host's
        std::vector<std::array<uint8_t, 32>> pins;      // tls: SHA-256 of a SubjectPublicKeyInfo (RFC 7858 §4.2): the leaf's, or of the chain verified for the name
    };

    // What a lookup is asked to do
    struct DnsSettings {
        tracked_ptr<const ResolvConf> conf;
        vector<DnsServerSpec> servers;  // not empty: these alone, in place of the file's
        duration timeout = {};          // per query; zero: the file's
        int attempts = 0;               // zero: the file's
        bool opportunistic = false;     // tls: no authentication required, clear text when TLS fails (RFC 8310 §5)
        bool https_get = false;         // https: GET with dns= in place of POST
        string roots_pem;               // tls, https: the roots a chain must lead to; empty: the system's
        // A name under .local (and the link-local reverse zones) asked by
        // multicast DNS; false: such a name is not found, nothing sent. The
        // checks of mail turn it off: a name in another party's record
        // (SPF, DKIM, DMARC, MTA-STS, TLS-RPT) means nothing on this link,
        // and anyone on the link could answer it
        bool multicast = true;
        // The end of the whole lookup, however many servers, attempts and
        // timeouts it has left (a check's budget, SPF's); the epoch: none
        time_point deadline = {};
        // A name server's forwarding (net/dns_server): the queries with DO
        // and CD, and the answer's bytes kept in the context (DnsContext::kept)
        bool dnssec_ok = false;
        bool checking_disabled = false;
        bool keep = false;
        bool keep_referrals = false;    // an iterative resolution's: a referral's bytes kept too (no answer, no AA)
        bool no_recursion = false;      // RD clear: a question to an authoritative server
        // DNSSEC (dns::options::dnssec): each answer validated by this validator's state (dnssec.h); null: none
        tracked_ptr<DnssecValidatorState> validator;
    };

    // One lookup's state, one managed object: the settings, the buffer
    // (the query at its start, the answers after), the sockets in use, so
    // that a stop closes them, and the channel the lookup's task answers
    // in when a stop is watched beside it
    struct DnsContext {
        static constexpr size_t QuerySize = 512;             // 2 + 12 + 255 + 4 + 11 at most
        static constexpr size_t AnswerSize = 1536;           // past DnsUdpPayload: a longer datagram is cut, and says so

        SGCL_INLINE_HOT explicit DnsContext(DnsSettings s, async::stop_token t) noexcept
        : settings(std::move(s))
        , stop(std::move(t))
        , done(1) {
        }

        // The socket of the exchange in progress, held for a stop; false
        // when the stop came first
        bool hold(const udp::socket& s) noexcept {
            std::lock_guard lock(m);
            if (stopped) {
                return false;
            }
            udp_socket = s;
            return true;
        }

        SGCL_API bool hold(const connection& c) noexcept;

        SGCL_API void let_go() noexcept;

        void cancel() noexcept {
            std::lock_guard lock(m);
            stopped = true;
            if (udp_socket) {
                (void)udp_socket.close();
            }
            if (tcp) {
                (void)tcp.close();
            }
        }

        bool is_stopped() noexcept {
            std::lock_guard lock(m);
            return stopped;
        }

        SGCL_INLINE_HOT uint8_t* query() noexcept {
            return reinterpret_cast<uint8_t*>(buffer.data());
        }

        SGCL_INLINE_HOT uint8_t* answer() noexcept {
            return reinterpret_cast<uint8_t*>(buffer.data() + QuerySize);
        }

        DnsSettings settings;
        async::stop_token stop;
        std::mutex m;
        bool stopped = false;
        udp::socket udp_socket;
        connection tcp;
        async::detail::ChannelState<DnsAnswer> done;
        array<byte, QuerySize + AnswerSize> buffer;
        vector<byte> kept;   // settings.keep: the last answer's bytes (an answer: ok, NXDOMAIN or NODATA; a referral with keep_referrals)

        // An answer's bytes kept, when the settings ask for them
        SGCL_API void keep_answer(const uint8_t* p, size_t n, DnsStatus st) noexcept;
    };

    inline DnsAnswer dns_outcome(DnsStatus s) noexcept {
        DnsAnswer a;
        a.status = s;
        return a;
    }

    // A socket's error as an exchange's outcome
    SGCL_API DnsAnswer dns_socket_failure(DnsContext& ctx, const io::error& e) noexcept;

    // One exchange over TCP (RFC 1035 §4.2.2, RFC 7766): the message after
    // its length in two bytes, both ways, all of it before the deadline
    SGCL_API async::task<DnsAnswer> dns_exchange_tcp(tracked_ptr<DnsContext> ctx, endpoint server, DnsName qname, uint16_t qtype, time_point deadline) noexcept;

    // One exchange over UDP: the query sent, the datagrams read until the
    // answer to it comes or the deadline passes; a truncated one asks
    // again over TCP, within the same deadline
    SGCL_API async::task<DnsAnswer> dns_exchange_udp(tracked_ptr<DnsContext> ctx, endpoint server, DnsName qname, uint16_t qtype, time_point deadline) noexcept;

    // The transports of TLS and HTTPS: installed by the headers that have
    // them (detail/dns_tls.h through tls.h, http/detail/doh.h through
    // the http client), so that dns.h needs neither TLS nor HTTP. Each
    // asks the settings' server of the index given
    using DnsSecureExchange = async::task<DnsAnswer> (*)(tracked_ptr<DnsContext> ctx, size_t server, DnsName qname, uint16_t qtype, time_point deadline);

    struct DnsHooks {
        std::atomic<DnsSecureExchange> tls{nullptr};
        std::atomic<DnsSecureExchange> https{nullptr};
    };

#if defined(SGCL_WEAK_OVERRIDE)
    // The transports as constants of the link, not of a run: null by weak
    // definitions in dns_resolver.cpp, the exchanges by strong ones in
    // dns_tls.cpp and http/detail/doh.cpp, which replace the weak ones when
    // the program links those sources (tls.h and http/client.h pull them in
    // by the anchors dns_tls_installed / dns_https_installed). Constant
    // initialized: there at load, before any initializer of the program, in
    // a static build too, and no initializer of their own; dns_hooks() takes
    // them at its first call (SGCL_WEAK_OVERRIDE, core/detail/api.h; Windows,
    // every compiler: the headers' inline variables install them as they did)
    extern DnsSecureExchange dns_tls_exchange;
    extern DnsSecureExchange dns_https_exchange;
#endif

    SGCL_API DnsHooks& dns_hooks() noexcept;

    // A server of a transport no header installed: its failure, the
    // protocol not supported
    inline DnsAnswer dns_unsupported() noexcept {
        DnsAnswer a = dns_outcome(DnsStatus::failed);
        a.error = io::error(error_code(EPROTONOSUPPORT, std::system_category()), "lookup", "");
        return a;
    }

    // One query to the settings' server of index i, by its transport
    SGCL_API async::task<DnsAnswer> dns_exchange(tracked_ptr<DnsContext> ctx, size_t i, DnsName qname, uint16_t qtype, time_point deadline) noexcept;

    // The servers, `attempts` rounds over them: the first answer (ok,
    // nxdomain, nodata), else the last failure
    SGCL_API async::task<DnsAnswer> dns_ask(tracked_ptr<DnsContext> ctx, DnsName qname, uint16_t qtype, size_t start) noexcept;

    // DNSSEC (settings.validator set): the answer the context kept validated,
    // its security put in the answer; bogus: status bogus; indeterminate:
    // status failed with server_failure and the reason (src/net/dnssec.cpp)
    SGCL_API async::task<void> dns_validate_answer(tracked_ptr<DnsContext> ctx, DnsAnswer& a) noexcept;

    // The records of a type at the end of an answer's chain from `name` (its CNAME and DNAME steps followed, at
    // most DnsMaxHops): what a lookup of that type is answered with, never a record of another owner
    SGCL_API vector<dns::record> dns_chain_end(const dns::answer& a, const string& name, uint16_t type);

    // A service's TLSA RRset (src/net/dnssec.cpp): the records usable (RFC 7671 §4.1), and how many the secure
    // RRset held in all (RFC 7672 §2.2: a secure non-empty RRset of none usable still makes TLS mandatory)
    struct DnsTlsaSet {
        vector<dns::tlsa> usable;
        size_t records = 0;
    };

    SGCL_API async::task<expected<DnsTlsaSet, io::error>> dns_lookup_tlsa_set(string host, uint16_t port, string protocol, dns::options o, async::stop_token stop) noexcept;

    // One name of the search list: asked, and asked again at the end of a
    // chain the server left unfollowed. `canonical` (lookup_cname): a
    // name that exists is the answer, with or without records of the type
    SGCL_API async::task<DnsAnswer> dns_resolve_name(tracked_ptr<DnsContext> ctx, DnsName qname, uint16_t qtype, bool canonical, size_t start) noexcept;

    // Multicast DNS (mdns_engine.h, included at the end): a name under
    // .local, and the reverse zones of link-local addresses, go to it alone
    // (RFC 6762 §3, §4)
    SGCL_API bool mdns_is_local(const DnsName& n) noexcept;
    SGCL_API async::task<DnsAnswer> mdns_resolve(tracked_ptr<DnsContext> ctx, DnsName qname, uint16_t qtype) noexcept;

    // The search list's candidates in turn: the first that answers, else
    // what the name as given came to (else the first candidate's)
    SGCL_API async::task<DnsAnswer> dns_resolve(tracked_ptr<DnsContext> ctx, string name, uint16_t qtype, bool canonical) noexcept;

    inline async::task<void> dns_resolve_into(tracked_ptr<DnsContext> ctx, string name, uint16_t qtype, bool canonical) noexcept {
        DnsAnswer a = co_await dns_resolve(ctx, name, qtype, canonical);
        ctx->done.try_send(std::move(a));
    }

    // A lookup with its stop: without one possible, the resolution itself;
    // with one, the resolution as a task of its own beside the stop, which
    // ends the wait with cancelled at once and closes the socket in use
    inline async::task<DnsAnswer> dns_lookup(string name, uint16_t qtype, bool canonical, DnsSettings settings, async::stop_token stop) noexcept {
        if (stop.stop_requested()) {
            co_return dns_outcome(DnsStatus::cancelled);
        }
        if (!settings.conf) {
            settings.conf = resolv_conf_cache().get();
        }
        bool watched = stop.stop_possible();
        tracked_ptr<DnsContext> ctx = make_tracked<DnsContext>(std::move(settings), stop);
        if (!watched) {
            co_return co_await dns_resolve(ctx, name, qtype, canonical);
        }
        async::go(dns_resolve_into(ctx, name, qtype, canonical));
        optional<DnsAnswer> got;
        bool stopped = false;
        co_await sgcl::async::select(ctx->done.on_receive([&](optional<DnsAnswer> a) { got = std::move(a); }), stop.on_stop([&] { stopped = true; }));
        if (stopped || stop.stop_requested() || !got) {   // the stop wins over an answer that came with it
            ctx->cancel();
            co_return dns_outcome(DnsStatus::cancelled);
        }
        co_return std::move(*got);
    }

    // A lookup's outcome as the error the public functions return: the
    // operation "lookup", the name as asked
    inline io::error dns_error(const DnsAnswer& a, const string& name) noexcept {
        switch (a.status) {
            case DnsStatus::nxdomain:
            case DnsStatus::invalid:
                return net_error(errc::host_not_found, "lookup", name);
            case DnsStatus::nodata:
                return net_error(errc::no_data, "lookup", name);
            case DnsStatus::servfail:
                return net_error(errc::server_failure, "lookup", name);
            case DnsStatus::timeout:
                return system_error(ETIMEDOUT, "lookup", name);
            case DnsStatus::cancelled:
                return system_error(ECANCELED, "lookup", name);
            case DnsStatus::bogus:
                return net_error(errc::dnssec_bogus, "lookup", a.security_reason.empty() ? name : a.security_reason);
            case DnsStatus::failed:
                if (a.error) {
                    return io::error(a.error->code(), "lookup", name);
                }
                [[fallthrough]];
            default:
                return net_error(errc::server_misbehaving, "lookup", name);
        }
    }

    // An address with an optional port, `port` when it has none:
    // "10.0.0.1", "10.0.0.1:5353", "::1", "[::1]:53", "fe80::1%en0"
    inline optional<endpoint> dns_address(const string& text, uint16_t port) noexcept {
        if (auto a = IpText::parse(IpText::view(text))) {
            return endpoint(*a, port);
        }
        if (auto e = parse_endpoint(text)) {
            if (e->port() != 0) {
                return *e;
            }
        }
        return nullopt;
    }

    // A server's text read: an address with an optional port, asked over
    // UDP (port 53; "udp://" may stand before it), "tcp://" the same over
    // TCP alone, "tls://" a host (a name or an address) with an optional
    // port (853), "https://" a URL of RFC 8484's template. `what` names
    // the server in an error
    inline expected<DnsServerSpec, io::error> dns_server_spec(const string& text) noexcept {
        std::string_view v = text.as_string_view();
        DnsServerSpec spec;
        auto bad = [&]() { return fail(net_error(errc::invalid_address, "lookup", text)); };
        auto starts = [&](std::string_view p) {
            if (v.size() < p.size()) {
                return false;
            }
            for (size_t i = 0; i < p.size(); ++i) {
                char c = v[i];
                if (c >= 'A' && c <= 'Z') {
                    c = char(c + 32);
                }
                if (c != p[i]) {
                    return false;
                }
            }
            return true;
        };
        if (starts("https://")) {
            auto u = url::parse(text);
            if (!u || u->scheme() != "https" || u->host().empty()) {
                return bad();
            }
            spec.transport = DnsTransport::https;
            spec.host = u->to_string();
            return spec;
        }
        uint16_t port = 53;
        if (starts("tls://")) {
            spec.transport = DnsTransport::tls;
            port = 853;
            v.remove_prefix(6);
        } else if (starts("tcp://")) {
            spec.transport = DnsTransport::tcp;
            v.remove_prefix(6);
        } else if (starts("udp://")) {
            v.remove_prefix(6);
        }
        if (v.empty()) {
            return bad();
        }
        string rest{v};
        if (auto e = dns_address(rest, port)) {
            spec.address = *e;
            spec.host = string(e->address().with_zone(string()).to_string());
            spec.port = e->port();
            return spec;
        }
        if (spec.transport != DnsTransport::tls) {
            return bad();   // a name is no server's address: it would need a resolver to be asked
        }
        // a name, with or without a port
        std::string_view host = v;
        uint16_t p = port;
        if (auto colon = v.rfind(':'); colon != std::string_view::npos) {
            auto q = parse_port(v.substr(colon + 1));
            if (!q || *q == 0) {
                return bad();
            }
            host = v.substr(0, colon);
            p = *q;
        }
        DnsName check;
        if (host.empty() || host.find_first_of(" []/%") != std::string_view::npos || !dns_name_from_text(host, check)) {
            return bad();
        }
        spec.host = string(host);
        spec.port = p;
        return spec;
    }

    // RFC 2782's order: by priority, and within one priority by weight,
    // at random: the records of weight 0 first, then each pick a uniform
    // number in [0, the sum of the weights left] and the first record whose
    // running sum reaches it
    template<class Srv>
    void dns_order_srv(vector<Srv>& v) noexcept {
        // in place: the sorts and partitions of std that keep the order take a
        // buffer of plain memory, where a record's strings may not live; and
        // RFC 2782 leaves the order of one priority's records free
        std::sort(v.begin(), v.end(), [](const Srv& a, const Srv& b) { return a.priority < b.priority; });
        size_t i = 0;
        while (i < v.size()) {
            size_t j = i;
            uint32_t sum = 0;
            while (j < v.size() && v[j].priority == v[i].priority) {
                sum += v[j].weight;
                ++j;
            }
            std::partition(v.begin() + ptrdiff_t(i), v.begin() + ptrdiff_t(j), [](const Srv& s) { return s.weight == 0; });
            for (size_t k = i; k + 1 < j; ++k) {
                uint32_t pick = dns_random_upto(sum);
                uint32_t running = 0;
                size_t at = k;
                for (size_t m = k; m < j; ++m) {
                    running += v[m].weight;
                    if (running >= pick) {
                        at = m;
                        break;
                    }
                }
                sum -= v[at].weight;
                if (at != k) {
                    Srv chosen = v[at];
                    for (size_t m = at; m > k; --m) {
                        v[m] = v[m - 1];   // the others keep their order: the zeros stay first
                    }
                    v[k] = chosen;
                }
            }
            i = j;
        }
    }

    // RFC 5321 §5.1: by preference, the ones of one preference at random:
    // shuffled, then sorted in place, which leaves the ones of one
    // preference in an order as random as the shuffle's
    template<class Mx>
    void dns_order_mx(vector<Mx>& v) noexcept {
        for (size_t i = v.size(); i > 1; --i) {
            size_t k = dns_random_upto(uint32_t(i - 1));
            if (k != i - 1) {
                std::swap(v[k], v[i - 1]);
            }
        }
        std::sort(v.begin(), v.end(), [](const Mx& a, const Mx& b) { return a.preference < b.preference; });
    }

    // RFC 9460 §2.4.1: by SvcPriority, the records of one priority
    // shuffled, as MX's of one preference are
    template<class Svcb>
    void dns_order_svcb(vector<Svcb>& v) noexcept {
        for (size_t i = v.size(); i > 1; --i) {
            size_t k = dns_random_upto(uint32_t(i - 1));
            if (k != i - 1) {
                std::swap(v[k], v[i - 1]);
            }
        }
        std::sort(v.begin(), v.end(), [](const Svcb& a, const Svcb& b) { return a.priority < b.priority; });
    }
}

#include <src/net/detail/mdns_engine.h>   // IWYU pragma: export (multicast DNS, the lookups of names under .local: one engine)

namespace sgcl::inline v1::net {
    namespace detail {
        // The settings of the module's resolver made of dns::options, for
        // the checks of mail (spf, dkim, dmarc) that ask for records of
        // their own types; the typing of a ServiceMode record, for the
        // tests, the benchmark and the fuzzer (which gives the SvcParams in
        // a buffer of their own)
        struct DnsAccess {
            static expected<DnsSettings, io::error> settings(const dns::options& o) noexcept {
                return dns::_settings(o);
            }

            // The TXT records of a name for the checks of mail (dkim, arc,
            // dmarc, mta_sts, tls_rpt): never by multicast DNS (the name
            // comes from another party), and within `deadline` when one is
            // given; the errors of dns::lookup_txt
            static async::task<expected<vector<string>, io::error>> mail_txt(string name, dns::options o, time_point deadline = {}) noexcept {
                return dns::_co_lookup_texts(std::move(name), dns_type::txt, std::move(o), async::stop_token(), false, deadline);
            }

            static dns::svcb svcb_of(uint16_t priority, const string& target, const DnsName& owner, const uint8_t* params, size_t size) noexcept {
                return dns::_svcb_of(priority, target, owner, params, size);
            }

            static dns::svcb svcb_of(const DnsRecordData& r, const DnsName& owner) noexcept {
                return dns::_svcb_of(r.first, r.name, owner, reinterpret_cast<const uint8_t*>(r.text.data()), r.text.size());
            }

            // The states behind the handles of DNSSEC and TSIG (dnssec.h, tsig.h)
            static const tracked_ptr<TsigKeyState>& key_state(const dns::tsig_key& k) noexcept {
                return k._s;
            }

            static const tracked_ptr<DnssecValidatorState>& validator_state(const dns::validator& v) noexcept {
                return v._s;
            }

            static dns::validator make_validator(tracked_ptr<DnssecValidatorState> s) noexcept {
                return dns::validator(std::move(s));
            }
        };
    }
}
