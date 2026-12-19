[sgcl](../../README.md) › [net](../README.md) › [tls_rpt](README.md)

# sgcl::net::tls_rpt::receive

```cpp
net::http::handler receive(function<void(const report&)> on_report);
```

The receiving side over HTTPS (RFC 8460 §5.4): an [http::handler](../http/handler/README.md) for the `https:`
destination of a domain's record. It takes a POST of `application/tlsrpt+gzip` or `application/tlsrpt+json`, calls
`on_report` with the [report](report/README.md) and answers 201; 405 for another method, 415 for another type, 400
for a body that is no report, 413 past 16 MB.

## Parameters

| Parameter | Description |
|---|---|
| `on_report` | what is done with each report, on the request's task |

## Return value

The handler.

## Complexity

Linear in each body.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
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
    net::http::server srv;
    srv.route("/tlsrpt", net::tls_rpt::receive([](const net::tls_rpt::report& got) {
        println("from {}: {}", got.organization, got.domain());
    }));
    auto req = net::http::test_request("POST", "/tlsrpt", r.to_json());
    req.set_header("Content-Type", "application/tlsrpt+json");
    net::http::response_recorder rec;
    rec.serve(srv, req);
    println("{}", rec.status());
}
```

Output:

```text
from Company-X: company-y.example
201
```

## See also

- [send](send.md), [report::parse](report/parse.md)
- [tls_rpt](README.md)
