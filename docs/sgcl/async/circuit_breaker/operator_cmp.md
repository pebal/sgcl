[sgcl](../../README.md) › [async](../README.md) › [circuit_breaker](README.md)

# sgcl::async::operator==, operator!= (sgcl::async::circuit_breaker)

```cpp
friend bool operator==(const circuit_breaker& a, const circuit_breaker& b) noexcept;
```

Checks whether two breakers are the same: a copy of a breaker is. `!=` is its negation, rewritten by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the breakers to compare |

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
    async::circuit_breaker a;
    async::circuit_breaker b = a;
    async::circuit_breaker c;
    println("{} {}", a == b, a == c);
}
```

Output:

```text
true false
```

## See also

- [(constructor)](circuit_breaker.md): a copy shares the breaker
- [sgcl::async::circuit_breaker](README.md)
