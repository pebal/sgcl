[sgcl](../README.md) › [time](README.md)

# sgcl::time::from_calendar

```cpp
expected<date, error> from_calendar(const calendar_date& c) noexcept;
```

The date of a calendar's date, or why there is none: a day past its month's end, a month the year does not have (the
Hebrew Adar I in a common year), a Japanese year that is not in its era or an era CLDR does not have, a Gregorian year
below 1 or an era other than 0 (BC) and 1 (AD), a day outside the range of a date.

## Parameters

| Parameter | Description |
|---|---|
| `c` | the date of the calendar |

## Return value

The date, or an [error](error/README.md).

## Complexity

Constant; the Umm al-Qura calendar walks its table.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    println(*time::from_calendar({time::calendar::islamic_umalqura, 0, 1447, 9, 1}));
    println(time::from_calendar({time::calendar::hebrew, 0, 5786, 6, 1}).error().message());
    println(*time::from_calendar({time::calendar::buddhist, 0, 2569, 1, 1}));
}
```

Output:

```text
2026-02-18
no such day in the calendar
2026-01-01
```

## See also

- [to_calendar](to_calendar.md)
- [time](README.md)
