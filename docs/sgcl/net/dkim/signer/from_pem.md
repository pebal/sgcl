[sgcl](../../../README.md) › [net](../../README.md) › [dkim](../README.md) › [signer](README.md)

# sgcl::net::dkim::signer::from_pem

```cpp
static expected<signer, io::error> from_pem(string_view domain, string_view selector,    // (1)
                                            span<const byte> key_pem) noexcept;
static expected<signer, io::error> from_pem(const fields& f) noexcept;                   // (2)
```

A signer of the domain and the selector with the key of the PEM text, as the [constructor](signer.md) makes one, a
failure given back rather than thrown: its first private key block, `PRIVATE KEY` (PKCS #8, of RSA or Ed25519) or
`RSA PRIVATE KEY` (PKCS #1); a key of another kind (an EC key) is `crypto::errc::unsupported`.

1. The domain, the selector and the key given in that order.
2. The same three named in a [fields](../signer-fields.md): `from_pem({.domain = …, .selector = …, .key_pem = …})`.

## Parameters

| Parameter | Description |
|---|---|
| `domain` | the signing domain, `d=` |
| `selector` | the selector, `s=` |
| `key_pem` | the private key in PEM |
| `f` | the three by name |

## Return value

The signer; an `io::error` of operation `"dkim"`: `net::errc::invalid_address` for a domain or a selector that is
no name, `crypto::errc::malformed` for a text without a key block or a key that does not read,
`crypto::errc::authentication` for an encrypted key, `crypto::errc::unsupported` for a key of another kind.

## Complexity

Linear in the text, and the key's checks.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    auto ec = crypto::p256::private_key::generate();
    auto s = net::dkim::signer::from_pem({.domain = "example.com", .selector = "s1",
                                          .key_pem = ec.to_pem()});
    println("{}", s.error().message());
}
```

Output:

```text
dkim a private key of neither RSA nor Ed25519: unsupported algorithm or parameter
```

The three given in order (1), and a domain that is no name:

```cpp
#include <sgcl/core.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    auto key = crypto::ed25519::private_key::generate();
    auto s = net::dkim::signer::from_pem("example..com", "s1", key.to_pem().as_span());
    println("{}", s.has_value());
}
```

Output:

```text
false
```

## See also

- [(constructor)](signer.md)
- [fields](../signer-fields.md)
- [signer](README.md)
