[sgcl](../../README.md) › [core](../README.md) › [stacktrace](README.md)

# sgcl::stacktrace::at

```cpp
stacktrace_entry at(size_t i) const;
```

Frame `i`, checked: `out_of_range` past the end.

## Parameters

| Parameter | Description |
|---|---|
| `i` | the frame |

## Return value

The entry.

## Complexity

Constant.

## Exceptions

- `out_of_range` when `i >= size()`.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/stacktrace.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    stacktrace t = stacktrace::current(0, 1);
    println("{}", t.at(0).description());
    try {
        t.at(1);
    } catch (const out_of_range&) {
        println("one frame");
    }
}
```

Output:

```text
main
one frame
```

## See also

- [sgcl::stacktrace](README.md)
