//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/time/zone.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/hash_bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/time/date.h>
#include <sgcl/time/detail/posix_rule.h>
#include <sgcl/time/detail/tzif.h>
#include <sgcl/time/error.h>
#include <sgcl/time/zone.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/detail/sip_hash.h>   // SipHash-2-4, the primitive (core: time is below hash)
#include <sgcl/core/detail/text_checks.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/root_ptr.h>
#include <src/time/detail/files.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#if defined(_WIN32)
#include <src/time/detail/win_zone.h>
#endif

namespace sgcl::inline v1::time {
    namespace detail {
        // Where the systems keep the database: Linux and macOS (whose
        // /usr/share/zoneinfo is a link to the second), then Solaris and
        // the rarer places Go also looks in. SGCL_TIME_NO_SYSTEM_ZONEINFO,
        // a switch of the library's build: the tests of a system with none
        // (the library read alone: DESIGN 573)
#if defined(SGCL_TIME_NO_SYSTEM_ZONEINFO)
        constexpr const char* ZoneDirectories[] = {
            "/nonexistent/sgcl-zoneinfo/",
        };
#else
        constexpr const char* ZoneDirectories[] = {
            "/usr/share/zoneinfo/",
            "/var/db/timezone/zoneinfo/",
            "/usr/share/lib/zoneinfo/",
            "/usr/lib/locale/TZ/",
            "/etc/zoneinfo/",
        };
#endif

        auto ZoneData::rule_next(int64_t t) const noexcept -> optional<int64_t> {
            if (!rule.has_dst) {
                return nullopt;
            }
            int64_t y = year_of(t, rule.std_offset);
            int64_t best = INT64_MAX;
            for (int64_t k = y - 1; k <= y + 2; ++k) {
                PosixYear c = posix_changes(rule, k);
                for (int64_t e : {c.start, c.end}) {
                    if (e > t && e < best && rule_dst(e - 1) != rule_dst(e)) {
                        best = e;
                    }
                }
            }
            return best == INT64_MAX ? nullopt : optional<int64_t>(best);
        }

        auto ZoneData::rule_previous(int64_t t) const noexcept -> optional<int64_t> {
            if (!rule.has_dst) {
                return nullopt;
            }
            int64_t y = year_of(t, rule.std_offset);
            int64_t best = INT64_MIN;
            for (int64_t k = y - 2; k <= y + 1; ++k) {
                PosixYear c = posix_changes(rule, k);
                for (int64_t e : {c.start, c.end}) {
                    if (e < t && e > best && rule_dst(e - 1) != rule_dst(e)) {
                        best = e;
                    }
                }
            }
            return best == INT64_MIN ? nullopt : optional<int64_t>(best);
        }

        auto ZoneData::next_change(int64_t t) const noexcept -> optional<int64_t> {
            size_t n = at.size();
            const int64_t* first = at.data();
            if (n == 0 || (rule_everywhere && t < at[0])) {
                if (has_rule) {
                    auto r = rule_next(t);
                    if (r && (n == 0 || *r < at[0])) {
                        return r;
                    }
                }
                if (n == 0) {
                    return nullopt;
                }
            }
            size_t j = size_t(std::upper_bound(first, first + n, t) - first);
            if (j < n) {
                return at[j];
            }
            return has_rule ? rule_next(t) : nullopt;
        }

        auto ZoneData::previous_change(int64_t t) const noexcept -> optional<int64_t> {
            size_t n = at.size();
            const int64_t* first = at.data();
            if (n != 0 && has_rule && t > at[n - 1]) {
                auto r = rule_previous(t);
                if (r && *r > at[n - 1]) {
                    return r;
                }
                return at[n - 1];
            }
            size_t j = size_t(std::lower_bound(first, first + n, t) - first);
            if (j > 0) {
                return at[j - 1];
            }
            if (has_rule && (n == 0 || rule_everywhere)) {
                return rule_previous(t);
            }
            return nullopt;
        }

