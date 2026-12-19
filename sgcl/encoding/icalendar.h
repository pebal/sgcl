//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/family.h>
#include <sgcl/encoding/content_line.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/recurrence.h>
#include <sgcl/encoding/detail/content_reader.h>
#include <sgcl/encoding/family.h>
#include <sgcl/encoding/mixin/file_format.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/detail/work_budget.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/map.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/mixin/text.h>   // detail::array_text
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/time/date.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace sgcl::inline v1::encoding {
    namespace detail {
        struct IcalNode;
        struct IcalendarAccess;
    }

    // One component of iCalendar (RFC 5545): a VCALENDAR, or a VEVENT, a
    // VTODO, a VJOURNAL, a VFREEBUSY, a VTIMEZONE (with its STANDARD and
    // DAYLIGHT), a VALARM, any other inside it; its properties and the
    // components inside it, in order. Immutable, one word shared by
    // copying. A calendar reads the times of its components with its own
    // VTIMEZONEs (datetime_of) and expands their recurrences (occurrences).
    class icalendar
    : public mixin::file_format<icalendar> {
    public:
        using families = sgcl::families<encoding::family::file_format>;
        using error = encoding::error;
        using property = content_line;

        // What a parse accepts
        struct options {
            uint32_t max_depth = 64;              // components inside one another
            size_t max_size = size_t(64) << 20;   // the text's bytes
        };

        // A VCALENDAR of VERSION:2.0 and a PRODID, nothing else
        SGCL_API icalendar() noexcept;

        // An empty component of the name: icalendar("VEVENT")
        SGCL_API explicit icalendar(string_view name) noexcept;

        // A char array is read up to its first NUL or its end, never past
        // (RULES 4, DESIGN 980): the better match for an array, which never
        // decays into the view's strlen
        template<size_t N>
        explicit icalendar(const char (&name)[N]) noexcept
        : icalendar(sgcl::detail::array_text<char, std::char_traits<char>>(name)) {
        }

        // A null pointer is no name (a std::string_view would take it and
        // read address 0): refused at compile time, as a literal 0 is
        icalendar(std::nullptr_t) = delete;

        // A text of exactly one VCALENDAR
        SGCL_API static expected<icalendar, error> parse(string_view text) noexcept;
        SGCL_API static expected<icalendar, error> parse(string_view text, const options& o) noexcept;
        SGCL_API static expected<icalendar, error> parse(const io::reader& in);
        SGCL_API static expected<icalendar, error> parse(const io::reader& in, const options& o);
        SGCL_API static async::task<expected<icalendar, error>> async_parse(io::reader in) noexcept;
        SGCL_API static async::task<expected<icalendar, error>> async_parse(io::reader in, options o) noexcept;

        // Every VCALENDAR of a text (a stream of several)
        SGCL_API static expected<vector<icalendar>, error> parse_all(string_view text) noexcept;
        SGCL_API static expected<vector<icalendar>, error> parse_all(string_view text, const options& o) noexcept;

        // The calendar of a file: icalendar::load("team.ics"); to_string into a file, made or written over;
        // the same in a task. load, save, async_load and async_save are mixin::file_format's: a file that does
        // not open is errc::io, io_error() saying why

        // BEGIN:name, the properties, the components, END:name, each line
        // folded at 75 octets and ended by CRLF. invalid_argument for a name
        // that is none
        SGCL_API string to_string() const;

        // VCALENDAR, VEVENT, ...: upper-cased
        string name() const noexcept;

        slice<const property> properties() const noexcept;

        // The first property of the name (in any case), every one
        SGCL_API optional<property> property_of(string_view name) const noexcept;
        // No key of a null pointer: a view takes one (C++20) and reads address 0;
        // each lookup by a text below refuses it beside its view form
        optional<property> property_of(std::same_as<std::nullptr_t> auto) const = delete;
        SGCL_API vector<property> properties_of(string_view name) const noexcept;
        vector<property> properties_of(std::same_as<std::nullptr_t> auto) const = delete;

        // The first property's text() (SUMMARY, LOCATION), or the fallback
        SGCL_API string text(string_view name, const string& fallback) const noexcept;
        string text(std::same_as<std::nullptr_t> auto, const string&) const = delete;

        slice<const icalendar> components() const noexcept;

        // The components of the name: events() is components_of("VEVENT")
        SGCL_API vector<icalendar> components_of(string_view name) const noexcept;
        vector<icalendar> components_of(std::same_as<std::nullptr_t> auto) const = delete;

        // On a calendar, the instant of a DATE-TIME of one of its
        // components: UTC, a TZID of one of the calendar's VTIMEZONEs (in the
        // fixed zone of its offset then), else a TZID the system knows; a
        // floating one, and a DATE at its midnight, in the zone given (the
        // system's local zone without one). nullopt for a value that is no
        // DATE or DATE-TIME, an unknown TZID, a year outside time's
        SGCL_API optional<time::datetime> datetime_of(const property& p) const noexcept;
        SGCL_API optional<time::datetime> datetime_of(const property& p, const time::zone& floating) const noexcept;

        // On a calendar, the starts of a component of it: DTSTART, the times
        // of its RRULEs and RDATEs, less its EXDATEs; those at or after from
        // and before to, in order, at most limit (100 000 without it), in
        // DTSTART's zone. Floating and DATE starts in the zone given (the
        // system's local zone without one). Empty without a DTSTART
        SGCL_API vector<time::datetime> occurrences(const icalendar& component, const time::datetime& from, const time::datetime& to) const;
        SGCL_API vector<time::datetime> occurrences(const icalendar& component, const time::datetime& from, const time::datetime& to, size_t limit) const;
        SGCL_API vector<time::datetime> occurrences(const icalendar& component, const time::datetime& from, const time::datetime& to, size_t limit,
                                           const time::zone& floating) const;

        // New versions: a property or a component added at the end, every
        // property of a line's name replaced by it, every property of a
        // name taken out
        SGCL_API icalendar add(const property& p) const noexcept;
        SGCL_API icalendar add(const icalendar& component) const noexcept;
        SGCL_API icalendar set(const property& p) const noexcept;
        SGCL_API icalendar erase(string_view name) const noexcept;
        icalendar erase(std::same_as<std::nullptr_t> auto) const = delete;

        // The same name, properties and components, in the same order
        friend bool operator==(const icalendar& a, const icalendar& b) noexcept;

    private:
        friend struct detail::IcalendarAccess;

        tracked_ptr<const detail::IcalNode> _node;

        const detail::IcalNode& _n() const noexcept;
    };

    namespace detail {
        struct IcalNode {
            string name;
            // the vectors' buffers taken over, the elements dying with them:
            // a slice properties() or components() gave outlives the
            // component (detail::VectorRelease, DESIGN 1069); a new version
            // shares what it does not change
            slice<const content_line> properties;
            slice<const icalendar> components;
        };

        struct IcalendarAccess {
            SGCL_API static icalendar make(string name, slice<const content_line> properties, slice<const icalendar> components) noexcept;

            // A component of the tree read, its lines moved out of the tree
            // into it (not copied)
            SGCL_API static icalendar build(ContentTree& t, size_t index) noexcept;

            static const IcalNode& node(const icalendar& c) noexcept {
                return c._n();
            }
        };

        // The largest value of the intervals [lo, hi) that hold a point: a
        // segment tree over the intervals' ends, each interval put on the
        // O(log n) nodes that cover its slots, a point's answer the largest
        // on its slot's path to the root. Built once, asked in O(log n)
        class IcalIntervalMax {
        public:
            struct Interval {
                int64_t lo, hi, value;
            };

            static constexpr int64_t None = INT64_MIN;

            SGCL_API void build(const std::vector<Interval>& all);

            // The largest value of the intervals holding x, None for none
            SGCL_API int64_t at(int64_t x) const noexcept;

        private:
            std::vector<int64_t> _xs;     // the ends, sorted: slot j is [_xs[j], _xs[j + 1])
            std::vector<int64_t> _tree;
            size_t _size = 1;
        };

        // The onsets a VTIMEZONE may have: 10 000 in all, its observances'
        // DTSTARTs, RDATEs and the times of their RRULEs together (a real
        // zone has a few hundred; a thousand observances of FREQ=SECONDLY
        // were 10^8). Past them the last offset holds
        inline constexpr size_t IcalMaxOnsets = 10000;
        // The onsets of all the zones one call builds: ten zones full. A
        // calendar of hundreds of zones each of 10 000 onsets held hundreds
        // of MB for one call; past them a zone is built empty, as one of no
        // onsets, and its TZID falls to the system's
        inline constexpr size_t IcalMaxCallOnsets = 10 * IcalMaxOnsets;
        // The steps of the budget a TZID the system is asked for costs: a
        // few files opened, tens of microseconds
        inline constexpr uint64_t IcalSystemZoneCost = 1000;

        SGCL_INLINE_HOT int64_t ical_add(int64_t a, int64_t b) noexcept {
            int64_t r;
            return __builtin_add_overflow(a, b, &r) ? (b > 0 ? INT64_MAX : INT64_MIN) : r;
        }

        // A VTIMEZONE's offsets: its observances' onsets, from the instant
        // each begins the offset it goes to
        class IcalZone {
        public:
            // The onsets of the walls a call asks for, from `since` (two years
            // before them) to the wall clock until (past them: two years for
            // occurrences, one for datetime_of), and the
            // last onset of each rule before since: the one in effect when
            // the window opens (of a rule that ended before it, the onsets of
            // its last two years). At most IcalMaxOnsets,
            // each RRULE its share of them (a rule of every second shares
            // them with the others, a zone's yearly rules have room for
            // thousands of years); at most room of them (what the call has
            // left of IcalMaxCallOnsets); the rules' walks and the onsets
            // themselves paid from budget
            SGCL_API IcalZone(const icalendar& vtimezone, int64_t since, int64_t until, size_t room, sgcl::detail::WorkBudget& budget);

            bool empty() const noexcept {
                return _onsets.empty();
            }

            size_t size() const noexcept {
                return _onsets.size();
            }

            // The offset at an instant
            SGCL_API int64_t offset_at(int64_t utc) const noexcept;

            // A wall clock's instant: of the offsets the clock may be in, the
            // largest that is in effect then (the first of a time shown
            // twice); a time skipped moved on by the skip. O(log n): the
            // walls of each offset in effect looked up, not every offset
            // tried at every onset
            SGCL_API int64_t resolve(int64_t wall) const noexcept;

        private:
            struct Onset {
                int64_t at;
                int64_t from, to;
            };

            std::vector<Onset> _onsets;
            IcalIntervalMax _spans;   // a wall's largest offset in effect
            IcalIntervalMax _gaps;    // a skipped wall's first onset, as -index
            int64_t _first = 0;
        };

        // The zones of one call, by TZID: the VTIMEZONEs indexed once (each
        // TZID's in their order: one without onsets gives way to the next of
        // its TZID, as the scan of them did), each zone built once; the
        // system's zones too, a TZID the system does not know among them (a
        // property of another TZID built its zone again, and an EXDATE of a
        // million values of an unknown TZID asked the system a million times)
        class IcalZones {
        public:
            IcalZones(const icalendar& cal, int64_t since, int64_t until, sgcl::detail::WorkBudget& budget) noexcept
            : _cal(cal), _since(since), _until(until), _budget(budget) {
            }

            // The zone of the TZID, null when the calendar has none of it
            // (or only ones without onsets): the zones' own, valid while
            // they live (one call's)
            SGCL_API const IcalZone* find(const string& tzid);

            // The system's zone of the TZID, nullopt when it has none; asked
            // once a TZID, each asking paid from the budget as the files it
            // opens cost (a million TZIDs each asked once were a million
            // rounds of the zone directories); none asked once it is spent
            SGCL_API optional<time::zone> system(const string& tzid) noexcept;

        private:
            const icalendar& _cal;
            int64_t _since;
            int64_t _until;
            sgcl::detail::WorkBudget& _budget;
            size_t _room = IcalMaxCallOnsets;   // the onsets the zones still to build may have
            bool _indexed = false;
            std::unordered_map<std::string, std::vector<size_t>, sgcl::detail::KeyedHash, std::equal_to<>> _index;
            std::unordered_map<std::string, std::unique_ptr<IcalZone>, sgcl::detail::KeyedHash, std::equal_to<>> _zones;   // each zone's one owner
            sgcl::map<string, optional<time::zone>> _system;   // managed: a zone is a handle
        };

        // How a DATE-TIME of a calendar becomes instants: its wall clock's
        // resolver and the zone its results are shown in
        struct IcalClock {
            enum class kind { utc, system, vtimezone, floating } k = kind::floating;
            time::zone zone;              // system, floating
            const IcalZone* vz = nullptr;  // vtimezone: the call's IcalZones', which outlive the clock's use

            SGCL_API int64_t resolve(int64_t wall) const noexcept;

            SGCL_API time::datetime show(int64_t utc, int64_t nanos = 0) const noexcept;
        };
    }

    // rules-lint: ok never empty: every constructor makes the state, the default one in src/encoding/icalendar.cpp, and a move copies the word (H3 cannot see that body)
    inline const detail::IcalNode& icalendar::_n() const noexcept {
        return *_node;
    }

    inline string icalendar::name() const noexcept {
        return _n().name;
    }

    inline slice<const icalendar::property> icalendar::properties() const noexcept {
        return _n().properties;   // the buffer's: the properties live as long as the slice
    }

    inline slice<const icalendar> icalendar::components() const noexcept {
        return _n().components;   // the buffer's: the components live as long as the slice
    }

    SGCL_API bool operator==(const icalendar& a, const icalendar& b) noexcept;

    namespace detail {
        // The clock of a property of a calendar: UTC, a VTIMEZONE of it, a
        // zone of the system, or floating
        SGCL_API bool ical_clock(IcalZones& zones, const content_line& p, const time::zone& floating, const RecMoment& m, IcalClock& clock);
    }

    inline optional<time::datetime> icalendar::datetime_of(const property& p) const noexcept {
        return datetime_of(p, time::zone::local());
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::encoding::icalendar) == 8);
    static_assert(alignof(sgcl::encoding::icalendar) == 8);
}
#endif
// ABI layout end
