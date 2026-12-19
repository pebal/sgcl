[sgcl](../../README.md) › [crypto](../README.md) › [pkcs11](../pkcs11.md) › [session](README.md)

# sgcl::crypto::pkcs11::session::generate

```cpp
expected<private_key, error> generate(x509::key_kind kind, const generate_options& o) const;    // (1)
async::task<expected<private_key, error>> async_generate(x509::key_kind kind,                   // (2)
                                                         generate_options o) const noexcept;
```

A key pair made on the token (C_GenerateKeyPair): RSA of `o.bits` with the exponent 65537, ECDSA on P-256, P-384 or
P-521, Ed25519 — these kinds only; Ed448 is not made on a token. The private key is sensitive and not extractable,
signing (and an RSA one decrypting, an EC one deriving), both halves of `o.label` and `o.id` (the SHA-1 of the public
key's value when `o.id` is empty).

1. waiting for the token;
2. the same on the blocking pool, for a task.

## Parameters

| Parameter | Description |
|---|---|
| `kind` | the kind ([x509::key_kind](../x509-key_kind.md)): `rsa`, `p256`, `p384`, `p521` or `ed25519` |
| `o` | the label, the id, the bits, whether on the token ([generate_options](../pkcs11-generate_options.md)) |

## Return value

The private key, or a [crypto::error](../error/README.md): `errc::unsupported` for another kind (`ed448`, `none`),
refused before the token is asked, and for a kind the token does not make (CKR_MECHANISM_INVALID); `errc::unavailable`
for a session that is not read-write (CKR_SESSION_READ_ONLY), a user not logged in.

## Complexity

The token's own generation: an RSA key of 3072 bits takes seconds on a card.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::pkcs11::module hsm("/usr/local/lib/softhsm/libsofthsm2.so");
    auto session = hsm.open("signing", true);
    session->login(crypto::secret_text("1234").as_span());
    auto key = session->generate(crypto::x509::key_kind::p384, {.label = "ca"});
    println("{} {}", key->label(), key->kind() == crypto::x509::key_kind::p384);
}
```

Output:

```text
ca true
```

## See also

- [destroy](destroy.md), [generate_options](../pkcs11-generate_options.md)
- [sgcl::crypto::pkcs11::session](README.md)
