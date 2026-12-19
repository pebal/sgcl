[sgcl](../../../README.md) › [net](../../README.md) › [ntp](../README.md) › [cookie_keys](README.md)

# sgcl::net::ntp::cookie_keys::operator==

```cpp
friend bool operator==(const cookie_keys& a, const cookie_keys& b) noexcept;
```

Whether `a` and `b` are the same keys: copies of one handle. Two handles made apart, even from one secret, are not
the same object, though they seal alike. `!=` is its negation.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the handles |

## Return value

`true` for copies of one handle.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/ntp.h>

using namespace sgcl;

int main() {
    net::ntp::cookie_keys k;
    net::ntp::cookie_keys same = k;
    println("{} {}", same == k, net::ntp::cookie_keys() != k);
}
```

Output:

```text
true true
```

## See also

- [(constructor)](cookie_keys.md)
- [cookie_keys](README.md)
