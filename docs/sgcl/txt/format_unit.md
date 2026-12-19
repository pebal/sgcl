[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::format_unit

```cpp
template<class T>
string format_unit(T value, unit u, const locale& l = {}, const unit_options& o = {});
```

A measure as the locale writes it: the number by the locale's decimal format and the options' digits, in the unit's
pattern of the width for the plural form of the number as written — `5,2 km`, `3 godziny`, `1,0 kilometra` (a number
written with a fraction is not of the form of one). `T` is any arithmetic type but `bool`. Nothing is converted: the
unit is the value's.

## Parameters

| Parameter | Description |
|---|---|
| `value` | the number |
| `u` | its unit |
| `l` | the locale; the default one when not given |
| `o` | the width and the number's options |

## Return value

The text.

## Complexity

Linear in the length of the result.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::locale pl("pl");
    println(txt::format_unit(5.2, txt::unit::kilometer, pl));
    for (int n : {1, 2, 5, 22}) {
        println(txt::format_unit(n, txt::unit::hour, pl, {.width = txt::width::wide}));
    }
    println(txt::format_unit(1.0, txt::unit::kilometer, pl, {.width = txt::width::wide, .number = {.min_fraction = 1}}));
    println(txt::format_unit(65, txt::unit::mile_per_hour, txt::locale("en")));
}
```

Output:

```text
5,2 km
1 godzina
2 godziny
5 godzin
22 godziny
1,0 kilometra
65 mph
```

## See also

- [unit](unit.md), [unit_options](unit_options.md)
- [format_bytes](format_bytes.md), [format_duration](format_duration.md)
- [format_number](format_number.md)
- [sgcl::txt](README.md)
