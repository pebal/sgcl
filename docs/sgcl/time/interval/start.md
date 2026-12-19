[sgcl](../../README.md) › [time](../README.md) › [interval](README.md)

# sgcl::time::interval::start

```cpp
datetime start() const noexcept;
```

The first instant of the interval, in the zone it was given in.

## Parameters

None.

## Return value

The start.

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
    time::interval i("2026-03-01T09:00+01:00/PT8H");
    println("{} {}", i.start(), i.end());
}
```

Output:

```text
2026-03-01T09:00:00+01:00 2026-03-01T17:00:00+01:00
```

## See also

- [length](length.md)
- [sgcl::time::interval](README.md)
