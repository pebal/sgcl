[sgcl](../../README.md) › [encoding](../README.md) › [recurrence](README.md)

# sgcl::encoding::recurrence::occurrences

```cpp
vector<time::datetime> occurrences(const time::datetime& start, const time::datetime& from,    // (1)
                                   const time::datetime& to) const;
vector<time::datetime> occurrences(const time::datetime& start, const time::datetime& from,    // (2)
                                   const time::datetime& to, size_t limit) const;
```

The instances from the start in its zone, by the [rules](README.md#rules): the start first, matching the rule or
not (the first instance, as DTSTART is), then the rule's times after it; those at or after `from` and before `to`,
in the order of their instants, each once (a time the zone skips moves on by the skip, past the times after it).

1. At most 100 000.
2. At most `limit`, and never more than 4 194 304.

The periods before `from` are passed over when the rule has no COUNT, and with COUNT when the rule is of
FREQ=SECONDLY to WEEKLY without a BY part: each of its periods makes one instance, so the periods before `from` are
counted, not walked (`FREQ=SECONDLY;COUNT=999999999` from 1900 asked for 2026 answers at once). A rule of periods
shorter than a day passes over the periods of an hour or a minute its BYHOUR or BYMINUTE does not take at once
(`FREQ=MINUTELY;BYHOUR=9;BYMINUTE=0` takes five steps a day, not 1 440). A rule that makes no time in ten million
periods and such passes in a row ends there.

The walk of one call is bounded: at most 4 000 000 steps and 16 more for each instance asked (`limit`, counted up
to 4 194 304), a step being a period, a day of a period or a candidate time of the rule; past it the instances found
so far are returned. A period's candidates are not held (a YEARLY rule with every BYMONTHDAY, BYHOUR, BYMINUTE and
BYSECOND has 31.5 million of them); with BYSETPOS at most the first and the last 366 of a period are. A value a BY
part repeats counts once.

## Parameters

| Parameter | Description |
|---|---|
| `start` | the first instance: its clock and its zone are the rule's |
| `from`, `to` | the range, `to` not in it |
| `limit` | the most instances |

## Return value

The instances.

## Complexity

Linear in the periods, their days and the candidates from the start (from `from` without COUNT, or with COUNT for a
rule without a BY part) to `to`, at most 4 000 000 steps and 16 per instance asked. The memory is the instances
returned and, while the rule is walked, at most four times as many (and 16) held beside them, whatever the range.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    auto ny = time::zone::load("America/New_York").value();
    auto start = time::date(2026, 3, 1).at(9, 0, ny);
    encoding::recurrence weekly("FREQ=WEEKLY;BYDAY=SU,TU");
    auto to = time::date(2026, 3, 12).at(0, 0, ny);
    for (const auto& t : weekly.occurrences(start, start, to)) {
        println(t.to_string());
    }
}
```

Output:

```text
2026-03-01T09:00:00-05:00
2026-03-03T09:00:00-05:00
2026-03-08T09:00:00-04:00
2026-03-10T09:00:00-04:00
```

## See also

- [icalendar::occurrences](../icalendar/occurrences.md)
- [sgcl::encoding::recurrence](README.md)
