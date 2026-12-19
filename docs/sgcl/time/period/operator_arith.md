[sgcl](../../README.md) › [time](../README.md) › [period](README.md)

# sgcl::time::period::operator+=, operator-=, sgcl::time::operator+, operator-, operator* (sgcl::time::period)

```cpp
friend constexpr period operator+(const period& a, const period& b) noexcept;    // (1)
friend constexpr period operator-(const period& a, const period& b) noexcept;    // (2)
friend constexpr period operator-(const period& p) noexcept;                     // (3)
friend constexpr period operator*(const period& p, int n) noexcept;              // (4)
friend constexpr period operator*(int n, const period& p) noexcept;              // (5)
constexpr period& operator+=(const period& p) noexcept;                          // (6)
constexpr period& operator-=(const period& p) noexcept;                          // (7)
friend date operator+(const date& d, const period& p) noexcept;                  // (8)
friend date operator-(const date& d, const period& p) noexcept;                  // (9)
friend datetime operator+(const datetime& t, const period& p) noexcept;          // (10)
friend datetime operator-(const datetime& t, const period& p) noexcept;          // (11)
```

The arithmetic of periods and of the times they move. The operators other than the compound assignments are hidden
friends, found through a `period` argument.

- (1–7) Field by field, nothing carried: `P1M + P20D` is `P1M20D`, `P11M + P1M` is `P12M`. Each field saturates at the
  ends of 32 bits and the time at the ends of a duration.
8. The date moved: the years and the months first, the day cut to the month's last where the month is shorter
   (2026-01-31 plus `P1M` is 2026-02-28), then the days, then the time counted from the date's midnight, of which
   the date is kept — XML Schema 1.1's rule for a date (appendix E): `PT36H` is a day on, `PT-1S` a day back. A
   result past either end of the calendar is that end.
9. `d + -p`.
10. The datetime moved, in its zone: the years, the months and the days on its clock in one step (the same time of the
    clock on the new date, read as [date::at](../date/at.md) reads a time a change skipped or showed twice), then the
    time as elapsed time. `P1D` across a change of the clock is 23 or 25 hours, `PT24H` always 24.
11. `t + -p`.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b`, `p` | the periods |
| `n` | the factor |
| `d` | the date |
| `t` | the datetime |

## Return value

- (1–5) The period.
- (6–7) `*this`.
- (8–9) The date, saturated at the ends of the calendar.
- (10–11) The datetime in `t`'s zone, saturated at the ends of a datetime's range.

## Complexity

Constant; (10–11) a lookup of the zone's changes.

## Exceptions

None.

## Notes

The steps of the calendar are not associative: `P1M` twice from 2026-01-31 is 2026-03-28, `P2M` at once 2026-03-31,
and `(t + P1M) - P1M` need not be `t`. A period of months and days is applied as one: `P1M1D` from 2026-01-31 is
2026-03-01, the month cut first.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    time::period month(0, 1, 0);
    println("{} {} {}", month + time::period(0, 0, 20), month * 3, -month);
    time::date d(2026, 1, 31);
    println("{} {} {}", d + month, d + month * 2, d + time::period(0, 1, 1));
    println("{} {}", d + time::period("PT36H"), d - time::period("PT1S"));
    time::datetime t = time::date(2026, 10, 24).at(12, 0, time::zone("Europe/Warsaw"));
    println("{} {}", t + time::period(0, 0, 1), t + time::period("PT24H"));
}
```

Output:

```text
P1M20D P3M -P1M
2026-02-28 2026-03-31 2026-03-01
2026-02-01 2026-01-30
2026-10-25T12:00:00+01:00 2026-10-25T11:00:00+01:00
```

## See also

- [between](../between.md): the period from one to the other
- [date::add_months](../date/add_months.md), [datetime::add_days](../datetime/add_days.md): one field at a time
- [sgcl::time::period](README.md)
