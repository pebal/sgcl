[sgcl](../../../README.md) › [net](../../README.md) › [tls_rpt](../README.md) › [recorder](README.md)

# sgcl::net::tls_rpt::recorder::recorder

```cpp
recorder();                                      // (1)
explicit recorder(const options& o);             // (2)
recorder(const recorder&) noexcept = default;    // (3), implicitly declared
```

1. An empty recorder; its period starts now, and it keeps what the default [options](../recorder-options.md) allow:
   32768 policies and failures, 16 MiB of what they hold.
2. The same, keeping at most `o.max_entries` policies and failures a period and `o.max_bytes` of what they hold;
   zero in either is no bound of its kind.
3. A handle of the same recorder, equal to it.

## Parameters

| Parameter | Description |
|---|---|
| `o` | the bound of what a period keeps |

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
    net::tls_rpt::recorder a;
    net::tls_rpt::recorder b = a;
    println("{} {}", a.size(), a == b);
    net::tls_rpt::recorder small({.max_entries = 1});
    net::tls_rpt::session s;
    s.domain = "a.example";
    small.add(s);
    s.domain = "b.example";
    small.add(s);
    println("{} {}", small.size(), small.dropped());
}
```

Output:

```text
0 true
2 1
```

## See also

- [recorder](README.md)
