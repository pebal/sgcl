[sgcl](../../../README.md) › [net](../../README.md) › [tls_rpt](../README.md) › [recorder](README.md)

# sgcl::net::tls_rpt::operator== (sgcl::net::tls_rpt::recorder)

```cpp
friend bool operator==(const recorder& a, const recorder& b) noexcept;
```

Whether two handles are the same recorder.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the handles |

## Return value

`true` for the same recorder.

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
    println("{} {}", a == b, a == net::tls_rpt::recorder());
}
```

Output:

```text
true false
```

## See also

- [recorder](README.md)
