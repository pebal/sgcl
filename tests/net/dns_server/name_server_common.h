//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The tests of net::dns::name_server: a server on the loopback (UDP and
// TCP on one port), questions written by hand and their responses read
// with the codec's reader, dig and Go as oracles.
#pragma once

#include <tests/types.h>
#include <tests/net/capped_starts.h>
#include <tests/source_root.h>

#include <sgcl/io/exec.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net/http.h>
#include <sgcl/net/tls.h>
#include <src/net/dns_server/detail/faces.h>     // white box: the codec's reader, the transfer reader
#include <src/net/dns_server/detail/iterative.h>
#include <src/net/dns_server/detail/rpz.h>
#include <src/net/dns_server/detail/transfer.h>
#include <src/net/dns_server/detail/update.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <sstream>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

namespace ns_test {
    using namespace sgcl;
    namespace nd = sgcl::net::detail;
    using dns = sgcl::net::dns;

    inline std::string str(const sgcl::string& s) {
        return std::string(s.as_string_view());
    }

    // The upstreams of a forwarder, its names under test. too: test. is a
    // local zone (RFC 6761 §6.2), never sent upstream, and a forward zone
    // as long as it takes it back (the other local zones stay)
    inline void forward_all(dns::name_server& ns, const dns::options& o) {
        ns.forward = o;
        ns.forward_zones["test."] = o;
    }

    // A name server on 127.0.0.1, UDP and TCP on one port, for the test's scope
    struct Served {
        dns::name_server ns;
        net::udp::socket udp;
        net::listener tcp;
        async::task<expected<void, io::error>> udp_task;
        async::task<expected<void, io::error>> tcp_task;
        uint16_t port = 0;

        explicit Served(const dns::name_server& server)
        : ns(server) {
            for (int i = 0; i < 50 && !tcp; ++i) {
                auto u = net::udp::bind("127.0.0.1:0");
                if (!u) {
                    break;
                }
                udp = *u;
                port = udp.local_endpoint().port();
                auto l = net::tcp::listen(sgcl::string("127.0.0.1:" + std::to_string(port)));
                if (l) {
                    tcp = *l;
                } else {
                    (void)udp.close();
                    udp = net::udp::socket();
                }
            }
            if (udp && tcp) {
                udp_task = async::spawn(ns.async_serve(udp));
                tcp_task = async::spawn(ns.async_serve(tcp));
            }
        }

        ~Served() {
            if (!udp || !tcp) {
                return;
            }
            ns.close();
            (void)udp_task.wait();
            (void)tcp_task.wait();
        }

        bool ok() const {
            return udp && tcp;
        }

        std::string address() const {
            return "127.0.0.1:" + std::to_string(port);
        }

        dns::options options() const {
            dns::options o;
            o.servers = {sgcl::string(address())};
            o.timeout = std::chrono::milliseconds(2000);
            o.attempts = 1;
            return o;
        }
    };

    // A question as bytes
    struct Ask {
        std::string name;
        uint16_t type = 1;
        uint16_t klass = 1;
        uint16_t id = 0x4242;
        bool rd = true;
        bool cd = false;
        bool edns = true;
        uint16_t payload = 1232;
        bool dnssec_ok = false;
        uint8_t version = 0;
        int opcode = 0;
        std::vector<std::pair<uint16_t, std::vector<uint8_t>>> options;   // EDNS options
        std::vector<uint8_t> authority;   // records of the authority section, already in wire form
        uint16_t authorities = 0;
    };

    inline std::vector<uint8_t> query_bytes(const Ask& a) {
        std::vector<uint8_t> buf(4096);
        nd::DnsWriter w(buf.data(), buf.size());
        nd::DnsHeader h;
        h.id = a.id;
        h.flags = uint16_t((a.opcode << 11) | (a.rd ? nd::DnsFlagRecursionDesired : 0) | (a.cd ? 0x10 : 0));
        h.questions = 1;
        h.authorities = a.authorities;
        h.additionals = a.edns ? 1 : 0;
        w.header(h);
        nd::DnsName n;
        nd::dns_name_from_text(a.name, n);
        w.question(n, a.type, a.klass);
        if (!a.authority.empty()) {
            w.bytes(a.authority.data(), a.authority.size());
        }
        if (a.edns) {
            size_t len = 0;
            for (auto& o : a.options) {
                len += 4 + o.second.size();
            }
            uint32_t ttl = uint32_t(a.version) << 16 | (a.dnssec_ok ? 0x8000u : 0u);
            w.u8(0);
            w.u16(41);
            w.u16(a.payload);
            w.u32(ttl);
            w.u16(uint16_t(len));
            for (auto& o : a.options) {
                w.u16(o.first);
                w.u16(uint16_t(o.second.size()));
                w.bytes(o.second.data(), o.second.size());
            }
        }
        buf.resize(w.size());
        return buf;
    }

