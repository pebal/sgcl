[sgcl](../../../README.md) › [net](../../README.md) › [ntp](../README.md)

# sgcl::net::ntp::cookie_keys

```cpp
#include <sgcl/net/ntp.h>

namespace sgcl::net::ntp {
    class cookie_keys;
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::ntp::cookie_keys` is the keys an NTS [server](../server/README.md) seals its cookies under
(AEAD_AES_SIV_CMAC_256, [crypto::aes_siv](../../../crypto/aes_siv/README.md)). A cookie carries a client's two keys,
sealed so that only the server can read them back: the server keeps no state per client (RFC 8915 §6). Servers that
take each other's cookies — a pool behind one key exchange — share the keys: copies of the handle, or keys
[from_secret](from_secret.md) on each machine.

## Rules

- A handle of one word, safe from many threads: copies share the keys. A server's `cookie_keys` is made with it (random
  keys) and shared by the server's copies.
- A key per period: the current one seals, the two before it still open, so a cookie lives through a client's polls
  for two periods after its own (RFC 8915 §6).
- Keys are made when their period starts and never written anywhere.

## How it works

A cookie is the key's id (4 bytes), a random nonce (16) and AES-SIV under the period's key of the AEAD's id and the
client's two keys: 102 bytes for AES-SIV-CMAC-256. Opening one finds the key by its id among the current period's and
the two before it — a cookie of an older key, or one that does not open, is answered with NTS NAK. Random keys
([cookie_keys()](cookie_keys.md)) are drawn from the system's generator when their period starts, a period of an
hour; [rotate](rotate.md) starts a new one at once. Keys [from_secret](from_secret.md) are HKDF-SHA256 of the secret
and the period's number since 1970, worked out by every server of the pool alike, with no coordination. Sealing a
cookie is one AES-SIV of 66 bytes; a server's answer seals one cookie per cookie the client is missing.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](cookie_keys.md) | random keys of an hour's period, or a copy that shares them |
| `operator=` | the handle of other keys |
| [from_secret](from_secret.md) | keys derived from a secret the servers of a pool share (static) |
| [rotate](rotate.md) | random keys: a new current key now |
| [operator==](operator_cmp.md) | whether two handles are the same keys |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/ntp.h>

using namespace sgcl;

int main() {
    net::ntp::cookie_keys pool = net::ntp::cookie_keys::from_secret(
        encoding::hex::decode("000102030405060708090a0b0c0d0e0f").value());
    net::ntp::server a;
    net::ntp::server b;
    a.cookie_keys = pool;  // the two servers take each other's cookies
    b.cookie_keys = pool;
    println("{}", a.cookie_keys == b.cookie_keys);
}
```

Output:

```text
true
```

## See also

- [server](../server/README.md): what seals and opens with them
- [crypto::aes_siv](../../../crypto/aes_siv/README.md): the AEAD
- [ntp](../README.md)
