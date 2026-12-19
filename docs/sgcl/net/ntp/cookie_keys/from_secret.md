[sgcl](../../../README.md) › [net](../../README.md) › [ntp](../README.md) › [cookie_keys](README.md)

# sgcl::net::ntp::cookie_keys::from_secret

```cpp
static cookie_keys from_secret(span<const byte> secret, duration period = std::chrono::hours(1));
```

Keys derived from a secret the servers of a pool share: the key of each period is HKDF-SHA256 of the secret and the
period's number since 1970, so every server of the pool seals and opens with the same key at the same time, with no
coordination but their clocks. [rotate](rotate.md) does not change them: they are the period's. The secret is read
during the call and copied into the keys' own storage; a program holds its own as a
[crypto::secret_bytes](../../../crypto/secret_bytes/README.md), which passes as it is, or a
[crypto::secret_text](../../../crypto/secret_text/README.md), through its `as_span()`.

## Parameters

| Parameter | Description |
|---|---|
| `secret` | the pool's secret, any length but empty; 32 random bytes are enough |
| `period` | how long a key seals; a second at least, an hour by default |

## Return value

The keys.

## Complexity

Constant: the secret copied.

## Exceptions

`invalid_argument` for an empty secret or a period under a second.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/ntp.h>

using namespace sgcl;

int main() {
    crypto::secret_bytes secret = crypto::secret_text("the pool's shared secret").into_bytes();
    auto a = net::ntp::cookie_keys::from_secret(secret);
    auto b = net::ntp::cookie_keys::from_secret(secret, std::chrono::minutes(30));
    println("{}", a == b);  // separate handles, each the pool's keys
    try {
        net::ntp::cookie_keys::from_secret(crypto::secret_bytes());
    } catch (const invalid_argument& e) {
        println("{}", e.what());
    }
}
```

Output:

```text
false
sgcl::net::ntp::cookie_keys::from_secret: an empty secret
```

## See also

- [(constructor)](cookie_keys.md): random keys
- [cookie_keys](README.md)
