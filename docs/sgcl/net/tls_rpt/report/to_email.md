[sgcl](../../../README.md) › [net](../../README.md) › [tls_rpt](../README.md) › [report](README.md)

# sgcl::net::tls_rpt::report::to_email

```cpp
encoding::email to_email(string_view from, string_view to) const;
```

The report as mail (RFC 8460 §5.3): From and To as given; the Subject
`Report Domain: <domain> Submitter: <organization> Report-ID: <<id>>`; the fields `TLS-Report-Domain` and `TLS-Report-Submitter`; a body
`multipart/report; report-type="tlsrpt"` of a line of text and the [gzip](to_gzip.md) as an attachment
`<sender>!<domain>!<start>!<end>!<id>.json.gz` — the sender the domain of `from`, the times in seconds since the
epoch, of the id only its letters, digits, `-`, `_` and `.`. The mail must go DKIM-signed by the sender's domain
([smtp::options](../../smtp/options.md)' `dkim`; [send](../send.md) does it). The addresses are each a
[string_view](../../../core/aliases.md), which every text converts to, read during the call: the message keeps the
addresses it parses of them.

## Parameters

| Parameter | Description |
|---|---|
| `from` | the sender's address |
| `to` | the destination, a `mailto:` of the domain's record without its scheme |

## Return value

The message, [encoding::email](../../../encoding/email/README.md).

## Complexity

Linear in the report.

## Exceptions

What [encoding::email::set_from](../../../encoding/email/set_from.md) and `add_to` throw for a text that is no address.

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
    println("{}", m.subject());
    println("{}", m.header("TLS-Report-Domain"));
    println("{}", m.attachments()[0].filename());
}
```

Output:

```text
Report Domain: company-y.example Submitter: Company-X Report-ID: <5065427c-23d3-47ca-b6e0-946ea0e8c4be>
company-y.example
sender.example!company-y.example!1459468800!1459555199!5065427c-23d3-47ca-b6e0-946ea0e8c4be.json.gz
```

## See also

- [from_email](from_email.md), [send](../send.md)
- [report](README.md)
