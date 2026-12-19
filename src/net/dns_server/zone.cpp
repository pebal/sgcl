//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/dns_server/zone.h (DESIGN 570/571: the compiled library)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/dns_server/zone.h>
#include <src/net/detail/dns_message.h>
#include <src/net/dns_server/detail/master_file.h>
#include <src/net/dns_server/detail/rdata.h>
#include <src/net/dns_server/detail/zone_index.h>
#include <sgcl/async/blocking.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/file.h>

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net {
    namespace {
        // The zone's data, or std::logic_error for an empty zone (DESIGN 782)
        const detail::ZoneData& zone_data(const tracked_ptr<detail::ZoneData>& z) {
            return *io::detail::held(z, "net::dns::zone");
        }

        expected<dns::zone, io::error> zone_of(std::string_view origin, const vector<dns::record>& records) {
            detail::DnsName o;
            std::string why;
            if (!detail::dns_name_from_text(origin, o)) {
                return unexpected(detail::zone_error("zone", "no name: \"" + std::string(origin) + "\""));
            }
            detail::DnsZoneRecords parsed;
            parsed.list.reserve(records.size());
            detail::DnsName owner;
            detail::DnsBytes rdata;
            for (size_t k = 0; k < records.size(); ++k) {
                if (!detail::dns_record_wire(records[k], o, owner, rdata, why) || !parsed.add(owner, uint16_t(records[k].type), records[k].ttl, rdata, k, why)) {
                    return unexpected(detail::zone_error("zone " + std::string(origin), "record " + std::to_string(k) + ": " + why));
                }
            }
            tracked_ptr<detail::ZoneData> z = make_tracked<detail::ZoneData>();
            if (!detail::dns_build_zone(o, std::move(parsed), *z, why, true)) {
                return unexpected(detail::zone_error("zone " + std::string(origin), why));
            }
            return detail::ZoneAccess::make(z);
        }

        expected<dns::zone, io::error> zone_parse(std::string_view text, std::string_view origin, const detail::DnsIncludeReader* include, const std::string& dir, const std::string& op,
                                                  const dns::zone::options& opt) {
            detail::DnsMasterState st;
            st.max_generated = opt.max_generated;
            if (!origin.empty()) {
                if (!detail::dns_name_from_text(origin, st.origin)) {
                    return unexpected(detail::zone_error(op, "no name: \"" + std::string(origin) + "\""));
                }
                st.has_origin = true;
            }
            detail::DnsZoneRecords records;
            std::string why;
            if (!detail::dns_parse_master(text, st, records, why, include, dir)) {
                return unexpected(detail::zone_error(op, why));
            }
            if (!st.has_origin) {
                return unexpected(detail::zone_error(op, "no origin and no record"));
            }
            // the zone's origin: the one given, else the first $ORIGIN or owner (st.origin may have moved on)
            detail::DnsName apex = st.origin;
            if (origin.empty()) {
                for (const auto& r : records.list) {
                    if (r.type == detail::dns_type::soa) {
                        apex = records.owner(r);
                        break;
                    }
                }
            } else {
                detail::dns_name_from_text(origin, apex);
            }
            tracked_ptr<detail::ZoneData> z = make_tracked<detail::ZoneData>();
            if (!detail::dns_build_zone(apex, std::move(records), *z, why)) {
                return unexpected(detail::zone_error(op, why));
            }
            return detail::ZoneAccess::make(z);
        }
    }

    dns::zone::zone(string_view origin, const vector<record>& records) {
        auto z = zone_of(origin, records);
        if (!z) {
            throw std::invalid_argument(std::string(z.error().message()));
        }
        _z = detail::ZoneAccess::data(*z);
    }

    expected<dns::zone, io::error> dns::zone::parse(string_view text, string_view origin, const options& o) {
        return zone_parse(text, origin, nullptr, std::string(), "parse zone", o);
    }

    expected<dns::zone, io::error> dns::zone::load(string_view path, string_view origin, const options& o) {
        auto text = io::read_text(path);
        if (!text) {
            return unexpected(text.error());
        }
        detail::DnsIncludeReader reader = [](const std::string& p, std::string& out, std::string& error) {
            auto t = io::read_text(string(std::string_view(p)));
            if (!t) {
                error = std::string(t.error().message());
                return false;
            }
            out.assign(t->data(), t->size());
            return true;
        };
        std::string p(path);
        std::string dir = p.find_last_of('/') == std::string::npos ? std::string(".") : p.substr(0, p.find_last_of('/'));
        return zone_parse(text->as_string_view(), origin, &reader, dir, "load zone " + p, o);
    }

    async::task<expected<dns::zone, io::error>> dns::zone::async_load(string path, string origin, options o) noexcept {
        co_return co_await async::spawn_blocking([path, origin, o] { return load(path, origin, o); });
    }

    string dns::zone::origin() const {
        return detail::dns_name_string(zone_data(_z).origin);
    }

    uint32_t dns::zone::serial() const {
        return zone_data(_z).serial;
    }

    size_t dns::zone::size() const {
        return zone_data(_z).records;
    }

    vector<dns::record> dns::zone::records() const {
        const detail::ZoneData& z = zone_data(_z);
        vector<record> out;
        out.reserve(z.records);
        for (const auto& n : z.nodes) {
            if (n.empty()) {
                continue;
            }
            const detail::DnsName owner = z.name(n);
            for (const auto& s : z.sets_of(n)) {
                for (const detail::DnsRdata d : z.rdata_of(s)) {
                    out.push_back(detail::dns_record_of(owner, s.type, s.ttl, d.data(), d.size()));
                }
            }
        }
        return out;
    }

    vector<dns::record> dns::zone::find(string_view name, dns::type t) const {
        const detail::ZoneData& z = zone_data(_z);
        vector<record> out;
        detail::DnsName n;
        if (!detail::dns_name_of_text(name, z.origin, n)) {
            return out;
        }
        int64_t k = z.lookup(n);
        if (k < 0) {
            return out;
        }
        const detail::DnsNode& node = z.nodes[size_t(k)];
        if (const detail::DnsRrset* s = z.find(node, uint16_t(t))) {
            for (const detail::DnsRdata d : z.rdata_of(*s)) {
                out.push_back(detail::dns_record_of(z.name(node), s->type, s->ttl, d.data(), d.size()));
            }
        }
        return out;
    }

    string dns::zone::to_string() const {
        return detail::dns_zone_text(zone_data(_z));
    }

    expected<dns::zone, io::error> dns::zone::apply(const changes& c) const {
        const detail::ZoneData& z = zone_data(_z);
        detail::DnsZoneRecords records = detail::dns_zone_record_list(z);
        std::string why;
        std::vector<detail::DnsParsedRecord> removed;
        removed.reserve(c.remove.size());
        for (size_t k = 0; k < c.remove.size(); ++k) {
            detail::DnsParsedRecord r;
            if (!detail::dns_record_wire(c.remove[k], z.origin, r.owner, r.rdata, why)) {
                return unexpected(detail::zone_error("apply", "remove " + std::to_string(k) + ": " + why));
            }
            r.type = uint16_t(c.remove[k].type);
            removed.push_back(std::move(r));
        }
        if (size_t k = detail::dns_remove_records(records, removed); k < removed.size()) {
            return unexpected(detail::zone_error("apply", "remove " + std::to_string(k) + ": no such record " + std::string(c.remove[k].to_string().as_string_view())));
        }
        bool soa_added = false;
        detail::DnsName owner;
        detail::DnsBytes rdata;
        for (size_t k = 0; k < c.add.size(); ++k) {
            if (!detail::dns_record_wire(c.add[k], z.origin, owner, rdata, why)) {
                return unexpected(detail::zone_error("apply", "add " + std::to_string(k) + ": " + why));
            }
            const uint16_t type = uint16_t(c.add[k].type);
            if (type == detail::dns_type::soa) {
                soa_added = true;
                std::erase_if(records.list, [](const detail::DnsZoneRecord& x) { return x.type == detail::dns_type::soa; });   // the new SOA replaces the old
            }
            if (!records.add(owner, type, c.add[k].ttl, rdata, k, why)) {
                return unexpected(detail::zone_error("apply", "add " + std::to_string(k) + ": " + why));
            }
        }
        // the serial: the one given, else the current plus one, into the SOA
        // (an SOA added keeps its own unless a serial is given)
        uint32_t serial = c.serial ? c.serial : z.serial + 1;
        bool has_soa = false;
        for (const auto& r : records.list) {
            if (r.type == detail::dns_type::soa && r.data_size >= 20) {
                has_soa = true;
                if (!soa_added || c.serial) {
                    uint8_t* p = records.data_of(r) + r.data_size - 20;
                    p[0] = uint8_t(serial >> 24);
                    p[1] = uint8_t(serial >> 16);
                    p[2] = uint8_t(serial >> 8);
                    p[3] = uint8_t(serial);
                }
            }
        }
        if (!has_soa) {
            return unexpected(detail::zone_error("apply", "the SOA removed and none added"));
        }
        tracked_ptr<detail::ZoneData> next = make_tracked<detail::ZoneData>();
        if (!detail::dns_build_zone(z.origin, std::move(records), *next, why, true)) {
            return unexpected(detail::zone_error("apply", why));
        }
        return detail::ZoneAccess::make(next);
    }
}
