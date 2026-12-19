[sgcl](../../../README.md) › [net](../../README.md) › [sasl](../README.md) › [scram_server](README.md)

# sgcl::net::sasl::scram_server::user

```cpp
string user() const noexcept;
```

The user the client named in its first message, unescaped; who is logged in once [authenticated](authenticated.md).

## Parameters

None.

## Return value

The user; empty before [first](first.md).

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
    srv.first("n,,n=a=2Cb,r=xyz");
    println("{}", srv.user());
}
```

Output:

```text
a,b
```

## See also

- [authzid](authzid.md)
- [scram_server](README.md)
