[sgcl](../README.md) › [net](README.md) › [dns](dns/README.md) › [tsig_key](dns-tsig_key/README.md) › fields

# sgcl::net::dns::tsig_key::fields

```cpp
#include <sgcl/net/dns.h>   // or <sgcl/net.h>

namespace sgcl::net {
    struct dns {
        class tsig_key {
        public:
            struct fields {
                string name;
                tsig_algorithm algorithm = tsig_algorithm::hmac_sha256;
                crypto::secret_bytes secret;
            };
        };
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::dns::tsig_key::fields` is what a [tsig_key](dns-tsig_key/README.md) is made of, given to its
[constructor](dns-tsig_key/dns-tsig_key.md) by designated initializers.

## Member objects

| Member | Description |
|---|---|
| `name` | the key's name, a domain name: `"update-key."` |
| `algorithm` | its MAC ([tsig_algorithm](dns-tsig_algorithm.md)); `hmac_sha256` by default |
| `secret` | the shared secret's bytes, base64-decoded ([crypto::secret_bytes](../crypto/secret_bytes/README.md)) |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dns::tsig_key key({.name = "update-key.", .secret = crypto::secret_bytes(32)});
    println("{}", key.name());
}
```

Output:

```text
update-key.
```

## See also

- [tsig_key](dns-tsig_key/README.md)
