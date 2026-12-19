[sgcl](../README.md) › [time](README.md)

# sgcl::time::calendar_of

```cpp
calendar calendar_of(const txt::locale& l) noexcept;
```

The calendar a locale writes dates in: its `-u-ca-` keyword where it names one of the module's
([txt::locale::calendar_keyword](../txt/locale/calendar_keyword.md): `th-TH-u-ca-gregory`, `ja-u-ca-japanese`,
`ar-SA-u-ca-islamic-umalqura`), else the calendar its region prefers when that is not the Gregorian (CLDR's
calendarPreference: Thailand the Buddhist, Iran and Afghanistan the Persian), else the Gregorian. A keyword of a
calendar the module does not count in (`chinese`, `indian`) is the Gregorian. The datetime and date `format` of a
locale writes in this calendar ([Localized](README.md#localized)).

## Parameters

| Parameter | Description |
|---|---|
| `l` | the locale |

## Return value

The calendar.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/time.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    for (const char* tag : {"pl", "th-TH", "fa-IR", "ja-JP", "ja-JP-u-ca-japanese", "th-TH-u-ca-gregory"}) {
        println("{} {}", tag, int(time::calendar_of(txt::locale(tag))));
    }
}
```

Output:

```text
pl 0
th-TH 1
fa-IR 3
ja-JP 0
ja-JP-u-ca-japanese 2
th-TH-u-ca-gregory 0
```

## See also

- [calendar](calendar.md)
- [date_format](date_format/README.md)
- [time](README.md)