        uint16_t find_or_add_type(vector<ZoneType>& types, int32_t offset, bool dst, std::string_view abbreviation) noexcept {
            for (size_t i = 0; i < types.size(); ++i) {
                if (types[i].offset == offset && types[i].dst == dst && std::string_view(types[i].abbreviation) == abbreviation) {
                    return uint16_t(i);
                }
            }
            types.push_back(ZoneType{offset, dst, string(abbreviation)});
            return uint16_t(types.size() - 1);
        }

        tracked_ptr<ZoneData> build_zone(const string& name, const TzifData& file, const optional<PosixRule>& rule) noexcept {
            auto z = make_tracked<ZoneData>();
            z->name = name;
            // room for the file's entries and two changes a year of a rule
            // from 1970 (the year of most files' last transition or after)
            size_t room = file.at.size() + (rule && rule->has_dst ? size_t(2 * (ExpandedUntil - 1970 + 1)) : 1);
            z->at.reserve(room);
            z->type_of.reserve(room);
            z->types.reserve(file.types.size() + 2);
            for (auto& t : file.types) {
                z->types.push_back(ZoneType{t.offset, t.dst, string(t.abbreviation)});
            }
            uint16_t current = 0;
            for (size_t i = 0; i < file.at.size(); ++i) {
                uint16_t type = file.type_of[i];
                if (same_type(z->types[type], z->types[current])) {
                    continue;
                }
                z->at.push_back(file.at[i]);
                z->type_of.push_back(type);
                current = type;
            }
            if (!rule) {
                return z;
            }
            z->has_rule = true;
            z->rule_everywhere = file.at.empty();
            ZoneRule& r = z->rule;
            r.std_offset = rule->std_offset;
            r.dst_offset = rule->dst_offset;
            r.has_dst = rule->has_dst;
            r.start = rule->start;
            r.end = rule->end;
            r.start_time = rule->start_time;
            r.end_time = rule->end_time;
            r.std_type = find_or_add_type(z->types, rule->std_offset, false, rule->std_name);
            r.dst_type = rule->has_dst ? find_or_add_type(z->types, rule->dst_offset, true, rule->dst_name) : r.std_type;
            // RFC 9636: the rule gives the time from the file's last
            // transition on — the last of the file, not of the entries kept
            // — and where the file disagrees with it there, the rule wins
            bool from_file = !file.at.empty();
            int64_t last = from_file ? file.at.back() : INT64_MIN;
            if (from_file) {
                uint16_t there = z->rule_type(last);
                if (!z->at.empty() && z->at.back() == last) {
                    z->type_of.back() = there;
                    uint16_t before = z->at.size() > 1 ? z->type_of[z->at.size() - 2] : 0;
                    if (same_type(z->types[before], z->types[there])) {
                        z->at.pop_back();
                        z->type_of.pop_back();
                    }
                } else if (!same_type(z->types[there], z->types[current])) {
                    z->at.push_back(last);
                    z->type_of.push_back(there);
                }
                current = there;
            }
            if (!rule->has_dst) {
                return z;
            }
            // The rule's changes appended, from the year of the file's last
            // transition (or from 1900 for a zone of a rule alone, whose
            // time before then the rule still gives) through 2100; a last
            // transition before 1676 (a file from anywhere: -2^59, the start
            // of 64 bits) starts them in 1676, not billions of years back
            int64_t from = from_file ? std::max(year_of(last, r.std_offset), ExpandedFrom) : 1900;
            if (!from_file) {
                // Before the first entry the rule answers (rule_everywhere),
                // so the first entry is the first change of the rule
                current = z->rule_type(days_from_civil(from, 1) * 86400 - r.std_offset);
            }
            if (from > ExpandedUntil) {
                return z;   // a file from anywhere whose transitions go on past 2100: nothing to add
            }
            // The changes of every year the walk asks about, worked out
            // once: from the year before the first to the one after the last
            std::array<PosixYear, size_t(ExpandedUntil - ExpandedFrom + 4)> all;   // from is ExpandedFrom or later
            PosixYear* years = all.data();
            size_t count = size_t(ExpandedUntil + 1 - (from - 1) + 1);
            // In order — each year's two changes apart and all of them
            // after the year before's — the time a change goes to is the
            // change's own (daylight saving time at the start, standard at
            // the end): the latest change at or before it is itself, which
            // is what rule_dst finds. Otherwise (daylight saving time all
            // year, a change across New Year) rule_dst is asked.
            int64_t jan1 = days_from_civil(from - 1, 1);
            bool ordered = true;
            for (size_t k = 0; k < count; ++k) {
                int64_t y = from - 1 + int64_t(k);
                years[k] = posix_changes(z->rule, y, jan1);
                jan1 += posix_leap(y) ? 366 : 365;
                const PosixYear& c = years[k];
                ordered &= c.start != c.end && (k == 0 || std::min(c.start, c.end) > std::max(years[k - 1].start, years[k - 1].end));
            }
            auto changes = [&](int64_t k) noexcept {
                return k >= from - 1 && k <= ExpandedUntil + 1 ? years[size_t(k - (from - 1))] : posix_changes(r, k);
            };
            for (int64_t y = from; y <= ExpandedUntil; ++y) {
                PosixYear c = years[size_t(y - (from - 1))];
                int64_t first = std::min(c.start, c.end);
                int64_t second = std::max(c.start, c.end);
                for (int64_t e : {first, second}) {
                    if (e <= last) {
                        continue;
                    }
                    bool dst = ordered ? e == c.start : ZoneData::rule_dst(e, year_of(e, r.std_offset), changes);
                    uint16_t type = dst ? r.dst_type : r.std_type;
                    if (same_type(z->types[type], z->types[current])) {
                        continue;
                    }
                    z->at.push_back(e);
                    z->type_of.push_back(type);
                    current = type;
                    last = e;
                }
            }
            return z;
        }

