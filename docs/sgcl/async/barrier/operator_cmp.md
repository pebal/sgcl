[sgcl](../../README.md) › [async](../README.md) › [barrier](README.md)

# sgcl::async::operator==, operator!= (sgcl::async::barrier)

```cpp
friend bool operator==(const barrier& a, const barrier& b) noexcept;
```

Checks whether two barriers are the same: a copy of a barrier is. `!=` is its negation, rewritten by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the barriers to compare |

## Return value

`true` when `a` and `b` share their state.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::barrier a(2);
    async::barrier b = a;
    async::barrier c(2);
    println("{} {}", a == b, a == c);
}
```

Output:

```text
true false
```

## See also

- [(constructor)](barrier.md): a copy shares the barrier
- [sgcl::async::barrier](README.md)
