[sgcl](../../README.md) › [async](../README.md) › [pool](README.md)

# sgcl::async::pool\<T\>::size

```cpp
size_t size() const noexcept;
```

The resources alive: the ones out in leases and the idle ones; the ones being made are not counted until they are made.

## Parameters

None.

## Return value

The number of resources alive.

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
    auto a = p.get().wait();
    auto b = p.get().wait();
    println("{}", p.size());
}
```

Output:

```text
2
```

## See also

- [sgcl::async::pool\<T\>](README.md)
