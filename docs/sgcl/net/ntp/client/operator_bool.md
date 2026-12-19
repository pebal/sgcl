[sgcl](../../../README.md) › [net](../../README.md) › [ntp](../README.md) › [client](README.md)

# sgcl::net::ntp::client::operator bool

```cpp
explicit operator bool() const noexcept;
```

Whether the handle holds a client: true for every client a constructor made.

## Parameters

None.

## Return value

`true` for a client.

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
    net::ntp::client c;
    println("{}", bool(c));
}
```

Output:

```text
true
```

## See also

- [(constructor)](client.md)
- [client](README.md)
