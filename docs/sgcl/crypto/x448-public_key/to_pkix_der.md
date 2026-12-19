[sgcl](../../README.md) › [crypto](../README.md) › [x448](../x448.md) › [public_key](README.md)

# sgcl::crypto::x448::public_key::to_pkix_der

```cpp
vector<byte> to_pkix_der() const noexcept;
```

Returns the key as a SubjectPublicKeyInfo (RFC 8410, OID 1.3.101.111), 68 bytes, byte for byte as OpenSSL writes it.
A public key is not a secret, so the DER is a managed `vector<byte>`.

## Parameters

None.

## Return value

The DER, 68 bytes.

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
    // RFC 7748 §6.2's key of Bob
    auto bob = crypto::x448::public_key::from_bytes(encoding::hex::decode(
        "3eb7a829b0cd20f5bcfc0b599b6feccf6da4627107bdb0d4f345b430"
        "27d8b972fc3e34fb4232a13ca706dcb57aec3dae07bdc1c67bf33609"));
    print("{}", encoding::pem("PUBLIC KEY", bob->to_pkix_der()).to_string());
}
```

Output:

```text
-----BEGIN PUBLIC KEY-----
MEIwBQYDK2VvAzkAPreoKbDNIPW8/AtZm2/sz22kYnEHvbDU80W0MCfYuXL8PjT7
QjKhPKcG3LV67D2uB73BxnvzNgk=
-----END PUBLIC KEY-----
```

## See also

- [from_pkix_der](from_pkix_der.md): the reverse
- [bytes](bytes.md): the 56 bytes alone
- [sgcl::crypto::x448::public_key](README.md)
