//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::dns's dynamic update client (RFC 2136) and its TSIG keys (RFC 8945)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/promise.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/io/error.h>
#include <sgcl/net/dns.h>
#include <sgcl/async/select.h>
#include <sgcl/crypto/random.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/error.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/tls.h>
#include <sgcl/time/datetime.h>
#include <src/crypto/detail/key_gate.h>
#include <src/net/detail/dns_message.h>
#include <src/net/detail/dns_resolver.h>
#include <src/net/detail/dns_update.h>
#include <src/net/detail/resolv_conf.h>
#include <src/net/detail/secret_base64.h>
#include <src/net/detail/tsig.h>
#include <src/net/dns_server/detail/master_file.h>
#include <src/net/dns_server/detail/rdata.h>
#include <src/net/detail/lent.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net {
    namespace detail {
        namespace {
            io::error update_error(errc e, const std::string& what) noexcept {
                return net_error(e, "dns update", string(what));
            }

            io::error update_einval(const std::string& what) noexcept {
                return system_error(EINVAL, "dns update", string(what));
            }

            // The key closed (tsig_key::close(), DESIGN 1101): the update
            // is not sent, or its answer not read
            io::error update_key_closed() noexcept {
                return closed_error("dns update", string("the TSIG key is closed"));
            }

            // A key's name: a domain name written in visible ASCII without '"' or '\\' (the clause to_string
            // writes quotes it, and no escape is read back)
            bool key_name(std::string_view text, DnsName& out) {
                for (char c : text) {
                    if (c < 0x21 || c > 0x7E || c == '"' || c == '\\') {
                        return false;
                    }
                }
                if (text.empty() || !dns_name_from_text(text, out) || out.is_root()) {
                    return false;
                }
                dns_name_lower(out);
                return true;
            }

            int64_t wall_seconds() noexcept {
                return time::detail::now_nanos() / 1000000000;
            }

            const char* rcode_name(int rcode) noexcept {
                switch (rcode) {
                    case 0: return "NOERROR";
                    case 1: return "FORMERR";
                    case 2: return "SERVFAIL";
                    case 3: return "NXDOMAIN";
                    case 4: return "NOTIMP";
                    case 5: return "REFUSED";
                    case 6: return "YXDOMAIN";
                    case 7: return "YXRRSET";
                    case 8: return "NXRRSET";
                    case 9: return "NOTAUTH";
                    case 10: return "NOTZONE";
                    case 16: return "BADSIG";
                    case 17: return "BADKEY";
                    case 18: return "BADTIME";
                    case 22: return "BADTRUNC";
                }
                return "RCODE";
            }
        }
    }

    // ------------------------------------------------------------ dns::tsig_key
    dns::tsig_key::tsig_key(fields f) {
        net::detail::DnsName n;
        if (!net::detail::key_name(f.name.as_string_view(), n)) {
            throw invalid_argument("sgcl::net::dns::tsig_key: a key name that is not a domain name: \"" + std::string(f.name.as_string_view()) + "\"");
        }
        if (f.secret.size() == 0) {
            throw invalid_argument("sgcl::net::dns::tsig_key: an empty secret");
        }
        _s = make_tracked<net::detail::TsigKeyState>();
        _s->name = n;
        _s->name_text = std::string(f.name.as_string_view());
        _s->algorithm = f.algorithm;
        auto bytes = f.secret.as_span();
        _s->secret.assign(reinterpret_cast<const uint8_t*>(bytes.data()), reinterpret_cast<const uint8_t*>(bytes.data()) + bytes.size());
    }

    namespace detail {
        namespace {
            // A word of BIND's clause, by its place in the key text (a secret among them: no copy of it
            // is made); a quoted string without its quotes
            struct ClauseWord {
                uint32_t begin = 0;
                uint32_t size = 0;
                bool quoted = false;

                std::string_view in(std::string_view t) const noexcept {
                    return t.substr(begin, size);
                }

                bool is(std::string_view t, std::string_view w) const noexcept {
                    return !quoted && in(t) == w;
                }
            };

            ClauseWord clause_word(size_t begin, size_t size, bool quoted) noexcept {
                return {uint32_t(begin), uint32_t(size), quoted};   // the text is at most 16 KB (tsig_key::parse)
            }

            // The words of BIND's clause: names, quoted strings, braces and semicolons; '#', '//' comments
            bool clause_words(std::string_view t, std::vector<ClauseWord>& out) {
                size_t i = 0;
                while (i < t.size()) {
                    const char c = t[i];
                    if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                        ++i;
                    } else if (c == '#' || (c == '/' && i + 1 < t.size() && t[i + 1] == '/')) {
                        while (i < t.size() && t[i] != '\n') {
                            ++i;
                        }
                    } else if (c == '{' || c == '}' || c == ';') {
                        out.push_back(clause_word(i, 1, false));
                        ++i;
                    } else if (c == '"') {
                        const size_t end = t.find('"', i + 1);
                        if (end == std::string_view::npos) {
                            return false;
                        }
                        out.push_back(clause_word(i + 1, end - i - 1, true));
                        i = end + 1;
                    } else {
                        size_t j = i;
                        while (j < t.size() && t[j] != ' ' && t[j] != '\t' && t[j] != '\r' && t[j] != '\n' && t[j] != '{' && t[j] != '}' && t[j] != ';' && t[j] != '"') {
                            ++j;
                        }
                        out.push_back(clause_word(i, j - i, false));
                        i = j;
                    }
                    if (out.size() > 64) {
                        return false;   // a key clause has a dozen words
                    }
                }
                return true;
            }
        }
    }

    expected<dns::tsig_key, io::error> dns::tsig_key::parse(string_view text) {
        auto bad = [&](const char* why) {
            return unexpected(net::detail::net_error(errc::invalid_tsig_key, "parse tsig key", string(why)));
        };
        // The secret is read where it lies: the words are places in the text and
        // the base64 is decoded straight into a secret_bytes (zeroed when it goes),
        // no string or std::string of the secret's text or bytes made (RULES 3.17)
        std::string_view t = text;
        if (t.size() > 16384) {
            return bad("a key text past 16 KB");
        }
        std::string_view name, secret;
        tsig_algorithm alg = tsig_algorithm::hmac_sha256;
        // BIND's clause: key "name" { algorithm A; secret "S"; };
        std::vector<net::detail::ClauseWord> w;
        const size_t first = t.find_first_not_of(" \t\r\n");
        if (first != std::string_view::npos && t.substr(first, 3) == "key") {
            if (!net::detail::clause_words(t, w) || w.size() < 4 || !w[0].is(t, "key") || !w[2].is(t, "{")) {
                return bad("not a key clause");
            }
            name = w[1].in(t);
            bool have_alg = false, have_secret = false;
            size_t i = 3;
            for (; i < w.size() && !w[i].is(t, "}"); ++i) {
                if (w[i].is(t, "algorithm") && i + 2 < w.size() && w[i + 2].is(t, ";")) {
                    if (!net::detail::tsig_algorithm_of(w[i + 1].in(t), alg)) {
                        return bad("an algorithm not offered (hmac-sha256, -sha384, -sha512, -sha224, -sha1)");
                    }
                    have_alg = true;
                    i += 2;
                } else if (w[i].is(t, "secret") && i + 2 < w.size() && w[i + 2].is(t, ";")) {
                    secret = w[i + 1].in(t);
                    have_secret = true;
                    i += 2;
                } else {
                    return bad("an unknown statement in the key clause");
                }
            }
            if (i >= w.size() || !have_alg || !have_secret) {
                return bad("a key clause without its algorithm or secret, or not closed");
            }
        } else {
            // nsupdate -y: [alg:]name:secret
            std::string_view s = t;
            while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) {
                s.remove_suffix(1);
            }
            const size_t last = s.rfind(':');
            if (last == std::string_view::npos) {
                return bad("neither a key clause nor [alg:]name:secret");
            }
            secret = s.substr(last + 1);
            const std::string_view head = s.substr(0, last);
            const size_t colon = head.find(':');
            if (colon != std::string_view::npos) {
                if (!net::detail::tsig_algorithm_of(head.substr(0, colon), alg)) {
                    return bad("an algorithm not offered (hmac-sha256, -sha384, -sha512, -sha224, -sha1)");
                }
                name = head.substr(colon + 1);
            } else {
                name = head;
            }
        }
        // through the constant-time coder (DESIGN 1582): the key's characters index no table
        crypto::secret_bytes raw;
        if (!net::detail::decode_base64_secret(secret, raw) || raw.size() == 0) {
            return bad("a secret that is not base64");
        }
        net::detail::DnsName dn;
        if (!net::detail::key_name(name, dn)) {
            return bad("a key name that is not a domain name");
        }
        fields f;
        f.name = string(name);
        f.algorithm = alg;
        f.secret = std::move(raw);
        return tsig_key(std::move(f));
    }

    dns::tsig_key::tsig_key(string_view text)
    : tsig_key(parse(text).value()) {
    }

    dns::tsig_key dns::tsig_key::generate(const string& name, tsig_algorithm a) {
        const size_t n = (a == tsig_algorithm::hmac_sha384 || a == tsig_algorithm::hmac_sha512) ? 64 : 32;
        fields f;
        f.name = name;
        f.algorithm = a;
        f.secret = crypto::secret_bytes(n);
        crypto::random::fill(f.secret.as_span());
        return tsig_key(std::move(f));
    }

    const net::detail::TsigKeyState& dns::tsig_key::_state() const {
        return *io::detail::held(_s, "net::dns::tsig_key");
    }

    void dns::tsig_key::close() noexcept {
        if (_s) {
            crypto::detail::close_keys(*sgcl::detail::nonnull(_s));
        }
    }

    string dns::tsig_key::name() const {
        return string(_state().name_text);
    }

    dns::tsig_algorithm dns::tsig_key::algorithm() const {
        return _state().algorithm;
    }

    crypto::secret_text dns::tsig_key::to_string() const {
        // the clause holds the secret's base64: written straight into the
        // zeroing storage of the result, sized once and exactly (the name,
        // the algorithm, the fixed parts, the base64), so that no other
        // buffer ever holds it (RULES 3.17)
        const net::detail::TsigKeyState& st = _state();
        const crypto::detail::KeyUse<const net::detail::TsigKeyState> use(st);
        if (!use) {
            throw std::logic_error("sgcl::net::dns::tsig_key::to_string: the key is closed");
        }
        const std::string_view algorithm = net::detail::tsig_algorithm_text(st.algorithm);
        const std::string_view parts[] = {"key \"", st.name_text, "\" {\n\talgorithm ", algorithm, ";\n\tsecret \""};
        const std::string_view tail = "\";\n};\n";
        const span<const byte> secret(reinterpret_cast<const byte*>(st.secret.data()), st.secret.size());
        const size_t encoded = net::detail::base64_secret_size(secret.size());
        size_t total = encoded + tail.size();
        for (std::string_view p : parts) {
            total += p.size();
        }
        crypto::secret_bytes out(total);
        char* at = reinterpret_cast<char*>(out.as_span().data());
        for (std::string_view p : parts) {
            sgcl::detail::copy_bytes(at, p.data(), p.size());
            at += p.size();
        }
        at += net::detail::encode_base64_secret(at, secret);   // the constant-time coder (DESIGN 1582)
        sgcl::detail::copy_bytes(at, tail.data(), tail.size());
        return crypto::secret_text(std::move(out));
    }

    // ------------------------------------------------------------ the UPDATE message
    namespace detail {
        // A record of the update in wire form
        struct UpdateRecord {
            DnsName owner;
            uint16_t type = 0;
            uint16_t klass = DnsClassIn;
            uint32_t ttl = 0;
            DnsBytes rdata;
        };

        expected<std::vector<uint8_t>, io::error> update_message(const dns::update& u, const DnsName& zone, uint16_t id) {
            std::vector<UpdateRecord> pre, upd;
            const DnsName root;
            auto wire = [&](const dns::record& r, bool data, UpdateRecord& out) -> optional<io::error> {
                std::string error;
                if (data && !r.data.empty()) {
                    if (!dns_record_wire(r, root, out.owner, out.rdata, error)) {
                        return update_einval("the record " + std::string(r.name.as_string_view()) + " does not read: " + error);
                    }
                } else {
                    if (!dns_name_from_text(r.name.as_string_view(), out.owner)) {
                        return update_einval("the name " + std::string(r.name.as_string_view()) + " does not read");
                    }
                }
                out.type = uint16_t(r.type);
                return nullopt;
            };
            // §2.4.1/2.4.2: an RRset named with and without data is a contradiction
            std::map<std::pair<std::string, uint16_t>, int> kinds;
            for (auto& r : u.rrsets_exist) {
                UpdateRecord x;
                if (auto e = wire(r, true, x)) {
                    return unexpected(*e);
                }
                DnsName lower = x.owner;
                dns_name_lower(lower);
                const int kind = r.data.empty() ? 1 : 2;
                int& seen = kinds[{std::string(reinterpret_cast<const char*>(lower.bytes), lower.size), x.type}];
                if (seen && seen != kind) {
                    return unexpected(update_einval("the RRset " + std::string(r.name.as_string_view()) + " both with and without data among the prerequisites"));
                }
                seen = kind;
                if (r.data.empty()) {
                    x.klass = 255;   // ANY: the RRset exists, value independent
                }
                pre.push_back(std::move(x));
            }
            auto name_record = [&](const string& name, uint16_t klass) -> optional<io::error> {
                UpdateRecord x;
                if (!dns_name_from_text(name.as_string_view(), x.owner)) {
                    return update_einval("the name " + std::string(name.as_string_view()) + " does not read");
                }
                x.type = 255;   // ANY
                x.klass = klass;
                pre.push_back(std::move(x));
                return nullopt;
            };
            for (auto& n : u.names_in_use) {
                if (auto e = name_record(n, 255)) {
                    return unexpected(*e);
                }
            }
            for (auto& r : u.rrsets_not_exist) {
                UpdateRecord x;
                if (auto e = wire(r, false, x)) {
                    return unexpected(*e);
                }
                x.klass = 254;   // NONE
                pre.push_back(std::move(x));
            }
            for (auto& n : u.names_not_in_use) {
                if (auto e = name_record(n, 254)) {
                    return unexpected(*e);
                }
            }
            for (auto& r : u.remove) {
                UpdateRecord x;
                if (auto e = wire(r, true, x)) {
                    return unexpected(*e);
                }
                x.klass = r.data.empty() ? 255 : 254;   // the RRset (type ANY: every RRset) or that record
                upd.push_back(std::move(x));
            }
            for (auto& r : u.add) {
                UpdateRecord x;
                if (r.data.empty()) {
                    return unexpected(update_einval("a record to add without data: " + std::string(r.name.as_string_view())));
                }
                if (auto e = wire(r, true, x)) {
                    return unexpected(*e);
                }
                x.ttl = r.ttl;
                upd.push_back(std::move(x));
            }
            for (auto* list : {&pre, &upd}) {
                for (auto& x : *list) {
                    if (!dns_name_under(x.owner, zone)) {
                        DnsName lower = x.owner;
                        dns_name_lower(lower);
                        DnsName z = zone;
                        dns_name_lower(z);
                        if (!dns_name_under(lower, z)) {
                            return unexpected(update_einval("the name " + std::string(dns_name_string(x.owner).as_string_view()) + " is outside the zone " + std::string(dns_name_string(zone).as_string_view())));
                        }
                    }
                }
            }
            if (pre.size() > 0xFFFF || upd.size() > 0xFFFF) {
                return unexpected(update_einval("more than 65535 records in a section"));
            }
            size_t total = DnsHeaderSize + zone.size + 4;
            for (auto* list : {&pre, &upd}) {
                for (auto& x : *list) {
                    total += x.owner.size + 10 + x.rdata.size();
                }
            }
            if (total > 65535 - 512) {
                return unexpected(update_einval("an update past 64 KB"));   // room for the TSIG within TCP's 65535
            }
            std::vector<uint8_t> m(total);
            DnsWriter w(m.data(), m.size());
            DnsHeader h;
            h.id = id;
            h.flags = uint16_t(5 << 11);   // opcode UPDATE
            h.questions = 1;
            h.answers = uint16_t(pre.size());
            h.authorities = uint16_t(upd.size());
            w.header(h);
            w.question(zone, dns_type::soa, DnsClassIn);
            for (auto* list : {&pre, &upd}) {
                for (auto& x : *list) {
                    w.record_begin(x.owner, x.type, x.klass, x.ttl);
                    w.bytes(x.rdata.data(), x.rdata.size());
                    w.record_end();
                }
            }
            if (!w.ok() || w.size() != total) {
                return unexpected(update_einval("the update does not fit a message"));
            }
            return m;
        }

        // The first name of the update, in the message's order
        optional<string> update_first_name(const dns::update& u) {
            for (auto& r : u.rrsets_exist) {
                return r.name;
            }
            for (auto& n : u.names_in_use) {
                return n;
            }
            for (auto& r : u.rrsets_not_exist) {
                return r.name;
            }
            for (auto& n : u.names_not_in_use) {
                return n;
            }
            for (auto& r : u.remove) {
                return r.name;
            }
            for (auto& r : u.add) {
                return r.name;
            }
            return nullopt;
        }

        // One SOA question through the module's resolver: the message's bytes
        async::task<expected<std::vector<uint8_t>, io::error>> soa_message(DnsSettings settings, DnsName name, async::stop_token stop) {
            settings.keep = true;
            if (!settings.conf) {
                settings.conf = resolv_conf_cache().get();
            }
            tracked_ptr<DnsContext> ctx = make_tracked<DnsContext>(std::move(settings), stop);
            DnsAnswer a = co_await dns_ask(ctx, name, dns_type::soa, 0);
            if (a.status != DnsStatus::ok && a.status != DnsStatus::nodata && a.status != DnsStatus::nxdomain) {
                co_return unexpected(dns_error(a, dns_name_string(name)));
            }
            co_return std::vector<uint8_t>(reinterpret_cast<const uint8_t*>(ctx->kept.data()), reinterpret_cast<const uint8_t*>(ctx->kept.data()) + ctx->kept.size());
        }

        // The zone of a name (RFC 2136 §4.3, the SOA asked walking up) and its
        // SOA's MNAME: the owner of an SOA in the answer or the authority
        async::task<expected<std::pair<DnsName, DnsName>, io::error>> find_zone(DnsSettings settings, DnsName name, async::stop_token stop) {
            DnsName current = name;
            for (size_t step = 0; step < 128; ++step) {
                auto m = co_await soa_message(settings, current, stop);
                if (!m) {
                    co_return unexpected(m.error());
                }
                DnsReader r(m->data(), m->size());
                DnsHeader h;
                if (r.header(h)) {
                    bool ok = true;
                    for (uint16_t i = 0; i < h.questions && ok; ++i) {
                        DnsName q;
                        uint16_t t = 0, c = 0;
                        ok = r.question(q, t, c);
                    }
                    const size_t records = size_t(h.answers) + h.authorities;
                    for (size_t i = 0; i < records && ok; ++i) {
                        DnsReader::Record rec;
                        if (!r.record(rec)) {
                            break;
                        }
                        if (rec.type == dns_type::soa && rec.klass == DnsClassIn) {
                            DnsSoa soa;
                            DnsName owner = rec.name, lower = current;
                            dns_name_lower(owner);
                            dns_name_lower(lower);
                            if (dns_read_soa(r, rec, soa) && dns_name_under(lower, owner)) {
                                co_return std::pair<DnsName, DnsName>(rec.name, soa.mname);
                            }
                        }
                    }
                }
                DnsName parent;
                if (!dns_name_parent(current, parent)) {
                    break;
                }
                current = parent;
            }
            co_return unexpected(net_error(errc::no_data, "dns update", string("no SOA above ") + dns_name_string(name)));
        }

        // The answer's outcome: the rcode's error, or the TSIG's
        expected<void, io::error> update_outcome(int rcode) {
            switch (rcode) {
                case 0: return expected<void, io::error>();
                case 3: case 6: case 7: case 8:
                    return unexpected(update_error(errc::dns_prerequisite_failed, rcode_name(rcode)));
                case 5: case 9: case 10:
                    return unexpected(update_error(errc::dns_refused, rcode_name(rcode)));
                case 2:
                    return unexpected(update_error(errc::server_failure, "SERVFAIL"));
                default:
                    return unexpected(update_error(errc::server_misbehaving, std::string(rcode_name(rcode)) + (rcode > 10 ? " " + std::to_string(rcode) : "")));
            }
        }

        UpdateReply update_read(const uint8_t* m, size_t n, uint16_t id, const tracked_ptr<TsigKeyState>& key, const uint8_t* request_mac, size_t request_mac_size) {
            UpdateReply out;
            DnsReader r(m, n);
            DnsHeader h;
            if (!r.header(h) || h.id != id || !(h.flags & DnsFlagResponse) || h.opcode() != 5) {
                return out;   // not the answer to this update
            }
            if (h.flags & DnsFlagTruncated) {
                out.truncated = true;
                out.done = true;
                return out;
            }
            int rcode = h.rcode();
            if (key) {
                TsigRecord t;
                const TsigCheck c = tsig_check(m, n, *key, request_mac, request_mac_size, wall_seconds(), t);
                switch (c) {
                    case TsigCheck::ok:
                        break;
                    case TsigCheck::unsigned_error:
                        if (t.error == tsig_error::badkey || t.error == tsig_error::badsig) {
                            out.unverified = std::string(rcode_name(t.error)) + " (unsigned, not authenticated)";
                        }
                        return out;
                    case TsigCheck::badtime:
                        out.unverified = "an answer signed outside the fudge of this clock";
                        return out;
                    case TsigCheck::closed:
                        out.done = true;
                        out.outcome = unexpected(update_key_closed());
                        return out;
                    default:
                        return out;   // missing, misplaced, another key, a MAC that does not verify: waited past
                }
                if (t.error != 0) {
                    // a signed TSIG error: BADTIME (the server's time in Other Data), BADTRUNC
                    std::string what = rcode_name(t.error);
                    if (t.error == tsig_error::badtime && t.other_size == 6) {
                        uint64_t st = 0;
                        for (int i = 0; i < 6; ++i) {
                            st = st << 8 | t.other[i];
                        }
                        what += " (the server's time " + std::to_string(st) + ", this clock's " + std::to_string(wall_seconds()) + ")";
                    }
                    out.done = true;
                    out.outcome = unexpected(update_error(errc::tsig_failed, what));
                    return out;
                }
            }
            out.done = true;
            out.outcome = update_outcome(rcode);
            return out;
        }

        constinit std::atomic<void (*)(const udp::socket&)> update_send_test_hook = {nullptr};
        constinit std::atomic<void (*)(const udp::socket&)> update_answered_test_hook = {nullptr};

        async::task<> close_on_stop_udp(udp::socket u, async::stop_token stop, tracked_ptr<async::promise<bool>> done, tracked_ptr<std::atomic<bool>> stopped) {
            bool now = false;
            co_await async::select(stop.on_stop([&] { now = true; }), done->on_done([] {}));
            if (now) {
                stopped->store(true);
                (void)u.close();
            }
        }

        async::task<> close_on_stop_conn(connection c, async::stop_token stop, tracked_ptr<async::promise<bool>> done, tracked_ptr<std::atomic<bool>> stopped) {
            bool now = false;
            co_await async::select(stop.on_stop([&] { now = true; }), done->on_done([] {}));
            if (now) {
                stopped->store(true);
                (void)c.close();
            }
        }

        // The message over UDP: datagrams read until the answer (§5.4: an answer that does not verify is
        // waited past), the deadline or the stop
        // rules-lint: ok the program's update message, held for the call it awaits
        async::task<UpdateReply> update_udp(endpoint server, std::vector<uint8_t> m, uint16_t id, tracked_ptr<TsigKeyState> key, std::vector<uint8_t> request_mac,
                                            time_point deadline, async::stop_token stop) {
            // rules-lint: ok an answer to one datagram; the wait ends at update_options::timeout (10 s by default, the whole exchange;
            // sgcl/net/dns.h)
            UpdateReply out;
            auto u = connect_udp_to(server, string());
            if (!u) {
                out.done = true;
                out.outcome = unexpected(u.error());
                co_return out;
            }
            u->set_read_deadline(deadline);
            tracked_ptr<async::promise<bool>> done = make_tracked<async::promise<bool>>();
            tracked_ptr<std::atomic<bool>> stopped = make_tracked<std::atomic<bool>>(false);
            async::task<> closer;
            if (stop.stop_possible()) {
                closer = async::spawn(close_on_stop_udp(*u, stop, done, stopped));
            }
            // rules-lint: ok an answer to one datagram; the wait ends at update_options::timeout (10 s by default, the whole exchange;
            // sgcl/net/dns.h)
            std::string unverified;
            if (auto hook = update_send_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                hook(*u);
            }
            auto w = co_await net::detail::async_lent_send(*u, span<const byte>(reinterpret_cast<const byte*>(m.data()), m.size()));
            if (!w) {
                out.done = true;
                out.outcome = unexpected(w.error());
            }
            vector<byte> in(4096);
            while (!out.done) {
                auto d = co_await u->async_receive(in.as_slice());
                if (!d) {
                    out.done = true;
                    if (stopped->load()) {
                        out.outcome = unexpected(system_error(ECANCELED, "dns update", server.to_string()));
                    } else if (!unverified.empty() && d.error().is_timeout()) {
                        out.outcome = unexpected(update_error(errc::tsig_failed, unverified));
                    } else {
                        out.outcome = unexpected(d.error());
                    }
                    break;
                }
                UpdateReply r = update_read(reinterpret_cast<const uint8_t*>(in.data()), *d, id, key, request_mac.data(), request_mac.size());
                if (r.done) {
                    out = std::move(r);
                } else if (!r.unverified.empty()) {
                    unverified = r.unverified;
                }
            }
            if (auto hook = update_answered_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                hook(*u);
            }
            (void)u->close();
            done->set_value(true);
            if (stop.stop_possible()) {
                co_await closer;
            }
            if (stopped->load() && !out.outcome) {
                // the stop closed the socket: whatever failed then (the send, the receive) is the stop's, as over a
                // stream (before, a send that met the closed socket was io::errc::closed); an answer read before
                // the stop stays the outcome (the server applied the update)
                out.done = true;
                out.truncated = false;
                out.outcome = unexpected(system_error(ECANCELED, "dns update", server.to_string()));
            }
            co_return out;
        }

        // The message over a stream (TCP or TLS): its length before it, the answer's the same way
        // rules-lint: ok the program's update message, held for the call it awaits
        async::task<UpdateReply> update_stream(connection c, std::vector<uint8_t> m, uint16_t id, tracked_ptr<TsigKeyState> key, std::vector<uint8_t> request_mac,
                                               time_point deadline, async::stop_token stop) {
            // rules-lint: ok its text is the library's own (an rcode's name and a fixed phrase, under 64 bytes), set after the answer's read; the waits end at the update's deadline (update_options::timeout or 10 s, set in send_update)
            UpdateReply out;
            out.done = true;
            c.set_deadline(deadline);
            tracked_ptr<async::promise<bool>> done = make_tracked<async::promise<bool>>();
            tracked_ptr<std::atomic<bool>> stopped = make_tracked<std::atomic<bool>>(false);
            async::task<> closer;
            if (stop.stop_possible()) {
                closer = async::spawn(close_on_stop_conn(c, stop, done, stopped));
            }
            // rules-lint: ok the program's update message, framed, held for the call it awaits
            std::vector<uint8_t> framed(m.size() + 2);
            framed[0] = uint8_t(m.size() >> 8);
            framed[1] = uint8_t(m.size());
            sgcl::detail::copy_bytes(framed.data() + 2, m.data(), m.size());
            auto w = co_await net::detail::async_lent_write(c, span<const byte>(reinterpret_cast<const byte*>(framed.data()), framed.size()));
            if (!w) {
                out.outcome = unexpected(w.error());
            } else {
                uint8_t len[2];
                auto r = co_await net::detail::async_lent_read_full(c, span<byte>(reinterpret_cast<byte*>(len), 2));
                if (!r || *r != 2) {
                    out.outcome = r ? unexpected(update_error(errc::server_misbehaving, "the server closed before its answer")) : unexpected(r.error());
                } else {
                    const size_t n = size_t(len[0]) << 8 | len[1];
                    vector<byte> in(n);
                    auto body = co_await c.async_read_full(in.as_slice());
                    if (!body || *body != n) {
                        out.outcome = body ? unexpected(update_error(errc::server_misbehaving, "the server closed within its answer")) : unexpected(body.error());
                    } else {
                        UpdateReply got = update_read(reinterpret_cast<const uint8_t*>(in.data()), n, id, key, request_mac.data(), request_mac.size());
                        if (got.done && !got.truncated) {
                            out = std::move(got);
                        } else {
                            // over a stream the one answer is the answer: one that does not verify fails (§5.4)
                            out.outcome = unexpected(got.unverified.empty() ? update_error(key ? errc::tsig_failed : errc::server_misbehaving, "an answer that is not this update's or does not verify")
                                                                            : update_error(errc::tsig_failed, got.unverified));
                        }
                    }
                }
            }
            (void)c.close();
            done->set_value(true);
            if (stop.stop_possible()) {
                co_await closer;
            }
            if (stopped->load() && !out.outcome) {   // an answer read before the stop stays the outcome
                out.outcome = unexpected(system_error(ECANCELED, "dns update", c.remote_endpoint().to_string()));
            }
            co_return out;
        }

        async::task<expected<void, io::error>> send_update(dns::update u, dns::update_options o, async::stop_token stop) noexcept {
            if (o.key && *o.key && DnsAccess::key_state(*o.key)->closed()) {
                co_return unexpected(update_key_closed());   // before any lookup or connection
            }
            const time_point deadline = sgcl::clock::now() + (o.timeout > duration::zero() ? o.timeout : duration(std::chrono::seconds(10)));
            auto settings = DnsAccess::settings(o.dns);
            if (!settings) {
                co_return unexpected(settings.error());
            }
            settings->deadline = deadline;
            DnsName zone;
            DnsName mname;
            bool have_mname = false;
            if (!u.zone.empty()) {
                if (!dns_name_from_text(u.zone.as_string_view(), zone)) {
                    co_return unexpected(update_einval("the zone " + std::string(u.zone.as_string_view()) + " does not read"));
                }
            } else {
                auto first = update_first_name(u);
                DnsName name;
                if (!first || !dns_name_from_text(first->as_string_view(), name)) {
                    co_return unexpected(update_einval("an update without a zone or a name to find it by"));
                }
                auto z = co_await find_zone(*settings, name, stop);
                if (!z) {
                    co_return unexpected(z.error());
                }
                zone = z->first;
                mname = z->second;
                have_mname = true;
            }
            const uint16_t id = dns_random16();
            auto message = update_message(u, zone, id);
            if (!message) {
                co_return unexpected(message.error());
            }
            // the server: given, or the zone's primary (its SOA's MNAME, §4)
            // rules-lint: ok the program's configuration, held for the call it awaits
            DnsServerSpec spec;
            if (!o.server.address.empty()) {
                auto s = dns_server_spec(o.server.address);
                if (!s) {
                    co_return unexpected(s.error());
                }
                spec = std::move(*s);
                if (!o.server.name.empty()) {
                    spec.name = o.server.name;
                }
            } else {
                if (!have_mname) {
                    auto z = co_await find_zone(*settings, zone, stop);
                    if (!z) {
                        co_return unexpected(z.error());
                    }
                    mname = z->second;
                }
                auto addresses = co_await dns::async_lookup(dns_name_string(mname), o.dns, stop);
                if (!addresses || addresses->empty()) {
                    co_return unexpected(addresses ? update_error(errc::host_not_found, std::string(dns_name_string(mname).as_string_view())) : addresses.error());
                }
                spec.transport = DnsTransport::udp;
                spec.address = endpoint((*addresses)[0], 53);
            }
            // signed: the TSIG appended, its MAC kept for the answer's (§5.1)
            tracked_ptr<TsigKeyState> key;
            // rules-lint: ok short: a MAC
            std::vector<uint8_t> request_mac;
            if (o.key) {
                key = DnsAccess::key_state(*o.key);
                const size_t room = key->name.size + 10 + DnsMaxName + 10 + TsigMaxMac + 6;
                message->resize(message->size() + room);
                size_t size = message->size() - room;
                request_mac.resize(tsig_hash_size(key->algorithm));
                TsigVariables v;
                v.time_signed = uint64_t(wall_seconds());
                if (!tsig_sign(message->data(), size, message->size(), *key, id, v, nullptr, 0, false, request_mac.data())) {
                    co_return unexpected(key->closed() ? update_key_closed() : update_einval("no room for the TSIG"));
                }
                message->resize(size);
            }
            // rules-lint: ok its text is the library's own (an rcode's name and a fixed phrase, under 64 bytes); the waits end at the update's deadline (update_options::timeout or 10 s, set above)
            UpdateReply reply;
            switch (spec.transport) {
                case DnsTransport::udp:
                    if (message->size() <= 512) {
                        reply = co_await update_udp(spec.address, *message, id, key, request_mac, deadline, stop);
                        if (!(reply.done && reply.truncated)) {
                            break;
                        }
                    }
                    [[fallthrough]];
                case DnsTransport::tcp: {
                    auto c = co_await tcp::async_connect(spec.address.to_string(), stop);
                    if (!c) {
                        co_return unexpected(c.error());
                    }
                    reply = co_await update_stream(*c, *message, id, key, request_mac, deadline, stop);
                    break;
                }
                case DnsTransport::tls: {
                    tls::config cfg;
                    cfg.server_name = spec.name.empty() ? spec.host : spec.name;
                    if (!o.dns.roots_pem.empty()) {
                        auto pool = crypto::x509::certificate_pool::from_pem(o.dns.roots_pem);
                        cfg.roots = pool;
                    }
                    cfg.handshake_timeout = deadline - sgcl::clock::now();
                    // rules-lint: ok the program's server name, held for the call it awaits
                    std::string address = std::string(spec.host.as_string_view());
                    if (address.find(':') != std::string::npos) {
                        address = "[" + address + "]";
                    }
                    address += ":" + std::to_string(spec.port ? spec.port : 853);
                    auto c = co_await tls::async_connect(string(address), cfg);
                    if (!c) {
                        co_return unexpected(c.error());
                    }
                    reply = co_await update_stream(*c, *message, id, key, request_mac, deadline, stop);
                    break;
                }
                case DnsTransport::https:
                    co_return unexpected(system_error(EPROTONOSUPPORT, "dns update", string("DNS UPDATE is not sent over HTTPS")));
            }
            co_return reply.outcome;
        }
    }

    expected<void, io::error> dns::send_update(const update& u) {
        return async_send_update(u, update_options()).wait();
    }

    expected<void, io::error> dns::send_update(const update& u, const update_options& o) {
        return async_send_update(u, o).wait();
    }

    async::task<expected<void, io::error>> dns::async_send_update(update u, async::stop_token stop) noexcept {
        return net::detail::send_update(std::move(u), update_options(), std::move(stop));
    }

    async::task<expected<void, io::error>> dns::async_send_update(update u, update_options o, async::stop_token stop) {
        if (o.key && !*o.key) {
            // a program's mistake known before the call: never a null key's state in the exchange
            io::detail::refused_empty("net::dns::send_update", "tsig key");
        }
        return net::detail::send_update(std::move(u), std::move(o), std::move(stop));
    }
}