        string offset_text(int32_t offset) noexcept {
            char text[16];
            size_t n = 0;
            text[n++] = offset < 0 ? '-' : '+';
            int32_t a = offset < 0 ? -offset : offset;
            auto two = [&](int v) {
                text[n++] = char('0' + v / 10);
                text[n++] = char('0' + v % 10);
            };
            two(a / 3600);
            text[n++] = ':';
            two(a / 60 % 60);
            if (a % 60) {
                text[n++] = ':';
                two(a % 60);
            }
            return string(text, n);
        }

        tracked_ptr<ZoneData> make_fixed_zone(int32_t offset, const string& name) noexcept {
            auto d = make_tracked<ZoneData>();
            d->fixed = true;
            d->fixed_offset = offset;
            d->name = name;
            d->types.push_back(ZoneType{offset, false, name});
            return d;
        }

        ZoneRegistry& registry() noexcept {
            // A root_ptr, as stencil's table of functions: the registry
            // holds tracked pointers and lives as long as the program does.
            // Never destroyed: a zone held by a static of the program, or
            // used from an atexit handler, points into it after every
            // destructor of statics has run
            static root_ptr<ZoneRegistry>* r = [] {
                auto* p = new root_ptr<ZoneRegistry>(make_tracked<ZoneRegistry>());
                for (int i = 0; i < 193; ++i) {
                    int32_t offset = (i - 96) * 900;
                    (*p)->quarters[size_t(i)] = make_fixed_zone(offset, i == 96 ? string("UTC") : offset_text(offset));   // offset 0 is UTC's own data
                }
                return p;
            }();
            return **r;
        }

        const std::array<const ZoneData*, 193>& quarter_zones() noexcept {
            static const std::array<const ZoneData*, 193> quarters = [] {
                std::array<const ZoneData*, 193> t{};
                auto& r = registry();
                for (size_t i = 0; i < t.size(); ++i) {
                    t[i] = r.quarters[i].get();
                }
                return t;
            }();
            return quarters;
        }

