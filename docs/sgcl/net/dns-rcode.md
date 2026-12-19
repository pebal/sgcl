[sgcl](../README.md) › [net](README.md) › [dns](dns/README.md) › rcode

# sgcl::net::dns::rcode

```cpp
#include <sgcl/net/dns.h>   // or <sgcl/net.h>

namespace sgcl::net {
    struct dns {
        enum rcode : int {
            drop = -1,
            noerror = 0,
            formerr = 1,
            servfail = 2,
            nxdomain = 3,
            notimp = 4,
            refused = 5,
            yxdomain = 6,
            yxrrset = 7,
            nxrrset = 8,
            notauth = 9,
            notzone = 10,
            badvers = 16
        };
    };
}
```

`sgcl::net::dns::rcode` is a response's code (RFC 1035 §4.1.1, RFC 2136, RFC 6891), named as dig names it: the
[answer](dns-answer.md) a [name_server](dns-name_server/README.md)'s hook gives carries one, and its
[decision](../core/decision/README.md)'s `deny` takes one as its code: `deny("blocked", net::dns::nxdomain)`. An
enumeration without a scope, in `dns`'s, so that its values are `int`s where the decision wants one. `drop` is no
code of the protocol: no response at all.

| Value | Description |
|---|---|
| `drop` | no response is sent (a policy's DROP, an abusive client) |
| `noerror` | the answer, or no data of the type asked (NODATA) |
| `formerr` | the query did not read |
| `servfail` | the server could not answer (an upstream failed, a zone without data) |
| `nxdomain` | no such name |
| `notimp` | the opcode is not done |
| `refused` | refused by policy: not authoritative and no recursion, not allowed |
| `yxdomain`, `yxrrset`, `nxrrset` | UPDATE's prerequisites (RFC 2136): a name that should not exist does, an RRset that should not exist does, one that should does not; YXDOMAIN also a DNAME's name past 255 bytes |
| `notauth`, `notzone` | not authoritative for the zone; a name outside the zone (UPDATE, transfers) |
| `badvers` | an EDNS version the server does not speak (RFC 6891; the extended rcode in the OPT record) |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dns::rcode r = net::dns::nxdomain;
    println("{} {} {}", to_string(r), int(r), to_string(net::dns::drop));
}
```

Output:

```text
NXDOMAIN 3 DROP
```

## See also

- [answer](dns-answer.md): the answer of a hook
- [to_string](to_string.md): the name
- [decision](../core/decision/README.md): a hook's verdict
