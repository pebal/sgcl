[sgcl](../README.md) › [crypto](README.md)

# sgcl::crypto::cose

```cpp
#include <sgcl/crypto/cose.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::cose {
    enum class algorithm : int32_t;
    class key;

    vector<byte> sign1(span<const byte> payload, const req::declares<family::signer> auto& k,
                       span<const byte> external_aad = {});
    vector<byte> sign1(span<const byte> payload, const rsa::private_key& k, algorithm alg,
                       span<const byte> external_aad = {});
    expected<vector<byte>, error> verify_sign1(span<const byte> message, const key& k,
                                               span<const byte> external_aad = {});
}
```

`sgcl::crypto::cose` is COSE (RFC 9052, RFC 9053), CBOR Object Signing and Encryption: the keys and signatures of
CBOR as [jose](jose.md)'s are JSON's. A [key](cose-key/README.md) is a COSE_Key holding one of the module's public keys —
EC2 on P-256, P-384 and P-521 (ES256, ES384, ES512), OKP Ed25519 and Ed448 (EdDSA), RSA (RS256, PS256) — what a WebAuthn
credential's public key is ([webauthn](webauthn.md)); [sign1](cose-sign1.md) and [verify_sign1](cose-verify_sign1.md)
are COSE_Sign1, the signed message of CWT, of the ISO mobile driving licence and of the EUDI wallets.

**The implementation has not been through an independent cryptographic audit.**

## Rules

- **Signatures in COSE's form**: ECDSA as r ‖ s (RFC 9053 §2.1), Ed25519's 64 bytes, Ed448's 114, RSA PKCS #1 v1.5 (RS256) or
  PSS with a salt of 32 bytes (PS256). WebAuthn's assertions are ECDSA in DER: [key::verify_der](cose-key/verify_der.md).
- **A key signs with one algorithm**: an EC2 key its curve's ESxxx, an RSA key the one it was given (RS256 when
  none was); a message of another algorithm does not verify.
- **The payload is in the message**: a COSE_Sign1 with a detached payload is refused.
- **No crit**: a message whose protected header has `crit` (label 2), the parameters a recipient must understand, is
  refused with [errc::unsupported](errc.md) (RFC 9052 §3.1): none beyond `alg` is processed here, and a parameter that
  must be understood is never ignored. In the unprotected header, where it must not stand, it is
  [errc::malformed](errc.md).

## Member types

| Type | Definition |
|---|---|
| [cose::algorithm](cose-algorithm.md) | the algorithms, by their COSE numbers |
| [cose::key](cose-key/README.md) | a COSE_Key with a public key of the module |

## Non-member functions

| Function | Description |
|---|---|
| [cose::sign1](cose-sign1.md) | a COSE_Sign1 of a payload |
| [cose::verify_sign1](cose-verify_sign1.md) | the payload of a COSE_Sign1 whose signature is a key's |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto signer = crypto::p256::private_key::generate();
    crypto::cose::key key(signer.public_key());
    auto message = crypto::cose::sign1(string("a claim").as_span(), signer);
    auto payload = crypto::cose::verify_sign1(message, key);
    println("{}", string(payload.value()));
    message[message.size() - 1] ^= byte(1);
    println("{}", crypto::cose::verify_sign1(message, key).error().message());
}
```

Output:

```text
a claim
cose: the signature does not verify
```

## See also

- [jose](jose.md): the same for JSON
- [webauthn](webauthn.md): passkeys, whose keys are COSE_Keys
- [encoding::cbor](../encoding/cbor/README.md): the encoding
- [The module](README.md)
