[sgcl](../../README.md) › [async](../README.md) › [pool](README.md)

# sgcl::async::pool\<T\>::closed

```cpp
bool closed() const noexcept;
```

Checks whether the pool is [closed](close.md).

## Parameters

None.

## Return value

`true` once the pool was closed.

## Complexity

Constant: one atomic load.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::pool<int> p([] { return 1; });
    println("{}", p.closed());
    p.close();
    println("{}", p.closed());
}
```

Output:

```text
false
true
```

## See also

- [sgcl::async::pool\<T\>](README.md)
