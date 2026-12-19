[sgcl](../../../README.md) › [net](../../README.md) › [tls_rpt](../README.md)

# sgcl::net::tls_rpt::report

```cpp
#include <sgcl/net/tls_rpt.h>   // or <sgcl/net/smtp.h>

namespace sgcl::net::tls_rpt {
    struct report;
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::tls_rpt::report` is a TLS report (RFC 8460 §4): who wrote it, the period, and for each policy the
sender applied to the domain's exchangers the sessions that succeeded and those that failed, grouped by what failed
where. A plain value of the JSON's fields: [parse](parse.md) reads one, [to_json](to_json.md) writes one,
[to_email](to_email.md) and [to_gzip](to_gzip.md) make the forms it travels in, [from_email](from_email.md) takes one
out of a message. A sender gets its reports from a [recorder](../recorder/README.md).

## Member types

| Type | Definition |
|---|---|
| [failure](../report-failure.md) | a group of failed sessions: the result type, the exchanger, the addresses, the count |
| [policy](../report-policy.md) | a policy and its sessions: the type, the policy's lines, the domain, the counts, the failures |

## Member objects

| Member | Description |
|---|---|
| `organization` | `organization-name`: the sender's organization |
| `start`, `end` | `date-range`: the period, written in UTC |
| `contact` | `contact-info`: an address or a URI of the sender's |
| `id` | `report-id`: unique per report |
| `policies` | the [policies](../report-policy.md) and their sessions |

## Member functions

| Function | Description |
|---|---|
| [parse](parse.md) | a report of its JSON, or of a body that may be its gzip |
| [from_email](from_email.md) | the report a message carries |
| [to_json](to_json.md) | the JSON |
| [to_gzip](to_gzip.md) | the JSON gzipped |
| [to_email](to_email.md) | the report as mail |
| [domain](domain.md) | the policies' domain |
| [operator==](operator_cmp.md) | whether two reports are the same in every member |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    net::tls_rpt::report r;
    r.organization = "Company-X";
    r.start = time::datetime::from_unix(1459468800, time::zone::utc());
    r.end = time::datetime::from_unix(1459555199, time::zone::utc());
    r.contact = "sts-reporting@company-x.example";
    r.id = "5065427c-23d3-47ca-b6e0-946ea0e8c4be";
    net::tls_rpt::report::policy p;
    p.type = net::tls_rpt::policy_type::sts;
    p.domain = "company-y.example";
    p.successful = 5326;
    r.policies.push_back(p);
    println("{} {} {}", r.domain(), r.policies.size(), r.policies[0].successful);
}
```

Output:

```text
company-y.example 1 5326
```

## See also

- [recorder](../recorder/README.md), [send](../send.md), [receive](../receive.md)
- [tls_rpt](../README.md)
