[sgcl](../../README.md) › [core](../README.md) › [stacktrace_entry](README.md)

# sgcl::stacktrace_entry::description

```cpp
string description() const;
```

The function's name, demangled: from the image's debug map or symbol table (local functions included), else the system's `dladdr`; `""` when none names it.

## Parameters

None.

## Return value

The name.

## Complexity

Constant once the image is read; its first reading is linear in its symbols.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/stacktrace.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println("{}", stacktrace::current()[0].description());
}
```

Output:

```text
main
```

## See also

- [sgcl::stacktrace_entry](README.md)
