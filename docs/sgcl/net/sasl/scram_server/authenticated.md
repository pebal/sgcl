[sgcl](../../../README.md) › [net](../../README.md) › [sasl](../README.md) › [scram_server](README.md)

# sgcl::net::sasl::scram_server::authenticated

```cpp
bool authenticated() const noexcept;
```

Whether [final](final.md) took the client's proof: the user is who it says.

## Parameters

None.

## Return value

`true` after a final that succeeded.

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
    net::sasl::scram_server srv(net::sasl::scram_hash::sha256, {});
    println("{}", srv.authenticated());
}
```

Output:

```text
false
```

## See also

- [final](final.md)
- [scram_server](README.md)
