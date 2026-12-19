[sgcl](../../../README.md) › [net](../../README.md) › [mta_sts](../README.md) › [record](README.md)

# sgcl::net::mta_sts::record::to_string

```cpp
string to_string() const;
```

The record's text to publish at `_mta-sts.<domain>`: `"v=STSv1; id=<id>;"`.

## Parameters

None.

## Return value

The text.

## Complexity

Linear in the id.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    println("{}", net::mta_sts::record("v=STSv1;id=x1").to_string());
}
```

Output:

```text
v=STSv1; id=x1;
```

## See also

- [parse](parse.md)
- [record](README.md)
