[sgcl](../../README.md) › [core](../README.md) › [stacktrace_entry](README.md)

# sgcl::stacktrace_entry::stacktrace_entry

```cpp
constexpr stacktrace_entry() noexcept = default;
```

An empty entry: no frame. An entry of a frame comes from a [stacktrace](../stacktrace/README.md).

## Parameters

None.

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
    stacktrace_entry e;
    println("{} {}", bool(e), e.native_handle());
}
```

Output:

```text
false 0
```

## See also

- [sgcl::stacktrace_entry](README.md)
