[sgcl](../../README.md) › [time](../README.md)

# sgcl::time::period

```cpp
#include <sgcl/time/period.h>   // or <sgcl/time.h>

namespace sgcl::time {
    class period;

    period between(const date& a, const date& b) noexcept;
    period between(const datetime& a, const datetime& b) noexcept;
}
```

`sgcl::time::period` is a span of the calendar and of the clock, as ISO 8601 writes one: `P1Y2M10DT2H30M`, one
year, two months, ten days, two hours and a half. The years, the months and the days are counted by the calendar —
a month is 28 to 31 days, a day of a zone 23 to 25 hours across a change of the clock — and the time is elapsed time,
a [duration](../../core/duration/README.md). It is Java's `Period` and `Duration` in one value and XML Schema's
`xs:duration`; Go has no such type. "Every month on the 31st", "a subscription of a year", the `DURATION` of an
event are periods, not durations: a month from January 31 is February 28.

A period keeps its fields as they are given: `P12M` is not `P1Y` ([normalized](normalized.md) makes it one), and
two periods are equal when their fields are. A date or a [datetime](../datetime/README.md) plus a period moves by
the years and months first, the day cut to the month's last, then by the days, then by the time
([operator+](operator_arith.md)); [between](../between.md) is the period from one to the other, so that
`a + between(a, b) == b`. The text is read by [parse](parse.md) and written by [to_string](to_string.md);
[interval](../interval/README.md) holds a stretch between two instants, written with a period or without.

## Rules

- A plain value of 24 bytes, trivially copyable: it lives anywhere.
- A field may be negative, each on its own (`P1Y-2M`); a sign before the `P` negates them all.
- The arithmetic of periods saturates at the ends of 32 bits and of a duration, as a duration's does.
- Nothing throws but the constructor from a literal text, which throws `parse`'s error.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](period.md) | constructs a period: `P0D`, from its fields, from a literal text |

#### Fields

| Function | Description |
|---|---|
| [years](years.md) | the years |
| [months](months.md) | the months |
| [days](days.md) | the days |
| [time](time.md) | the time, a duration |
| [is_zero](is_zero.md) | checks whether every field is zero |
| [normalized](normalized.md) | the months brought into years |

#### Text

| Function | Description |
|---|---|
| [parse](parse.md) | reads ISO 8601's text of a period (static) |
| [to_string](to_string.md) | writes it, `"P1Y2M10DT2H30M"` |

#### Arithmetic

| Function | Description |
|---|---|
| [operator+=, operator-=](operator_arith.md) | adds or subtracts a period field by field |

## Non-member functions

| Function | Description |
|---|---|
| [operator+, operator-, operator*](operator_arith.md) | periods field by field; a date or a datetime moved by a period |
| [operator==](operator_cmp.md) | compares the fields of two periods |
| [operator\<\<](to_string.md) | writes `to_string()` to a stream |
| [between](../between.md) | the period from one date or datetime to another |

## Complexity

Constant, but the text, linear in its length.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    time::period p("P1Y2M10DT2H30M");
    println("{} years, {} months, {} days and {}", p.years(), p.months(), p.days(), p.time());
    println(time::date(2026, 1, 31) + time::period(0, 1, 0));
    time::zone warsaw("Europe/Warsaw");
    time::datetime t = time::date(2026, 3, 28).at(12, 0, warsaw);
    println("{} {}", t + time::period(0, 0, 1), t + time::period(0, 0, 0, std::chrono::hours(24)));
    println(time::between(time::date(2026, 1, 15), time::date(2027, 3, 20)));
}
```

Output:

```text
1 years, 2 months, 10 days and 2h30m0s
2026-02-28
2026-03-29T12:00:00+02:00 2026-03-29T13:00:00+02:00
P1Y2M5D
```

## See also

- [interval](../interval/README.md): a stretch between two instants
- [duration](../../core/duration/README.md): elapsed time alone
- [date::add_months](../date/add_months.md), [datetime::add_months](../datetime/add_months.md): one field at a time
- [time](../README.md)