        const ZoneData& fixed_zone(int32_t seconds) noexcept {
            if (seconds % 900 == 0) {
                return *quarter_zones()[size_t(seconds / 900 + 96)];
            }
            auto& r = registry();
            auto found = r.by_offset.find(seconds);
            if (found != r.by_offset.end()) {
                return *found->second.get();
            }
            auto [it, inserted] = r.by_offset.try_emplace(seconds, make_fixed_zone(seconds, offset_text(seconds)));
            return *it->second.get();
        }

        std::atomic<const EmbeddedZones*>& embedded_zones() noexcept {
            static std::atomic<const EmbeddedZones*> zones{nullptr};
            return zones;
        }

        bool zone_name_ok(std::string_view name) noexcept {
            if (name.empty() || name.size() > 255 || name[0] == '/' || name[0] == '.' || name.back() == '/') {
                return false;
            }
            // One name for one zone: no empty part and no "." part, which
            // would read the same file under another name
            if (name.find("//") != std::string_view::npos || name.find("/./") != std::string_view::npos
                || name.find("/.") != std::string_view::npos) {
                return false;
            }
            // The copy of the database that counts leap seconds in its
            // times is not POSIX time, which a datetime is
            if (name.substr(0, 6) == "right/") {
                return false;
            }
            for (size_t i = 0; i < name.size(); ++i) {
                char c = name[i];
                bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')
                       || c == '/' || c == '_' || c == '-' || c == '+' || c == '.';
                if (!ok || (c == '.' && i + 1 < name.size() && name[i + 1] == '.')) {
                    return false;
                }
            }
            return true;
        }

        // The names of the system's database as its files spell them,
        // sorted: the files under the first of ZoneDirectories that is a
        // directory (posix/ and right/ left out), listed once for the
        // program. zone::load opens and keeps only a name found here, so
        // the registry holds at most these; available() is the ones of
        // them that are TZif files
        struct DatabaseNames {
            bool system = false;          // a directory of the database was found
            std::string dir;              // that directory, with its trailing '/'
            std::vector<std::string> names;
        };

        const DatabaseNames& database_names() noexcept {
            // Never destroyed, as the registry: a zone loaded from an
            // atexit handler still looks its name up here
            static const DatabaseNames* names = [] {
                auto* d = new DatabaseNames();
                for (const char* dir : ZoneDirectories) {
                    error_code ec;
                    if (!std::filesystem::is_directory(dir, ec)) {
                        continue;
                    }
                    d->system = true;
                    for (auto& n : files_under(dir, {"posix", "right"})) {
                        if (zone_name_ok(n)) {
                            d->names.push_back(std::move(n));
                        }
                    }
                    std::sort(d->names.begin(), d->names.end());
                    d->dir = dir;
                    break;
                }
                return d;
            }();
            return *names;
        }

        size_t database_size() noexcept {
            return database_names().names.size();
        }

        bool in_database(std::string_view name) noexcept {
            const auto& n = database_names().names;
            return std::binary_search(n.begin(), n.end(), name, [](std::string_view a, std::string_view b) {
                return a < b;
            });
        }

        // "<before>"<name, escaped>"<after>": a name from outside goes into
        // a message through escape_controls (RULES §4 "Errors")
        string quoted_message(std::string_view before, std::string_view name, std::string_view after) {
            std::string s(before);
            s += '"';
            sgcl::detail::append_escaped_controls(s, name);
            s += '"';
            s.append(after);
            return string(s);
        }

        expected<tracked_ptr<ZoneData>, error> zone_from_bytes(span<const byte> bytes, const string& name) noexcept {
            auto file = read_tzif(bytes);
            if (!file) {
                return unexpected(file.error());
            }
            optional<PosixRule> rule;
            if (!file->footer.empty()) {
                auto r = read_posix(file->footer);
                if (!r) {
                    // The offset of the footer's character in the file
                    size_t at = bytes.size() - 1 - file->footer.size() + r.error().offset();
                    return unexpected(error(string("TZif: the footer is not a POSIX TZ string: " + std::string(r.error().message())), at));
                }
                rule = std::move(*r);
            }
            return build_zone(name, *file, rule);
        }

