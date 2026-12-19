[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::unit

```cpp
#include <sgcl/txt/units.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    enum class unit : uint8_t {
        acre, bit, byte, celsius, centimeter, day, degree, fahrenheit, fluid_ounce, foot, gallon, gigabit,
        gigabyte, gram, hectare, hour, inch, kilobit, kilobyte, kilogram, kilometer, liter, megabit, megabyte,
        meter, microsecond, mile, mile_scandinavian, milliliter, millimeter, millisecond, minute, month, nanosecond,
        ounce, percent, petabyte, pound, second, stone, terabit, terabyte, week, yard, year,
        kilometer_per_hour, meter_per_second, mile_per_hour,
    };
}
```

`sgcl::txt::unit` is a unit [format_unit](format_unit.md) writes a measure in: the units ECMA-402 sanctions for
`Intl.NumberFormat`'s unit style, and three speeds, with CLDR's names of them in every locale in three widths and the
plural forms of each language. A unit is not converted: `format_unit(5, unit::mile, l)` writes five miles.

| Value | Description |
|---|---|
| `acre` | acre |
| `bit` | bit |
| `byte` | byte |
| `celsius` | celsius |
| `centimeter` | centimeter |
| `day` | day |
| `degree` | degree |
| `fahrenheit` | fahrenheit |
| `fluid_ounce` | fluid ounce |
| `foot` | foot |
| `gallon` | gallon |
| `gigabit` | gigabit |
| `gigabyte` | gigabyte |
| `gram` | gram |
| `hectare` | hectare |
| `hour` | hour |
| `inch` | inch |
| `kilobit` | kilobit |
| `kilobyte` | kilobyte |
| `kilogram` | kilogram |
| `kilometer` | kilometer |
| `liter` | liter |
| `megabit` | megabit |
| `megabyte` | megabyte |
| `meter` | meter |
| `microsecond` | microsecond |
| `mile` | mile |
| `mile_scandinavian` | mile scandinavian |
| `milliliter` | milliliter |
| `millimeter` | millimeter |
| `millisecond` | millisecond |
| `minute` | minute |
| `month` | month |
| `nanosecond` | nanosecond |
| `ounce` | ounce |
| `percent` | percent |
| `petabyte` | petabyte |
| `pound` | pound |
| `second` | second |
| `stone` | stone |
| `terabit` | terabit |
| `terabyte` | terabyte |
| `week` | week |
| `yard` | yard |
| `year` | year |
| `kilometer_per_hour` | kilometer per hour |
| `meter_per_second` | meter per second |
| `mile_per_hour` | mile per hour |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    for (auto u : {txt::unit::kilometer, txt::unit::hour, txt::unit::celsius, txt::unit::megabyte}) {
        println(txt::format_unit(5, u, txt::locale("pl"), {.width = txt::width::wide}));
    }
}
```

Output:

```text
5 kilometrów
5 godzin
5 stopni Celsjusza
5 megabajtów
```

## See also

- [format_unit](format_unit.md)
- [sgcl::txt](README.md)
