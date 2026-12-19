[sgcl](../../README.md) › [core](../README.md) › [stacktrace_entry](README.md)

# sgcl::stacktrace_entry::operator bool

```cpp
constexpr explicit operator bool() const noexcept;
```

Whether the entry is a frame.

## Parameters

None.

## Return value

`native_handle() != 0`.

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
    println("{} {}", bool(stacktrace::current()[0]), bool(stacktrace_entry()));
}
```

Output:

```text
true false
```

## See also

- [sgcl::stacktrace_entry](README.md)
