[sgcl](../../README.md) › [async](../README.md) › [pool](README.md)

# sgcl::async::operator==, operator!= (sgcl::async::pool)

```cpp
friend bool operator==(const pool& a, const pool& b) noexcept;
```

Checks whether two pools are the same: a copy of a pool is. `!=` is its negation, rewritten by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the pools to compare |

## Return value

`true` when `a` and `b` share their state.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::pool<int> a([] { return 1; });
    async::pool<int> b = a;
    async::pool<int> c([] { return 1; });
    println("{} {}", a == b, a == c);
}
```

Output:

```text
true false
```

## See also

- [(constructor)](pool.md): a copy shares the pool
- [sgcl::async::pool\<T\>](README.md)
