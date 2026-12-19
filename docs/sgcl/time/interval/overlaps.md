[sgcl](../../README.md) › [time](../README.md) › [interval](README.md)

# sgcl::time::interval::overlaps

```cpp
bool overlaps(const interval& other) const noexcept;
```

Whether the two intervals share an instant. Two that only touch, one ending where the other starts, do not; an empty interval overlaps nothing.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the other interval |

## Return value

`true` when an instant is in both.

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
    time::interval morning("2026-01-01T08:00Z/PT4H");
    println("{} {}", morning.overlaps(time::interval("2026-01-01T11:00Z/PT2H")),
            morning.overlaps(time::interval("2026-01-01T12:00Z/PT2H")));
}
```

Output:

```text
true false
```

## See also

- [contains](contains.md)
- [sgcl::time::interval](README.md)
