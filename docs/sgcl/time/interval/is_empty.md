[sgcl](../../README.md) › [time](../README.md) › [interval](README.md)

# sgcl::time::interval::is_empty

```cpp
bool is_empty() const noexcept;
```

Whether the interval has no instant: its end is not after its start.

## Parameters

None.

## Return value

`true` for an empty interval.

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
    println("{} {}", time::interval().is_empty(), time::interval("2026-01-01/P1D").is_empty());
}
```

Output:

```text
true false
```

## See also

- [length](length.md)
- [sgcl::time::interval](README.md)
