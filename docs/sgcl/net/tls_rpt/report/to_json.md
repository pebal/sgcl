[sgcl](../../../README.md) › [net](../../README.md) › [tls_rpt](../README.md) › [report](README.md)

# sgcl::net::tls_rpt::report::to_json

```cpp
string to_json() const;
```

The report's JSON on one line, its members in the order of RFC 8460 §4.4: `organization-name`, `date-range`,
`contact-info`, `report-id`, `policies`; a policy's `policy-string` and `mx-host` left out when empty, its
`failure-details` when it has none; a failure's members that are empty left out.

## Parameters

None.

## Return value

The JSON.

## Complexity

Linear in the report.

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
    string j = r.to_json();
    println("{}", j.size());
    println("{}", net::tls_rpt::report::parse(j).value() == r);
}
```

Output:

```text
390
true
```

## See also

- [parse](parse.md), [to_gzip](to_gzip.md)
- [report](README.md)
