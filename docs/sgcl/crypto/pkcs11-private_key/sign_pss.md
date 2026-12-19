[sgcl](../../README.md) › [crypto](../README.md) › [pkcs11](../pkcs11.md) › [private_key](README.md)

# sgcl::crypto::pkcs11::private_key::sign_pss

```cpp
expected<vector<byte>, error> sign_pss(hash_id h, span<const byte> message) const;
```

An RSASSA-PSS signature of the message (CKM_RSA_PKCS_PSS: MGF1 of `h`, a salt of `h`'s size), the digest made here.

## Parameters

| Parameter | Description |
|---|---|
| `h` | the hash of the digest and of MGF1 |
| `message` | the message |

## Return value

The signature, or a [crypto::error](../error/README.md): `errc::unsupported` for a key that is not RSA or a token
without PSS.

## Complexity

Linear in the message, and the token's signature.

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
    auto key = session->generate(crypto::x509::key_kind::rsa, {.label = "signer"});
    string m = "a message";
    auto sig = key->sign_pss(crypto::hash_id::sha256, m.as_span());
    println("{}", key->public_key().rsa().verify_pss(crypto::hash_id::sha256, m.as_span(), *sig));
}
```

Output:

```text
true
```

## See also

- [sign](sign.md)
- [sgcl::crypto::pkcs11::private_key](README.md)
