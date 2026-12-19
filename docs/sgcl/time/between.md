[sgcl](../README.md) › [time](README.md)

# sgcl::time::between

```cpp
period between(const date& a, const date& b) noexcept;            // (1)
period between(const datetime& a, const datetime& b) noexcept;    // (2)
```

The [period](period/README.md) from `a` to `b`, so that `a + between(a, b) == b`.

1. Whole months, as years and months, then the days left. A month is whole where `b`'s day of the month reaches
   `a`'s: from January 31 to February 28 is `P28D`, to March 31 `P2M`. That is java.time's `Period.between` where
   `b` is not before `a`; where it is, the same rule backwards (from March 31 to February 28 is `P-1M`, where
   java.time's `P-1M-3D` does not lead back to February 28). The fields are of one sign, the months under twelve.
2. The same on `a`'s clock and in its zone, a month whole where `b`'s day and time of the clock reach `a`'s; then the
   most days that do not pass `b`, and the time left as elapsed time: under a day, and 25 hours at most on the day of
   a change of the clock. `b` in another zone is read on `a`'s clock.

## Parameters

| Parameter | Description |
|---|---|
| `a` | where the period starts |
| `b` | where it ends |

## Return value

The period, negative in every field when `b` is before `a`.

## Complexity

Constant; (2) a few lookups of the zone's changes.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    time::date born(1990, 5, 20);
    time::period age = time::between(born, time::date(2026, 10, 6));
    println("{} years, {} months, {} days", age.years(), age.months(), age.days());
    println("{} {}", time::between(time::date(2026, 1, 31), time::date(2026, 2, 28)),
            time::between(time::date(2026, 3, 31), time::date(2026, 2, 28)));
    time::zone warsaw("Europe/Warsaw");
    time::datetime a = time::date(2026, 1, 31).at(10, 0, warsaw);
    println(time::between(a, time::date(2026, 3, 1).at(12, 30, warsaw)));
}
```

Output:

```text
36 years, 4 months, 16 days
P28D -P1M
P1M1DT2H30M
```

## See also

- [period](period/README.md)
- [date::days_until](date/days_until.md): the days alone
- [datetime](datetime/README.md): `b - a`, the elapsed time
- [sgcl::time](README.md)
