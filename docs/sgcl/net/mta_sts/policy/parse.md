[sgcl](../../../README.md) › [net](../../README.md) › [mta_sts](../README.md) › [policy](README.md)

# sgcl::net::mta_sts::policy::parse

```cpp
static expected<policy, io::error> parse(string_view text);
```

A policy of a file's text, as RFC 8461 §3.2 has it: lines ending in CRLF or LF, each a field `name: value` —
`version: STSv1`, `mode:`, `max_age:` and an `mx:` per pattern (none needed when the mode is `none`). Fields of
other names (extensions) are passed over; a field other than `mx` given twice is taken at its first. The names are
compared as written (`Mode:` is no field of the RFC's). `domain`, `id` and `fetched` are left empty.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the policy file's text |

## Return value

The policy; `net::errc::malformed_mta_sts` for a line that is no field, a version other than `STSv1`, a mode of
another word, a `max_age` that is no number of up to ten digits or is past 31557600, a pattern that is no domain,
or a required field missing.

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
    auto p = net::mta_sts::policy::parse("version: STSv1\r\nmode: testing\r\n"
                                         "mx: *.example.net\r\nmax_age: 86400\r\n");
    println("{} {}", net::mta_sts::to_string(p->mode), p->mx[0]);
    auto bad = net::mta_sts::policy::parse("version: STSv1\nmode: enforce\nmax_age: 86400\n");
    println("{}", bad.error().message());
}
```

Output:

```text
testing *.example.net
mta-sts policy no mx: malformed MTA-STS record or policy
```

## See also

- [to_string](to_string.md), [(constructor)](policy.md)
- [policy](README.md)
