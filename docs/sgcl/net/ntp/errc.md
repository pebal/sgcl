[sgcl](../../README.md) › [net](../README.md) › [ntp](README.md)

# sgcl::net::ntp::errc

```cpp
#include <sgcl/net/ntp.h>

namespace sgcl::net::ntp {
    enum class errc {
        kiss_of_death = 1,
        unsynchronized,
        malformed,
        nts_key_exchange,
        nts_refused
    };
}
```

The refusals of a server's answer, and the failures of NTS, in the category `"ntp"` ([category](category.md)).

| Value | Description |
|---|---|
| `kiss_of_death` | "kiss-o'-death": stratum 0 with a code, the path: DENY or RSTR (go away), RATE (ask less often) |
| `unsynchronized` | "the server is not synchronized": leap 3, or a stratum past 15 |
| `malformed` | "malformed NTP packet": not a server's answer, shorter than 48 bytes |
| `nts_key_exchange` | "the NTS key exchange failed": the server's Error or Warning record (its code in the path), a malformed answer, no AEAD or protocol in common, no cookie, ALPN `ntske/1` not agreed, a retry of a [client](client/README.md) before its interval (RFC 8915 §4.2) |
| `nts_refused` | "the server refused the NTS cookies": an NTS NAK again after a new key exchange |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/ntp.h>

using namespace sgcl;

int main() {
    error_code e = net::ntp::errc::kiss_of_death;
    println("{}", e.message());
}
```

Output:

```text
kiss-o'-death
```

## See also

- [query](query.md)
- [client](client/README.md)
- [category](category.md)
