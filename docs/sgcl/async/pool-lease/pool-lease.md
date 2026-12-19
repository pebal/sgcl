[sgcl](../../README.md) › [async](../README.md) › [pool](../pool/README.md) › [lease](README.md)

# sgcl::async::pool\<T\>::lease::lease

```cpp
lease(lease&& other) noexcept(std::is_nothrow_move_constructible_v<T>);    // (1)
lease(const lease&) = delete;                                              // (2)
```

1. Takes the resource of `other` over; `other` holds nothing after it.
2. A lease is not copyable: one resource, one holder.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the lease whose resource is taken over |

## Complexity

Constant: a move of `T`.

## Exceptions

What the move constructor of `T` throws.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::pool<int> p([] { return 5; });
    auto got = p.get().wait();
    async::pool<int>::lease mine = std::move(*got);
    println("{} {}", (bool)*got, *mine);
}
```

Output:

```text
false 5
```

## See also

- [operator=](operator_assign.md): the same into a lease that may hold one
- [sgcl::async::pool\<T\>::lease](README.md)