        expected<tracked_ptr<ZoneData>, error> zone_from_rule(const string& text) noexcept {
            auto r = read_posix(std::string_view(text));
            if (!r) {
                return unexpected(r.error());
            }
            TzifData file;
            file.version = 3;
            file.types.push_back(TzifType{r->std_offset, false, r->std_name});
            return build_zone(text, file, *r);
        }

        void sweep_dead(ZoneRegistry& r) noexcept {
            for (auto it = r.by_content.begin(); it != r.by_content.end();) {
                if (it->second.expired()) {
                    it = r.by_content.erase(it);
                } else {
                    ++it;
                }
            }
        }

        optional<zone> zone_from_tz(const string& tz) noexcept {
            std::string_view v(tz);
            if (v.empty()) {
                return zone::utc();
            }
            std::string_view name = v[0] == ':' ? v.substr(1) : v;
            if (!name.empty() && name[0] == '/') {
                auto bytes = read_small_file(std::string(name));
                if (bytes.error) {
                    return nullopt;
                }
                string zone_name("Local");
                if (size_t k = name.rfind("zoneinfo/"); k != std::string_view::npos && zone_name_ok(name.substr(k + 9))) {
                    zone_name = string(name.substr(k + 9));
                }
                auto z = zone::from_tzif(bytes_of(bytes.bytes), zone_name);
                return z ? optional<zone>(*z) : nullopt;
            }
            if (auto z = zone::load(string(name))) {
                return *z;
            }
            if (auto z = zone::from_posix(string(v))) {
                return *z;
            }
            return nullopt;
        }

        optional<zone> zone_from_localtime(const std::string& path) noexcept {
            if (auto target = link_target(path)) {
                std::string_view t(*target);
                if (size_t k = t.rfind("zoneinfo/"); k != std::string_view::npos) {
                    if (auto z = zone::load(string(t.substr(k + 9)))) {
                        return *z;
                    }
                }
            }
            auto bytes = read_small_file(path);
            if (bytes.error) {
                return nullopt;
            }
            auto z = zone::from_tzif(bytes_of(bytes.bytes), string("Local"));
            return z ? optional<zone>(*z) : nullopt;
        }
    }

    expected<zone, error> zone::load(const string& name) noexcept {
        std::string_view v(name);
        if (v == "UTC") {
            return zone::utc();
        }
        if (!detail::zone_name_ok(v)) {
            return unexpected(error(detail::quoted_message("not a name of a time zone: ", v, "")));
        }
        // Found in the registry, it was admitted before; else only a name
        // the database spells so is opened and kept: on a file system that
        // ignores case "europe/warsaw" would open Warsaw's file and become
        // a zone of its own, one for every spelling (DESIGN 1015)
        return detail::intern_zone(detail::registry().by_name, name, [&]() noexcept -> expected<tracked_ptr<detail::ZoneData>, error> {
            // The database is the one directory the names were listed from
            // (DESIGN 1015): a file gone since the listing falls to the
            // built-in database, as a name it never held does
            if (detail::in_database(v)) {
                auto bytes = detail::read_small_file(detail::database_names().dir + std::string(v));
                if (bytes.error && bytes.error != ENOENT && bytes.error != ENOTDIR) {
                    return unexpected(error(detail::quoted_message("time zone ", v, ": " + detail::error_text(bytes.error))));
                }
                if (!bytes.error) {
                    auto z = detail::zone_from_bytes(detail::bytes_of(bytes.bytes), name);
                    if (!z) {
                        return unexpected(error(detail::quoted_message("time zone ", v, ": " + std::string(z.error().message())), z.error().offset()));
                    }
                    return *z;
                }
            }
            if (const detail::EmbeddedZones* built_in = detail::embedded_zones().load(std::memory_order_acquire)) {
                return built_in->load(name);   // its own table, by the exact name
            }
            return unexpected(error(detail::quoted_message("unknown time zone ", v, "")));
        });
    }

