[sgcl](../../README.md) › [crypto](../README.md) › [openpgp](../openpgp.md) › [certificate](README.md)

# sgcl::crypto::openpgp::certificate::to_bytes

```cpp
vector<byte> to_bytes() const;
```

Returns the certificate's packets, binary: the primary key, its direct key signatures, the user IDs with their
certifications, the subkeys with their bindings, as they were read or made. A certificate read from data is written
back byte for byte.

## Parameters

None.

## Return value

The packets.

## Complexity

Linear in the size of the certificate.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

const char a3[] = R"(-----BEGIN PGP PUBLIC KEY BLOCK-----

xioGY4d/4xsAAAAg+U2nu0jWCmHlZ3BqZYfQMxmZu52JGggkLq2EVD34laPCsQYf
GwoAAABCBYJjh3/jAwsJBwUVCg4IDAIWAAKbAwIeCSIhBssYbE8GCaaX5NUt+mxy
KwwfHifBilZwj2Ul7Ce62azJBScJAgcCAAAAAK0oIBA+LX0ifsDm185Ecds2v8lw
gyU2kCcUmKfvBXbAf6rhRYWzuQOwEn7E/aLwIwRaLsdry0+VcallHhSu4RN6HWaE
QsiPlR4zxP/TP7mhfVEe7XWPxtnMUMtf15OyA51YBM4qBmOHf+MZAAAAIIaTJINn
+eUBXbki+PSAld2nhJh/LVmFsS+60WyvXkQ1wpsGGBsKAAAALAWCY4d/4wKbDCIh
BssYbE8GCaaX5NUt+mxyKwwfHifBilZwj2Ul7Ce62azJAAAAAAQBIKbpGG2dWTX8
j+VjFM21J0hqWlEg+bdiojWnKfA5AQpWUWtnNwDEM0g12vYxoWM8Y81W+bHBw805
I8kWVkXU6vFOi+HWvv/ira7ofJu16NnoUkhclkUrk0mXubZvyl4GBg==
-----END PGP PUBLIC KEY BLOCK-----
)";

int main() {
    auto cert = crypto::openpgp::certificate::parse(string(a3).as_span());
    auto bytes = cert->to_bytes();
    println("{} bytes", bytes.size());
    println("{}", crypto::openpgp::certificate::parse(bytes)->fingerprint() == cert->fingerprint());
}
```

Output:

```text
424 bytes
true
```

## See also

- [to_armor](to_armor.md): the armored form
- [parse_all](parse_all.md): a keyring of such packets
- [sgcl::crypto::openpgp::certificate](README.md)
