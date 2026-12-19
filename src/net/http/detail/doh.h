//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/request.h>
#include <src/net/detail/dns_message.h>
#include <src/net/detail/dns_resolver.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/map.h>
#include <sgcl/core/root_ptr.h>

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string_view>

// DNS over HTTPS (RFC 8484), the stub resolver's transport for a server
// "https://...", there in every program that includes http/client.h: its
// dns_https_link links doh.cpp in, whose constant dns_https_exchange takes the
// place of the resolver's null one (net/detail/dns_resolver.h; Windows:
// http/client.h calls install_dns_https), so that dns.h needs no HTTP.
//
// The queries go through an http::client of the transport's own, one per
// set of roots and server name, kept for the process: its pool keeps the
// connections, HTTP/2 offered first by ALPN multiplexes the queries over
// one, HTTP/1.1 where the server has no HTTP/2. A query is the message
// with id 0 (§4.1: the same question is the same request, for the caches
// on the way), padded to a multiple of 128 bytes (RFC 8467 §4.1), sent
// as the body of a POST of application/dns-message, or with
// DnsSettings::https_get as GET with the message in base64url without
// padding in the variable `dns` (§4.1). An answer counts only as a 2xx of
// application/dns-message whose body, at most 65535 bytes, reads as the
// answer to the question; anything else is the server's failure (§4.2.1),
// and the next server is asked. The resolver keeps no cache, so the
// freshness of the response (Cache-Control, Age, §5.1) changes nothing.
namespace sgcl::inline v1::net::detail {
    inline constexpr size_t DohMaxAnswer = 65535;
    inline constexpr size_t DohFirstRoom = 2048;       // an answer of no Content-Length: its first room, doubled as it comes
    inline constexpr size_t DohDrainMax = 64 * 1024;   // the body of an answer that is no answer, dropped to keep its connection

    struct DohPool {
        std::mutex m;
        map<string, http::client> clients;

        SGCL_API http::client client(const DnsSettings& s, const DnsServerSpec& spec) noexcept;
    };

    inline DohPool& doh_pool() noexcept {
        static root_ptr<DohPool>* pool = new root_ptr<DohPool>(make_tracked<DohPool>());   // never destroyed
        return **pool;
    }

    // What one exchange came to: the answer's bytes, or the error
    struct DohWait {
        SGCL_INLINE_HOT DohWait() noexcept
        : done(1) {
        }

        vector<byte> answer;
        size_t size = 0;
        optional<io::error> error;
        bool misbehaving = false;   // an answer that is no answer: not 2xx, another type, too long
        async::detail::ChannelState<bool> done;
    };

    // The content type without its parameters, compared without case
    SGCL_INLINE_HOT bool doh_is_message(const string& type) noexcept {
        std::string_view v = type.as_string_view();
        if (auto semi = v.find(';'); semi != std::string_view::npos) {
            v = v.substr(0, semi);
        }
        while (!v.empty() && (v.back() == ' ' || v.back() == '\t')) {
            v.remove_suffix(1);
        }
        constexpr std::string_view want = "application/dns-message";
        if (v.size() != want.size()) {
            return false;
        }
        for (size_t i = 0; i < want.size(); ++i) {
            char c = v[i];
            if (c >= 'A' && c <= 'Z') {
                c = char(c + 32);
            }
            if (c != want[i]) {
                return false;
            }
        }
        return true;
    }

    // The request sent, its answer read into the wait (at most
    // DohMaxAnswer bytes), the wait told
    SGCL_API async::task<void> doh_send(http::client c, http::request req, tracked_ptr<DohWait> w) noexcept;

    // What an exchange that came back says: no answer for a response that
    // is no DNS message, else the message read as the answer to the
    // question, its id 0; one to another question is the server's fault
    SGCL_API DnsAnswer doh_answer(const DohWait& w, const DnsName& qname, uint16_t qtype) noexcept;

    // One query to the settings' server of index i: the request spawned,
    // waited for until the deadline or the lookup's stop (the exchange
    // itself goes on to its end and is dropped, the connection kept)
    SGCL_API async::task<DnsAnswer> doh_exchange(tracked_ptr<DnsContext> ctx, size_t i, DnsName qname, uint16_t qtype, time_point deadline) noexcept;
}
