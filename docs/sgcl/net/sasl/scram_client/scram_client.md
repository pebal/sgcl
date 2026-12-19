[sgcl](../../../README.md) › [net](../../README.md) › [sasl](../README.md) › [scram_client](README.md)

# sgcl::net::sasl::scram_client::scram_client

```cpp
scram_client(scram_hash h, string_view user, string_view password);                      // (1)
scram_client(scram_hash h, string_view user, string_view password, const options& o);    // (2)
scram_client(const scram_client& other);                                                 // (3)
```

1. An exchange of the hash for the user and the password, both SASLprep'd (RFC 4013), bound to no channel ("n").
2. The same with the [options](../scram_client-options.md): an authzid, the channel's binding, the client's nonce.
3. The same exchange: a copy shares it.

- (1–2) The password is read here, as a view: a literal, a `string`, a
  [crypto::secret_text](../../../crypto/secret_text/README.md)'s `as_string_view()`. Its SASLprep'd form is kept in a
  `crypto::secret_text` of the exchange and zeroed in [final](final.md), once the salted password is derived. An
  exchange that ends before `final` derives it keeps it until the collector destroys the exchange's state; the
  library's imap, pop3 and smtp clients zero it when their exchange ends, however it ends. A password past ASCII
  passes on its way through the buffers of the normalization (NFKC), which are not zeroed.
- (1–2) The user is read here too, as a [string_view](../../../core/aliases.md), which every text converts to (a
  `char` array as std reads one, to its NUL): the exchange keeps the form it builds of it, the user SASLprep'd and
  escaped as the exchange sends it (`=2C` for `,`, `=3D` for `=`).

A user or password SASLprep refuses (a control character, a private-use code point) is not an error here: [final](final.md)
refuses the exchange.

## Parameters

| Parameter | Description |
|---|---|
| `h` | SHA-1 or SHA-256 |
| `user` | the user |
| `password` | the password |
| `o` | the options |
| `other` | the exchange to share |

## Complexity

Constant, but the SASLprep of non-ASCII text, linear in it.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/sasl.h>

using namespace sgcl;

int main() {
    // RFC 7677 §3's exchange, its nonce fixed
    net::sasl::scram_client::options o;
    o.nonce = "rOprNGfwEbeRWgbNEkqO";
    net::sasl::scram_client c(net::sasl::scram_hash::sha256, "user", "pencil", o);
    println("{}", c.first());
}
```

Output:

```text
n,,n=user,r=rOprNGfwEbeRWgbNEkqO
```

## See also

- [first](first.md)
- [scram_client::options](../scram_client-options.md)
- [scram_client](README.md)
