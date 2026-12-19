[sgcl](../../README.md) › [core](../README.md) › [stacktrace](README.md)

# sgcl::stacktrace::begin

```cpp
const_iterator begin() const noexcept;
```

An iterator to the first frame: a random-access iterator whose element is a `stacktrace_entry`, made from its address as it is read.

## Parameters

None.

## Return value

The iterator.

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
    stacktrace t = stacktrace::current(0, 2);
    for (stacktrace_entry e : t) {
        println("{}", bool(e));
    }
}
```

Output:

```text
true
true
```

## See also

- [sgcl::stacktrace](README.md)
