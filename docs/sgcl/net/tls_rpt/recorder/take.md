[sgcl](../../../README.md) › [net](../../README.md) › [tls_rpt](../README.md) › [recorder](README.md)

# sgcl::net::tls_rpt::recorder::take

```cpp
vector<report> take(const string& organization, const string& contact) const;
```

A [report](../report/README.md) per policy domain of what was counted since the period began (or since the last take),
from the period's start to now, in the order the domains were first counted; the counts emptied and a new period begun,
[size](size.md) and [dropped](dropped.md) back at 0. A report of a period whose `dropped()` was not 0 lacks the dropped
sessions' policies, or their failures' details. Each report's id is `<start>.<16 hex digits>@<organization>`, the start
in seconds since the epoch and the digits random.

## Parameters

| Parameter | Description |
|---|---|
| `organization` | `organization-name` of the reports |
| `contact` | `contact-info` of the reports |

## Return value

The reports; empty when nothing was counted.

## Complexity

Linear in what was counted.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    net::tls_rpt::recorder rec;
    net::tls_rpt::session s;
    s.domain = "example.com";
    rec.add(s);
    s.domain = "example.org";
    rec.add(s);
    for (auto& r : rec.take("Example Sender", "tlsrpt@sender.example")) {
        println("{} {}", r.domain(), r.id);
    }
    println("{}", rec.take("Example Sender", "tlsrpt@sender.example").size());
}
```

Sample output:

```text
example.com 1791270000.9f3a2c4d1b7e8a60@Example Sender
example.org 1791270000.04c1e9b2a7d35f18@Example Sender
0
```

## See also

- [add](add.md), [send](../send.md)
- [recorder](README.md)
