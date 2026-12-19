//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::dns's DNSSEC and DANE: dnskey, ds, tlsa, the validator's handle,
// dns::ask, dns::lookup_tlsa, and the resolver's validation of its answers
// (options::dnssec). The validation itself: src/net/detail/dnssec*.cpp
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/dns.h>
#include <sgcl/async/select.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/sha512.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/net/error.h>
#include <sgcl/time/datetime.h>
#include <src/net/detail/dns_message.h>
#include <src/net/detail/dns_resolver.h>
#include <src/net/detail/dnssec.h>
#include <src/net/detail/resolv_conf.h>
#include <src/net/dns_server/detail/master_file.h>
#include <src/net/dns_server/detail/rdata.h>
#include <src/net/dns_server/detail/server.h>

#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net {
    namespace detail {
        namespace {
            int64_t wall_now() noexcept {
                return time::detail::now_nanos() / 1000000000;
            }

            // A record's data in wire form when it is of the type; false otherwise
            bool record_wire(const dns::record& r, dns::type t, DnsName& owner, DnsBytes& rdata) {
                if (r.type != t) {
                    return false;
                }
                std::string error;
                return dns_record_wire(r, DnsName(), owner, rdata, error);
            }

            bool owner_of(std::string_view text, DnsName& out) {
                if (!dns_name_from_text(text, out)) {
                    return false;
                }
                dns_name_lower(out);
                return true;
            }

            // The server a lookup's answers came through, for decision 6's memory: the first of the settings'
            std::string first_server(const DnsSettings& s) {
                if (!s.servers.empty()) {
                    return std::string(s.servers[0].host.as_string_view()) + "|" + std::string(s.servers[0].address.to_string().as_string_view());
                }
                if (s.conf && !s.conf->servers.empty()) {
                    return std::string(s.conf->servers[0].to_string().as_string_view());
                }
                return "resolv.conf";
            }
        }

        async::task<void> dns_validate_answer(tracked_ptr<DnsContext> ctx, DnsAnswer& a) noexcept {
            // rules-lint: ok short: a server's name
            const std::string server = first_server(ctx->settings);
            // from the cache on this task first: nothing copied, no fetch made, when the keys are known
            tracked_ptr<DnssecRun> rest;
            optional<dns::validator::result> now = dnssec_validate_now(ctx->settings.validator, reinterpret_cast<const uint8_t*>(ctx->kept.data()), ctx->kept.size(),
                                                                       wall_now(), server, &rest);
            dns::validator::result r;
            if (now) {
                r = std::move(*now);
            } else {
                // the same validation goes on (its checks and budgets kept), its missing chains fetched
                DnsSettings fetch_settings = ctx->settings;
                fetch_settings.validator = nullptr;
                r = co_await dnssec_validate_rest(std::move(rest), dnssec_settings_fetch(std::move(fetch_settings)), true, ctx->stop);
            }
            a.security = uint8_t(r.security);
            a.security_reason = r.reason;
            if (r.security == dns::security::bogus) {
                a.status = DnsStatus::bogus;
            } else if (r.security == dns::security::indeterminate) {
                a.status = DnsStatus::failed;
                a.error = net_error(errc::server_failure, "dnssec", r.reason);
            }
            co_return;
        }

        async::task<DnsValidation> dns_server_validate(tracked_ptr<DnsValidateRequest> req) noexcept {
            tracked_ptr<DnssecValidatorState> st = req->validator ? static_pointer_cast<DnssecValidatorState>(const_pointer_cast<void>(req->validator))
                                                                  : dnssec_process_validator();
            tracked_ptr<DnssecRun> rest;
            optional<dns::validator::result> now = dnssec_validate_now(st, reinterpret_cast<const uint8_t*>(req->response.data()), req->response.size(), req->now, {}, &rest);
            dns::validator::result r;
            if (now) {
                r = std::move(*now);
            } else {
                auto fetch = req->fetch;
                DnssecFetch f = [fetch](const DnsName& name, uint16_t type) {
                    return fetch(name, type);
                };
                // the server's own cache and upstreams answer the fetches (no program's function): joined; no
                // allowance for a stripping upstream (decision 6: the upstreams must pass DNSSEC when `validate` is on)
                r = co_await dnssec_validate_rest(std::move(rest), std::move(f), true, async::stop_token());
            }
            DnsValidation v;
            switch (r.security) {
                case dns::security::secure: v.state = DnsValidation::secure; break;
                case dns::security::insecure: v.state = DnsValidation::insecure; break;
                case dns::security::indeterminate: v.state = DnsValidation::indeterminate; break;
                default: v.state = DnsValidation::bogus; break;
            }
            v.ede = r.ede;
            v.reason = r.reason;
            v.ttl_cap = r.ttl_cap;
            co_return v;
        }

        // One question to the settings' servers, watched by the stop as dns_lookup's are
        async::task<DnsAnswer> dns_ask_once(tracked_ptr<DnsContext> ctx, DnsName qname, uint16_t qtype) noexcept {
            DnsAnswer a = co_await dns_ask(ctx, qname, qtype, 0);
            if (ctx->settings.validator && (a.status == DnsStatus::ok || a.status == DnsStatus::nodata || a.status == DnsStatus::nxdomain)) {
                co_await dns_validate_answer(ctx, a);
            }
            co_return a;
        }

        async::task<void> dns_ask_into(tracked_ptr<DnsContext> ctx, DnsName qname, uint16_t qtype) noexcept {
            DnsAnswer a = co_await dns_ask_once(ctx, qname, qtype);
            ctx->done.try_send(std::move(a));
        }

        // The question's raw answer through the module's resolver (validated when the options say so): the
        // message's bytes and what the resolver made of it
        async::task<std::pair<DnsAnswer, vector<byte>>> dns_ask_raw(DnsSettings settings, DnsName qname, uint16_t qtype, async::stop_token stop) noexcept {
            settings.keep = true;
            if (!settings.conf) {
                settings.conf = resolv_conf_cache().get();
            }
            if (stop.stop_requested()) {
                co_return std::pair<DnsAnswer, vector<byte>>(dns_outcome(DnsStatus::cancelled), vector<byte>());
            }
            tracked_ptr<DnsContext> ctx = make_tracked<DnsContext>(std::move(settings), stop);
            if (!stop.stop_possible()) {
                DnsAnswer a = co_await dns_ask_once(ctx, qname, qtype);
                co_return std::pair<DnsAnswer, vector<byte>>(std::move(a), std::move(ctx->kept));
            }
            async::go(dns_ask_into(ctx, qname, qtype));
            optional<DnsAnswer> got;
            bool stopped = false;
            co_await sgcl::async::select(ctx->done.on_receive([&](optional<DnsAnswer> a) { got = std::move(a); }), stop.on_stop([&] { stopped = true; }));
            if (stopped || stop.stop_requested() || !got) {
                ctx->cancel();
                co_return std::pair<DnsAnswer, vector<byte>>(dns_outcome(DnsStatus::cancelled), vector<byte>());
            }
            co_return std::pair<DnsAnswer, vector<byte>>(std::move(*got), std::move(ctx->kept));
        }

        // The message as dns::answer: its rcode and sections, RRSIG, NSEC and NSEC3 left out unless asked for; one
        // that does not read is the server's fault (server_misbehaving, as the resolver reports such an answer)
        expected<dns::answer, io::error> answer_of(const uint8_t* m, size_t n, uint16_t qtype, const string& name) {
            DnsReader r(m, n);
            DnsHeader h;
            if (!r.header(h)) {
                return unexpected(net_error(errc::server_misbehaving, "ask", name));
            }
            for (uint16_t i = 0; i < h.questions; ++i) {
                DnsName q;
                uint16_t t = 0, c = 0;
                if (!r.question(q, t, c)) {
                    return unexpected(net_error(errc::server_misbehaving, "ask", name));
                }
            }
            dns::answer out;
            out.rcode = dns::rcode(h.rcode());
            const bool dnssec_asked = qtype == dns_type::rrsig || qtype == dns_type::nsec || qtype == 50;
            const size_t counts[3] = {h.answers, h.authorities, h.additionals};
            vector<dns::record>* sections[3] = {&out.answers, &out.authority, &out.additional};
            for (int s = 0; s < 3; ++s) {
                for (size_t i = 0; i < counts[s]; ++i) {
                    DnsReader::Record rec;
                    if (!r.record(rec)) {
                        return unexpected(net_error(errc::server_misbehaving, "ask", name));
                    }
                    if (rec.type == dns_type::opt || rec.type == 250 || rec.klass != DnsClassIn) {
                        continue;
                    }
                    if (!dnssec_asked && (rec.type == dns_type::rrsig || rec.type == dns_type::nsec || rec.type == 50)) {
                        continue;
                    }
                    DnsBytes rdata;
                    if (!dns_rdata_from_message(r, rec, rdata)) {
                        return unexpected(net_error(errc::server_misbehaving, "ask", name));
                    }
                    sections[s]->push_back(dns_record_of(rec.name, rec.type, rec.ttl, rdata.data(), rdata.size()));
                }
            }
            return out;
        }

        async::task<expected<dns::answer, io::error>> co_ask(string name, uint16_t type, dns::options o, async::stop_token stop) noexcept {
            auto settings = DnsAccess::settings(o);
            if (!settings) {
                co_return unexpected(settings.error());
            }
            DnsName q;
            if (!dns_name_from_text(name.as_string_view(), q)) {
                co_return unexpected(net_error(errc::host_not_found, "ask", name));
            }
            // a chain the server left unfinished (an authoritative server's CNAME or DNAME into a zone it does not
            // have) asked on from its end, as the module's resolver does: the answers of each message joined, the
            // last message's rcode and other sections, the least secure verdict (at most DnsMaxHops in all)
            expected<dns::answer, io::error> out = unexpected(net_error(errc::server_misbehaving, "ask", name));
            vector<dns::record> chain;
            dns::security worst = dns::security::secure;
            string worst_reason;
            int hops = 0;
            for (;;) {
                auto [a, bytes] = co_await dns_ask_raw(*settings, q, type, stop);
                if (a.status != DnsStatus::ok && a.status != DnsStatus::nodata && a.status != DnsStatus::nxdomain) {
                    co_return unexpected(dns_error(a, name));
                }
                out = answer_of(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size(), type, name);
                if (!out) {
                    co_return out;
                }
                if (o.dnssec && uint8_t(a.security) > uint8_t(worst)) {
                    worst = dns::security(a.security);
                    worst_reason = a.security_reason;
                }
                if (a.status == DnsStatus::nodata && a.hops > 0 && hops + a.hops < DnsMaxHops) {
                    hops += a.hops;
                    for (auto& r : out->answers) {
                        chain.push_back(std::move(r));
                    }
                    q = a.end;
                    continue;
                }
                break;
            }
            if (!chain.empty()) {
                for (auto& r : out->answers) {
                    chain.push_back(std::move(r));
                }
                out->answers = std::move(chain);
            }
            if (o.dnssec) {
                out->security = worst;
                out->security_reason = worst_reason;
            }
            co_return out;
        }

        vector<dns::record> dns_chain_end(const dns::answer& a, const string& name, uint16_t type) {
            DnsName cur;
            if (!owner_of(name, cur)) {
                return {};
            }
            // the answer's records read once: their owners lowercased, their data in wire form
            struct Read {
                DnsName owner;
                uint16_t type;
                DnsBytes rdata;
                size_t index;
            };
            std::vector<Read> all;
            all.reserve(a.answers.size());
            for (size_t i = 0; i < a.answers.size(); ++i) {
                Read r;
                std::string error;
                if (!dns_record_wire(a.answers[i], DnsName(), r.owner, r.rdata, error)) {
                    continue;
                }
                dns_name_lower(r.owner);
                r.type = uint16_t(a.answers[i].type);
                r.index = i;
                all.push_back(std::move(r));
            }
            for (size_t hops = 0; hops <= DnsMaxHops; ++hops) {
                vector<dns::record> out;
                const Read* cname = nullptr;
                const Read* dname = nullptr;
                for (auto& r : all) {
                    if (r.owner == cur && r.type == type) {
                        out.push_back(a.answers[r.index]);
                    } else if (r.owner == cur && r.type == dns_type::cname) {
                        cname = &r;
                    } else if (r.type == dns_type::dname && !(r.owner == cur) && dns_name_under(cur, r.owner) &&
                               (!dname || dns_name_under(r.owner, dname->owner))) {
                        dname = &r;
                    }
                }
                if (!out.empty()) {
                    return out;
                }
                DnsName next;
                if (cname) {
                    dns_wire_name_read(cname->rdata.data(), cname->rdata.size(), next);
                } else if (dname) {
                    // RFC 6672 §2.2: the labels above the DNAME's owner, then its target
                    DnsName target;
                    dns_wire_name_read(dname->rdata.data(), dname->rdata.size(), target);
                    dns_name_lower(target);
                    const size_t keep = size_t(cur.size) - dname->owner.size;
                    if (keep + target.size > DnsMaxName) {
                        return {};
                    }
                    sgcl::detail::copy_bytes(next.bytes, cur.bytes, keep);
                    sgcl::detail::copy_bytes(next.bytes + keep, target.bytes, target.size);
                    next.size = uint16_t(keep + target.size);
                } else {
                    return {};
                }
                dns_name_lower(next);
                cur = next;
            }
            return {};
        }

        async::task<expected<DnsTlsaSet, io::error>> dns_lookup_tlsa_set(string host, uint16_t port, string protocol, dns::options o, async::stop_token stop) noexcept {
            // rules-lint: ok short: a host name
            std::string h(host.as_string_view());
            while (!h.empty() && h.back() == '.') {
                h.pop_back();
            }
            const string name = string("_" + std::to_string(port) + "._" + std::string(protocol.as_string_view()) + "." + h + ".");
            o.dnssec = true;   // DANE without DNSSEC means nothing (RFC 7671 §4)
            auto a = co_await co_ask(name, dns_type::tlsa, std::move(o), std::move(stop));
            if (!a) {
                co_return unexpected(a.error());
            }
            DnsTlsaSet out;
            if (a->security != dns::security::secure || a->rcode != dns::noerror) {
                co_return out;   // insecure (no DANE, RFC 7672 §2.2), or provably none
            }
            // the TLSA records of the service's own name (at the end of its chain), never another owner's
            for (auto& r : dns_chain_end(*a, name, dns_type::tlsa)) {
                ++out.records;
                if (auto t = dns::tlsa::of(r)) {
                    out.usable.push_back(std::move(*t));
                }
            }
            co_return out;
        }

        async::task<expected<vector<dns::tlsa>, io::error>> co_lookup_tlsa(string host, uint16_t port, string protocol, dns::options o, async::stop_token stop) noexcept {
            auto set = co_await dns_lookup_tlsa_set(std::move(host), port, std::move(protocol), std::move(o), std::move(stop));
            if (!set) {
                co_return unexpected(set.error());
            }
            co_return std::move(set->usable);
        }
    }

    // ------------------------------------------------------------ dnskey
    uint16_t dns::dnskey::key_tag() const noexcept {
        net::detail::DnsBytes rdata;
        rdata.reserve(4 + public_key.size());
        rdata.push_back(uint8_t(flags >> 8));
        rdata.push_back(uint8_t(flags));
        rdata.push_back(protocol);
        rdata.push_back(algorithm);
        rdata.insert(rdata.end(), reinterpret_cast<const uint8_t*>(public_key.data()), reinterpret_cast<const uint8_t*>(public_key.data()) + public_key.size());
        return net::detail::dnssec_key_tag(rdata.data(), rdata.size());
    }

    optional<dns::dnskey> dns::dnskey::of(const record& r) noexcept {
        net::detail::DnsName owner;
        net::detail::DnsBytes rdata;
        if (!net::detail::record_wire(r, type::dnskey, owner, rdata) || rdata.size() < 4) {
            return nullopt;
        }
        dnskey k;
        k.flags = uint16_t(rdata[0] << 8 | rdata[1]);
        k.protocol = rdata[2];
        k.algorithm = rdata[3];
        k.public_key = vector<byte>(reinterpret_cast<const byte*>(rdata.data() + 4), reinterpret_cast<const byte*>(rdata.data() + rdata.size()));
        return k;
    }

    dns::record dns::dnskey::to_record(string_view owner, uint32_t ttl) const {
        net::detail::DnsName o;
        if (!net::detail::dns_name_from_text(owner, o)) {
            throw invalid_argument("sgcl::net::dns::dnskey::to_record: an owner that is not a domain name");
        }
        net::detail::DnsBytes rdata = {uint8_t(flags >> 8), uint8_t(flags), protocol, algorithm};
        rdata.insert(rdata.end(), reinterpret_cast<const uint8_t*>(public_key.data()), reinterpret_cast<const uint8_t*>(public_key.data()) + public_key.size());
        return net::detail::dns_record_of(o, net::detail::dns_type::dnskey, ttl, rdata.data(), rdata.size());
    }

    // ------------------------------------------------------------ ds
    dns::ds dns::ds::of(string_view owner, const dnskey& key, uint8_t digest_type) {
        if (digest_type != 2 && digest_type != 4) {
            throw invalid_argument("sgcl::net::dns::ds::of: a digest type of " + std::to_string(digest_type) + ", not 2 (SHA-256) or 4 (SHA-384)");
        }
        net::detail::DnsName o;
        if (!net::detail::owner_of(owner, o)) {
            throw invalid_argument("sgcl::net::dns::ds::of: an owner that is not a domain name");
        }
        net::detail::DnsBytes rdata = {uint8_t(key.flags >> 8), uint8_t(key.flags), key.protocol, key.algorithm};
        rdata.insert(rdata.end(), reinterpret_cast<const uint8_t*>(key.public_key.data()), reinterpret_cast<const uint8_t*>(key.public_key.data()) + key.public_key.size());
        net::detail::DnsBytes digest;
        net::detail::dnssec_ds_digest(o, rdata.data(), rdata.size(), digest_type, digest);
        ds d;
        d.key_tag = key.key_tag();
        d.algorithm = key.algorithm;
        d.digest_type = digest_type;
        d.digest = vector<byte>(reinterpret_cast<const byte*>(digest.data()), reinterpret_cast<const byte*>(digest.data() + digest.size()));
        return d;
    }

    optional<dns::ds> dns::ds::of(const record& r) noexcept {
        net::detail::DnsName owner;
        net::detail::DnsBytes rdata;
        if (!net::detail::record_wire(r, type::ds, owner, rdata) || rdata.size() < 5) {
            return nullopt;
        }
        ds d;
        d.key_tag = uint16_t(rdata[0] << 8 | rdata[1]);
        d.algorithm = rdata[2];
        d.digest_type = rdata[3];
        d.digest = vector<byte>(reinterpret_cast<const byte*>(rdata.data() + 4), reinterpret_cast<const byte*>(rdata.data() + rdata.size()));
        return d;
    }

    dns::record dns::ds::to_record(string_view owner, uint32_t ttl) const {
        net::detail::DnsName o;
        if (!net::detail::dns_name_from_text(owner, o) || digest.empty()) {
            throw invalid_argument("sgcl::net::dns::ds::to_record: an owner that is not a domain name, or no digest");
        }
        net::detail::DnsBytes rdata = {uint8_t(key_tag >> 8), uint8_t(key_tag), algorithm, digest_type};
        rdata.insert(rdata.end(), reinterpret_cast<const uint8_t*>(digest.data()), reinterpret_cast<const uint8_t*>(digest.data()) + digest.size());
        return net::detail::dns_record_of(o, net::detail::dns_type::ds, ttl, rdata.data(), rdata.size());
    }

    // ------------------------------------------------------------ tlsa
    namespace detail {
        namespace {
            bool tlsa_data(const crypto::x509::certificate& c, dns::tlsa_selector s, dns::tlsa_matching m, vector<byte>& out) {
                slice<const byte> in = s == dns::tlsa_selector::cert ? c.raw() : c.raw_subject_public_key_info();
                switch (m) {
                    case dns::tlsa_matching::full:
                        out = vector<byte>(in.data(), in.data() + in.size());
                        return true;
                    case dns::tlsa_matching::sha256: {
                        auto d = crypto::sha256::of(in);
                        out = vector<byte>(d.data(), d.data() + d.size());
                        return true;
                    }
                    case dns::tlsa_matching::sha512: {
                        auto d = crypto::sha512::of(in);
                        out = vector<byte>(d.data(), d.data() + d.size());
                        return true;
                    }
                }
                return false;
            }
        }
    }

    dns::tlsa dns::tlsa::of(const crypto::x509::certificate& c, tlsa_usage u, tlsa_selector s, tlsa_matching m) {
        tlsa t;
        t.usage = u;
        t.selector = s;
        t.matching = m;
        if (!net::detail::tlsa_data(c, s, m, t.data)) {
            throw invalid_argument("sgcl::net::dns::tlsa::of: a selector or matching type outside RFC 6698's");
        }
        return t;
    }

    bool dns::tlsa::matches(const crypto::x509::certificate& c) const noexcept {
        vector<byte> mine;
        if (!net::detail::tlsa_data(c, selector, matching, mine)) {
            return false;
        }
        return mine.size() == data.size() && (mine.empty() || std::memcmp(mine.data(), data.data(), mine.size()) == 0);
    }

    optional<dns::tlsa> dns::tlsa::of(const record& r) noexcept {
        net::detail::DnsName owner;
        net::detail::DnsBytes rdata;
        if (!net::detail::record_wire(r, type::tlsa, owner, rdata) || rdata.size() < 4) {
            return nullopt;
        }
        // RFC 7671 §4.1: unknown usages, selectors and matching types unusable
        if (rdata[0] > 3 || rdata[1] > 1 || rdata[2] > 2) {
            return nullopt;
        }
        const size_t n = rdata.size() - 3;
        if ((rdata[2] == 1 && n != 32) || (rdata[2] == 2 && n != 64)) {
            return nullopt;   // a digest of the wrong length matches nothing
        }
        tlsa t;
        t.usage = tlsa_usage(rdata[0]);
        t.selector = tlsa_selector(rdata[1]);
        t.matching = tlsa_matching(rdata[2]);
        t.data = vector<byte>(reinterpret_cast<const byte*>(rdata.data() + 3), reinterpret_cast<const byte*>(rdata.data() + rdata.size()));
        return t;
    }

    dns::record dns::tlsa::to_record(string_view owner, uint32_t ttl) const {
        net::detail::DnsName o;
        if (!net::detail::dns_name_from_text(owner, o) || data.empty()) {
            throw invalid_argument("sgcl::net::dns::tlsa::to_record: an owner that is not a domain name, or no data");
        }
        net::detail::DnsBytes rdata = {uint8_t(usage), uint8_t(selector), uint8_t(matching)};
        rdata.insert(rdata.end(), reinterpret_cast<const uint8_t*>(data.data()), reinterpret_cast<const uint8_t*>(data.data()) + data.size());
        return net::detail::dns_record_of(o, net::detail::dns_type::tlsa, ttl, rdata.data(), rdata.size());
    }

    // ------------------------------------------------------------ validator
    dns::validator::validator()
    : _s(make_tracked<net::detail::DnssecValidatorState>()) {
        net::detail::dnssec_root_anchors(*_s);
        _s->own_settings = true;
    }

    dns::validator::validator(const options& o)
    : _s(make_tracked<net::detail::DnssecValidatorState>()) {
        for (auto& a : o.trust_anchors) {
            net::detail::DnsName owner;
            net::detail::DnsBytes rdata;
            std::string error;
            if ((a.type != type::ds && a.type != type::dnskey) || !net::detail::dns_record_wire(a, net::detail::DnsName(), owner, rdata, error)) {
                throw invalid_argument("sgcl::net::dns::validator: a trust anchor neither DS nor DNSKEY, or one that does not read: " + std::string(a.to_string().as_string_view()));
            }
            net::detail::dns_name_lower(owner);
            net::detail::DnssecAnchor* anchor = nullptr;
            for (auto& x : _s->anchors) {
                if (x.zone == owner) {
                    anchor = &x;
                }
            }
            if (!anchor) {
                _s->anchors.emplace_back();
                anchor = &_s->anchors.back();
                anchor->zone = owner;
            }
            if (a.type == type::ds) {
                anchor->ds.emplace_back(rdata, rdata.size() > 3 ? rdata[3] : 0);
            } else {
                anchor->keys.push_back(rdata);
            }
        }
        if (_s->anchors.empty()) {
            net::detail::dnssec_root_anchors(*_s);
        }
        for (auto& n : o.negative_trust_anchors) {
            net::detail::DnsName name;
            if (!net::detail::owner_of(n, name)) {
                throw invalid_argument("sgcl::net::dns::validator: a negative trust anchor that is not a domain name: " + std::string(n.as_string_view()));
            }
            _s->negative.push_back(name);
        }
        _s->cache_size = o.cache_size;
        _s->program_fetch = o.fetch;
        if (!o.fetch) {
            auto settings = net::detail::DnsAccess::settings(o.dns);
            if (!settings) {
                throw invalid_argument("sgcl::net::dns::validator: " + std::string(settings.error().message().as_string_view()) + " " + std::string(settings.error().path().as_string_view()));
            }
            _s->settings = std::move(*settings);
            _s->settings.validator = nullptr;
            _s->own_settings = true;
        }
    }

    dns::validator::result dns::validator::validate(span<const byte> response) const {
        // from the cache on this thread when the keys are known (no copy, no task); else the same validation goes on
        // in a task that fetches what it lacks (its checks and budgets kept)
        tracked_ptr<net::detail::DnssecRun> rest;
        if (auto r = net::detail::dnssec_validate_now(_s, reinterpret_cast<const uint8_t*>(response.data()), response.size(), net::detail::wall_now(), {}, &rest)) {
            return std::move(*r);
        }
        return net::detail::dnssec_validate_rest(std::move(rest), net::detail::dnssec_state_fetch(_s), !_s->program_fetch, async::stop_token()).wait();
    }

    async::task<dns::validator::result> dns::validator::async_validate(vector<byte> response, async::stop_token stop) const noexcept {
        return [](tracked_ptr<net::detail::DnssecValidatorState> s, vector<byte> response, async::stop_token stop) -> async::task<result> {
            tracked_ptr<net::detail::DnssecRun> rest;
            if (auto r = net::detail::dnssec_validate_now(s, reinterpret_cast<const uint8_t*>(response.data()), response.size(), net::detail::wall_now(), {}, &rest)) {
                co_return std::move(*r);
            }
            co_return co_await net::detail::dnssec_validate_rest(std::move(rest), net::detail::dnssec_state_fetch(s), !s->program_fetch, std::move(stop));
        }(_s, std::move(response), std::move(stop));
    }

    void dns::validator::clear() const noexcept {
        _s->clear();
    }

    // ------------------------------------------------------------ ask, lookup_tlsa
    expected<dns::answer, io::error> dns::ask(const string& name, dns::type t) {
        return async_ask(name, t, options()).wait();
    }

    expected<dns::answer, io::error> dns::ask(const string& name, dns::type t, const options& o) {
        return async_ask(name, t, o).wait();
    }

    async::task<expected<dns::answer, io::error>> dns::async_ask(string name, dns::type t, async::stop_token stop) noexcept {
        return net::detail::co_ask(std::move(name), uint16_t(t), options(), std::move(stop));
    }

    async::task<expected<dns::answer, io::error>> dns::async_ask(string name, dns::type t, options o, async::stop_token stop) noexcept {
        return net::detail::co_ask(std::move(name), uint16_t(t), std::move(o), std::move(stop));
    }

    expected<vector<dns::tlsa>, io::error> dns::lookup_tlsa(const string& host, uint16_t port) {
        return async_lookup_tlsa(host, port, string("tcp"), options()).wait();
    }

    expected<vector<dns::tlsa>, io::error> dns::lookup_tlsa(const string& host, uint16_t port, const options& o) {
        return async_lookup_tlsa(host, port, string("tcp"), o).wait();
    }

    expected<vector<dns::tlsa>, io::error> dns::lookup_tlsa(const string& host, uint16_t port, const string& protocol, const options& o) {
        return async_lookup_tlsa(host, port, protocol, o).wait();
    }

    async::task<expected<vector<dns::tlsa>, io::error>> dns::async_lookup_tlsa(string host, uint16_t port, async::stop_token stop) noexcept {
        return net::detail::co_lookup_tlsa(std::move(host), port, string("tcp"), options(), std::move(stop));
    }

    async::task<expected<vector<dns::tlsa>, io::error>> dns::async_lookup_tlsa(string host, uint16_t port, options o, async::stop_token stop) noexcept {
        return net::detail::co_lookup_tlsa(std::move(host), port, string("tcp"), std::move(o), std::move(stop));
    }

    async::task<expected<vector<dns::tlsa>, io::error>> dns::async_lookup_tlsa(string host, uint16_t port, string protocol, options o, async::stop_token stop) noexcept {
        return net::detail::co_lookup_tlsa(std::move(host), port, std::move(protocol), std::move(o), std::move(stop));
    }
}
