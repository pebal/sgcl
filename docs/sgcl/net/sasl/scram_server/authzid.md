[sgcl](../../../README.md) › [net](../../README.md) › [sasl](../README.md) › [scram_server](README.md)

# sgcl::net::sasl::scram_server::authzid

```cpp
string authzid() const noexcept;
```

The identity the client asked to act as (the GS2 header's `a=`); empty when it asked for none, its own. The program
decides whether the user may act as it.

## Parameters

None.

## Return value

The authzid, or empty.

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
    srv.first("n,a=admin,n=ann,r=xyz");
    println("{} as {}", srv.user(), srv.authzid());
}
```

Output:

```text
ann as admin
```

## See also

- [user](user.md)
- [scram_server](README.md)
