[sgcl](../../README.md) › [core](../README.md) › [stacktrace](README.md)

# sgcl::stacktrace::operator[]

```cpp
stacktrace_entry operator[](size_t i) const noexcept;
```

Frame `i`, 0 the innermost; an empty entry past the end.

## Parameters

| Parameter | Description |
|---|---|
| `i` | the frame |

## Return value

The entry.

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
    stacktrace t = stacktrace::current();
    println("{} {}", t[0].description(), bool(t[t.size()]));
}
```

Output:

```text
main false
```

## See also

- [sgcl::stacktrace](README.md)
