[sgcl](../../../README.md) › [net](../../README.md) › [tls_rpt](../README.md)

# sgcl::net::tls_rpt::session

```cpp
#include <sgcl/net/tls_rpt.h>   // or <sgcl/net/smtp.h>

namespace sgcl::net::tls_rpt {
    struct session {
        string domain;
        policy_type type = policy_type::no_policy_found;
        vector<string> policy_strings;
        vector<string> mx_hosts;
        optional<result_type> failure;
        string receiving_mx_hostname;
        string receiving_mx_helo;
        optional<ip_address> sending_mta_ip;
        optional<ip_address> receiving_ip;
        string failure_reason_code;
        string additional_information;
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::tls_rpt::session` is one TLS session a sender made, or tried, with an exchanger of a domain, as a
[recorder](../recorder/README.md) counts it: under which policy, whether TLS was made as the policy asks, and when it
was not, why and where. [smtp::deliver](../../smtp/deliver.md) records its own; a program with its own transport
fills one per session.

## Member objects

| Member | Description |
|---|---|
| `domain` | the policy domain: the recipients' |
| `type` | the [policy_type](../policy_type.md) applied |
| `policy_strings` | the policy's lines |
| `mx_hosts` | an MTA-STS policy's patterns |
| `failure` | why TLS was not made as the policy asks; none: it was |
| `receiving_mx_hostname` | the exchanger's name |
| `receiving_mx_helo` | the name its greeting gave |
| `sending_mta_ip`, `receiving_ip` | the two ends' addresses |
| `failure_reason_code` | the sender's text of the reason |
| `additional_information` | a URI with more |

## Member functions

| Function | Description |
|---|---|
| [of](of.md) | a session under an MTA-STS policy |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    net::tls_rpt::session s;
    s.domain = "example.com";
    s.receiving_mx_hostname = "mx1.example.com";
    s.failure = net::tls_rpt::result_type::starttls_not_supported;
    net::tls_rpt::recorder rec;
    rec.add(s);
    println("{}", rec.size());
}
```

Output:

```text
1
```

## See also

- [recorder](../recorder/README.md)
- [tls_rpt](../README.md)
