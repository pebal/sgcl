[sgcl](../../README.md) › [net](../README.md) › [mta_sts](README.md)

# sgcl::net::mta_sts::options

```cpp
#include <sgcl/net/mta_sts.h>   // or <sgcl/net/smtp.h>

namespace sgcl::net::mta_sts {
    struct options {
        net::dns::options dns;
        net::http::client http;
        duration timeout = 60 * second;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::mta_sts::options` is how [lookup](lookup.md) and [cache::get](cache/get.md) find a policy: the resolver
of the record, the HTTP client of the fetch and how long the fetch may take. A delivery
([smtp::deliver](../smtp/deliver.md)) makes its own of the [smtp::options](../smtp/options.md): their resolver,
their TLS roots, their dial's wait.

## Member objects

| Member | Description |
|---|---|
| `dns` | the resolver of the TXT record ([dns::options](../dns-options.md)): its servers empty, `/etc/resolv.conf`'s |
| `http` | the [http::client](../http/client/README.md) of the fetch: its TLS roots, proxy, dial, timeouts; its redirects are never followed (§3.3) |
| `timeout` | the whole fetch; 60 seconds by default |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    net::mta_sts::options o;
    o.timeout = 10s;
    auto p = net::mta_sts::lookup("example.com", o);
    println("{}", p ? string("a policy") : p.error().message());
}
```

Sample output:

```text
mta-sts _mta-sts.example.com: no DNS record of the type asked
```

## See also

- [lookup](lookup.md), [cache::get](cache/get.md)
- [mta_sts](README.md)
