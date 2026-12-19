[sgcl](../../../README.md) › [net](../../README.md) › [ntp](../README.md) › [cookie_keys](README.md)

# sgcl::net::ntp::cookie_keys::cookie_keys

```cpp
cookie_keys();                               // (1)
cookie_keys(const cookie_keys&) noexcept;    // (2), implicitly declared
```

1. Random keys with a period of an hour, each made from the system's generator when its period starts.
2. The same keys: a copy of the handle.

## Parameters

None.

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
    println("{} {}", same == k, net::ntp::cookie_keys() == k);
}
```

Output:

```text
true false
```

## See also

- [from_secret](from_secret.md): keys a pool shares
- [cookie_keys](README.md)
