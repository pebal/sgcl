[sgcl](../../../README.md) › [net](../../README.md) › [tls_rpt](../README.md) › [recorder](README.md)

# sgcl::net::tls_rpt::recorder::dropped

```cpp
uint64_t dropped() const noexcept;
```

The sessions of this period that [add](add.md) dropped past either bound of the options, `max_entries` or
`max_bytes`, one count for both: a session of a policy not kept yet, and the details of a failure not kept yet. A report [taken](take.md) from this period lacks those sessions'
policies, or their failures' details; a dropped failure's session still counts in its policy's `failed`.
[take](take.md) and [clear](clear.md) set it back to 0.

## Parameters

None.

## Return value

The count; 0 while every entry of the period was kept.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    net::tls_rpt::recorder rec({.max_entries = 2});
    net::tls_rpt::session s;
    for (int i : range(5)) {
        s.domain = string::concat("d", to_string(i), ".example");
        rec.add(s);
    }
    println("{} {}", rec.size(), rec.dropped());
    auto reports = rec.take("Example Sender", "tlsrpt@sender.example");
    println("{} {}", reports.size(), rec.dropped());
}
```

Output:

```text
5 3
2 0
```

## See also

- [options](../recorder-options.md)
- [recorder](README.md)
