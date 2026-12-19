[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [tlsa](README.md)

# sgcl::net::dns::tlsa::matches

```cpp
bool matches(const crypto::x509::certificate& c) const noexcept;
```

Whether `c` matches the record's selector, matching type and data: its bytes or its key's, as they are or digested,
equal to `data`. The usage is not looked at: which certificate of a chain must match, and what else is checked, is
the handshake's ([tls::config](../tls/config.md)`::dane`).

## Parameters

| Parameter | Description |
|---|---|
| `c` | the certificate |

## Return value

`true` when it matches.

## Complexity

Linear in the size of the certificate.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    auto leaf = crypto::x509::certificate::from_pem(
        io::read_text("tests/net/tls_testdata/ecdsa.pem")).value();
    net::dns::tlsa t = net::dns::tlsa::of(leaf);
    auto ca = crypto::x509::certificate::from_pem(
        io::read_text("tests/net/tls_testdata/ca.pem")).value();
    println("{} {}", t.matches(leaf), t.matches(ca));
}
```

Output:

```text
true false
```

## See also

- [of](of.md)
- [tlsa](README.md)
