[sgcl](../../../README.md) › [net](../../README.md) › [mta_sts](../README.md) › [policy](README.md)

# sgcl::net::mta_sts::policy::matches

```cpp
bool matches(string_view mx_host) const noexcept;
```

Whether an exchanger's name matches one of the policy's patterns (RFC 8461 §4.1): equal to a pattern, or under a
pattern `"*.example.net"` with exactly one label in place of the `*` (`mx1.example.net`, not `example.net` nor
`a.b.example.net`). Without regard to case; a final dot of either is passed over.

## Parameters

| Parameter | Description |
|---|---|
| `mx_host` | the exchanger's name, as its MX record gives it |

## Return value

`true` when a pattern names it.

## Complexity

Linear in the patterns and the names.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    net::mta_sts::policy p("version: STSv1\nmode: enforce\nmx: *.example.net\n"
                           "mx: mail.example.com\nmax_age: 60\n");
    for (auto h : {"mx1.example.net", "a.b.example.net", "example.net", "MAIL.example.com."}) {
        println("{} {}", h, p.matches(h));
    }
}
```

Output:

```text
mx1.example.net true
a.b.example.net false
example.net false
MAIL.example.com. true
```

## See also

- [policy](README.md)
