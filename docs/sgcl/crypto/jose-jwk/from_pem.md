[sgcl](../../README.md) › [crypto](../README.md) › [jose](../jose.md) › [jwk](README.md)

# sgcl::crypto::jose::jwk::from_pem

```cpp
static expected<jwk, error> from_pem(string_view pem) noexcept;                               // (1)
static expected<jwk, error> from_pem(const secret_bytes& pem) noexcept;                       // (2)
static expected<jwk, error> from_pem(string_view pem, span<const byte> password) noexcept;    // (3)
static expected<jwk, error> from_pem(const secret_bytes& pem,                                 // (4)
                                     span<const byte> password) noexcept;
```

The private key of the first key block of a PEM text, as the keys' own `from_pem` read it: PKCS #8 (`PRIVATE KEY`) of
P-256, P-384, P-521, RSA, Ed25519, X25519, Ed448 or X448, SEC 1 (`EC PRIVATE KEY`), PKCS #1 (`RSA PRIVATE KEY`). Its
base64 is decoded straight into plain memory; the text may be the [secret_bytes](../secret_bytes/README.md) of
[read_secret](../read_secret.md). The key has no `kid`, `alg` or `use`.

The text is read where it lies and not kept: (1) and (3) take it as a [string_view](../../core/aliases.md), which every
text converts to, so a literal or a `std::string` is not made a `string` at the call and no copy of the text is made; a
[secret_text](../secret_text/README.md) is given as its [as_string_view](../secret_text/as_string_view.md), a
[secret_bytes](../secret_bytes/README.md) to (2) and (4).

(3–4) read an encrypted key with its password, as the keys' `from_pem(text, password)` read it: an `ENCRYPTED PRIVATE
KEY` ([pkcs8::decrypt](../pkcs8-decrypt.md)), or OpenSSL's traditional `DEK-Info` form; a key that is not encrypted is
read as (1–2) read it.

## Parameters

| Parameter | Description |
|---|---|
| `pem` | the PEM text: any text, or a secret_bytes |
| `password` | (3–4) the password, its bytes as given |

## Return value

The key, or an error: `errc::malformed` for text without a key block, `errc::authentication` for an encrypted key read
by (1–2) and, in (3–4), "the key does not decrypt (a wrong password?)" for every failure after the decryption, as in
the keys' [from_pem](../mixin/private_key/from_pem.md) (a wrong password, and a decrypted key of a kind the module
does not have alike: no MAC tells them apart), `errc::unsupported` for a key of a kind the module does not have in a
block that is not encrypted and for an encryption [pkcs8::decrypt](../pkcs8-decrypt.md) does not read.

## Complexity

Linear in the length of the text, and the check of the key.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto pem = crypto::p256::private_key::generate().to_pem();
    auto key = crypto::jose::jwk::from_pem(pem.as_string_view());
    println("{} {}", key->crv(), key->is_private());
}
```

Output:

```text
P-256 true
```

## See also

- [to_pem](to_pem.md): the other way
- [sgcl::crypto::jose::jwk](README.md)
