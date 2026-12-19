[sgcl](../../../README.md) › [net](../../README.md) › [mta_sts](../README.md) › [record](README.md)

# sgcl::net::mta_sts::record::parse

```cpp
static expected<record, io::error> parse(string_view text);
```

A record of a TXT record's text, as RFC 8461 §3.1 has it: `v=STSv1` first, then fields `name=value` separated by
`;` and spaces, among them `id`; fields of other names (extensions) are passed over, the first `id` is the record's.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the record's text, `"v=STSv1; id=20160831085700Z;"` |

## Return value

The record; `net::errc::malformed_mta_sts` for a text that does not start with `v=STSv1`, has no `id`, an `id` of
other characters than letters and digits or of more than 32, or a field that is no `name=value`.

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
    auto r = net::mta_sts::record::parse("v=STSv1; id=20160831085700Z; ext=1");
    println("{}", r->id);
    println("{}", net::mta_sts::record::parse("v=STSv1; id=a-b").error().message());
}
```

Output:

```text
20160831085700Z
mta-sts record an id of other characters than letters and digits: malformed MTA-STS record or policy
```

## See also

- [to_string](to_string.md), [(constructor)](record.md)
- [record](README.md)
