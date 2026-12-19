[sgcl](../../README.md) › [crypto](../README.md) › [ed448](../ed448.md) › [public_key](README.md)

# sgcl::crypto::ed448::public_key::to_pkix_der

```cpp
vector<byte> to_pkix_der() const noexcept;
```

Returns the key as a SubjectPublicKeyInfo (RFC 8410, OID 1.3.101.113), 69 bytes, byte for byte as OpenSSL writes it:
what a certificate or a file of public keys holds. A public key is not a secret, so the DER is a managed
`vector<byte>`.

## Parameters

None.

## Return value

The DER, 69 bytes.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // RFC 8032 §7.4's "Blank" key
    auto key = crypto::ed448::private_key::from_seed(encoding::hex::decode(
        "6c82a562cb808d10d632be89c8513ebf6c929f34ddfa8c9f63c9960ef6"
        "e348a3528c8a3fcc2f044e39a3fc5b94492f8f032e7549a20098f95b"));
    auto der = key->public_key().to_pkix_der();
    println("{}", encoding::hex::encode(der.as_slice().subslice(0, 12)));
    print("{}", encoding::pem("PUBLIC KEY", der).to_string());
}
```

Output:

```text
3043300506032b6571033a00
-----BEGIN PUBLIC KEY-----
MEMwBQYDK2VxAzoAX9dEm1m0Yf0s54fsYWrUah2hNCSFpw4fig6nXYDpZ3jt8SR2
m0bHBhvWeD3x5Q9s0foavq/oJWGA
-----END PUBLIC KEY-----
```

## See also

- [from_pkix_der](from_pkix_der.md): the reverse
- [bytes](bytes.md): the 57 bytes alone
- [sgcl::crypto::ed448::public_key](README.md)
