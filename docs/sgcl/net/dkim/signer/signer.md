[sgcl](../../../README.md) › [net](../../README.md) › [dkim](../README.md) › [signer](README.md)

# sgcl::net::dkim::signer::signer

```cpp
signer() noexcept;                                                             // (1)
signer(string_view domain, string_view selector, span<const byte> key_pem);    // (2)
explicit signer(const fields& f);                                              // (3)
signer(const signer& other) noexcept = default;                                // (4)
```

1. An empty handle: `operator bool` is false, and every other operation but `==` throws `std::logic_error`
   ([the empty handle](README.md#rules)); a signer is given to it by an assignment.
2. A signer of the domain and the selector with the key of the PEM text: its first private key block, `PRIVATE KEY`
   (PKCS #8, of RSA or Ed25519) or `RSA PRIVATE KEY` (PKCS #1). The text is read where it lies, during the call, and
   nothing of it is kept: its key's DER is put straight into memory that is zeroed and never managed. It is a file
   read with [crypto::read_secret](../../../crypto/read_secret.md), a buffer, or a text through its `as_span()`.
   What [from_pem](from_pem.md) refuses is thrown (DESIGN 234: a key the program holds is constructed, input is
   parsed). The domain and the selector are each a [string_view](../../../core/aliases.md), which every text converts
   to, read during the call (a `char` array as std reads one, to its NUL): the signer keeps the forms it builds of
   them, the domain in lower case without a dot at its end and the selector in lower case.
3. The same, the three named in a [fields](../signer-fields.md):
   `signer s({.domain = …, .selector = …, .key_pem = …})`. The domain and the selector are both names; swapped, the
   signer is made and its signatures fail at every receiver, which the names at the call rule out.
4. The same signer: the handle copied, the key shared. A move copies it too: a moved-from signer is the same signer.

## Parameters

| Parameter | Description |
|---|---|
| `domain` | the signing domain, `d=` |
| `selector` | the selector, `s=` |
| `key_pem` | the private key in PEM |
| `f` | the three by name |
| `other` | the signer to share |

## Complexity

- (1), (4) Constant.
- (2–3) Linear in the text, and the key's checks.

## Exceptions

- (2–3) `bad_expected_access<io::error>` with [from_pem](from_pem.md)'s error: no key in the text, a key of
  another kind, an encrypted key, a domain or a selector that is no name.
- (1), (4) None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    auto key = crypto::ed25519::private_key::generate();
    net::dkim::signer s({.domain = "Example.COM", .selector = "Mail", .key_pem = key.to_pem()});
    println("{} {}", s.domain(), s.selector());
    try {
        net::dkim::signer bad({.domain = "example.com", .selector = "mail",
                               .key_pem = crypto::secret_text(crypto::secret_bytes(16))});
    } catch (const bad_expected_access<io::error>& e) {
        println("{}", e.error().message());
    }
}
```

Output:

```text
example.com mail
dkim PEM: no private key block: malformed data
```

The three given in order (2):

```cpp
#include <sgcl/core.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    auto key = crypto::ed25519::private_key::generate();
    net::dkim::signer s("example.com", "mail", key.to_pem().as_span());
    println("{}", s.record_name());
}
```

Output:

```text
mail._domainkey.example.com
```

## See also

- [fields](../signer-fields.md)
- [from_pem](from_pem.md), [generate](generate.md)
- [signer](README.md)
