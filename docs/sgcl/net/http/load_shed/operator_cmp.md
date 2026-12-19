[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [load_shed](README.md)

# sgcl::net::http::operator==, operator!= (sgcl::net::http::load_shed)

```cpp
friend bool operator==(const load_shed& a, const load_shed& b) noexcept;
```

Checks whether `a` and `b` are handles of the same state: copies of one handle, which shed their routes together, not two middlewares made apart, which shed apart. `a != b` is `!(a == b)`, rewritten by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the handles to compare |

## Return value

`true` when the two share one state; `false` otherwise.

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
    net::http::load_shed shed;
    net::http::load_shed copy = shed;
    net::http::load_shed other;
    println("{} {} {}", shed == copy, shed == other, shed != other);
}
```

Output:

```text
true false true
```

## See also

- [(constructor)](load_shed.md)
- [sgcl::net::http::load_shed](README.md)
