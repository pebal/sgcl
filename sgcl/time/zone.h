//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/concurrent/map.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/time/detail/posix_rule.h>
#include <sgcl/time/detail/tzif.h>
#include <sgcl/time/error.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdlib>
#include <cstdint>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace sgcl::inline v1::time {
    class datetime;
    class zone;

    namespace detail {
        using namespace sgcl::detail;

        struct ZoneAccess;

        // A local time type of a zone: the offset from UTC in seconds
        // east, whether it is daylight saving time, the abbreviation
        struct ZoneType {
            int32_t offset = 0;
            bool dst = false;
            string abbreviation;
        };

        // The part of a POSIX TZ rule the lookups need, the names turned
        // into two types of the zone
        struct ZoneRule {
            int32_t std_offset = 0;
            int32_t dst_offset = 0;
            bool has_dst = false;
            PosixDate start, end;
            int32_t start_time = 0;
            int32_t end_time = 0;
            uint16_t std_type = 0;
            uint16_t dst_type = 0;
        };

        // What a zone is made of, built once and never changed. A managed
        // object that the registry below holds for the rest of the
        // program, so that a zone may point at it with a raw pointer and a
        // datetime stays a value of sixteen bytes that any memory may
        // hold, as std::chrono::tzdb hands out a const time_zone*.
        //
        // The table is the file's transitions with those that change
        // nothing dropped (every entry left changes the offset, the flag
        // of daylight saving time or the abbreviation), and then the
        // changes of the POSIX rule through the year 2100 appended to it,
        // so that every time up to then is a binary search; a later time
        // asks the rule, which is what the rule is there for.
        // The tag of the private constructors of zone and datetime that
        // the library makes them with (ZoneAccess::make, make_datetime)
        struct MadeInPlace {};

        struct ZoneData {
            bool fixed = false;             // a fixed offset: fixed_offset and nothing else
            int32_t fixed_offset = 0;
            string name;
            vector<int64_t> at;             // seconds since 1970 UTC, ascending
            vector<uint16_t> type_of;       // the type each entry goes to
            vector<ZoneType> types;        // type 0 is the time before the first entry
            bool has_rule = false;          // the rule governs after the last entry
            bool rule_everywhere = false;   // and before the first too: a zone of a rule alone
            ZoneRule rule;

            // Whether the rule has daylight saving time at t
            SGCL_INLINE_HOT bool rule_dst(int64_t t) const noexcept {
                return rule_dst(t, year_of(t, rule.std_offset), [this](int64_t k) noexcept { return posix_changes(rule, k); });
            }

            // The same, t in the year y, with the changes of a year from
            // changes(k) (build_zone's are worked out once a year)
            template<class Changes>
            static bool rule_dst(int64_t t, int64_t y, const Changes& changes) noexcept {
                // The changes of the year before, this one and the next,
                // in order; the last at or before t says which time it is
                // (the year before settles one early in January in the
                // south, where the time is still the summer's)
                bool dst = false;
                int64_t best = INT64_MIN;
                for (int64_t k = y - 1; k <= y + 1; ++k) {
                    PosixYear c = changes(k);
                    // Of two changes at the same moment the later of the
                    // year's order wins: the end of one year and the start
                    // of the next, both at New Year in a zone of daylight
                    // saving time all year, leave it on
                    int64_t first = std::min(c.start, c.end);
                    int64_t second = std::max(c.start, c.end);
                    bool first_dst = c.start <= c.end;
                    if (first <= t && first >= best) {
                        best = first;
                        dst = first_dst;
                    }
                    if (second <= t && second >= best) {
                        best = second;
                        dst = !first_dst;
                    }
                }
                return dst;
            }

            SGCL_INLINE_HOT uint16_t rule_type(int64_t t) const noexcept {
                if (!rule.has_dst) {
                    return rule.std_type;
                }
                return rule_dst(t) ? rule.dst_type : rule.std_type;
            }

            // The type in force at t (seconds since 1970 UTC)
            uint16_t type_at(int64_t t) const noexcept {
                size_t n = at.size();
                if (n == 0 || t < at[0]) {
                    return (rule_everywhere || (n == 0 && has_rule)) ? rule_type(t) : 0;
                }
                const int64_t* first = at.data();
                size_t i = size_t(std::upper_bound(first, first + n, t) - first) - 1;
                if (i == n - 1 && has_rule) {
                    return rule_type(t);
                }
                return type_of[i];
            }

            // The rule's changes after t, or before it, that change
            // something (the end of one year of daylight saving time all
            // year and the start of the next are not one), looked for
            // over a few years at most
            SGCL_API optional<int64_t> rule_next(int64_t t) const noexcept;

            SGCL_API optional<int64_t> rule_previous(int64_t t) const noexcept;

            // The first change after t
            SGCL_API optional<int64_t> next_change(int64_t t) const noexcept;

            // The last change before t
            SGCL_API optional<int64_t> previous_change(int64_t t) const noexcept;
        };

        // The years the table carries the rule over: from the year before
        // the first a datetime holds (1677; no time before it is asked of a
        // zone but to be saturated at the range's start), through 2100
        inline constexpr int64_t ExpandedFrom = 1676;
        inline constexpr int64_t ExpandedUntil = 2100;

        SGCL_API uint16_t find_or_add_type(vector<ZoneType>& types, int32_t offset, bool dst, std::string_view abbreviation) noexcept;

        SGCL_INLINE_HOT bool same_type(const ZoneType& a, const ZoneType& b) noexcept {
            return a.offset == b.offset && a.dst == b.dst && a.abbreviation == b.abbreviation;
        }

        // The zone built from what a file or a rule gave: the entries that
        // change nothing dropped, the rule's changes appended to 2100
        SGCL_API tracked_ptr<ZoneData> build_zone(const string& name, const TzifData& file, const optional<PosixRule>& rule) noexcept;
    }

    namespace detail {
        // The zones of the program. Held for the rest of it: the ones of
        // the database by name, a name kept only as the database spells it
        // (at most its names), and the fixed offsets (the whole seconds of
        // less than a day either way, 172 799; a text reaches every one, an
        // iCalendar UTC-OFFSET carrying seconds: about 48 MB at 284 B a
        // zone if all are made) — finitely many of both — and the local
        // zone. Not held: a zone made from
        // bytes or a TZ string that came from anywhere (from_tzif,
        // from_posix), which lives while a zone or a datetime has it and
        // is found again by what it was made of while it does (the same
        // bytes under the same name are the same zone); its entry dies
        // with it and is swept, so input from outside does not grow this.
        struct ZoneRegistry {
            concurrent::map<string, tracked_ptr<ZoneData>> by_name;
            concurrent::map<string, weak_ptr<ZoneData>> by_content;
            std::atomic<size_t> content_inserts{0};        // since the last sweep of by_content
            std::atomic<bool> sweeping{false};
            array<tracked_ptr<ZoneData>, 193> quarters;   // the offsets of whole quarters of an hour, -24h to +24h
            concurrent::map<int32_t, tracked_ptr<ZoneData>> by_offset;
            tracked_ptr<ZoneData> local;                  // the local zone's data, whatever it was made from
        };

        // The text of an offset: "+05:30", "-03:30", "+05:30:15"
        SGCL_API string offset_text(int32_t offset) noexcept;

        // A fixed offset as a zone of one type and no changes: every
        // lookup takes the same road as for any zone (type_at is 0 at once)
        SGCL_API tracked_ptr<ZoneData> make_fixed_zone(int32_t offset, const string& name) noexcept;

        SGCL_API ZoneRegistry& registry() noexcept;

        // The registry's zones of whole quarters of an hour as plain
        // pointers, taken once (the registry holds them for the program)
        SGCL_API const std::array<const ZoneData*, 193>& quarter_zones() noexcept;

        // UTC's data: a fixed offset of 0 named "UTC", so that every lookup
        // has an object to refer to
        SGCL_INLINE_HOT const ZoneData& utc_data() noexcept {
            return *quarter_zones()[96];
        }

        // The data of a fixed offset: one object per offset, for the
        // program's life (finitely many: the whole seconds of less than a
        // day either way, 172 799, a text's offset included)
        SGCL_API const ZoneData& fixed_zone(int32_t seconds) noexcept;

        // The database built into the program, when it includes
        // sgcl/time/tzdata.h (Go's time/tzdata): its header registers it
        // here, an inline variable's initialization storing the pointer,
        // and zone::load and zone::available turn to it when the system
        // has no database (Windows, a container with no /usr/share/zoneinfo)
        struct EmbeddedZones {
            expected<tracked_ptr<ZoneData>, error> (*load)(const string& name) noexcept;
            std::vector<std::string> (*names)() noexcept;
        };

        SGCL_API std::atomic<const EmbeddedZones*>& embedded_zones() noexcept;

        // A name of the database, and not a path out of it: no "..", no
        // leading slash, nothing that is not a character of a name there
        SGCL_API bool zone_name_ok(std::string_view name) noexcept;

        // How many names of the system's database zone::load admits (it
        // keeps a name only as the database spells it): the bound of the
        // registry's names, for the tests
        SGCL_API size_t database_size() noexcept;

        SGCL_INLINE_HOT span<const byte> bytes_of(const std::string& s) noexcept {
            return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
        }

        // A zone of the database from its bytes: the file read, the
        // footer read as a rule
        SGCL_API expected<tracked_ptr<ZoneData>, error> zone_from_bytes(span<const byte> bytes, const string& name) noexcept;

        SGCL_API expected<tracked_ptr<ZoneData>, error> zone_from_rule(const string& text) noexcept;
    }

    // A time zone: the rules that give the offset from UTC of a place's
    // clock at every moment, with the abbreviation and whether it is
    // daylight saving time. UTC, a fixed offset, a zone of the system's
    // tz database ("Europe/Warsaw"), one read from the bytes of a TZif
    // file of any origin, or one from a POSIX TZ string.
    //
    // A value of one word, copied freely and kept anywhere: UTC is the
    // word itself, null, nothing allocated; a fixed offset and any other
    // zone point at data that the library keeps for the rest of the
    // program (a fixed offset's in a registry, made once per offset),
    // read once — the second load of a name reads nothing. Two zones are
    // equal when they are the same zone: the same name read from the same
    // place, the same offset. Nothing here waits once a zone is loaded.
    class zone {
    public:
        // UTC
        zone() noexcept = default;

        SGCL_INLINE_HOT static zone utc() noexcept {
            return zone();
        }

        // A zone that is always `offset` east of UTC, named for it
        // ("+05:30"); whole seconds, less than a day. zone::fixed(0) is UTC
        SGCL_INLINE_HOT static zone fixed(duration offset) {
            int64_t seconds = offset.nanoseconds() / 1000000000;
            if (seconds <= -86400 || seconds >= 86400) {
                throw invalid_argument("sgcl::time::zone::fixed: an offset of a day or more");
            }
            if (seconds == 0) {
                return zone();
            }
            return zone(detail::MadeInPlace(), detail::fixed_zone(int32_t(seconds)));
        }

        // A zone of the system's database by its name: "Europe/Warsaw",
        // "America/New_York", "UTC". Read from the system's database the
        // first time, from memory every time after: the database is the
        // first directory found of /usr/share/zoneinfo and the other places
        // systems keep it, for loading and listing alike: a name only a
        // later one holds is not read. A name is the database's spelling:
        // one that the database does not hold as it is written
        // ("europe/warsaw" for "Europe/Warsaw", also where the file system
        // ignores case) is unknown. An unknown name, a name that is not
        // one ("../x"), or a file that is not a TZif file is an error
        SGCL_API static expected<zone, error> load(const string& name) noexcept;

        // The zone a name written in the program names: load's zone, or
        // bad_expected_access<time::error> with load's message, as
        // std::chrono::locate_zone throws for a name it does not know. A
        // name that comes from outside (a setting, the user) is loaded;
        // one the program itself wrote is constructed (DESIGN 234)
        SGCL_INLINE_HOT explicit zone(const string& name)
        : zone(load(name).value()) {
        }

        // A zone from the bytes of a TZif file (RFC 9636, versions 1 to
        // 4), which may come from anywhere: a database of one's own, the
        // network. The same bytes under the same name give the same zone
        SGCL_API static expected<zone, error> from_tzif(span<const byte> data, const string& name) noexcept;

        // A zone from a POSIX TZ string alone: "CET-1CEST,M3.5.0,M10.5.0/3";
        // named by it
        SGCL_API static expected<zone, error> from_posix(const string& rule) noexcept;

        // The zone of this computer: the TZ variable of the environment
        // (":Europe/Warsaw", "Europe/Warsaw", a path to a TZif file, or a
        // POSIX TZ string; empty means UTC), else the zone /etc/localtime
        // is, else UTC. Settled once, the first time it is asked for
        static zone local() noexcept;

        // The names of the zones of the system's database, sorted; the
        // database's directory is listed once for the program, the names
        // load admits
        SGCL_API static vector<string> available() noexcept;

        // What the zone is at an instant: the offset from UTC (+2h in
        // Warsaw in summer), the abbreviation ("CEST"; for UTC "UTC", for
        // a fixed offset its name), whether it is daylight saving time
        duration offset_at(const datetime& t) const noexcept;
        string abbreviation_at(const datetime& t) const noexcept;
        bool is_dst_at(const datetime& t) const noexcept;

        // The first change of the zone after t and the last before it
        // (strictly: a change at t itself is neither), in this zone; a
        // change is one of the offset, of daylight saving time or of the
        // abbreviation. Nothing for UTC and a fixed offset, and nothing
        // past the last change of a zone that stopped changing
        optional<datetime> next_transition(const datetime& t) const noexcept;
        SGCL_API optional<datetime> previous_transition(const datetime& t) const noexcept;

        // "Europe/Warsaw", "UTC", "+05:30", the TZ string of a zone made
        // from one; a zone read from /etc/localtime that is not a link
        // into the database is "Local"
        string name() const noexcept;

        SGCL_INLINE_HOT friend bool operator==(const zone& a, const zone& b) noexcept {
            const detail::ZoneData* pa = a._ptr.get();   // null and UTC's data are both UTC
            const detail::ZoneData* pb = b._ptr.get();
            return (pa ? pa : &detail::utc_data()) == (pb ? pb : &detail::utc_data());
        }

    private:
        friend struct detail::ZoneAccess;

        // The library's own (ZoneAccess::make): the zone of this data
        SGCL_INLINE_HOT zone(detail::MadeInPlace, const detail::ZoneData& data) noexcept
        : _ptr(&data) {
        }

        // null: UTC (zone() allocates nothing); otherwise the zone's data,
        // a fixed offset's too. Read once by ZoneAccess::data, and the
        // data passed on by reference
        tracked_ptr<const detail::ZoneData> _ptr;
    };

    namespace detail {
        // What the zone is at one moment
        struct ZoneState {
            int32_t offset = 0;
            bool dst = false;
            const string* abbreviation = nullptr;   // null for UTC and a fixed offset
        };

        // The lookups the zone's members and datetime are made of, in
        // seconds since 1970 UTC
        struct ZoneAccess {
            // A zone of this data, and a datetime of an instant in the zone
            // of this data: the constructors that are the library's own
            SGCL_INLINE_HOT static zone make(const ZoneData& d) noexcept {
                return zone(MadeInPlace(), d);
            }

            template<class Datetime>
            SGCL_INLINE_HOT static Datetime make_datetime(int64_t ns, const ZoneData& d) noexcept {
                return Datetime(MadeInPlace(), ns, d);
            }

            // The zone's data, its pointer read once: the public call that
            // holds the zone asks this, and passes the data on by reference
            SGCL_INLINE_HOT static const ZoneData& data(const zone& z) noexcept {
                auto p = sgcl::detail::load_plain(z._ptr);   // a value's own word, which no other thread writes while this one reads it
                return p ? *p : utc_data();
            }

            SGCL_INLINE_HOT static ZoneState state_at(const ZoneData& d, int64_t t) noexcept {
                if (d.fixed) {
                    return {d.fixed_offset, false, nullptr};
                }
                const ZoneType& type = d.types[d.type_at(t)];
                return {type.offset, type.dst, &type.abbreviation};
            }

            SGCL_INLINE_HOT static int32_t offset_at(const ZoneData& d, int64_t t) noexcept {
                return d.fixed ? d.fixed_offset : d.types[d.type_at(t)].offset;
            }

            // The offset asked of the zone itself, its word read once: UTC's
            // is 0 with no data to look at (datetime's fields ask this)
            SGCL_INLINE_HOT static int32_t offset_at(const zone& z, int64_t t) noexcept {
                auto p = sgcl::detail::load_plain(z._ptr);
                return p ? offset_at(*p, t) : 0;
            }

            SGCL_INLINE_HOT static optional<int64_t> next_change(const ZoneData& d, int64_t t) noexcept {
                return d.fixed ? nullopt : d.next_change(t);
            }

            SGCL_INLINE_HOT static optional<int64_t> previous_change(const ZoneData& d, int64_t t) noexcept {
                return d.fixed ? nullopt : d.previous_change(t);
            }

            // The abbreviation of a state of the zone; a fixed offset's and
            // UTC's are their names ("+05:30", "UTC")
            SGCL_INLINE_HOT static string abbreviation(const ZoneData& d, const ZoneState& s) noexcept {
                return s.abbreviation ? *s.abbreviation : d.name;
            }
        };

        // The entries of by_content whose zones are gone, dropped with their
        // keys (the bytes of a file)
        SGCL_API void sweep_dead(ZoneRegistry& r) noexcept;

        // sweep_dead by one thread at a time, once the map has had half as
        // many insertions as it has entries (64 at least): the cost of a
        // sweep spread over the insertions that made the dead entries
        SGCL_INLINE_HOT void sweep_content(ZoneRegistry& r) noexcept {
            size_t n = r.content_inserts.fetch_add(1, std::memory_order_relaxed) + 1;
            if (n < std::max<size_t>(64, r.by_content.size() / 2) || r.sweeping.exchange(true, std::memory_order_acquire)) {
                return;
            }
            r.content_inserts.store(0, std::memory_order_relaxed);
            sweep_dead(r);
            r.sweeping.store(false, std::memory_order_release);
        }

        // The zone made from `key` (the bytes of a file and a name, or a TZ
        // string) while it lives, made by `make` otherwise; two threads
        // that make it at once both keep the one that got in first
        template<class Make>
        expected<zone, error> intern_foreign(const string& key, Make&& make) noexcept(std::is_nothrow_invocable_v<Make&>) {
            auto& r = registry();
            for (;;) {
                auto found = r.by_content.find(key);
                if (found != r.by_content.end()) {
                    if (auto held = found->second.lock()) {
                        return expected<zone, error>(ZoneAccess::make(*held));
                    }
                    r.by_content.erase(found);   // its zone is gone: made again below
                    continue;
                }
                expected<tracked_ptr<ZoneData>, error> made = make();
                if (!made) {
                    return unexpected(made.error());
                }
                auto [it, inserted] = r.by_content.try_emplace(key, weak_ptr<ZoneData>(*made));
                if (inserted) {
                    sweep_content(r);
                    return expected<zone, error>(ZoneAccess::make(**made));
                }
                if (auto held = it->second.lock()) {
                    return expected<zone, error>(ZoneAccess::make(*held));
                }
                r.by_content.erase(it);   // the one that got in first is gone already
            }
        }

        // The zone kept under `key` in `table` for the program, made by
        // `make` if nobody has made it yet; two threads that make it at
        // once both keep the one that got in first
        template<class Make>
        expected<zone, error> intern_zone(concurrent::map<string, tracked_ptr<ZoneData>>& table, const string& key, Make&& make) noexcept(std::is_nothrow_invocable_v<Make&>) {
            auto found = table.find(key);
            if (found != table.end()) {
                return expected<zone, error>(ZoneAccess::make(*found->second.get()));
            }
            expected<tracked_ptr<ZoneData>, error> made = make();
            if (!made) {
                return unexpected(made.error());
            }
            auto [it, inserted] = table.try_emplace(key, *made);
            return expected<zone, error>(ZoneAccess::make(*it->second.get()));
        }

        // The zone a TZ variable names, or nullopt when it names none
        SGCL_API optional<zone> zone_from_tz(const string& tz) noexcept;

        // The zone /etc/localtime is: the one of the database its link
        // points at, or the file's bytes under the name "Local"
        SGCL_API optional<zone> zone_from_localtime(const std::string& path) noexcept;

        SGCL_API zone find_local() noexcept;
    }

    namespace detail {
        // The data of the local zone (null: UTC), settled once; held by
        // the registry
        SGCL_API const ZoneData& local_data() noexcept;
    }

    SGCL_INLINE_HOT zone zone::local() noexcept {
        return zone(detail::MadeInPlace(), detail::local_data());
    }

    SGCL_INLINE_HOT string zone::name() const noexcept {
        return detail::ZoneAccess::data(*this).name;
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
#include <cstddef>
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::time::zone) == 8);
    static_assert(alignof(sgcl::time::zone) == 8);
    static_assert(sizeof(sgcl::time::detail::ZoneType) == 16);
    static_assert(alignof(sgcl::time::detail::ZoneType) == 8);
    static_assert(offsetof(sgcl::time::detail::ZoneType, offset) == 0);
    static_assert(offsetof(sgcl::time::detail::ZoneType, dst) == 4);
    static_assert(offsetof(sgcl::time::detail::ZoneType, abbreviation) == 8);
    static_assert(sizeof(sgcl::time::detail::ZoneRule) == 40);
    static_assert(alignof(sgcl::time::detail::ZoneRule) == 4);
    static_assert(offsetof(sgcl::time::detail::ZoneRule, std_offset) == 0);
    static_assert(offsetof(sgcl::time::detail::ZoneRule, dst_offset) == 4);
    static_assert(offsetof(sgcl::time::detail::ZoneRule, has_dst) == 8);
    static_assert(offsetof(sgcl::time::detail::ZoneRule, start) == 10);
    static_assert(offsetof(sgcl::time::detail::ZoneRule, end) == 18);
    static_assert(offsetof(sgcl::time::detail::ZoneRule, start_time) == 28);
    static_assert(offsetof(sgcl::time::detail::ZoneRule, end_time) == 32);
    static_assert(offsetof(sgcl::time::detail::ZoneRule, std_type) == 36);
    static_assert(offsetof(sgcl::time::detail::ZoneRule, dst_type) == 38);
    static_assert(sizeof(sgcl::time::detail::ZoneData) == 136);
    static_assert(alignof(sgcl::time::detail::ZoneData) == 8);
    static_assert(offsetof(sgcl::time::detail::ZoneData, fixed) == 0);
    static_assert(offsetof(sgcl::time::detail::ZoneData, fixed_offset) == 4);
    static_assert(offsetof(sgcl::time::detail::ZoneData, name) == 8);
    static_assert(offsetof(sgcl::time::detail::ZoneData, at) == 16);
    static_assert(offsetof(sgcl::time::detail::ZoneData, type_of) == 40);
    static_assert(offsetof(sgcl::time::detail::ZoneData, types) == 64);
    static_assert(offsetof(sgcl::time::detail::ZoneData, has_rule) == 88);
    static_assert(offsetof(sgcl::time::detail::ZoneData, rule_everywhere) == 89);
    static_assert(offsetof(sgcl::time::detail::ZoneData, rule) == 92);
}
#pragma GCC diagnostic pop
#endif
// ABI layout end
