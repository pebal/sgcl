[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [uploads](README.md)

# sgcl::net::http::operator==, operator!= (sgcl::net::http::uploads)

```cpp
friend bool operator==(const uploads& a, const uploads& b) noexcept;
```

Checks whether `a` and `b` are handles of the same store: copies of one handle, not two stores made apart, even over one storage. `a != b` is `!(a == b)`, rewritten by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the handles to compare |

## Return value

`true` when the two share one store; `false` otherwise.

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
    io::fs storage = io::memory_fs();
    net::http::uploads up(storage);
    net::http::uploads copy = up;
    net::http::uploads other(storage);
    println("{} {} {}", up == copy, up == other, up != other);
}
```

Output:

```text
true false true
```

## See also

- [(constructor)](uploads.md)
- [sgcl::net::http::uploads](README.md)
