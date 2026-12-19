[sgcl](../../README.md) › [async](../README.md) › [pool](README.md)

# sgcl::async::pool\<T\>::idle

```cpp
size_t idle() const noexcept;
```

The idle resources: given back and not yet handed out again or dropped.

## Parameters

None.

## Return value

The number of idle resources.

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
    {
        auto a = p.get().wait();
        println("{}", p.idle());
    }
    println("{}", p.idle());
}
```

Output:

```text
0
1
```

## See also

- [sgcl::async::pool\<T\>](README.md)
