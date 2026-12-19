[sgcl](../../README.md) › [crypto](../README.md) › [x509](../x509.md) › [signing_key](README.md)

# sgcl::crypto::x509::signing_key::signing_key

```cpp
template<class K>
signing_key(const K& k) noexcept;
```

A signing_key of the key `k`, implicit: a function that takes a `signing_key` takes the key itself. A key of the
module's six kinds is viewed, its address kept, and must outlive the signing_key; a key on a token is held, its handle
copied, and lives as long as the signing_key. `k` is a [family::signer](../family/signer.md) of the module's six kinds
or a key on a PKCS #11 token, each signing as its kind signs; the constructor takes part only for these seven kinds,
which it asks before the family:

- a P-256 key, ECDSA over SHA-256; a P-384 key, over SHA-384; a P-521 key, over SHA-512;
- an Ed25519 key; an Ed448 key, pure Ed448, no context;
- an RSA key, PKCS #1 v1.5 over SHA-256;
- a key on a token ([pkcs11::private_key](../pkcs11-private_key/README.md)) of RSA, P-256, P-384, P-521 or Ed25519 (a
  token's Ed448 key is not read), signing there with its [sign(message)](../pkcs11-private_key/sign.md): a failure of
  the token (a closed session, a removed device) is the error of the function signing, with the token's code and
  message, and its PKCS #8 ([pkcs12::encode](../pkcs12/encode.md)) is `std::logic_error`, since a token's key is not
  exported.

A PKCS #12 file's key is not made here: [pkcs12::signing_key](../pkcs12/signing_key.md) makes it, holding the file.

A key of another kind, ML-DSA, an SSH key or a signer of the program's own among them, does not convert.

## Parameters

| Parameter | Description |
|---|---|
| `k` | the private key: one of the module's kinds must outlive the signing_key, a token's is held by it |

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

#include <concepts>

using namespace sgcl;

int main() {
    auto ec = crypto::p256::private_key::generate();
    auto ed = crypto::ed25519::private_key::generate();
    crypto::x509::signing_key a = ec;
    crypto::x509::signing_key b = ed;
    using crypto::x509::key_kind;
    println("{} {}", a.kind() == key_kind::p256, b.kind() == key_kind::ed25519);
    println("{} {}", std::convertible_to<const crypto::ed448::private_key&, crypto::x509::signing_key>,
            std::convertible_to<const crypto::mldsa65::private_key&, crypto::x509::signing_key>);
}
```

Output:

```text
true true
true false
```

## See also

- [kind](kind.md)
- [family::signer](../family/signer.md): the keys that sign
- [sgcl::crypto::x509::signing_key](README.md)
