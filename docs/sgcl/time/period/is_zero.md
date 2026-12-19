[sgcl](../../README.md) › [time](../README.md) › [period](README.md)

# sgcl::time::period::is_zero

```cpp
constexpr bool is_zero() const noexcept;
```

Whether every field is zero: `P0D`, `PT0S`, a period of nothing. `P1M-1M`, which is no text, is not built; `period(0, 1, -30)` is not zero, though from some dates it leads to the same day.

## Parameters

None.

## Return value

`true` when the years, the months, the days and the time are all zero.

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
    println("{} {} {}", time::period().is_zero(), time::period("PT0S").is_zero(), time::period(0, 1, -30).is_zero());
}
```

Output:

```text
true true false
```

## See also

- [operator==](operator_cmp.md): the fields compared
- [sgcl::time::period](README.md)
