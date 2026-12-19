[sgcl](../../../README.md) › [net](../../README.md) › [tls_rpt](../README.md)

# sgcl::net::tls_rpt::record

```cpp
#include <sgcl/net/tls_rpt.h>   // or <sgcl/net/smtp.h>

namespace sgcl::net::tls_rpt {
    struct record;
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::tls_rpt::record` is the TXT record a domain publishes at `_smtp._tls.<domain>` (RFC 8460 §3): where
the reports of its sessions go, `mailto:` and `https:` URIs. A plain value: [parse](parse.md) reads one,
[to_string](to_string.md) writes one to publish.

## Member objects

| Member | Description |
|---|---|
| `rua` | the destinations, in their order: `"mailto:tlsrpt@example.com"`, `"https://reports.example.com/tlsrpt"` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](record.md) | an empty record, or one of a literal's text |
| [parse](parse.md) | a record of a TXT record's text |
| [to_string](to_string.md) | the record's text |
| [operator==](operator_cmp.md) | whether two records name the same destinations |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    net::tls_rpt::record r;
    r.rua.push_back("mailto:tlsrpt@example.com");
    r.rua.push_back("https://reports.example.com/tlsrpt");
    println("{}", r.to_string());
}
```

Output:

```text
v=TLSRPTv1; rua=mailto:tlsrpt@example.com,https://reports.example.com/tlsrpt
```

## See also

- [lookup](../lookup.md), [send](../send.md)
- [tls_rpt](../README.md)
