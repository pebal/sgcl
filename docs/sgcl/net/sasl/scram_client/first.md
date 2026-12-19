[sgcl](../../../README.md) › [net](../../README.md) › [sasl](../README.md) › [scram_client](README.md)

# sgcl::net::sasl::scram_client::first

```cpp
string first() const;
```

The client-first message (RFC 5802 §7): the GS2 header — `n` for no binding, `y` for a client over TLS that a
server offering no -PLUS cannot bind, `p=<binding>` for -PLUS, and the authzid — then the user (`=` and `,` escaped)
and the client's nonce. What the protocol sends first, as an initial response where it takes one.

## Parameters

None.

## Return value

The message.

## Complexity

Linear in the user's name.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/sasl.h>

using namespace sgcl;

int main() {
    net::sasl::scram_client::options o;
    o.authzid = "admin";
    o.nonce = "abc";
    println("{}", net::sasl::scram_client(net::sasl::scram_hash::sha256, "a,b=c", "p", o).first());
}
```

Output:

```text
n,a=admin,n=a=2Cb=3Dc,r=abc
```

## See also

- [final](final.md)
- [scram_client](README.md)
