[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [validator](README.md)

# sgcl::net::dns::validator::operator==

```cpp
friend bool operator==(const validator& a, const validator& b) noexcept;
```

Whether `a` and `b` are the same validator: copies of one handle, sharing its cache. `!=` is its negation.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the handles |

## Return value

`true` for the same validator.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dns::validator v;
    net::dns::validator same = v;
    println("{} {}", v == same, v == net::dns::validator());
}
```

Output:

```text
true false
```

## See also

- [operator bool](operator_bool.md)
- [validator](README.md)
