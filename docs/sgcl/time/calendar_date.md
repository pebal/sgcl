[sgcl](../README.md) › [time](README.md)

# sgcl::time::calendar_date

```cpp
#include <sgcl/time/calendar.h>   // or <sgcl/time.h>

namespace sgcl::time {
    struct calendar_date {
        time::calendar calendar = time::calendar::gregorian;
        int era = 1;
        int year = 1970;
        int month = 1;
        int day = 1;

        friend constexpr bool operator==(const calendar_date&, const calendar_date&) noexcept = default;
    };
}
```

`sgcl::time::calendar_date` is a date of a [calendar](calendar.md): its era, the year of the era, its month and day. The
eras are numbered as CLDR numbers them: the Japanese calendar's from Taika 0 to Reiwa 236, the Gregorian's BC 0 and AD
1, one era 0 for the others. The Hebrew months are counted from Tishri 1 to Elul 13, Adar I the sixth in a leap year and
no sixth month in a common one, Adar (Adar II in a leap year) the seventh, as CLDR names them.

## Member objects

| Field | Description |
|---|---|
| `calendar` | the calendar; `gregorian` by default |
| `era` | the era; 1 by default (AD) |
| `year` | the year of the era; 1970 by default |
| `month` | the month, 1 to 12 (the Hebrew 1 to 13); 1 by default |
| `day` | the day of the month; 1 by default |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    time::calendar_date nowruz{time::calendar::persian, 0, 1405, 1, 1};
    println(*time::from_calendar(nowruz));
    println(time::to_calendar(time::date(2026, 3, 21), time::calendar::persian) == nowruz);
}
```

Output:

```text
2026-03-21
true
```

## See also

- [to_calendar](to_calendar.md), [from_calendar](from_calendar.md)
- [time](README.md)
