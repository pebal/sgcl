[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::duration_options

```cpp
#include <sgcl/txt/units.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    struct duration_options {
        txt::width width = txt::width::abbreviated;
        bool digital = false;
    };
}
```

`sgcl::txt::duration_options` says how [format_duration](format_duration.md) writes a span of time: by its units in a
width (`Intl.DurationFormat`'s styles `long`, `short` and `narrow`), or with the hours, minutes and seconds in digits
as the locale's clock writes them (its style `digital`).

## Member objects

| Field | Description |
|---|---|
| `width` | the width of the units' names ([width](width.md)); `abbreviated` by default |
| `digital` | the hours, minutes and seconds as `1:05:03`, the days and longer still by their units; `false` by default |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>
#include <chrono>

using namespace sgcl;

int main() {
    duration d = std::chrono::minutes(65) + std::chrono::seconds(3);
    println(txt::format_duration(d, txt::locale("en"), {.width = txt::width::wide}));
    println(txt::format_duration(d, txt::locale("en"), {.width = txt::width::narrow}));
    println(txt::format_duration(d, txt::locale("en"), {.digital = true}));
}
```

Output:

```text
1 hour, 5 minutes, 3 seconds
1h 5m 3s
1:05:03
```

## See also

- [format_duration](format_duration.md)
- [sgcl::txt](README.md)
