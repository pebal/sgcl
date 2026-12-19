[sgcl](../../../README.md) › [net](../../README.md) › [tls_rpt](../README.md) › [report](README.md)

# sgcl::net::tls_rpt::report::to_gzip

```cpp
vector<byte> to_gzip() const;
```

The JSON gzipped: the body of `application/tlsrpt+gzip`, what goes by HTTPS POST and as the attachment of a mail
report.

## Parameters

None.

## Return value

The gzip's bytes.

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
    vector<byte> gz = r.to_gzip();
    println("{:02x} {:02x}", int(gz[0]), int(gz[1]));
    println("{}", net::tls_rpt::report::parse(gz).value() == r);
}
```

Output:

```text
1f 8b
true
```

## See also

- [to_json](to_json.md), [send](../send.md)
- [report](README.md)
