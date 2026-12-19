[sgcl](../../README.md) › [net](../README.md) › [snmp](README.md)

# sgcl::net::snmp::privacy

```cpp
#include <sgcl/net/snmp.h>

namespace sgcl::net::snmp {
    enum class privacy : uint8_t { none, aes128, aes192, aes256, aes192_cisco, aes256_cisco };
}
```

USM's privacy protocols: AES in CFB-128 mode (RFC 3826) under a key of 128 bits, and the 192- and 256-bit forms
whose keys are extended as draft-blumenthal-aes-usm says (net-snmp's "AES-192", "AES-256") or as
draft-reeder-snmpv3-usm-3desede says (Cisco's, net-snmp's "AES-256-C"). Privacy needs authentication. DES is not
offered.

| Value | Description |
|---|---|
| `none` | no privacy |
| `aes128` | usmAesCfb128Protocol (RFC 3826) |
| `aes192` | AES-192, the key extended by Blumenthal's rule |
| `aes256` | AES-256, the key extended by Blumenthal's rule |
| `aes192_cisco` | AES-192, the key extended by Reeder's rule (a megabyte more of hashing per engine) |
| `aes256_cisco` | AES-256, the key extended by Reeder's rule |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/snmp.h>

using namespace sgcl;

int main() {
    net::snmp::user u;
    println("{}", u.privacy == net::snmp::privacy::none);
}
```

Output:

```text
true
```

## See also

- [user](user.md)
- [auth](auth.md)
- [snmp](README.md)
