[sgcl](../../README.md) › [crypto](../README.md) › [cose](../cose.md)

# sgcl::crypto::cose::key

```cpp
#include <sgcl/crypto/cose.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::cose {
    class key {
    public:
        using families = sgcl::families<family::verifier>;
    };
}
```

`sgcl::crypto::cose::key` is a COSE_Key (RFC 9052 §7) holding a public key of the module: EC2 on P-256, P-384 and
P-521, OKP Ed25519 and Ed448, RSA. It is read from its CBOR ([parse](parse.md)) — a WebAuthn credential's public key is one — and
written to it ([to_bytes](to_bytes.md)), what a relying party stores; it [verifies](verify.md) signatures in COSE's form
and in DER ([verify_der](verify_der.md)). A value: copied, compared, nothing for the collector.

**The implementation has not been through an independent cryptographic audit.**

## Member functions

| Function | Description |
|---|---|
| [(constructor)](cose-key.md) | a COSE key of one of the module's keys |
| [parse](parse.md) | a key of a COSE_Key's CBOR bytes (static) |
| [from_cbor](from_cbor.md) | a key of a COSE_Key's CBOR item (static) |
| [alg](alg.md) | the algorithm it signs with |
| [to_bytes](to_bytes.md) | its COSE_Key's CBOR |
| [to_cbor](to_cbor.md) | its COSE_Key as a CBOR item |
| [verify](verify.md) | checks a signature in COSE's form |
| [verify_der](verify_der.md) | checks an ECDSA signature in DER |
| [p256, rsa, ed25519, ed448](p256.md) | the key as the module's type, when it is that one |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | whether two keys are the same |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto signer = crypto::p256::private_key::generate();
    crypto::cose::key key(signer.public_key());
    vector<byte> stored = key.to_bytes();  // what a relying party keeps
    auto back = crypto::cose::key::parse(stored);
    println("{} {}", back.value() == key, int32_t(back->alg()));
}
```

Output:

```text
true -7
```

## See also

- [cose::sign1](../cose-sign1.md): a message signed
- [webauthn::credential](../webauthn-credential.md): a credential's key
- [family::verifier](../family/verifier.md): the keys that verify, and a function over any of them
- [sgcl::crypto::cose](../cose.md)
