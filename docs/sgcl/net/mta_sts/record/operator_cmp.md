[sgcl](../../../README.md) › [net](../../README.md) › [mta_sts](../README.md) › [record](README.md)

# sgcl::net::mta_sts::record::operator==

```cpp
friend bool operator==(const record&, const record&) noexcept = default;
```

Whether two records name the same id. Two texts that differ only in spacing or in extension fields parse to equal
records.

## Parameters

None.

## Return value

`true` when the ids are equal.

## Complexity

Linear in the ids.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    net::mta_sts::record a("v=STSv1; id=x1");
    net::mta_sts::record b("v=STSv1;id=x1;ext=y");
    println("{}", a == b);
}
```

Output:

```text
true
```

## See also

- [record](README.md)
