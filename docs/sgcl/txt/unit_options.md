[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::unit_options

```cpp
#include <sgcl/txt/units.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    struct unit_options {
        txt::width width = txt::width::abbreviated;
        number_options number = {};
    };
}
```

`sgcl::txt::unit_options` says how [format_unit](format_unit.md) and [format_bytes](format_bytes.md) write a measure:
the width of the unit's name — `wide` "5 kilometrów", `abbreviated` "5 km", `narrow` the shortest a locale has — and
the options of the number ([number_options](number_options.md): its fraction digits, its grouping, its sign).

## Member objects

| Field | Description |
|---|---|
| `width` | the width of the unit's name ([width](width.md)); `abbreviated` by default, as `Intl.NumberFormat`'s `short` |
| `number` | how the number is written; the decimal style's defaults, at most three fraction digits |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::locale pl("pl");
    println(txt::format_unit(2.5, txt::unit::hour, pl));
    println(txt::format_unit(2.5, txt::unit::hour, pl, {.width = txt::width::wide}));
    println(txt::format_unit(2.5, txt::unit::hour, pl, {.number = {.min_fraction = 2}}));
}
```

Output:

```text
2,5 godz.
2,5 godziny
2,50 godz.
```

## See also

- [format_unit](format_unit.md)
- [sgcl::txt](README.md)
