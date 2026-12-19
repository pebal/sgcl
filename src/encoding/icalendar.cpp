//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/icalendar.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/small_vector.h>
#include <sgcl/core/detail/work_budget.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/content_line.h>
#include <sgcl/encoding/detail/content_reader.h>
#include <sgcl/encoding/detail/files.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/icalendar.h>
#include <sgcl/encoding/recurrence.h>
#include <sgcl/io/reader.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::encoding {
    namespace detail {
        auto IcalendarAccess::make(string name, slice<const content_line> properties, slice<const icalendar> components) noexcept -> icalendar {
            auto n = make_tracked<IcalNode>();
            n->name = std::move(name);
            n->properties = std::move(properties);
            n->components = std::move(components);
            icalendar c(string("X"));
            c._node = std::move(n);
            return c;
        }

        auto IcalendarAccess::build(ContentTree& t, size_t index) noexcept -> icalendar {
            // The component's subtree lies at [index, end): the reader adds
            // the nodes in the order their BEGINs come, a child after its
            // parent, so its last node is its last child's last. Built from
            // its last node back, each node finds its children built, with no
            // call a level (components nest as deep as max_depth lets the
            // text): built[end - 1 - i] is node i's component
            size_t last = index;
            while (!t.nodes[last].children.empty()) {
                last = t.nodes[last].children.back();
            }
            const size_t end = last + 1;
            vector<icalendar> built;
            built.reserve(end - index);
            for (size_t i = end; i-- > index;) {
                ContentNode& n = t.nodes[i];   // the tree's nodes stay where they are
                vector<icalendar> children;
                children.reserve(n.children.size());
                for (size_t c : n.children) {
                    children.push_back(built[end - 1 - c]);
                }
                built.push_back(make(n.name, sgcl::detail::VectorRelease::release(n.lines), sgcl::detail::VectorRelease::release(children)));
            }
            return built.back();
        }

        void IcalIntervalMax::build(const std::vector<Interval>& all) {
            _xs.clear();
            for (const Interval& i : all) {
                if (i.lo < i.hi) {
                    _xs.push_back(i.lo);
                    _xs.push_back(i.hi);
                }
            }
            std::sort(_xs.begin(), _xs.end());
            _xs.erase(std::unique(_xs.begin(), _xs.end()), _xs.end());
            _size = 1;
            while (_size < _xs.size()) {
                _size <<= 1;
            }
            _tree.assign(2 * _size, None);
            for (const Interval& i : all) {
                if (i.lo >= i.hi) {
                    continue;
                }
                size_t l = size_t(std::lower_bound(_xs.begin(), _xs.end(), i.lo) - _xs.begin()) + _size;
                size_t r = size_t(std::lower_bound(_xs.begin(), _xs.end(), i.hi) - _xs.begin()) + _size;
                for (; l < r; l >>= 1, r >>= 1) {
                    if (l & 1) {
                        _tree[l] = std::max(_tree[l], i.value);
                        ++l;
                    }
                    if (r & 1) {
                        --r;
                        _tree[r] = std::max(_tree[r], i.value);
                    }
                }
            }
        }

        int64_t IcalIntervalMax::at(int64_t x) const noexcept {
            if (_xs.size() < 2 || x < _xs.front() || x >= _xs.back()) {
                return None;
            }
            size_t p = size_t(std::upper_bound(_xs.begin(), _xs.end(), x) - _xs.begin()) - 1 + _size;
            int64_t best = None;
            for (; p; p >>= 1) {
                best = std::max(best, _tree[p]);
            }
            return best;
        }

        IcalZone::IcalZone(const icalendar& vtimezone, int64_t since, int64_t until, size_t room, sgcl::detail::WorkBudget& budget) {
            const size_t most = std::min(room, IcalMaxOnsets);
            size_t rules = 0;
            for (const icalendar& o : vtimezone.components()) {
                if (o.name().as_string_view() == "STANDARD" || o.name().as_string_view() == "DAYLIGHT") {
                    rules += o.properties_of("RRULE").size();
                }
            }
            const size_t share = std::max<size_t>(64, most / std::max<size_t>(rules, 1));
            int64_t earliest = INT64_MAX;
            for (const icalendar& o : vtimezone.components()) {
                if (_onsets.size() >= most) {
                    break;
                }
                if (o.name().as_string_view() != "STANDARD" && o.name().as_string_view() != "DAYLIGHT") {
                    continue;
                }
                auto start = o.property_of("DTSTART");
                auto from = o.property_of("TZOFFSETFROM");
                auto to = o.property_of("TZOFFSETTO");
                RecMoment m;
                if (!start || !from || !to || !rec_moment(start->value().as_string_view(), m)) {
                    continue;
                }
                auto f = from->as_utc_offset();
                auto t = to->as_utc_offset();
                if (!f || !t) {
                    continue;
                }
                int64_t fs = f->nanoseconds() / 1000000000, ts = t->nanoseconds() / 1000000000;
                auto add = [&](int64_t wall) {
                    if (_onsets.size() >= most) {
                        return;
                    }
                    _onsets.push_back({wall - fs, fs, ts});
                    if (wall - fs < earliest) {
                        earliest = wall - fs;
                        _first = fs;
                    }
                };
                add(m.wall);
                for (const content_line& r : o.properties_of("RRULE")) {
                    if (_onsets.size() >= most) {
                        break;
                    }
                    auto rule = r.as_recurrence();
                    if (!rule) {
                        continue;
                    }
                    RecResolve resolve = [fs](int64_t w) { return w - fs; };
                    const RecurrenceData& rd = RecurrenceAccess::data(*rule);
                    // the rule's onsets in [since, until], its DTSTART added
                    // already; a rule that ended (UNTIL) before since: its
                    // last two years, the offset it left in effect among
                    // them (a zone that kept its summer time for good in
                    // 2016 was read in 2026 with its offset of 1970)
                    int64_t lo = since;
                    RecMoment um;
                    if (!rd.until.empty() && rec_moment(rd.until.as_string_view(), um)) {
                        const int64_t end = um.utc ? um.wall : um.wall - fs;
                        if (end < since) {
                            lo = end - 2 * 366 * 86400;   // the walk itself ends at UNTIL (a DATE's day whole)
                        }
                    }
                    int64_t before = INT64_MIN;   // the last onset the walk passed before lo
                    // the resolver is the one offset fs: a wall is at most
                    // |fs| from its instant, and the walk starts there (two
                    // days of a rule of every second, for each of a
                    // hundred rules, were the budget of the call)
                    const int64_t margin = (fs < 0 ? -fs : fs) + 1;
                    auto walls = rec_expand(rd, m.wall, false, resolve, lo, until, std::min(share, most - _onsets.size()) + 1, budget, &before, margin);
                    if (before != INT64_MIN && before != m.wall) {
                        add(before);
                    }
                    for (int64_t w : walls) {
                        if (w != m.wall) {
                            add(w);
                        }
                    }
                }
                for (const content_line& r : o.properties_of("RDATE")) {
                    for (const string& v : r.list()) {
                        RecMoment rm;
                        if (rec_moment(v.as_string_view(), rm)) {
                            add(rm.wall);
                        }
                    }
                }
            }
            budget.spend(_onsets.size());   // what they cost to sort and to index, charged once
            std::sort(_onsets.begin(), _onsets.end(), [](const Onset& a, const Onset& b) { return a.at < b.at; });
            // the walls of each offset in effect: before the first onset
            // the first one's from, then each onset's to until the next
            std::vector<IcalIntervalMax::Interval> spans, gaps;
            if (!_onsets.empty()) {
                spans.push_back({INT64_MIN, ical_add(_onsets.front().at, _first), _first});
            }
            for (size_t i = 0; i < _onsets.size(); ++i) {
                const Onset& o = _onsets[i];
                const int64_t next = i + 1 < _onsets.size() ? _onsets[i + 1].at : INT64_MAX;
                spans.push_back({ical_add(o.at, o.to), next == INT64_MAX ? INT64_MAX : ical_add(next, o.to), o.to});
                if (o.to > o.from) {
                    // the walls a move forward skips: the first onset of them wins
                    gaps.push_back({ical_add(o.at, o.from), ical_add(o.at, o.to), -int64_t(i)});
                }
            }
            _spans.build(spans);
            _gaps.build(gaps);
        }

        int64_t IcalZone::resolve(int64_t wall) const noexcept {
            if (const int64_t off = _spans.at(wall); off != IcalIntervalMax::None) {
                return wall - off;
            }
            if (const int64_t g = _gaps.at(wall); g != IcalIntervalMax::None) {
                return wall - _onsets[size_t(-g)].from;
            }
            return wall - _first;
        }

        auto IcalZones::find(const string& tzid) -> const IcalZone* {
            if (!_indexed) {
                _indexed = true;
                const auto cs = _cal.components();
                for (size_t i = 0; i < cs.size(); ++i) {
                    if (cs[i].name().as_string_view() == "VTIMEZONE") {
                        const string id = cs[i].text("TZID", string());
                        _index[std::string(id.as_string_view())].push_back(i);
                    }
                }
            }
            const std::string key(tzid.as_string_view());
            if (auto it = _zones.find(key); it != _zones.end()) {
                return it->second.get();
            }
            std::unique_ptr<IcalZone> z;
            if (auto it = _index.find(key); it != _index.end()) {
                for (size_t i : it->second) {
                    z = std::make_unique<IcalZone>(_cal.components()[i], _since, _until, _room, _budget);
                    _room -= z->size();
                    if (!z->empty()) {
                        break;
                    }
                    z = nullptr;
                }
            }
            return _zones.emplace(key, std::move(z)).first->second.get();
        }

        auto IcalZones::system(const string& tzid) noexcept -> optional<time::zone> {
            if (auto it = _system.find(tzid); it != _system.end()) {
                return it->second;
            }
            if (!_budget.spend(IcalSystemZoneCost)) {
                return nullopt;
            }
            auto z = time::zone::load(tzid);
            optional<time::zone> found = z ? optional<time::zone>(*z) : nullopt;
            _system.insert_or_assign(tzid, found);
            return found;
        }

        int64_t IcalClock::resolve(int64_t wall) const noexcept {
            switch (k) {
                case kind::utc: return wall;
                case kind::vtimezone: return vz->resolve(wall);
                default: return cl_at(wall, zone).unix_seconds();
            }
        }

        auto IcalClock::show(int64_t utc, int64_t nanos) const noexcept -> time::datetime {
            switch (k) {
                case kind::utc: return time::datetime::from_unix_nano(utc * 1000000000 + nanos, time::zone::utc());
                case kind::vtimezone: return time::datetime::from_unix_nano(utc * 1000000000 + nanos, time::zone::fixed(duration(std::chrono::seconds(vz->offset_at(utc)))));
                default: return time::datetime::from_unix_nano(utc * 1000000000 + nanos, zone);
            }
        }
    }

    icalendar::icalendar() noexcept
    : icalendar(string("VCALENDAR")) {
        vector<content_line> props;
        props.push_back(content_line("VERSION", "2.0"));
        props.push_back(content_line("PRODID", "-//sgcl//sgcl//EN"));
        *this = detail::IcalendarAccess::make(string("VCALENDAR"), sgcl::detail::VectorRelease::release(props), {});
    }

    optional<icalendar::property> icalendar::property_of(string_view name) const noexcept {
        std::string u = detail::cl_upper(name);
        for (const property& p : _n().properties) {
            if (p.name().as_string_view() == u) {
                return p;
            }
        }
        return nullopt;
    }

    vector<icalendar::property> icalendar::properties_of(string_view name) const noexcept {
        std::string u = detail::cl_upper(name);
        vector<property> out;
        for (const property& p : _n().properties) {
            if (p.name().as_string_view() == u) {
                out.push_back(p);
            }
        }
        return out;
    }

    vector<icalendar> icalendar::components_of(string_view name) const noexcept {
        std::string u = detail::cl_upper(name);
        vector<icalendar> out;
        for (const icalendar& c : _n().components) {
            if (c.name().as_string_view() == u) {
                out.push_back(c);
            }
        }
        return out;
    }

    icalendar icalendar::set(const property& p) const noexcept {
        vector<property> props;
        bool placed = false;
        for (const property& q : _n().properties) {
            if (q.name() == p.name()) {
                if (!placed) {
                    props.push_back(p);
                    placed = true;
                }
            } else {
                props.push_back(q);
            }
        }
        if (!placed) {
            props.push_back(p);
        }
        return detail::IcalendarAccess::make(_n().name, sgcl::detail::VectorRelease::release(props), _n().components);
    }

    icalendar icalendar::erase(string_view name) const noexcept {
        std::string u = detail::cl_upper(name);
        vector<property> props;
        for (const property& q : _n().properties) {
            if (q.name().as_string_view() != u) {
                props.push_back(q);
            }
        }
        return detail::IcalendarAccess::make(_n().name, sgcl::detail::VectorRelease::release(props), _n().components);
    }

    bool operator==(const icalendar& a, const icalendar& b) noexcept {
        // the components inside compared from a stack of their pairs, not a
        // call a level (they nest as deep as a text or a program made them);
        // the nodes are kept by a and b
        struct Pair {
            const detail::IcalNode* x;
            const detail::IcalNode* y;
        };
        sgcl::detail::SmallVector<Pair, 16> todo;
        todo.push_back(Pair{&a._n(), &b._n()});
        while (!todo.empty()) {
            const Pair at = todo[todo.size() - 1];
            todo.resize(todo.size() - 1);
            const auto& x = *at.x;
            const auto& y = *at.y;
            if (&x == &y) {
                continue;   // one component (a copy of the value, a part a new version shares)
            }
            if (x.name != y.name || x.properties.size() != y.properties.size() || x.components.size() != y.components.size()) {
                return false;
            }
            for (size_t i = 0; i < x.properties.size(); ++i) {
                if (!(x.properties[i] == y.properties[i])) {
                    return false;
                }
            }
            for (size_t i = x.components.size(); i-- > 0;) {
                todo.push_back(Pair{&x.components[i]._n(), &y.components[i]._n()});
            }
        }
        return true;
    }

    expected<icalendar, icalendar::error> icalendar::parse(string_view text) noexcept {
        return parse(text, options());
    }

    expected<icalendar, icalendar::error> icalendar::parse(string_view text, const options& o) noexcept {
        auto all = parse_all(text, o);
        if (!all) {
            return unexpected<error>(std::move(all.error()));
        }
        if (all->size() != 1) {
            error e(errc::syntax, 0, string(all->empty() ? "no VCALENDAR" : "more than one VCALENDAR"));
            return unexpected<error>(std::move(e.locate(text)));
        }
        return (*all)[0];
    }

    expected<vector<icalendar>, icalendar::error> icalendar::parse_all(string_view text, const options& o) noexcept {
        detail::ContentLimits limits;
        limits.max_depth = o.max_depth;
        limits.max_size = o.max_size;
        auto tree = detail::content_read(text, false, limits);
        if (!tree) {
            return unexpected<error>(std::move(tree.error()));
        }
        vector<icalendar> out;
        for (size_t r : tree->roots) {
            if (tree->nodes[r].name.as_string_view() != "VCALENDAR") {
                error e(errc::syntax, 0, string("a top component that is no VCALENDAR: " + std::string(tree->nodes[r].name.as_string_view())));
                return unexpected<error>(std::move(e.locate(text)));
            }
            out.push_back(detail::IcalendarAccess::build(*tree, r));
        }
        return out;
    }

    expected<icalendar, icalendar::error> icalendar::parse(const io::reader& in) {
        return parse(in, options());
    }

    expected<icalendar, icalendar::error> icalendar::parse(const io::reader& in, const options& o) {
        auto all = detail::read_bounded(in, o.max_size);   // max_size + 1 bytes at most read and held
        if (!all) {
            return unexpected<error>(std::move(all.error()));
        }
        return parse(*all, o);
    }

    async::task<expected<icalendar, icalendar::error>> icalendar::async_parse(io::reader in, options o) noexcept {
        auto all = co_await detail::async_read_bounded(in, o.max_size);
        if (!all) {
            co_return unexpected<error>(std::move(all.error()));
        }
        co_return parse(*all, o);
    }

    string icalendar::to_string() const {
        std::string out;
        struct Frame {
            const icalendar* c;
            size_t next;
        };
        std::vector<Frame> stack{{this, 0}};
        auto begin = [&](const icalendar& c) {
            if (!detail::cl_valid_name(c.name().as_string_view())) {
                throw invalid_argument("sgcl::encoding::icalendar::to_string: a component's name that is none");
            }
            out += "BEGIN:";
            out.append(c.name().as_string_view());
            out += "\r\n";
            for (const property& p : c.properties()) {
                out.append(p.to_string().as_string_view());
            }
        };
        begin(*this);
        while (!stack.empty()) {
            Frame& f = stack.back();
            auto cs = f.c->components();
            if (f.next == cs.size()) {
                out += "END:";
                out.append(f.c->name().as_string_view());
                out += "\r\n";
                stack.pop_back();
                continue;
            }
            const icalendar* child = &cs[f.next++];
            begin(*child);
            stack.push_back({child, 0});
        }
        return string(out);
    }

    namespace detail {
        bool ical_clock(IcalZones& zones, const content_line& p, const time::zone& floating, const RecMoment& m, IcalClock& clock) {
            if (m.utc) {
                clock.k = IcalClock::kind::utc;
                return true;
            }
            auto tzid = p.param("TZID");
            if (!tzid || m.date) {
                clock.k = IcalClock::kind::floating;
                clock.zone = floating;
                return true;
            }
            if (auto z = zones.find(*tzid)) {
                clock.k = IcalClock::kind::vtimezone;
                clock.vz = z;
                return true;
            }
            auto z = zones.system(*tzid);
            if (!z) {
                return false;
            }
            clock.k = IcalClock::kind::system;
            clock.zone = *z;
            return true;
        }
    }

    optional<time::datetime> icalendar::datetime_of(const property& p, const time::zone& floating) const noexcept {
        detail::RecMoment m;
        if (!detail::rec_moment(p.value().as_string_view(), m) || !detail::cl_in_range(m.wall)) {
            return nullopt;
        }
        sgcl::detail::WorkBudget budget = detail::rec_budget(0);
        detail::IcalZones zones(*this, m.wall - 2 * 366 * 86400, m.wall + 366 * 86400, budget);
        detail::IcalClock clock;   // after the zones: its zone is theirs
        if (!detail::ical_clock(zones, p, floating, m, clock)) {
            return nullopt;
        }
        return clock.show(clock.resolve(m.wall));
    }

    vector<time::datetime> icalendar::occurrences(const icalendar& component, const time::datetime& from, const time::datetime& to, size_t limit,
                                                         const time::zone& floating) const {
        vector<time::datetime> result;
        auto start = component.property_of("DTSTART");
        detail::RecMoment m;
        if (!start || !detail::rec_moment(start->value().as_string_view(), m) || !detail::cl_in_range(m.wall)) {
            return result;
        }
        // one budget of work for the whole call: the zones' onsets, every
        // RRULE's walk (a calendar of a few kilobytes held a thread for
        // minutes without it)
        sgcl::detail::WorkBudget budget = detail::rec_budget(limit);
        detail::IcalZones zones(*this, std::min(m.wall, from.unix_seconds()) - 2 * 366 * 86400, std::max(m.wall, to.unix_seconds()) + 2 * 366 * 86400, budget);
        detail::IcalClock clock;
        if (!detail::ical_clock(zones, *start, floating, m, clock)) {
            return result;
        }
        detail::RecResolve resolve = [&clock](int64_t w) { return clock.resolve(w); };
        int64_t lo = from.unix_seconds() - 1, hi = to.unix_seconds() + 1;
        // the clock of an RDATE's or an EXDATE's value: UTC, its own TZID, or DTSTART's
        auto clock_of = [&](const content_line& r, const detail::RecMoment& rm, detail::IcalClock& rc) {
            if (rm.utc) {
                rc.k = detail::IcalClock::kind::utc;
                return true;
            }
            if (r.param("TZID") && r.param("TZID") != start->param("TZID")) {
                return detail::ical_clock(zones, r, floating, rm, rc);
            }
            rc = clock;
            return true;
        };
        // EXDATE first: DATE-TIMEs by their instants, DATEs by DTSTART's
        // date; sorted, each instance looked up in them (a scan of every
        // EXDATE for each instance was their product)
        std::vector<int64_t> ex_instants, ex_days;
        bool passed_over = false;   // an EXDATE left out for the budget
        for (const content_line& r : component.properties_of("EXDATE")) {
            for (const string& v : r.list()) {
                detail::RecMoment em;
                detail::IcalClock ec;
                if (!detail::rec_moment(v.as_string_view(), em) || !detail::cl_in_range(em.wall)) {
                    continue;
                }
                if (em.date) {
                    ex_days.push_back(detail::rec_floor_div(em.wall, 86400));
                    continue;
                }
                if (!clock_of(r, em, ec)) {
                    passed_over |= budget.exhausted();   // its zone not asked: the budget was spent
                    continue;
                }
                ex_instants.push_back(ec.resolve(em.wall));
            }
        }
        if (passed_over) {
            // an EXDATE of a zone the spent budget could not ask for was
            // passed over: nothing is returned that it might exclude
            return result;
        }
        std::sort(ex_instants.begin(), ex_instants.end());
        std::sort(ex_days.begin(), ex_days.end());
        auto excluded = [&](int64_t at) {
            if (std::binary_search(ex_instants.begin(), ex_instants.end(), at)) {
                return true;
            }
            if (!ex_days.empty()) {
                time::datetime shown = clock.show(at);
                int64_t day = std::chrono::sys_days(shown.date()).time_since_epoch().count();
                return std::binary_search(ex_days.begin(), ex_days.end(), day);
            }
            return false;
        };
        // the instances: every RRULE's and RDATE's, the excluded ones left
        // out as they come; kept to the smallest limit + 4 whenever twice
        // that many are held (a thousand RRULEs of 100 000 instances each
        // were 10^8 instants)
        const size_t most = std::min(limit, detail::RecMostInstances);   // a call's instances, whatever limit asks
        const size_t room = most + 4;
        std::vector<int64_t> instants;
        auto trim = [&] {
            std::sort(instants.begin(), instants.end());
            instants.erase(std::unique(instants.begin(), instants.end()), instants.end());
            if (instants.size() > room) {
                instants.resize(room);
            }
        };
        auto add = [&](int64_t at) {
            if (at < lo || at >= hi || excluded(at)) {
                return;
            }
            instants.push_back(at);
            if (instants.size() >= 2 * room) {
                trim();
            }
        };
        auto rules = component.properties_of("RRULE");
        if (rules.empty()) {
            add(clock.resolve(m.wall));
        }
        // the walk leaves the excluded instants out as it goes, so that the
        // walls it keeps are of the instants that may be returned
        const detail::RecExcluded left_out = excluded;
        for (const content_line& r : rules) {
            auto rule = r.as_recurrence();
            if (!rule) {
                continue;
            }
            for (int64_t w : detail::rec_expand(detail::RecurrenceAccess::data(*rule), m.wall, m.date, resolve, lo, hi, room, budget, nullptr,
                                                2 * 86400, &left_out)) {
                add(clock.resolve(w));
            }
        }
        // RDATE: DATE-TIMEs, DATEs or PERIODs (their starts), in their own TZID or DTSTART's clock
        for (const content_line& r : component.properties_of("RDATE")) {
            for (const string& v : r.list()) {
                std::string_view sv = v.as_string_view();
                sv = sv.substr(0, sv.find('/'));
                detail::RecMoment rm;
                detail::IcalClock rc;
                if (!detail::rec_moment(sv, rm) || !detail::cl_in_range(rm.wall) || !clock_of(r, rm, rc)) {
                    continue;
                }
                add(rc.resolve(rm.wall));
            }
        }
        trim();
        for (int64_t at : instants) {
            time::datetime t = clock.show(at);
            if (t >= from && t < to && result.size() < most) {
                result.push_back(t);
            }
        }
        return result;
    }
}

