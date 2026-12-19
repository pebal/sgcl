[sgcl](../../../README.md) › [net](../../README.md) › [sasl](../README.md) › [scram_client](README.md)

# sgcl::net::sasl::scram_client::verified

```cpp
bool verified() const noexcept;
```

Whether [verify](verify.md) took the server's signature: the exchange is done and the server proved itself.

## Parameters

None.

## Return value

`true` after a verify that succeeded.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/sasl.h>

using namespace sgcl;

int main() {
    net::sasl::scram_client c(net::sasl::scram_hash::sha256, "user", "pencil");
    println("{}", c.verified());
}
```

Output:

```text
false
```

## See also

- [verify](verify.md)
- [scram_client](README.md)
