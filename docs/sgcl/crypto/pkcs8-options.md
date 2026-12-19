[sgcl](../README.md) › [crypto](README.md) › [pkcs8](pkcs8.md)

# sgcl::crypto::pkcs8::options

```cpp
#include <sgcl/crypto/pkcs8.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::pkcs8 {
    struct options {
        pkcs8::kdf kdf = pkcs8::kdf::pbkdf2;
        uint32_t iterations = 600000;
        crypto::scrypt::options scrypt;
        uint32_t max_iterations = 1000000;
        uint64_t max_memory = 268435456;
    };
}
```

`sgcl::crypto::pkcs8::options` is how a key is sealed ([encrypt](pkcs8-encrypt.md), the key types' `to_pem` and
`to_pkcs8_der` with a password) and what a sealed key may ask of its reader ([decrypt](pkcs8-decrypt.md), the key
types' `from_pem` and `from_pkcs8_der` with a password): the writer's fields first, then the reader's limits.

## Member objects

| Member | Description |
|---|---|
| `kdf` | write: the derivation ([kdf](pkcs8-kdf.md)); PBKDF2-HMAC-SHA-256 by default |
| `iterations` | write: PBKDF2's count; 600 000 by default (OWASP's 2023 figure for HMAC-SHA-256): OpenSSL's own default of 2048 is cheap for an attacker who has the file |
| `scrypt` | write: scrypt's costs ([scrypt::options](scrypt-options.md)): N 32768, r 8, p 1, 32 MiB, by default |
| `max_iterations` | read: a PBKDF2, PBKDF1 or PKCS #12 count above it is `errc::unsupported` before it runs, the message naming `options::max_iterations`; 1 000 000 by default (about 0.11 s of PBKDF2-HMAC-SHA-256), [pkcs12](pkcs12/README.md)'s cap on one derivation too: a key file from outside asks no more; a program raises it for key files it trusts sealed with more. A key sealed with `iterations`' default reads under it |
| `max_memory` | read: scrypt's 128 r N p bytes above it is `errc::unsupported` before it runs, the message naming `options::max_memory`; 256 MiB by default; a key sealed with `scrypt`'s default (32 MiB) reads under it |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::p256::private_key::generate();
    const crypto::secret_text password = "pw";
    // OpenSSL's count, for a quick test
    string pem = key.to_pem(password.as_span(), {.iterations = 2048});
    // a reader that allows less than the file asks
    auto r = crypto::p256::private_key::from_pem(pem.as_span(), password.as_span(),
                                                 {.max_iterations = 1000});
    println("{}", r.error().message());
}
```

Output:

```text
sgcl::crypto::p256: more iterations than options::max_iterations
```

## See also

- [kdf](pkcs8-kdf.md)
- [sgcl::crypto::pkcs8](pkcs8.md)
