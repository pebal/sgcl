[sgcl](../../README.md) › [time](../README.md)

# sgcl::time::interval

```cpp
#include <sgcl/time/period.h>   // or <sgcl/time.h>

namespace sgcl::time {
    class interval;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::time::interval` is a stretch of time between two instants, the start in it and the end not, as ISO 8601
writes one: `2026-01-01T00:00Z/2026-02-01T00:00Z`, or with a [period](../period/README.md) on either side,
`2026-01-01T00:00Z/P1M`, `P1M/2026-02-01T00:00Z`. It is what a booking, a validity, a billing month or a maintenance
window is; Go has no such type, Java's `java.time` neither (ThreeTen-Extra's `Interval` is it). An interval made with
a period holds the instants the period leads to: `2026-01-31T00:00Z/P1M` ends on February 28.

The interval holds its two [datetimes](../datetime/README.md), each with its zone; two intervals are equal when their
instants are, whatever zones they are seen in. An end before the start makes an empty interval at the start, and an
empty interval contains nothing and overlaps nothing.

## Rules

- Two datetimes, which hold their zones: an interval lives where a datetime does.
- [parse](parse.md) refuses an end before the start; the constructors make it an empty interval.
- Nothing throws but the constructor from a literal text, which throws `parse`'s error.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](interval.md) | constructs an interval: empty, from two instants, from an instant and a period, from a literal text |

#### Observers

| Function | Description |
|---|---|
| [start](start.md) | the first instant |
| [end](end.md) | the instant after the last |
| [length](length.md) | the elapsed time from the start to the end |
| [is_empty](is_empty.md) | checks whether the interval has no instant |
| [contains](contains.md) | checks whether an instant is in it |
| [overlaps](overlaps.md) | checks whether two intervals share an instant |

#### Text

| Function | Description |
|---|---|
| [parse](parse.md) | reads ISO 8601's text of an interval (static) |
| [to_string](to_string.md) | writes it, `"start/end"` |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | compares the instants of two intervals |
| [operator\<\<](to_string.md) | writes `to_string()` to a stream |

## Complexity

Constant, but the text, linear in its length, and a period, which looks up the zone's changes.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    time::interval january("2026-01-01T00:00Z/P1M");
    println("{} {}", january, january.length());
    println(january.contains(time::datetime("2026-01-31T23:59:59Z", time::rfc3339)));
    time::interval week(time::datetime("2026-01-29T00:00Z", time::iso8601), time::period(0, 0, 7));
    println("{} {}", january.overlaps(week), week.end());
}
```

Output:

```text
2026-01-01T00:00:00Z/2026-02-01T00:00:00Z 744h0m0s
true
true 2026-02-05T00:00:00Z
```

## See also

- [period](../period/README.md): a span of the calendar and the clock
- [datetime](../datetime/README.md): an instant and its zone
- [time](../README.md)
