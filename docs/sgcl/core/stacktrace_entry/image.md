[sgcl](../../README.md) › [core](../README.md) › [stacktrace_entry](README.md)

# sgcl::stacktrace_entry::image

```cpp
string image() const;
```

The path of the executable or the shared library holding the frame, as the system loaded it.

## Parameters

None.

## Return value

The path; `""` for an empty entry.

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
    println("{}", stacktrace::current()[0].image().empty());
}
```

Output:

```text
false
```

## See also

- [sgcl::stacktrace_entry](README.md)
