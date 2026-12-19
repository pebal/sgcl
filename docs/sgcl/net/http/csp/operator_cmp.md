[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [csp](README.md)

# sgcl::net::http::operator==, operator!= (sgcl::net::http::csp)

```cpp
friend bool operator==(const csp& a, const csp& b) noexcept;
```

Checks whether `a` and `b` are handles of the same policy: copies of one handle, not two middlewares made apart, even of one policy. `a != b` is `!(a == b)`, rewritten by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the handles to compare |

## Return value

`true` when the two share one policy; `false` otherwise.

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
    net::http::csp policy;
    net::http::csp copy = policy;
    net::http::csp other;
    println("{} {} {}", policy == copy, policy == other, policy != other);
}
```

Output:

```text
true false true
```

## See also

- [(constructor)](csp.md)
- [sgcl::net::http::csp](README.md)
