[sgcl](../../README.md) › [core](../README.md) › [stacktrace_entry](README.md)

# sgcl::stacktrace_entry::source_file

```cpp
string source_file() const;
```

The source file of the call, from the image's DWARF (DWARF 2 to 5); `""` when the image has none (a build without `-g`).

## Parameters

None.

## Return value

The path.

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
    stacktrace_entry e = stacktrace::current()[0];
    println("file: '{}' line {}", e.source_file(), e.source_line());
}
```

Sample output:

```text
file: '' line 0
```

## See also

- [sgcl::stacktrace_entry](README.md)
