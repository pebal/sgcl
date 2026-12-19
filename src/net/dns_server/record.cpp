//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/dns_server/record.h (DESIGN 570/571: the compiled library)
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/io/error.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/dns_server/record.h>
#include <src/net/detail/dns_message.h>
#include <src/net/dns_server/detail/master_file.h>
#include <src/net/dns_server/detail/rdata.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace sgcl::inline v1::net {
    string to_string(dns::type t) {
        return string(std::string_view(detail::dns_type_text(uint16_t(t))));
    }

    string to_string(dns::rcode r) {
        switch (r) {
            case dns::drop: return string("DROP");
            case dns::noerror: return string("NOERROR");
            case dns::formerr: return string("FORMERR");
            case dns::servfail: return string("SERVFAIL");
            case dns::nxdomain: return string("NXDOMAIN");
            case dns::notimp: return string("NOTIMP");
            case dns::refused: return string("REFUSED");
            case dns::yxdomain: return string("YXDOMAIN");
            case dns::yxrrset: return string("YXRRSET");
            case dns::nxrrset: return string("NXRRSET");
            case dns::notauth: return string("NOTAUTH");
            case dns::notzone: return string("NOTZONE");
            case dns::badvers: return string("BADVERS");
        }
        return string(std::string_view("RCODE" + std::to_string(int(r))));
    }

    string to_string(dns::transport t) {
        switch (t) {
            case dns::transport::udp: return string("udp");
            case dns::transport::tcp: return string("tcp");
            case dns::transport::tls: return string("tls");
            case dns::transport::https: return string("https");
        }
        return string("udp");
    }

    expected<dns::record, io::error> dns::record::parse(string_view line) {
        std::string why;
        detail::DnsLexer lex(line);
        detail::DnsLine l;
        if (!lex.next(l, why)) {
            return unexpected(detail::zone_error("parse DNS record", why.empty() ? std::string("an empty line") : why));
        }
        detail::DnsLine rest;
        std::string more;
        if (lex.next(rest, more) || !more.empty()) {
            return unexpected(detail::zone_error("parse DNS record", "more than one line"));
        }
        if (l.blank_owner || l.tokens[0].quoted || l.tokens[0].text[0] == '$') {
            return unexpected(detail::zone_error("parse DNS record", "a record starts with its owner's name"));
        }
        detail::DnsMasterState st;   // the origin the root
        st.has_origin = true;
        st.default_ttl = 3600;
        detail::DnsParsedRecord r;
        if (!detail::dns_name_of_text(l.tokens[0].text, st.origin, r.owner)) {
            return unexpected(detail::zone_error("parse DNS record", "no name: " + std::string(l.tokens[0].text)));
        }
        bool ttl_given = false;
        if (!detail::dns_record_fields(l, 1, st, r, why, ttl_given)) {
            return unexpected(detail::zone_error("parse DNS record", why));
        }
        return detail::dns_record_of(r.owner, r.type, r.ttl, r.rdata.data(), r.rdata.size());
    }

    string dns::record::to_string() const {
        detail::DnsName owner;
        detail::DnsBytes rdata;
        std::string why;
        if (detail::dns_record_wire(*this, detail::DnsName(), owner, rdata, why)) {
            return string(std::string_view(detail::dns_record_line(owner, uint16_t(type), ttl, rdata.data(), rdata.size())));
        }
        std::string line(name.as_string_view());
        line += '\t';
        line += std::to_string(ttl);
        line += "\tIN\t";
        line += detail::dns_type_text(uint16_t(type));
        line += '\t';
        line += data.as_string_view();
        return string(std::string_view(line));
    }
}
