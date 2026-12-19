[sgcl](../README.md) › [net](README.md) › [dns](dns/README.md) › tsig_algorithm

# sgcl::net::dns::tsig_algorithm

```cpp
#include <sgcl/net/dns.h>   // or <sgcl/net.h>

namespace sgcl::net {
    struct dns {
        enum class tsig_algorithm : uint8_t {
            hmac_sha256,
            hmac_sha384,
            hmac_sha512,
            hmac_sha224,
            hmac_sha1
        };
    };
}
```

The MAC algorithm of a [TSIG key](dns-tsig_key/README.md) (RFC 8945 §6): HMAC-SHA256, which every implementation
has, by default; HMAC-SHA1 for servers that have nothing else. HMAC-MD5 and GSS-TSIG are not offered.

| Value | Description |
|---|---|
| `hmac_sha256` | `hmac-sha256`, the default; a generated secret of 32 bytes |
| `hmac_sha384` | `hmac-sha384`; 64 bytes generated |
| `hmac_sha512` | `hmac-sha512`; 64 bytes generated |
| `hmac_sha224` | `hmac-sha224`; 32 bytes generated |
| `hmac_sha1` | `hmac-sha1`, for old servers; 32 bytes generated |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    auto k = net::dns::tsig_key::generate("update-key.", net::dns::tsig_algorithm::hmac_sha512);
    println("{}", k.algorithm() == net::dns::tsig_algorithm::hmac_sha512);
}
```

Output:

```text
true
```

## See also

- [tsig_key](dns-tsig_key/README.md)
- [sgcl::net::dns](dns/README.md)
