[sgcl](../../../README.md) › [net](../../README.md) › [tls_rpt](../README.md) › [record](README.md)

# sgcl::net::tls_rpt::record::to_string

```cpp
string to_string() const;
```

The record's text to publish at `_smtp._tls.<domain>`: `"v=TLSRPTv1; rua=<uri>,<uri>"`.

## Parameters

None.

## Return value

The text.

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
    println("{}", net::tls_rpt::record("v=TLSRPTv1;rua=mailto:r@example.com").to_string());
}
```

Output:

```text
v=TLSRPTv1; rua=mailto:r@example.com
```

## See also

- [parse](parse.md)
- [record](README.md)
