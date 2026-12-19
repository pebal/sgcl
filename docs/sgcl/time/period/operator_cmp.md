[sgcl](../../README.md) › [time](../README.md) › [period](README.md)

# sgcl::time::operator==, operator!= (sgcl::time::period)

```cpp
friend constexpr bool operator==(const period& a, const period& b) noexcept;
```

Whether the two periods have the same fields. `P1Y` is not `P12M`, nor `P1D` `PT24H`: they lead to different times
from some dates, and a period is the fields it was given. To compare what two periods mean, compare the times they
lead to, or their [normalized](normalized.md) forms for the years and months. There is no order: `P1M` and `P30D`
are longer than each other from different dates. `!=` is the negation.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the periods |

## Return value

`true` when the years, the months, the days and the time are the same.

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
    time::period year(1, 0, 0), months(0, 12, 0);
    println("{} {}", year == months, year == months.normalized());
    println("{}", time::period("P2W") == time::period(0, 0, 14));
}
```

Output:

```text
false true
true
```

## See also

- [normalized](normalized.md)
- [sgcl::time::period](README.md)
