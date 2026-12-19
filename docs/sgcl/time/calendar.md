[sgcl](../README.md) › [time](README.md)

# sgcl::time::calendar

```cpp
#include <sgcl/time/calendar.h>   // or <sgcl/time.h>

namespace sgcl::time {
    enum class calendar : uint8_t {
        gregorian,
        buddhist,
        japanese,
        persian,
        islamic,
        islamic_civil,
        islamic_umalqura,
        hebrew,
    };
}
```

`sgcl::time::calendar` is a calendar the module counts days in beside the Gregorian one of its
[date](date/README.md): what [to_calendar](to_calendar.md) turns a date into, what [from_calendar](from_calendar.md)
reads back, and what a locale writes its dates in ([calendar_of](calendar_of.md), [Localized](README.md#localized)).
Each is written from its definition: the Buddhist years 543 ahead of the Gregorian; the Japanese eras from CLDR's table
of their starts; the Persian (solar Hijri) by its arithmetic of a 33-year cycle, the leap day of 78 of its years from
1502 AP (2123) on moved a year later as ICU moves it; the tabular Islamic by its 30-year cycle from 16 July 622; the Umm
al-Qura by its table of the month lengths of 1300 to 1600 AH, the tabular calendar outside it; the Hebrew by the molad
and the postponements of Rosh Hashanah (Reingold and Dershowitz, Calendrical Calculations). The Chinese and the Indian
calendars, which are astronomical, are not counted.

| Value | Description |
|---|---|
| `gregorian` | the Gregorian calendar of the module; eras BC 0 and AD 1 |
| `buddhist` | the Buddhist calendar of Thailand: the Gregorian months, the years from 543 BC (era BE) |
| `japanese` | the Gregorian months, the years of the eras from Taika (645) to Reiwa (2019), numbered as CLDR numbers them |
| `persian` | the solar Hijri calendar of Iran and Afghanistan: six months of 31 days, five of 30, Esfand 29 or 30 |
| `islamic` | the tabular Islamic calendar (the civil epoch); twelve months of 30 and 29 days by turns |
| `islamic_civil` | the same, as CLDR's `islamic-civil` |
| `islamic_umalqura` | the Umm al-Qura calendar of Saudi Arabia, by its table |
| `hebrew` | the Hebrew calendar: months from Tishri, Adar I in a leap year |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    time::date d(2026, 10, 6);
    for (auto c : {time::calendar::buddhist, time::calendar::japanese, time::calendar::persian,
                   time::calendar::islamic_umalqura, time::calendar::hebrew}) {
        time::calendar_date x = time::to_calendar(d, c);
        println("{} {} {} {}", x.era, x.year, x.month, x.day);
    }
}
```

Output:

```text
0 2569 10 6
236 8 10 6
0 1405 7 14
0 1448 4 25
0 5787 1 25
```

## See also

- [calendar_date](calendar_date.md), [to_calendar](to_calendar.md), [from_calendar](from_calendar.md)
- [calendar_of](calendar_of.md): a locale's calendar
- [date](date/README.md)
- [time](README.md)
