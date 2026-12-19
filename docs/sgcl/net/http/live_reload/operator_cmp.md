[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [live_reload](README.md)

# sgcl::net::http::operator==, operator!= (sgcl::net::http::live_reload)

```cpp
friend bool operator==(const live_reload& a, const live_reload& b) noexcept;
```

Checks whether `a` and `b` are handles of the same watches: copies of one handle, not two middlewares made apart, even of the same directories. `a != b` is `!(a == b)`, rewritten by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the handles to compare |

## Return value

`true` when the two share one set of watches; `false` otherwise.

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
    net::http::live_reload reload({.watch = {}});
    net::http::live_reload copy = reload;
    net::http::live_reload other({.watch = {}});
    println("{} {} {}", reload == copy, reload == other, reload != other);
}
```

Output:

```text
true false true
```

## See also

- [(constructor)](live_reload.md)
- [sgcl::net::http::live_reload](README.md)
