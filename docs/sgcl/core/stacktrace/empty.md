[sgcl](../../README.md) › [core](../README.md) › [stacktrace](README.md)

# sgcl::stacktrace::empty

```cpp
bool empty() const noexcept;
```

Whether the trace holds no frame.

## Parameters

None.

## Return value

`size() == 0`.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/stacktrace.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println("{} {}", stacktrace().empty(), stacktrace::current().empty());
}
```

Output:

```text
true false
```

## See also

- [sgcl::stacktrace](README.md)
