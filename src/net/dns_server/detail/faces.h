//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/mutex.h>
#include <sgcl/async/wait_group.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/socket.h>
#include <src/net/detail/dns_message.h>
#include <src/net/dns_server/detail/answer.h>
#include <src/net/dns_server/detail/rdata.h>
#include <src/net/dns_server/detail/resolver.h>
#include <src/net/dns_server/detail/server.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

// The faces of a name server: UDP (a loop per socket; an answer the
// resolver must ask upstream for runs as a task of its own, the loop goes
// on), TCP and TLS (RFC 7766: a connection's queries read one after
// another and answered as they finish, out of order, up to 64 in flight,
// its writes one at a time; idle_timeout between queries; edns-tcp-
// keepalive), HTTPS (RFC 8484: an http::handler, GET ?dns= and POST of
// application/dns-message). Response rate limiting (BIND's and Knot's
// RRL) on UDP alone.
namespace sgcl::inline v1::net::detail {
    inline constexpr size_t NsStreamInFlight = 64;
    inline constexpr size_t NsStreamSlack = 512;     // a stream message's first reserve before its bytes come

    enum class NsRrlVerdict : uint8_t {
        send,
        slip,   // an empty TC response in its place
        drop
    };

    // Whether a response of this kind to this client's network may go
    // (rate a second, a burst of two seconds; every second one over the
    // rate slips as TC, the rest are dropped)
    SGCL_API NsRrlVerdict ns_rrl(NsRrl& rrl, uint32_t rate, const ip_address& client, const DnsName& lower, int rcode);

    // ------------------------------------------------------------ TSIG (RFC 8945)
    // A request's TSIG verified against the server's keys (update_keys,
    // transfer_keys; RFC 8945 §5.2): verified, the record taken out of the
    // request's view and its key and MAC kept in qc for signing the answers;
    // BADKEY and BADSIG answered NOTAUTH with an unsigned TSIG, BADTIME with a
    // signed one; an UPDATE or a transfer without the TSIG its keys ask for,
    // or signed by a key of the other list, REFUSED. True when the request is
    // answered here (the response in out)
    SGCL_API bool ns_tsig_refused(NsQueryContext& qc, NsNext next, DnsRequest& q, uint8_t* out, size_t cap, size_t& size);

    // A response to a signed request signed (§5.3) in place: false when the buffer has no room (sent unsigned)
    // or the key is closed (tsig_key::close(), DESIGN 1101)
    SGCL_API bool ns_tsig_sign(const NsQueryContext& qc, uint8_t* out, size_t cap, size_t& size) noexcept;

    // A response to a signed request signed in place (ns_tsig_sign), or,
    // when the key closed since the request's check, never sent unsigned as
    // if it were: replaced by the answer to a request of a key the server
    // does not know (§5.2.1: NOTAUTH, an unsigned TSIG of error BADKEY,
    // §5.3.2), the server's side reporting io::errc::closed through
    // on_error (DESIGN 1144). Nothing for an unsigned request
    SGCL_API void ns_tsig_answer(const NsQueryContext& qc, const DnsRequest& q, uint8_t* out, size_t cap, size_t& size);

    // A transfer's messages (framed) signed in turn: the first with the request's MAC, each later one with the
    // MAC before it and its timers (§5.3.1). The key closed before a message is signed: that message and the
    // ones after it replaced by one unsigned NOTAUTH of error BADKEY (as ns_tsig_answer), which ends the
    // transfer (an error in any message is fatal to an AXFR client, RFC 5936 §2.2), the signed ones before it
    // kept
    SGCL_API void ns_tsig_sign_messages(const NsQueryContext& qc, const DnsRequest& q, vector<vector<byte>>& messages);

    // Called before each signing of ns_tsig_answer (0) and ns_tsig_sign_messages (the message's index): the
    // tests close a key there (tests/net/dns_server/tsig_validate.cpp)
    SGCL_API extern constinit std::atomic<void (*)(size_t)> ns_tsig_sign_test_hook;

