[sgcl](../../README.md) › [time](../README.md) › [period](README.md)

# sgcl::time::period::normalized

```cpp
constexpr period normalized() const noexcept;
```

The months brought into years, twelve to a year, the two of one sign: `P1Y14M` is `P2Y2M`, `P1Y-2M` is `P10M`. The days and the time stay as they are, since a month has no fixed number of days, nor a day of a zone a fixed number of hours: Java's `Period.normalized`.

## Parameters

None.

## Return value

The period with its months under twelve; the years saturated at the ends of 32 bits.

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
    println("{} {} {}", time::period(1, 14, 3).normalized(), time::period(1, -2, 0).normalized(),
            time::period(0, -25, 0).normalized());
}
```

Output:

```text
P2Y2M3D P10M -P2Y1M
```

## See also

- [months](months.md)
- [sgcl::time::period](README.md)
