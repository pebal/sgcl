[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::format_duration

```cpp
string format_duration(const duration& d, const locale& l = {}, const duration_options& o = {});           // (1)
string format_duration(const duration_fields& f, const locale& l = {}, const duration_options& o = {});    // (2)
```

A span of time of several units as the locale writes it, `Intl.DurationFormat`: each field that is not zero by its
unit, from the longest, joined as the parts of one measure (`1 godz. i 5 min`, `1 hr, 5 min, 3 sec`); a negative
duration's sign on its first field; a duration of nothing is zero seconds. With `digital`, the days and longer by their
units and the hours, minutes and seconds in digits by the locale's pattern (`1:05:03`), the seconds with the fraction
there is.

1. A [duration](../core/duration/README.md): its days, hours, minutes, seconds, milliseconds, microseconds and
   nanoseconds.
2. The fields as they are given ([duration_fields](duration_fields.md)): years and months too, nothing carried. Every
   field has the same sign, as `Intl.DurationFormat` requires: fields of mixed signs (`{.days = 1, .hours = -1}`)
   are a mistake of the program, which a Debug build stops at with an assertion. A Release build writes them with the
   first field's sign and the others' magnitudes; with `digital` it sums the hours, minutes, seconds and their
   fractions and writes the sum's sign once (`{.hours = -1, .nanoseconds = 1}` is `-0:59:59.999999999`).

## Parameters

| Parameter | Description |
|---|---|
| `d` | the span |
| `f` | the fields |
| `l` | the locale |
| `o` | the width, or digits |

## Return value

The text.

## Complexity

Linear in the number of fields.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>
#include <chrono>

using namespace sgcl;

int main() {
    using namespace std::chrono_literals;
    txt::locale pl("pl");
    println(txt::format_duration(65min, pl));
    println(txt::format_duration(65min + 3s, pl, {.width = txt::width::wide}));
    println(txt::format_duration(-90s, txt::locale("en")));
    println(txt::format_duration(26h + 5min + 3500ms, pl, {.digital = true}));
    println(txt::format_duration(duration(), txt::locale("en")));
}
```

Output:

```text
1 godz. i 5 min
1 godzina, 5 minut i 3 sekundy
-1 min, 30 sec
1 dzień i 2:05:03,5
0 sec
```

## See also

- [duration_options](duration_options.md), [duration_fields](duration_fields.md)
- [format_unit](format_unit.md)
- [format_relative](format_relative.md): a time relative to now
- [sgcl::txt](README.md)
