[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::format_bytes

```cpp
string format_bytes(uint64_t bytes, const locale& l = {}, const unit_options& o = {});
```

A size of data in the unit that fits it: bytes, or kilobytes, megabytes, gigabytes, terabytes and petabytes of a
thousand of the one before — as storage and networks count — with one fraction digit under 10 of the unit and none
from 10 up (`1,2 MB`, `15 MB`, `512 B`), unless the number's options say how many. The units of 1024 are not CLDR's
and are not written.

## Parameters

| Parameter | Description |
|---|---|
| `bytes` | the size |
| `l` | the locale |
| `o` | the width and the number's options |

## Return value

The text.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::locale pl("pl");
    for (uint64_t n : {512ull, 1234567ull, 15000000ull, 3999999999999ull}) {
        println(txt::format_bytes(n, pl));
    }
    println(txt::format_bytes(1234567, txt::locale("en"), {.width = txt::width::wide}));
}
```

Output:

```text
512 B
1,2 MB
15 MB
4 TB
1.2 megabytes
```

## See also

- [format_unit](format_unit.md)
- [sgcl::txt](README.md)