    // A response read: its header, its sections as records (the OPT apart)
    struct Reply {
        bool ok = false;
        std::vector<uint8_t> bytes;
        nd::DnsHeader header;
        int rcode = 0;
        dns::answer answer;
        bool has_opt = false;
        uint32_t opt_ttl = 0;
        std::vector<std::pair<uint16_t, std::vector<uint8_t>>> options;
        std::string question;
        uint16_t qtype = 0;

        bool flag(uint16_t f) const {
            return (header.flags & f) != 0;
        }

        bool aa() const { return flag(nd::DnsFlagAuthoritative); }
        bool tc() const { return flag(nd::DnsFlagTruncated); }
        bool ra() const { return flag(nd::DnsFlagRecursionAvailable); }

        // The data of the answer records of a type, in order
        std::vector<std::string> data(dns::type t) const {
            std::vector<std::string> out;
            for (const auto& r : answer.answers) {
                if (r.type == t) {
                    out.push_back(str(r.data));
                }
            }
            return out;
        }

        std::vector<std::string> types(const sgcl::vector<dns::record>& section) const {
            std::vector<std::string> out;
            for (const auto& r : section) {
                out.push_back(str(to_string(r.type)));
            }
            return out;
        }

        const std::vector<uint8_t>* option(uint16_t code) const {
            for (const auto& o : options) {
                if (o.first == code) {
                    return &o.second;
                }
            }
            return nullptr;
        }
    };

    inline Reply read_reply(const uint8_t* p, size_t n) {
        Reply r;
        r.bytes.assign(p, p + n);
        nd::DnsReader rd(p, n);
        if (!rd.header(r.header)) {
            return r;
        }
        if (r.header.questions == 1) {
            nd::DnsName q;
            uint16_t t = 0, c = 0;
            if (!rd.question(q, t, c)) {
                return r;
            }
            char text[nd::DnsMaxNameText];
            r.question = std::string(text, nd::dns_name_to_text(q, text));
            r.qtype = t;
        }
        nd::DnsReader::Record rec;
        for (size_t i = 0; i < size_t(r.header.answers) + r.header.authorities + r.header.additionals; ++i) {
            if (!rd.record(rec)) {
                return r;
            }
            if (rec.type == 41) {
                r.has_opt = true;
                r.opt_ttl = rec.ttl;
                for (size_t k = 0; k + 4 <= rec.length;) {
                    uint16_t code = nd::dns_u16(p + rec.rdata + k);
                    uint16_t len = nd::dns_u16(p + rec.rdata + k + 2);
                    r.options.emplace_back(code, std::vector<uint8_t>(p + rec.rdata + k + 4, p + rec.rdata + k + 4 + len));
                    k += 4 + len;
                }
            }
        }
        r.answer = nd::dns_answer_of(p, n);
        r.rcode = int(r.answer.rcode);
        r.ok = true;
        return r;
    }

    // The question over UDP to the port; an empty reply after the timeout
    inline Reply ask_udp(uint16_t port, const Ask& a, std::chrono::milliseconds timeout = std::chrono::milliseconds(3000)) {
        auto q = query_bytes(a);
        auto u = net::udp::connect(sgcl::string("127.0.0.1:" + std::to_string(port)));
        if (!u) {
            return Reply();
        }
        (void)u->send(span<const byte>(reinterpret_cast<const byte*>(q.data()), q.size()));
        u->set_read_deadline(sgcl::clock::now() + timeout);
        std::vector<uint8_t> in(65536);
        auto n = u->receive(span<byte>(reinterpret_cast<byte*>(in.data()), in.size()));
        (void)u->close();
        if (!n) {
            return Reply();
        }
        return read_reply(in.data(), *n);
    }

    // The question over TCP (its length first); the reply
    inline Reply ask_tcp(uint16_t port, const Ask& a) {
        auto q = query_bytes(a);
        auto c = net::tcp::connect(sgcl::string("127.0.0.1:" + std::to_string(port)));
        if (!c) {
            return Reply();
        }
        c->set_deadline(sgcl::clock::now() + std::chrono::seconds(5));
        std::vector<uint8_t> framed(q.size() + 2);
        framed[0] = uint8_t(q.size() >> 8);
        framed[1] = uint8_t(q.size());
        std::copy(q.begin(), q.end(), framed.begin() + 2);
        (void)c->write(span<const byte>(reinterpret_cast<const byte*>(framed.data()), framed.size()));
        uint8_t head[2];
        auto r = c->read_full(span<byte>(reinterpret_cast<byte*>(head), 2));
        if (!r || *r != 2) {
            return Reply();
        }
        size_t len = size_t(head[0]) << 8 | head[1];
        std::vector<uint8_t> in(len);
        r = c->read_full(span<byte>(reinterpret_cast<byte*>(in.data()), len));
        (void)c->close();
        if (!r || *r != len) {
            return Reply();
        }
        return read_reply(in.data(), len);
    }

