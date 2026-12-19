[sgcl](../../../README.md) › [net](../../README.md) › [tls_rpt](../README.md) › [report](README.md)

# sgcl::net::tls_rpt::report::domain

```cpp
string domain() const;
```

The domain the report is of: its policies' `policy-domain`, the same in every one.

## Parameters

None.

## Return value

The domain; `""` when the report has no policy, or its policies name more than one domain.

## Complexity

Linear in the policies.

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
    println("{}", r.domain());
    p.domain = "other.example";
    r.policies.push_back(p);
    println("\"{}\"", r.domain());
}
```

Output:

```text
company-y.example
""
```

## See also

- [send](../send.md)
- [report](README.md)
