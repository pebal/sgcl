[sgcl](../../../README.md) › [net](../../README.md) › [tls_rpt](../README.md) › [report](README.md)

# sgcl::net::tls_rpt::report::parse

```cpp
static expected<report, io::error> parse(string_view json_text);    // (1)
static expected<report, io::error> parse(span<const byte> body);    // (2)
```

1. A report of its JSON (RFC 8460 §4.4): an object with `organization-name`, `date-range` (two RFC 3339 times),
   `contact-info`, `report-id` and `policies`, each policy with its `policy-type`, `policy-domain` and `summary`, its
   `failure-details` when there are failures. Members the RFC does not name are passed over; a failure's members
   that are missing are left empty. The JSON is given as a [string_view](../../../core/aliases.md), which every text
   converts to: a string or a piece of one, a `std::string`, a literal, a `char*` or a character array read to its
   NUL, as std reads one into a view. It is read where it lies and not kept: the report's fields hold copies of what
   they name.
2. A body as it came by HTTPS or in a message: the JSON, or its gzip (what starts with the bytes `1F 8B`,
   `application/tlsrpt+gzip`), at most 16 MB once decompressed. The bytes are given as a
   [span](../../../core/aliases.md) and read where they lie, a `vector<byte>`, a slice or an array on the stack alike;
   a gzip is decompressed into a buffer of the call's own. A gzip is given as bytes: a text goes to (1) and is read
   as JSON.

## Parameters

| Parameter | Description |
|---|---|
| `json_text` | the report's JSON |
| `body` | the JSON or its gzip, as bytes |

## Return value

The report; `net::errc::malformed_tls_report` for a text that is not a JSON object, one without a required
member, a time that is not RFC 3339, a policy type of another name, a gzip that does not decompress.

## Complexity

Linear in the JSON; for a gzip, in the JSON it decompresses to.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    string json = R"({
      "organization-name": "Company-X",
      "date-range": {"start-datetime": "2016-04-01T00:00:00Z",
                     "end-datetime": "2016-04-01T23:59:59Z"},
      "contact-info": "sts-reporting@company-x.example",
      "report-id": "5065427c-23d3-47ca-b6e0-946ea0e8c4be",
      "policies": [{
        "policy": {"policy-type": "sts", "policy-domain": "company-y.example",
                   "policy-string": ["version: STSv1", "mode: testing",
                                     "mx: *.mail.company-y.example", "max_age: 86400"],
                   "mx-host": ["*.mail.company-y.example"]},
        "summary": {"total-successful-session-count": 5326, "total-failure-session-count": 303},
        "failure-details": [{"result-type": "certificate-expired",
                             "sending-mta-ip": "2001:db8:abcd:0012::1",
                             "receiving-mx-hostname": "mx1.mail.company-y.example",
                             "failed-session-count": 100}]
      }]
    })";
    auto r = net::tls_rpt::report::parse(json);
    println("{} {} {}", r->organization, r->start.to_string(), r->policies[0].failed);
    auto& f = r->policies[0].failures[0];
    println("{} {} {}", f.result, f.sending_mta_ip->to_string(), f.failed_session_count);
}
```

Output:

```text
Company-X 2016-04-01T00:00:00Z 303
certificate-expired 2001:db8:abcd:12::1 100
```

## See also

- [to_json](to_json.md), [from_email](from_email.md)
- [report](README.md)
