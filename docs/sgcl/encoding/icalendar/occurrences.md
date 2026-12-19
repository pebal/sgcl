[sgcl](../../README.md) › [encoding](../README.md) › [icalendar](README.md)

# sgcl::encoding::icalendar::occurrences

```cpp
vector<time::datetime> occurrences(const icalendar& component, const time::datetime& from,    // (1)
                                   const time::datetime& to) const;
vector<time::datetime> occurrences(const icalendar& component, const time::datetime& from,    // (2)
                                   const time::datetime& to, size_t limit) const;
vector<time::datetime> occurrences(const icalendar& component, const time::datetime& from,    // (3)
                                   const time::datetime& to, size_t limit,
                                   const time::zone& floating) const;
```

On a calendar, the starts of one of its components, by the [rules](README.md#rules): DTSTART, the times of its
RRULEs and RDATEs, less its EXDATEs; those at or after `from` and before `to`, in order, in DTSTART's zone (a
VTIMEZONE's offset as a fixed zone). Empty without a DTSTART or with an unknown TZID.

1. At most 100 000, floating times and DATEs in the system's local zone.
2. At most `limit`, and never more than 4 194 304.
3. Floating times and DATEs (an all-day event at midnight) in the zone given.

The work of one call is bounded: at most 4 000 000 steps and 16 more for each instance asked (`limit`, counted up to
4 194 304), shared by the expansion of the VTIMEZONEs' onsets and of every RRULE (a step is a period, a day, a
candidate time of a rule or an onset; a TZID asked of the system costs 1 000); past it the instances found so far
are returned, and none when it ran out before every EXDATE was read (an instance the EXDATE excludes might be among
them). A VTIMEZONE's onsets are made for the range asked, from two years before it to two years past it, with the
onset of each yearly rule in effect when that window opens (of a rule that ended earlier, its last two years): at
most 10 000, its observances' DTSTARTs, RDATEs and RRULE times together, each RRULE its share of them; past them its
last offset holds. Each VTIMEZONE is built once a call, found by its TZID (of several with one TZID, the first that
has onsets). The zones of one call hold at most 100 000 onsets together: a VTIMEZONE built past them has none, and
its TZID is asked of the system, as one the calendar does not define is, once a call.

## Parameters

| Parameter | Description |
|---|---|
| `component` | a VEVENT, a VTODO, a VJOURNAL of the calendar |
| `from`, `to` | the range, `to` not in it |
| `limit` | the most instances |
| `floating` | the zone of floating times and DATEs |

## Return value

The starts.

## Complexity

As [recurrence::occurrences](../recurrence/occurrences.md) for each RRULE, all of them and the VTIMEZONEs' onsets
within one budget of 4 000 000 steps and 16 per instance asked; linearithmic in the RDATEs and EXDATEs, an EXDATE
and an offset of a zone found in O(log n). The memory is the instances returned, the RDATEs and EXDATEs, and while
the rules are walked at most four times as many instances as asked (and 16) held beside them, whatever the range.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    auto calendar = encoding::icalendar::parse(
        "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:-//example//team//EN\r\n"
        "BEGIN:VEVENT\r\nUID:standup@example.com\r\nSUMMARY:Stand-up\\, daily\r\n"
        "DTSTART;TZID=Europe/Warsaw:20261005T093000\r\n"
        "RRULE:FREQ=WEEKLY;BYDAY=MO,TU,WE,TH,FR\r\n"
        "EXDATE;TZID=Europe/Warsaw:20261007T093000\r\nEND:VEVENT\r\n"
        "BEGIN:VTODO\r\nUID:report@example.com\r\nSUMMARY:Report\r\n"
        "DUE:20261009T170000Z\r\nEND:VTODO\r\n"
        "END:VCALENDAR\r\n").value();
    auto warsaw = time::zone::load("Europe/Warsaw").value();
    auto event = calendar.components_of("VEVENT")[0];
    auto from = time::date(2026, 10, 1).at(0, 0, warsaw);
    auto to = time::date(2026, 10, 13).at(0, 0, warsaw);
    for (const auto& t : calendar.occurrences(event, from, to, 6)) {
        println(t.to_string());
    }
}
```

Output:

```text
2026-10-05T09:30:00+02:00
2026-10-06T09:30:00+02:00
2026-10-08T09:30:00+02:00
2026-10-09T09:30:00+02:00
2026-10-12T09:30:00+02:00
```

## See also

- [recurrence](../recurrence/README.md)
- [datetime_of](datetime_of.md)
- [sgcl::encoding::icalendar](README.md)