    // ------------------------------------------------------------ the synchronous handling, shared by every face
    struct NsFaceInfo {
        uint8_t transport = 0;
        endpoint client;
        string server_name;
        string path;
        bool xot = false;          // TLS with ALPN dot (RFC 9103)
    };

    // A query's bytes handled as far as it goes without waiting: the
    // response in out (send), or none, or the job to run
    SGCL_API NsNext ns_handle(const tracked_ptr<NsState>& st, const tracked_ptr<NsSettings>& cfg, const NsFaceInfo& face, const uint8_t* in, size_t n, uint8_t* out, size_t cap,
                            size_t& size, NsQueryContext& qc, DnsRequest& q);

    // ------------------------------------------------------------ UDP
    SGCL_API async::task<> ns_udp_job(tracked_ptr<NsJob> j, udp::socket u, endpoint to, NsNext next) noexcept;

    SGCL_API async::task<expected<void, io::error>> ns_serve_udp(tracked_ptr<NsState> st, tracked_ptr<NsSettings> cfg, udp::socket u) noexcept;

    // ------------------------------------------------------------ TCP and TLS
    struct NsStream {
        net::connection c;
        async::mutex writing;
        std::atomic<size_t> in_flight{0};
        async::detail::ChannelState<bool> room{1};      // a job's end, when the connection waits for room
        async::detail::WaitGroupState jobs;
        std::atomic<bool> dead{false};
    };

    // Messages written to the stream, one writer at a time (each framed already)
    SGCL_API async::task<bool> ns_stream_write(tracked_ptr<NsStream> s, vector<vector<byte>> messages) noexcept;

    SGCL_API async::task<bool> ns_stream_write_one(tracked_ptr<NsStream> s, vector<byte> message) noexcept;

    SGCL_API vector<byte> ns_framed(const uint8_t* p, size_t n);

    // The answer when NsMaxJobs are in flight: SERVFAIL, EDE 22; its size
    SGCL_API size_t ns_busy(NsQueryContext& qc, const DnsRequest& q, uint8_t* out, size_t cap);

    SGCL_API async::task<> ns_stream_job(tracked_ptr<NsStream> s, tracked_ptr<NsJob> j, NsNext next, bool xot) noexcept;

    SGCL_API async::task<> ns_serve_stream(tracked_ptr<NsState> st, tracked_ptr<NsSettings> cfg, tracked_ptr<NsConn> node, uint8_t transport) noexcept;

    SGCL_API async::task<expected<void, io::error>> ns_serve_listener(tracked_ptr<NsState> st, tracked_ptr<NsSettings> cfg, net::listener l, uint8_t transport) noexcept;

    // UDP and TCP on one address: the UDP socket bound first, the TCP
    // listener on its port (an address of port 0 gets one port for both)
    SGCL_API async::task<expected<void, io::error>> ns_serve_address(tracked_ptr<NsState> st, tracked_ptr<NsSettings> cfg, string address) noexcept;

    // ------------------------------------------------------------ HTTPS (RFC 8484)
    // application/dns-message, its parameters and case aside
    SGCL_API bool ns_is_dns_message(std::string_view v) noexcept;

    SGCL_API bool ns_base64url(std::string_view s, DnsBytes& out);

    // The least TTL of the response's answer records, or for a negative one
    // its SOA's (RFC 8484 §5.1); none for an error
    SGCL_API optional<uint32_t> ns_response_max_age(const uint8_t* m, size_t n) noexcept;

    // ------------------------------------------------------------ the JSON form (E-1: Google's and Cloudflare's API)
    SGCL_API void ns_json_string(std::string_view s, std::string& out);

    // A response as JSON: Status, the flags, Question, Answer, Authority, Additional
    SGCL_API std::string ns_response_json(const uint8_t* m, size_t n);

    // The JSON form's question: ?name=&type=&do=&cd= into a query message
    SGCL_API bool ns_json_query(const http::request& req, DnsBytes& out);

    SGCL_API async::task<> ns_doh(tracked_ptr<NsState> st, tracked_ptr<NsSettings> cfg, http::request req, http::response_writer w) noexcept;
}
