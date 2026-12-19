[sgcl](../../README.md) › [core](../README.md) › [stacktrace_entry](README.md)

# sgcl::stacktrace_entry::source_line

```cpp
uint32_t source_line() const;
```

The line of the call in [source_file](source_file.md); 0 when unknown.

## Parameters

None.

## Return value

The line.

## Complexity

Logarithmic in the image's rows once its index is made.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/stacktrace.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println("{}", stacktrace::current()[0].source_line());
}
```

Sample output:

```text
0
```

## See also

- [sgcl::stacktrace_entry](README.md)
