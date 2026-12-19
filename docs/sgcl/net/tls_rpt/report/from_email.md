[sgcl](../../../README.md) › [net](../../README.md) › [tls_rpt](../README.md) › [report](README.md)

# sgcl::net::tls_rpt::report::from_email

```cpp
static expected<report, io::error> from_email(const encoding::email& m);
```

The report a message carries (RFC 8460 §5.3): its part of type `application/tlsrpt+gzip` or
`application/tlsrpt+json`, wherever it stands in the message's tree, [parsed](parse.md).

## Parameters

| Parameter | Description |
|---|---|
| `m` | the message, [encoding::email](../../../encoding/email/README.md) |

## Return value

The report; `net::errc::malformed_tls_report` for a message without such a part, or one that is no report.

## Complexity

Linear in the message.

## Exceptions

None.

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
    encoding::email m = r.to_email("tlsrpt@sender.example", "reports@company-y.example");
    auto back = net::tls_rpt::report::from_email(m);
    println("{}", *back == r);
}
```

Output:

```text
true
```

## See also

- [to_email](to_email.md)
- [report](README.md)
