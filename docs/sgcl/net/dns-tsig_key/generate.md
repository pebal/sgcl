[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [tsig_key](README.md)

# sgcl::net::dns::tsig_key::generate

```cpp
static tsig_key generate(const string& name, tsig_algorithm a = tsig_algorithm::hmac_sha256);
```

A new key of random bytes from the system's generator, `tsig-keygen`'s: 32 bytes, 64 for HMAC-SHA384 and
HMAC-SHA512. [to_string](to_string.md) gives the clause to put in the server's configuration.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the key's name |
| `a` | its algorithm; HMAC-SHA256 by default |

## Return value

The key.

## Complexity

Constant.

## Exceptions

`invalid_argument` for a name that is not a domain name.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dns::tsig_key a = net::dns::tsig_key::generate("update-key.");
    net::dns::tsig_key b = net::dns::tsig_key::generate("update-key.");
    println("{} {}", a.name(), a.to_string().as_string_view() != b.to_string().as_string_view());
}
```

Output:

```text
update-key. true
```

## See also

- [to_string](to_string.md)
- [tsig_key](README.md)
