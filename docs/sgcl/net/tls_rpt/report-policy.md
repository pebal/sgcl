[sgcl](../../README.md) › [net](../README.md) › [tls_rpt](README.md) › [report](report/README.md)

# sgcl::net::tls_rpt::report::policy

```cpp
#include <sgcl/net/tls_rpt.h>   // or <sgcl/net/smtp.h>

namespace sgcl::net::tls_rpt {
    struct report {
        struct policy {
            policy_type type = policy_type::no_policy_found;
            vector<string> strings;
            string domain;
            vector<string> mx_hosts;
            uint64_t successful = 0;
            uint64_t failed = 0;
            vector<failure> failures;
        };
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::tls_rpt::report::policy` is a policy of a report and its sessions (RFC 8460 §4.4, an element of
`policies`): which policy the sender applied, how many sessions succeeded under it and how many failed, and the
failures grouped.

## Member objects

| Member | Description |
|---|---|
| `type` | `policy-type`, the [policy_type](policy_type.md) |
| `strings` | `policy-string`: the policy's lines (an MTA-STS policy's file, line by line) |
| `domain` | `policy-domain` |
| `mx_hosts` | `mx-host`: an MTA-STS policy's patterns |
| `successful` | `total-successful-session-count` |
| `failed` | `total-failure-session-count` |
| `failures` | `failure-details`, the [failures](report-failure.md) grouped |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    net::tls_rpt::report::policy p;
    p.domain = "example.com";
    p.successful = 10;
    p.failed = 1;
    println("{} {} {}", net::tls_rpt::to_string(p.type), p.domain, p.successful + p.failed);
}
```

Output:

```text
no-policy-found example.com 11
```

## See also

- [report::failure](report-failure.md)
- [report](report/README.md)
