[sgcl](../../README.md) › [core](../README.md) › [stacktrace](README.md)

# sgcl::stacktrace::size

```cpp
size_t size() const noexcept;
```

The number of frames.

## Parameters

None.

## Return value

The number of frames.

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
    println("{} {}", stacktrace().size(), stacktrace::current(0, 2).size());
}
```

Output:

```text
0 2
```

## See also

- [sgcl::stacktrace](README.md)
