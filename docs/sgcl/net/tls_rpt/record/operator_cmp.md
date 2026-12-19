[sgcl](../../../README.md) › [net](../../README.md) › [tls_rpt](../README.md) › [record](README.md)

# sgcl::net::tls_rpt::record::operator==

```cpp
friend bool operator==(const record&, const record&) noexcept = default;
```

Whether two records name the same destinations in the same order.

## Parameters

None.

## Return value

`true` when the destinations are equal.

## Complexity

Linear in the destinations.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    net::tls_rpt::record a("v=TLSRPTv1; rua=mailto:r@example.com");
    net::tls_rpt::record b("v=TLSRPTv1;rua=mailto:r@example.com;x=1");
    println("{}", a == b);
}
```

Output:

```text
true
```

## See also

- [record](README.md)
