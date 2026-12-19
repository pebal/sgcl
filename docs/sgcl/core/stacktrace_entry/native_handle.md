[sgcl](../../README.md) › [core](../README.md) › [stacktrace_entry](README.md)

# sgcl::stacktrace_entry::native_handle

```cpp
constexpr uintptr_t native_handle() const noexcept;
```

The frame's address: the return address, the instruction after the call (what `atos` and `llvm-symbolizer` are given less one).

## Parameters

None.

## Return value

The address; 0 for an empty entry.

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
    stacktrace_entry e = stacktrace::current()[0];
    println("{:#x}", e.native_handle());
}
```

Sample output:

```text
0x100de8b3c
```

## See also

- [sgcl::stacktrace_entry](README.md)