    expected<zone, error> zone::from_tzif(span<const byte> data, const string& name) noexcept {
        // the name and the bytes each with its length before it: a name
        // holding a NUL does not make the key of another name and other
        // bytes (the zone of those then handed back for these). The bytes
        // as their size and a 128-bit digest under the process's secret
        // keys (SipHash-2-4, a PRF, twice), not the bytes themselves: the
        // registry kept every live zone's file again in its key (4.9 KB a
        // zone of a 4 KB file); a file made to collide with another needs
        // the keys
        const auto* p = reinterpret_cast<const unsigned char*>(data.data());
        const auto& k = sgcl::detail::hash_key().k;
        const uint64_t digest[3] = {uint64_t(data.size()), sgcl::detail::siphash(p, data.size(), k[0], k[1]), sgcl::detail::siphash(p, data.size(), k[2], k[3])};
        std::string key = sgcl::detail::compose_key({"T", name.as_string_view(), std::string_view(reinterpret_cast<const char*>(digest), sizeof digest)});
        return detail::intern_foreign(string(key), [&]() noexcept {
            return detail::zone_from_bytes(data, name);
        });
    }

    namespace detail {
        const ZoneData& local_data() noexcept {
            static const ZoneData* d = [] {
                zone z = find_local();
                const ZoneData& data = ZoneAccess::data(z);
                registry().local = tracked_ptr<ZoneData>(const_cast<ZoneData*>(&data));   // held for the program: it may have come from a TZ string or a file
                return &data;
            }();
            return *d;
        }
    }

    vector<string> zone::available() noexcept {
        if (const auto& d = detail::database_names(); d.system) {
            // The files that start with "TZif" are zones; the tables and
            // the copies of the whole database for other uses (posix/,
            // right/, left out of the names) are not
            vector<string> out;
            for (const auto& n : d.names) {
                std::string_view base(n);
                base = base.substr(base.rfind('/') == std::string_view::npos ? 0 : base.rfind('/') + 1);
                if (base == "posixrules" || base == "localtime") {
                    continue;
                }
                if (detail::starts_with(d.dir + n, "TZif")) {
                    out.push_back(string(n));
                }
            }
            return out;
        }
        if (const detail::EmbeddedZones* built_in = detail::embedded_zones().load(std::memory_order_acquire)) {
            std::vector<std::string> names = built_in->names();
            vector<string> out;
            out.reserve(names.size());
            for (auto& n : names) {
                out.push_back(string(n));
            }
            return out;
        }
        return {};
    }
}

namespace sgcl::inline v1::time::detail {
    zone find_local() noexcept {
        if (const char* tz = std::getenv("TZ")) {
            if (auto z = zone_from_tz(string(tz))) {
                return *z;
            }
            return zone::utc();
        }
#if defined(_WIN32)
        // Windows: the registry's zone by its name in the database
        // (built in with sgcl/time/tzdata.h), else this year's rule
        win::LocalZone w;
        if (win::local_zone(w)) {
            std::string_view iana = iana_of_windows(w.key);
            if (!iana.empty()) {
                if (auto z = zone::load(string(iana))) {
                    return *z;
                }
            }
            if (auto z = zone::from_posix(string(w.rule))) {
                return *z;
            }
        }
        return zone::utc();
#else
        if (auto z = zone_from_localtime("/etc/localtime")) {
            return *z;
        }
        return zone::utc();
#endif
    }
}

namespace sgcl::inline v1::time {
    expected<zone, error> zone::from_posix(const string& rule) noexcept {
        return detail::intern_foreign(string("P" + std::string(rule)), [&]() noexcept {
            return detail::zone_from_rule(rule);
        });
    }
}
