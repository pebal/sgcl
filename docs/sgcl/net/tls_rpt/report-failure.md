[sgcl](../../README.md) › [net](../README.md) › [tls_rpt](README.md) › [report](report/README.md)

# sgcl::net::tls_rpt::report::failure

```cpp
#include <sgcl/net/tls_rpt.h>   // or <sgcl/net/smtp.h>

namespace sgcl::net::tls_rpt {
    struct report {
        struct failure {
            string result;
            optional<ip_address> sending_mta_ip;
            string receiving_mx_hostname;
            string receiving_mx_helo;
            optional<ip_address> receiving_ip;
            uint64_t failed_session_count = 0;
            string additional_information;
            string failure_reason_code;
        };
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::tls_rpt::report::failure` is a group of failed sessions of a [policy](report-policy.md) of a report
(RFC 8460 §4.4, `failure-details`): the sessions that failed for the same reason at the same exchanger, from the
same address, counted.

## Member objects

| Member | Description |
|---|---|
| `result` | `result-type`: a [result_type](result_type.md)'s name; a name registered later kept as it came |
| `sending_mta_ip` | the sender's address; none when not given |
| `receiving_mx_hostname` | the exchanger's name as its MX record gave it |
| `receiving_mx_helo` | the name its greeting gave |
| `receiving_ip` | its address |
| `failed_session_count` | the sessions of the group |
| `additional_information` | a URI with more |
| `failure_reason_code` | the sender's own text of the reason |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    net::tls_rpt::report::failure f;
    f.result = net::tls_rpt::to_string(net::tls_rpt::result_type::starttls_not_supported);
    f.receiving_mx_hostname = "mx1.example.com";
    f.failed_session_count = 3;
    println("{} {} {}", f.result, f.receiving_mx_hostname, f.failed_session_count);
}
```

Output:

```text
starttls-not-supported mx1.example.com 3
```

## See also

- [report::policy](report-policy.md), [result_type](result_type.md)
- [report](report/README.md)
