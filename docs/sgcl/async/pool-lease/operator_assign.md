[sgcl](../../README.md) › [async](../README.md) › [pool](../pool/README.md) › [lease](README.md)

# sgcl::async::pool\<T\>::lease::operator=

```cpp
lease& operator=(lease&& other);            // (1)
lease& operator=(const lease&) = delete;    // (2)
```

1. Gives this lease's resource back to its pool, if it holds one, then takes the resource of `other` over.
2. A lease is not copyable.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the lease whose resource is taken over |

## Return value

`*this`.

## Complexity

Constant: the return of the resource held, and a move of `T`.

## Exceptions

What the move of `T` throws.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::pool<int> p([n = 0]() mutable { return ++n; });
    auto a = p.get().wait();
    auto b = p.get().wait();
    *a = std::move(*b);  // the first given back
    println("{} {}", **a, p.idle());
}
```

Output:

```text
2 1
```

## See also

- [(constructor)](pool-lease.md): a lease taken over
- [sgcl::async::pool\<T\>::lease](README.md)
