[sgcl](../../../README.md) › [net](../../README.md) › [tls_rpt](../README.md) › [recorder](README.md)

# sgcl::net::tls_rpt::recorder::clear

```cpp
void clear() const noexcept;
```

The counts dropped, [dropped](dropped.md)'s too; the period goes on from where it began.

## Parameters

None.

## Return value

None.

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
    rec.add(net::tls_rpt::session());
    rec.clear();
    println("{} {}", rec.size(), rec.take("Example Sender", "tlsrpt@sender.example").size());
}
```

Output:

```text
0 0
```

## See also

- [take](take.md)
- [recorder](README.md)
