[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [tlsa](README.md)

# sgcl::net::dns::tlsa::operator==, operator!=

```cpp
friend bool operator==(const tlsa&, const tlsa&) noexcept = default;
```

Whether two records are the same: every field equal. `!=` is its negation.

## Parameters

| Parameter | Description |
|---|---|
| (the two records) | the records compared |

## Return value

`true` when every field is equal.

## Complexity

Linear in the size of the data.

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
    net::dns::tlsa ee = net::dns::tlsa::of(leaf);
    net::dns::tlsa ta = net::dns::tlsa::of(leaf, net::dns::tlsa_usage::dane_ta);
    println("{} {}", ee == net::dns::tlsa::of(leaf), ee == ta);
}
```

Output:

```text
true false
```

## See also

- [matches](matches.md)
- [tlsa](README.md)
