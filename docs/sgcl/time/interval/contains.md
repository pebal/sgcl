[sgcl](../../README.md) › [time](../README.md) › [interval](README.md)

# sgcl::time::interval::contains

```cpp
bool contains(const datetime& t) const noexcept;
```

Whether `t` is in the interval: at or after the start and before the end, in any zone.

## Parameters

| Parameter | Description |
|---|---|
| `t` | the instant |

## Return value

`true` when `start() <= t < end()`.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    time::interval day("2026-01-01T00:00Z/P1D");
    for (const char* t : {"2026-01-01T00:00:00Z", "2026-01-01T23:59:59Z", "2026-01-02T00:00:00Z"}) {
        println("{} {}", t, day.contains(time::datetime(t, time::rfc3339)));
    }
}
```

Output:

```text
2026-01-01T00:00:00Z true
2026-01-01T23:59:59Z true
2026-01-02T00:00:00Z false
```

## See also

- [overlaps](overlaps.md)
- [sgcl::time::interval](README.md)
