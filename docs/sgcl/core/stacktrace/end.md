[sgcl](../../README.md) › [core](../README.md) › [stacktrace](README.md)

# sgcl::stacktrace::end

```cpp
const_iterator end() const noexcept;
```

An iterator past the last frame.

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
    println("{}", t.end() - t.begin());
}
```

Output:

```text
2
```

## See also

- [sgcl::stacktrace](README.md)
