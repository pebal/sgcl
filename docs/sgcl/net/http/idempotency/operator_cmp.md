[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [idempotency](README.md)

# sgcl::net::http::operator==, operator!= (sgcl::net::http::idempotency)

```cpp
friend bool operator==(const idempotency& a, const idempotency& b) noexcept;
```

Checks whether `a` and `b` are handles of the same store of keys: copies of one handle, not two middlewares made apart, even of the same options. `a != b` is `!(a == b)`, rewritten by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the handles to compare |

## Return value

`true` when the two share one store of keys; `false` otherwise.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::http::idempotency keys;
    net::http::idempotency copy = keys;
    net::http::idempotency other;
    println("{} {} {}", keys == copy, keys == other, keys != other);
}
```

Output:

```text
true false true
```

## See also

- [(constructor)](idempotency.md)
- [sgcl::net::http::idempotency](README.md)