namespace sgcl::inline v1::encoding {
    namespace detail {
        int64_t IcalZone::offset_at(int64_t utc) const noexcept {
            auto it = std::upper_bound(_onsets.begin(), _onsets.end(), utc, [](int64_t t, const Onset& o) { return t < o.at; });
            return it == _onsets.begin() ? _first : std::prev(it)->to;
        }
    }

    icalendar::icalendar(string_view name) noexcept
    : _node([&] {
          auto n = make_tracked<detail::IcalNode>();
          n->name = string(detail::cl_upper(name));
          return n;
      }()) {
    }

    string icalendar::text(string_view name, const string& fallback) const noexcept {
        auto p = property_of(name);
        return p ? p->text() : fallback;
    }

    icalendar icalendar::add(const property& p) const noexcept {
        vector<property> props(_n().properties.begin(), _n().properties.end());
        props.push_back(p);
        return detail::IcalendarAccess::make(_n().name, sgcl::detail::VectorRelease::release(props), _n().components);
    }

    icalendar icalendar::add(const icalendar& component) const noexcept {
        vector<icalendar> cs(_n().components.begin(), _n().components.end());
        cs.push_back(component);
        return detail::IcalendarAccess::make(_n().name, _n().properties, sgcl::detail::VectorRelease::release(cs));
    }
}

namespace sgcl::inline v1::encoding {
    expected<vector<icalendar>, icalendar::error> icalendar::parse_all(string_view text) noexcept {
        return parse_all(text, options());
    }

    async::task<expected<icalendar, icalendar::error>> icalendar::async_parse(io::reader in) noexcept {
        return async_parse(std::move(in), options());
    }

    vector<time::datetime> icalendar::occurrences(const icalendar& component, const time::datetime& from, const time::datetime& to) const {
        return occurrences(component, from, to, 100000, time::zone::local());
    }

    vector<time::datetime> icalendar::occurrences(const icalendar& component, const time::datetime& from, const time::datetime& to, size_t limit) const {
        return occurrences(component, from, to, limit, time::zone::local());
    }
}
