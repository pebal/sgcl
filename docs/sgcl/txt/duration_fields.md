[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::duration_fields

```cpp
#include <sgcl/txt/units.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    struct duration_fields {
        int64_t years = 0;
        int64_t months = 0;
        int64_t weeks = 0;
        int64_t days = 0;
        int64_t hours = 0;
        int64_t minutes = 0;
        int64_t seconds = 0;
        int64_t milliseconds = 0;
        int64_t microseconds = 0;
        int64_t nanoseconds = 0;
    };
}
```

`sgcl::txt::duration_fields` is a duration by its fields, `Intl.DurationFormat`'s duration record: for a span that is
not a count of nanoseconds — years and months of a calendar, a [period](../time/period/README.md)'s fields — given to
[format_duration](format_duration.md) as they are, nothing carried from one field into the next. The fields share one
sign: a negative duration has every field that is not zero negative (format_duration stops a Debug build at fields of
mixed signs).

## Member objects

| Field | Description |
|---|---|
| `years`, `months`, `weeks`, `days` | the fields of the calendar; 0 by default |
| `hours`, `minutes`, `seconds` | the fields of the clock; 0 by default |
| `milliseconds`, `microseconds`, `nanoseconds` | the fractions of a second; 0 by default |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::duration_fields contract{.years = 1, .months = 6};
    println(txt::format_duration(contract, txt::locale("pl"), {.width = txt::width::wide}));
}
```

Output:

```text
1 rok i 6 miesięcy
```

## See also

- [format_duration](format_duration.md)
- [sgcl::txt](README.md)
