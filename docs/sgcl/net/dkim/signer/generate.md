[sgcl](../../../README.md) › [net](../../README.md) › [dkim](../README.md) › [signer](README.md)

# sgcl::net::dkim::signer::generate

```cpp
static signer generate(string_view domain, string_view selector,                             // (1)
                       dkim::algorithm a = dkim::algorithm::rsa_sha256);
static signer generate(const fields& f, dkim::algorithm a = dkim::algorithm::rsa_sha256);    // (2)
```

A signer of a new key: RSA of 2048 bits (what RFC 8301 asks a signer to use at least) or Ed25519. Its
[record](record.md) is what the domain publishes, its [private_key_pem](private_key_pem.md) what is kept for the
next run.

1. The domain and the selector given in that order.
2. The same two named in a [fields](../signer-fields.md): `generate({.domain = …, .selector = …}, a)`. Its `key_pem`
   stays empty: the key is the one made here.

## Parameters

| Parameter | Description |
|---|---|
| `domain` | the signing domain, `d=` |
| `selector` | the selector, `s=` |
| `f` | the domain and the selector by name; `key_pem` empty |
| `a` | the [algorithm](../algorithm.md) of the key |

## Return value

The signer.

## Complexity

An RSA key: two primes of 1024 bits searched, some tens of milliseconds; an Ed25519 key: one scalar
multiplication.

## Exceptions

- (1–2) `bad_expected_access<io::error>` of `net::errc::invalid_address` for a domain or a selector that is no
  name.
- (2) `std::invalid_argument` for a `key_pem` that is not empty: a key given to be read is
  [from_pem](from_pem.md)'s.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    auto s = net::dkim::signer::generate({.domain = "example.com", .selector = "ed"},
                                         net::dkim::algorithm::ed25519_sha256);
    println("{}", s.record().size());
}
```

Output:

```text
66
```

The two given in order (1), the key RSA:

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    auto s = net::dkim::signer::generate("example.com", "rsa");
    println("{} {}", s.record_name(), s.algorithm() == net::dkim::algorithm::rsa_sha256);
}
```

Output:

```text
rsa._domainkey.example.com true
```

## See also

- [algorithm](../algorithm.md)
- [fields](../signer-fields.md)
- [signer](README.md)
