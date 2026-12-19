[sgcl](../../README.md) › [core](../README.md) › [stacktrace](README.md)

# sgcl::operator== (sgcl::stacktrace)

```cpp
friend bool operator==(const stacktrace& a, const stacktrace& b) noexcept;
```

Whether two traces hold the same frames, in the same order.

## Parameters

| Parameter | Description |
|---|---|
| `a, b` | the traces |

## Return value

Whether they are equal.

## Complexity

Linear in the frames.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/stacktrace.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    stacktrace a = stacktrace::current(0, 1);
    stacktrace b = a;
    println("{} {}", a == b, a == stacktrace());
}
```

Output:

```text
true false
```

## See also

- [sgcl::stacktrace](README.md)
