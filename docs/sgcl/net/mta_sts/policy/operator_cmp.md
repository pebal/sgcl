[sgcl](../../../README.md) › [net](../../README.md) › [mta_sts](../README.md) › [policy](README.md)

# sgcl::net::mta_sts::policy::operator==

```cpp
friend bool operator==(const policy&, const policy&) noexcept = default;
```

Whether two policies are the same in every member: the mode, the patterns in their order, the lifetime, and what a
lookup filled (the domain, the id, the time it was fetched).

## Parameters

None.

## Return value

`true` when every member is equal.

## Complexity

Linear in the policies.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    net::mta_sts::policy a("version: STSv1\nmode: enforce\nmx: mx.example.com\nmax_age: 60\n");
    net::mta_sts::policy b(a.to_string());
    println("{}", a == b);
}
```

Output:

```text
true
```

## See also

- [policy](README.md)
