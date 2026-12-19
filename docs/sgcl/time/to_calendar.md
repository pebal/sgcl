[sgcl](../README.md) › [time](README.md)

# sgcl::time::to_calendar

```cpp
calendar_date to_calendar(const date& d, calendar c) noexcept;
```

The date in a calendar: its era, the year of the era, the month and the day there ([calendar_date](calendar_date.md)).
A Japanese date before the first era is in era 0, Taika, its year 0 or below (601 is Taika -43), as ICU counts it.

## Parameters

| Parameter | Description |
|---|---|
| `d` | the date |
| `c` | the calendar |

## Return value

The date of the calendar.

## Complexity

Constant; the Umm al-Qura calendar walks its table, some 300 years at most.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    time::calendar_date x = time::to_calendar(time::date(2019, 5, 1), time::calendar::japanese);
    println("{} {} {} {}", x.era, x.year, x.month, x.day);
    time::calendar_date h = time::to_calendar(time::date(2024, 3, 25), time::calendar::hebrew);
    println("{} {} {}", h.year, h.month, h.day);
}
```

Output:

```text
236 1 5 1
5784 7 15
```

## See also

- [from_calendar](from_calendar.md)
- [calendar](calendar.md)
- [time](README.md)
