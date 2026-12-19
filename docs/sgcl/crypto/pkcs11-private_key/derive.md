[sgcl](../../README.md) › [crypto](../README.md) › [pkcs11](../pkcs11.md) › [private_key](README.md)

# sgcl::crypto::pkcs11::private_key::derive

```cpp
expected<secret_bytes, error> derive(const req::declares<family::public_key> auto& peer) const;
```

The ECDH shared secret with a peer's public key (CKM_ECDH1_DERIVE, no KDF): the x-coordinate, as
[p256::ecdh_key::shared_secret](../p256-ecdh_key/shared_secret.md) gives it, read from a session object the token
derives (extractable, not sensitive) and destroyed after. A secret to put through a key derivation before use. The
peer is a [family::public_key](../family/public_key.md) of P-256, P-384 or P-521, a list the function closes: a key
of another kind, X25519 among them, or a public key of the program's own, does not compile.

## Parameters

| Parameter | Description |
|---|---|
| `peer` | the peer's public key, of the key's curve |

## Return value

The secret, in a [secret_bytes](../secret_bytes/README.md), or a [crypto::error](../error/README.md):
`errc::invalid_key` for a peer of another curve, `errc::unsupported` for a token without the mechanism.

## Complexity

Constant, and the token's derivation.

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
    auto key = session->generate(crypto::x509::key_kind::p256, {.label = "signer"});
    auto mine = crypto::p256::ecdh_key::generate();
    auto z = key->derive(mine.public_key());
    auto peer = crypto::p256::public_key::from_bytes(key->public_key().p256().bytes());
    println("{}", *z == crypto::secret_bytes(*mine.shared_secret(*peer)));
}
```

Output:

```text
true
```

## See also

- [p256::ecdh_key](../p256-ecdh_key/README.md)
- [sgcl::crypto::pkcs11::private_key](README.md)
