[sgcl](../../README.md) › [net](../README.md) › [dkim](README.md) › [signer](signer/README.md) › fields

# sgcl::net::dkim::signer::fields

```cpp
#include <sgcl/net/dkim.h>   // or <sgcl/net/smtp.h>

namespace sgcl::net::dkim {
    class signer {
    public:
        struct fields {
            string domain;
            string selector;
            crypto::secret_text key_pem;
        };
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::dkim::signer::fields` is a signing identity by name, for the [constructor](signer/signer.md),
[from_pem](signer/from_pem.md) and [generate](signer/generate.md):
`net::dkim::signer s({.domain = "example.com", .selector = "s2026", .key_pem = pem})`. A plain struct, its fields in
the order of the `DKIM-Signature` field (`d=`, then `s=`) and of the positional forms. The domain and the selector are
both names that read alike without their names; swapped, a signer is made and every receiver fails its signatures,
with no error at the sender.

The struct holds the key: a [crypto::secret_text](../../crypto/secret_text/README.md), the form of a secret that is
text, made in place (a key's PEM as it comes, `{.key_pem = key.to_pem()}` or [private_key_pem](signer/private_key_pem.md);
a file's bytes taken over, `{.key_pem = crypto::secret_text(crypto::read_secret(path).value())}`) or a named one moved
in, and kept until the struct goes, wherever it was assigned. A copy of the struct copies the key along, in zeroing
storage of its own; a named key is copied only by name (`clone()`), never by passing it. The constructor, `from_pem`
and `generate` read it, nothing taken, so one value serves any number of calls.

## Member objects

| Member | Description |
|---|---|
| `domain` | the signing domain, `d=`, kept in lower case |
| `selector` | the selector, `s=`, under which the key is published, kept in lower case |
| `key_pem` | the private key in PEM, as the constructor and [from_pem](signer/from_pem.md) read it, a [crypto::secret_text](../../crypto/secret_text/README.md) the struct holds: one made in place, or a named one with `std::move` (a copy is asked for by name, `clone()`); a `string` does not convert, the positional forms take one through its `as_span()`. Empty by default and for [generate](signer/generate.md), which makes the key |

## Example

The fields set one after another, the key moved in, the signer read from them:

```cpp
#include <sgcl/core.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>
#include <utility>

using namespace sgcl;

int main() {
    crypto::secret_text pem = crypto::ed25519::private_key::generate().to_pem();
    net::dkim::signer::fields identity;
    identity.domain = "Example.COM";
    identity.selector = "s2026";
    identity.key_pem = std::move(pem);
    auto s = net::dkim::signer::from_pem(identity);
    println("{} | {}", s->record_name(), s->algorithm() == net::dkim::algorithm::ed25519_sha256);

    identity.key_pem = {};
    auto fresh = net::dkim::signer::generate(identity, net::dkim::algorithm::ed25519_sha256);
    println("{}", fresh.record_name());
}
```

Output:

```text
s2026._domainkey.example.com | true
s2026._domainkey.example.com
```

## See also

- [(constructor)](signer/signer.md), [from_pem](signer/from_pem.md), [generate](signer/generate.md): what takes the fields
- [signer](signer/README.md)
