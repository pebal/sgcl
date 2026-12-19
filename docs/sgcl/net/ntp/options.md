[sgcl](../../README.md) › [net](../README.md) › [ntp](README.md)

# sgcl::net::ntp::options

```cpp
#include <sgcl/net/ntp.h>

namespace sgcl::net::ntp {
    struct options {
        duration timeout = std::chrono::seconds(5);
        async::stop_token stop;
        bool nts = false;
        optional<tls::config> tls;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::ntp::options` is how a [query](query.md) or a [client](client/README.md) waits, and whether it asks
under Network Time Security (RFC 8915).

## Member objects

| Member | Description |
|---|---|
| `timeout` | the answer waited for at most; 5 s by default; zero: none |
| `stop` | ends the wait with `ECANCELED` |
| `nts` | NTS: a key exchange over TLS 1.3 with the server (`"host[:4460]"`) first, then the query authenticated; an answer that does not authenticate is dropped and waited past; false by default |
| `tls` | with `nts`, the key exchange's roots, client certificate and server name (empty: the host's) as a [tls::config](../tls/config.md); its ALPN and versions are NTS's (`ntske/1`, TLS 1.3) whatever it says; `nullopt` by default: the system's roots, no client certificate (a query without NTS copies no TLS config) |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/ntp.h>

using namespace sgcl;

int main() {
    net::ntp::options o;
    o.timeout = std::chrono::milliseconds(500);
    println("{}", bool(net::ntp::query("pool.ntp.org", o)));
}
```

Output:

```text
true
```

## See also

- [query](query.md)
- [client](client/README.md)
