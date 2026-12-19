[sgcl](../../README.md) › [crypto](../README.md) › [pkcs11](../pkcs11.md) › [private_key](README.md)

# sgcl::crypto::pkcs11::private_key::sign

```cpp
expected<vector<byte>, error> sign(span<const byte> message) const;                            // (1)
expected<vector<byte>, error> sign(hash_id h, span<const byte> message) const;                 // (2)
async::task<expected<vector<byte>, error>> async_sign(vector<byte> message) const noexcept;    // (3)
async::task<expected<vector<byte>, error>> async_sign(hash_id h,                               // (4)
                                                      vector<byte> message) const noexcept;
```

A signature of the message in the form the module's own keys give, the digest made here and the token signing it:
RSA PKCS #1 v1.5 (CKM_RSA_PKCS over the DigestInfo), ECDSA in DER (CKM_ECDSA over the digest; the token's r ‖ s
made DER), Ed25519's 64 bytes (CKM_EDDSA over the message, no digest).

1. The form of the family of the signers ([family::signer](../family/signer.md)), the hash the kind's own: the
   signature a key of the module of this kind gives with its `sign(message)`, `sign(h, message)` with `h` SHA-256 for
   RSA and P-256, SHA-384 for P-384, SHA-512 for P-521, and pure Ed25519.
2. With the hash `h`, unused by Ed25519.
- (1–2) Wait for the token on the calling thread.
- (3–4) (1) and (2) on the blocking pool, for a task: the message owned by the call.

## Parameters

| Parameter | Description |
|---|---|
| `h` | (2, 4) the hash: SHA-1, SHA-224, SHA-256, SHA-384, SHA-512 ([hash_id](../hash_id.md)) |
| `message` | the message |

## Return value

The signature, or a [crypto::error](../error/README.md): `errc::unsupported` for a mechanism the token lacks or
another hash, `errc::unavailable` for a token removed, a session or a module closed, or a device error (the CKR
named). Unlike the other members of the family, (1) gives an `expected`: a token may fail.

## Complexity

Linear in the message (its digest), and the token's signature.

## Exceptions

None.

## Notes

A function over any member of [family::signer](../family/signer.md) takes the key, as it takes a key of the module,
but what (1) gives is an `expected` and the key's public half an [x509::public_key](../x509-public_key/README.md),
not a [family::verifier](../family/verifier.md): code that uses the signature as it stands, or calls `verify` on the
public half, does not compile for it and asks for the module's kinds by name.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::pkcs11::module hsm("/usr/local/lib/softhsm/libsofthsm2.so");
    auto session = hsm.open("signing", true);
    session->login(crypto::secret_text("1234").as_span());
    string m = "a message";

    // the family's form: P-384 signs over SHA-384, as a p384::private_key does
    auto key = session->generate(crypto::x509::key_kind::p384, {.label = "signer"});
    auto sig = key->sign(m.as_span());
    println("{}", key->public_key().p384().verify(m.as_span(), *sig));

    // with the hash named
    auto other = key->sign(crypto::hash_id::sha256, m.as_span());
    println("{}", key->public_key().p384().verify_digest(crypto::sha256::of(m), *other));
}
```

Output:

```text
true
true
```

## See also

- [sign_digest](sign_digest.md), [sign_pss](sign_pss.md)
- [family::signer](../family/signer.md): the family of the keys that sign
- [sgcl::crypto::pkcs11::private_key](README.md)
