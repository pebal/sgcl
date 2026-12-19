[sgcl](../../../README.md) › [net](../../README.md) › [tls_rpt](../README.md) › [recorder](README.md)

# sgcl::net::tls_rpt::recorder::size

```cpp
size_t size() const noexcept;
```

The sessions counted in this period, those [dropped](dropped.md) past `max_entries` or `max_bytes` among them.

## Parameters

None.

## Return value

The count.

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
    net::tls_rpt::recorder rec;
    rec.add(net::tls_rpt::session());
    println("{}", rec.size());
}
```

Output:

```text
1
```

## See also

- [take](take.md)
- [recorder](README.md)
