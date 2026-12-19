[sgcl](../../../README.md) › [net](../../README.md) › [ntp](../README.md) › [cookie_keys](README.md)

# sgcl::net::ntp::cookie_keys::rotate

```cpp
void rotate() const noexcept;
```

Random keys only: a new current key at once, as when a period starts, the old ones still opening cookies for two
periods. Keys [from_secret](from_secret.md) are the period's and do not change.

## Parameters

None.

## Return value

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
    net::ntp::server srv;
    srv.cookie_keys.rotate();  // after a key may have leaked: the next cookies under a new one
    println("{}", srv.cookie_keys == net::ntp::server(srv).cookie_keys);
}
```

Output:

```text
true
```

## See also

- [(constructor)](cookie_keys.md)
- [cookie_keys](README.md)
