[sgcl](../../README.md) › [net](../README.md) › [tls_rpt](README.md)

# sgcl::net::tls_rpt::policy_type

```cpp
#include <sgcl/net/tls_rpt.h>   // or <sgcl/net/smtp.h>

namespace sgcl::net::tls_rpt {
    enum class policy_type : uint8_t { sts, tlsa, no_policy_found };
}
```

The kind of policy a session was made under (RFC 8460 §4.4); [to_string](to_string.md) writes it as a report does.

| Value | Description |
|---|---|
| `sts` | an [MTA-STS policy](../mta_sts/policy/README.md) (RFC 8461) |
| `tlsa` | DANE's TLSA records (RFC 7672) |
| `no_policy_found` | none: STARTTLS taken when offered |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    net::tls_rpt::session s;
    println("{}", net::tls_rpt::to_string(s.type));
}
```

Output:

```text
no-policy-found
```

## See also

- [session](session/README.md), [report::policy](report-policy.md)
- [tls_rpt](README.md)
