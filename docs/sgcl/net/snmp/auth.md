[sgcl](../../README.md) › [net](../README.md) › [snmp](README.md)

# sgcl::net::snmp::auth

```cpp
#include <sgcl/net/snmp.h>

namespace sgcl::net::snmp {
    enum class auth : uint8_t { none, sha1, sha224, sha256, sha384, sha512 };
}
```

USM's authentication protocols (RFC 3414, RFC 7860): HMAC of the hash, truncated as the RFCs say. HMAC-MD5 is not
offered.

| Value | Description |
|---|---|
| `none` | noAuthNoPriv: no authentication |
| `sha1` | usmHMACSHAAuthProtocol, HMAC-SHA-1-96: 12 bytes |
| `sha224` | usmHMAC128SHA224AuthProtocol: 16 bytes |
| `sha256` | usmHMAC192SHA256AuthProtocol: 24 bytes |
| `sha384` | usmHMAC256SHA384AuthProtocol: 32 bytes |
| `sha512` | usmHMAC384SHA512AuthProtocol: 48 bytes |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/snmp.h>

using namespace sgcl;

int main() {
    net::snmp::user u = {.name = "ops", .auth = net::snmp::auth::sha512,
                         .auth_password = "authpass123"};
    println("{}", u.auth == net::snmp::auth::sha512);
}
```

Output:

```text
true
```

## See also

- [user](user.md)
- [privacy](privacy.md)
- [snmp](README.md)