    // The tools of the machine
    inline std::string which(std::initializer_list<const char*> paths) {
        for (const char* p : paths) {
            if (::access(p, X_OK) == 0) {
                return p;
            }
        }
        return "";
    }

    inline std::string dig_path() {
        return which({"/usr/bin/dig", "/opt/homebrew/bin/dig"});
    }

    inline std::string go_path() {
        return which({"/opt/homebrew/bin/go", "/usr/local/go/bin/go", "/usr/local/bin/go"});
    }

    // dig's output for the arguments (its +short or +noall forms)
    inline std::string dig(uint16_t port, std::vector<std::string> args) {
        sgcl::vector<sgcl::string> a;
        a.push_back(sgcl::string("@127.0.0.1"));
        a.push_back(sgcl::string("-p"));
        a.push_back(sgcl::string(std::to_string(port)));
        a.push_back(sgcl::string("+time=3"));
        a.push_back(sgcl::string("+tries=1"));
        for (auto& x : args) {
            a.push_back(sgcl::string(x));
        }
        io::command c = test_helpers::capped(test_helpers::QueryCap, dig_path(), a);   // a run the cap ended fails the test
        auto out = test_helpers::output_of(c);
        return out ? std::string(out->as_string_view()) : std::string();
    }

    inline std::vector<std::string> lines(const std::string& text) {
        std::vector<std::string> v;
        std::istringstream in(text);
        std::string l;
        while (std::getline(in, l)) {
            if (!l.empty() && l[0] != ';') {
                v.push_back(l);
            }
        }
        return v;
    }

    // A record made of its line, for a zone's records in a test
    inline dns::record rr(const char* line) {
        return dns::record::parse(sgcl::string(line)).value();
    }

    // RFC 1034 §6.1's example: the root, EDU, the MIL and ARPA zones of
    // the 1980s, with SRI-NIC.ARPA as the server of ARPA and MIL
    inline const char* Rfc1034Arpa = R"(
$ORIGIN ARPA.
@        86400 IN SOA SRI-NIC.ARPA. HOSTMASTER.SRI-NIC.ARPA. 870611 1800 300 604800 86400
         86400    NS  SRI-NIC.ARPA.
         86400    NS  A.ISI.EDU.
SRI-NIC  86400    A   26.0.0.73
         86400    A   10.0.0.51
         86400    MX  0 SRI-NIC.ARPA.
         86400    HINFO "DEC-2060" "TOPS20"
ACC      86400    A   26.6.0.65
         86400    HINFO "PDP-11/70" "UNIX"
         86400    MX  10 ACC.ARPA.
USC-ISIC 86400    CNAME C.ISI.EDU.
73.0.0.26.IN-ADDR 86400 PTR SRI-NIC.ARPA.
65.0.6.26.IN-ADDR 86400 PTR ACC.ARPA.
51.0.0.10.IN-ADDR 86400 PTR SRI-NIC.ARPA.
52.0.0.10.IN-ADDR 86400 PTR C.ISI.EDU.
103.0.3.26.IN-ADDR 86400 PTR A.ISI.EDU.
)";

    inline const char* Rfc1034Mil = R"(
$ORIGIN MIL.
@        86400 IN SOA SRI-NIC.ARPA. HOSTMASTER.SRI-NIC.ARPA. 870611 1800 300 604800 86400
         86400    NS  SRI-NIC.ARPA.
         86400    NS  A.ISI.EDU.
UDEL     86400    A   192.0.2.37
LCS      86400    NS  ARPA.LCS.MIT.EDU.
)";

    // RFC 4592 §2.2.1's example of wildcards
    inline const char* Rfc4592 = R"(
$ORIGIN example.
example.                 3600 IN  SOA   ns.example.com. hostmaster.example.com. 1 3600 600 86400 3600
example.                 3600     NS    ns.example.com.
example.                 3600     NS    ns.example.net.
*.example.               3600     TXT   "this is a wildcard"
*.example.               3600     MX    10 host1.example.
sub.*.example.           3600     TXT   "this is not a wildcard"
host1.example.           3600     A     192.0.2.1
_ssh._tcp.host1.example. 3600     SRV   0 0 22 host1.example.
_ssh._tcp.host2.example. 3600     SRV   0 0 22 host2.example.
subdel.example.          3600     NS    ns.example.com.
subdel.example.          3600     NS    ns.example.net.
)";
}
