[sgcl](../README.md) › [crypto](README.md) › [cose](cose.md)

# sgcl::crypto::cose::verify_sign1

```cpp
[[nodiscard]] expected<vector<byte>, error> verify_sign1(span<const byte> message,
                                                       const key& k,
                                                       span<const byte> external_aad = {});
```

The payload of the COSE_Sign1 `message` (tagged 18 or not) when its protected `alg` is `k`'s and its signature over the
Sig_structure with `external_aad` is `k`'s. A message with `crit` (label 2) is refused: it names parameters the
recipient must understand, and none beyond `alg` is processed here (RFC 9052 §3.1).

## How it works

The message is read where it lies, and the signature checked over the hash of the Sig_structure taken over the
payload where it lies (EdDSA: over the Sig_structure as one buffer, the payload copied once into it). The payload
returned is a copy.

## Parameters

| Parameter | Description |
|---|---|
| `message` | the COSE_Sign1's CBOR |
| `k` | the signer's key |
| `external_aad` | the bytes the signer covered beside the message |

## Return value

The payload, or an [error](error/README.md): [errc::malformed](errc.md) for what is no COSE_Sign1 or one whose
payload is detached or that has `crit` in its unprotected header, [errc::unsupported](errc.md) for a `crit` in its
protected header, [errc::verification](errc.md) for another algorithm or a signature that does not verify.

## Complexity

Linear in the message, and one verification.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto signer = crypto::p256::private_key::generate();
    crypto::cose::key key(signer.public_key());
    auto message = crypto::cose::sign1(string("payload").as_span(), signer);
    println("{}", string(crypto::cose::verify_sign1(message, key).value()));
    crypto::cose::key other(crypto::p256::private_key::generate().public_key());
    println("{}", crypto::cose::verify_sign1(message, other).error().message());
}
```

Output:

```text
payload
cose: the signature does not verify
```

## See also

- [sign1](cose-sign1.md): the other way
- [sgcl::crypto::cose](cose.md)
