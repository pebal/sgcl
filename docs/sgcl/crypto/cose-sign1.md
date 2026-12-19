[sgcl](../README.md) › [crypto](README.md) › [cose](cose.md)

# sgcl::crypto::cose::sign1

```cpp
vector<byte> sign1(span<const byte> payload, const req::declares<family::signer> auto& k,    // (1)
                   span<const byte> external_aad = {});
vector<byte> sign1(span<const byte> payload, const rsa::private_key& k,                      // (2)
                   algorithm alg, span<const byte> external_aad = {});
```

A COSE_Sign1 (RFC 9052 §4.2) of `payload`, tagged 18: `[protected, unprotected, payload, signature]`, the protected
header `{1: alg}`, no unprotected parameters, the signature over the Sig_structure `["Signature1", protected,
external_aad, payload]`.

1. By a [family::signer](family/signer.md) whose kind names its algorithm: ECDSA on P-256 (ES256), P-384 (ES384) or
   P-521 (ES512), Ed25519 or Ed448 (EdDSA), a list the function closes. A key of another kind does not compile, a
   signer of the program's own among them, and an RSA key: it names its algorithm, (2).
2. By an RSA key, RS256 or PS256 as `alg` says.

## How it works

The Sig_structure is not built for ECDSA and RSA: the signature is over its hash, taken over the few bytes of its
heads and the payload where it lies. EdDSA, which reads its message twice, gets the Sig_structure as one buffer, the
payload copied once into it. The message is written once into a vector of its exact size, the payload
copied once into its place.

## Parameters

| Parameter | Description |
|---|---|
| `payload` | the bytes signed, in the message |
| `k` | the signer's private key |
| `alg` | (2) RS256 or PS256 |
| `external_aad` | bytes the signature covers that the message does not carry |

## Return value

The message's CBOR.

## Complexity

Linear in `payload.size()`, and one signature.

## Exceptions

- (1) None.
- (2) `invalid_argument` for an algorithm other than RS256 and PS256.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

// A kind of key sign1 takes without an algorithm
template<class K>
concept signs_cose = requires(const K& k) {
    crypto::cose::sign1(span<const byte>(), k);
};

int main() {
    auto signer = crypto::ed25519::private_key::generate();
    auto message = crypto::cose::sign1(string("hello").as_span(), signer,
                                       encoding::hex::decode("0102").value());
    crypto::cose::key key(signer.public_key());
    auto aad = encoding::hex::decode("0102").value();
    println("{}", crypto::cose::verify_sign1(message, key, aad).has_value());
    // without the external aad
    println("{}", crypto::cose::verify_sign1(message, key).has_value());
    println("{} {}", signs_cose<crypto::p521::private_key>, signs_cose<crypto::mldsa65::private_key>);
}
```

Output:

```text
true
false
true false
```

## See also

- [verify_sign1](cose-verify_sign1.md): the other way
- [sgcl::crypto::cose](cose.md)
