[sgcl](../../../README.md) › [net](../../README.md) › [tls_rpt](../README.md) › [record](README.md)

# sgcl::net::tls_rpt::record::parse

```cpp
static expected<record, io::error> parse(string_view text);
```

A record of a TXT record's text, as RFC 8460 §3 has it: `v=TLSRPTv1` first, then fields `name=value` separated by
`;`, among them `rua`, a list of URIs separated by commas. Fields of other names are passed over, the first `rua`
is the record's; URIs of schemes other than `mailto` and `https` are kept ([send](../send.md) passes them over).

## Parameters

| Parameter | Description |
|---|---|
| `text` | the record's text, `"v=TLSRPTv1; rua=mailto:tlsrpt@example.com"` |

## Return value

The record; `net::errc::malformed_tls_report` for a text that does not start with `v=TLSRPTv1`, has no `rua`, a
`rua` entry that is no URI, or a field that is no `name=value`.

## Complexity

Linear in the text.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    string text = "v=TLSRPTv1; rua=mailto:a@example.com, https://r.example.com/x";
    auto r = net::tls_rpt::record::parse(text);
    println("{} {}", r->rua.size(), r->rua[1]);
    println("{}", net::tls_rpt::record::parse("v=TLSRPTv1;").error().message());
}
```

Output:

```text
2 https://r.example.com/x
tls-rpt record no rua: malformed TLS-RPT record or report
```

## See also

- [to_string](to_string.md), [(constructor)](record.md)
- [record](README.md)
