[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [tlsa](README.md)

# sgcl::net::dns::tlsa::of

```cpp
static tlsa of(const crypto::x509::certificate& c, tlsa_usage u = tlsa_usage::dane_ee,             // (1)
               tlsa_selector s = tlsa_selector::spki, tlsa_matching m = tlsa_matching::sha256);
static optional<tlsa> of(const record& r) noexcept;                                                // (2)
```

1. The record of a certificate: "3 1 1" of a leaf by default, the SHA-256 of its SubjectPublicKeyInfo, what
   `openssl x509 -pubkey | openssl pkey -pubin -outform DER | sha256` and `ldns-dane create` give; another usage,
   selector or matching type as named.
2. The TLSA of a record, its data read from the presentation form. A usage, selector or matching type outside RFC
   6698's, or a digest of the wrong length, is no record a client can use (RFC 7671 §4.1): `nullopt`.

## Parameters

| Parameter | Description |
|---|---|
| `c` | the certificate: the server's leaf for DANE-EE, an authority's for DANE-TA |
| `u`, `s`, `m` | the usage, the selector and the matching type |
| `r` | a record of type TLSA |

## Return value

1. The record.
2. The record, or `nullopt` for a record of another type, data that does not read, or a usage, selector or matching
   type outside RFC 6698's.

## Complexity

Linear in the size of the certificate.

## Exceptions

- (1) `invalid_argument` for a selector or a matching type outside the enumerations.
- (2) None.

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
    net::dns::tlsa full = net::dns::tlsa::of(leaf, net::dns::tlsa_usage::dane_ee,
                                             net::dns::tlsa_selector::cert,
                                             net::dns::tlsa_matching::sha512);
    println("{}", full.data.size());
    auto unusable = net::dns::record::parse("_443._tcp.x.test. TLSA 9 1 1 00").value();
    println("{}", net::dns::tlsa::of(unusable).has_value());
}
```

Output:

```text
64
false
```

## See also

- [matches](matches.md)
- [to_record](to_record.md)
- [tlsa](README.md)
