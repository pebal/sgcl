[sgcl](../../README.md) › [crypto](../README.md) › [x509](../x509.md)

# sgcl::crypto::x509::signing_key

```cpp
#include <sgcl/crypto/x509_signing_key.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::x509 {
    class signing_key;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::crypto::x509::signing_key` is the private key a certificate or a certificate request is signed with, made from
the key itself where [create_certificate](../x509-create_certificate.md) and
[create_certificate_request](../x509-create_certificate_request.md) take one, and so are CMS, S/MIME, CAdES, JAdES and
XAdES signatures and a TSA's time stamps: a view of one of the module's six kinds of key,
[p256](../p256-private_key/README.md), [p384](../p256-private_key/README.md), [p521](../p256-private_key/README.md),
[ed25519](../ed25519-private_key/README.md), [ed448](../ed448-private_key/README.md) and
[rsa](../rsa-private_key/README.md); the handle of a key on a PKCS #11 token
([pkcs11::private_key](../pkcs11-private_key/README.md)), which it holds; or a PKCS #12 file's key, made by
[pkcs12::signing_key](../pkcs12/signing_key.md), which holds the file. Go passes a `crypto.Signer`, an interface
value; here it is four words (32 bytes): the kind, the address of a key of the module's, the word of a token key's
handle, the word of a file's state. Nothing is copied: the module's keys are move-only and their bytes stay where they
are, and a token's key and a file are handles, of which it copies the word. Its header,
`<sgcl/crypto/x509_signing_key.h>`, comes with `<sgcl/crypto/x509.h>`, and so with every header of the module that
signs: `pkcs12.h`, `cms.h`, `smime.h`, `tsp.h`, `cades.h`, `jades.h`, `xades.h`.

What each kind signs with is what Go and OpenSSL sign with by default: ECDSA over SHA-256 for P-256, SHA-384 for P-384
and SHA-512 for P-521 (the signature in DER), Ed25519 and Ed448 over the bytes themselves, RSA PKCS #1 v1.5 over
SHA-256.

## Rules

- **A view of a key of the module's.** A key of the six kinds must outlive it, as a string must outlive a
  `std::string_view` of it: it is a parameter, made where it is passed, and what keeps one (a task of an
  `async_sign`, a [local_stamper](../tsp-local_stamper.md)) needs the key to outlive that too.
- **A token's key held.** Made from a [pkcs11::private_key](../pkcs11-private_key/README.md), it holds a copy of the
  handle: the key lives as long as the signing_key, whatever becomes of the handle object it was made from. A failure
  of the token (a closed session, a removed device) is the error of the function signing, with the token's code and
  message.
- **A file's key held.** Made by [pkcs12::signing_key](../pkcs12/signing_key.md), it holds the file's state: the key
  lives as long as the signing_key, and each of its uses is a use of the file's key against the file's
  [close](../pkcs12/close.md). After the close every signing function answers [errc::closed](../errc.md) for it, and
  [pkcs12::encode](../pkcs12/encode.md), which has no error to answer with, throws `std::logic_error`; a signature begun
  before the close ends with the key it began with, and [public_key_der](public_key_der.md) answers after it.
- **A copy** copies the view of a key of the module's (the key must outlive the copy too), or shares the token key's
  handle or the file's state.
- **Made implicitly** from a key of any of the six kinds or a token's key: `create_certificate(t, key)` takes the key
  itself.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](x509-signing_key.md) | a view of a key of one of the six kinds, or a key on a PKCS #11 token held |
| [kind](kind.md) | the kind of the key |
| [public_key_der](public_key_der.md) | the SubjectPublicKeyInfo of the key's public half |

## See also

- [create_certificate](../x509-create_certificate.md), [create_certificate_request](../x509-create_certificate_request.md): what it signs
- [pkcs12::signing_key](../pkcs12/signing_key.md): a file's key
- [x509](../x509.md)
