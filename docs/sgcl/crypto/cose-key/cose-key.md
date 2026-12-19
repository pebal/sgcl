[sgcl](../../README.md) › [crypto](../README.md) › [cose](../cose.md) › [key](README.md)

# sgcl::crypto::cose::key::key

```cpp
template<class K>
explicit key(const K& k);                                 // (1)
explicit key(const rsa::public_key& k, algorithm alg);    // (2)
```

1. A key of a public key of the module, a [family::verifier](../family/verifier.md) of a kind COSE signs with, its
   algorithm the kind's: an EC2 key on P-256 (ES256), P-384 (ES384) or P-521 (ES512), an OKP key of Ed25519 or Ed448
   (EdDSA), an RSA key (RS256). It takes part only when `K` is one of these six kinds, which it asks before the
   family: a key of another kind, ML-DSA, SLH-DSA or a verifier of the program's own among them, does not compile.
2. An RSA key that signs with `alg`, RS256 or PS256. There is no default: an RSA key without an algorithm is (1),
   RS256.

## Parameters

| Parameter | Description |
|---|---|
| `k` | the public key |
| `alg` | (2) RS256 or PS256 |

## Complexity

Constant.

## Exceptions

- (1) None.
- (2) `invalid_argument` for an algorithm other than RS256 and PS256.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

#include <concepts>

using namespace sgcl;

int main() {
    crypto::cose::key key(crypto::p384::private_key::generate().public_key());
    println("{}", key.alg() == crypto::cose::algorithm::es384);

    auto rsa = crypto::rsa::private_key::from_pem(crypto::read_secret("tests/net/tls_testdata/rsa.key"));
    crypto::cose::key rs(rsa->public_key());
    crypto::cose::key ps(rsa->public_key(), crypto::cose::algorithm::ps256);
    println("{} {}", rs.alg() == crypto::cose::algorithm::rs256, ps.alg() == crypto::cose::algorithm::ps256);
    println("{}", std::constructible_from<crypto::cose::key, crypto::mldsa65::public_key>);
}
```

Output:

```text
true
true true
false
```

## See also

- [parse](parse.md): a key of its CBOR
- [sgcl::crypto::cose::key](README.md)
