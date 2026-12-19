[sgcl](../../../README.md) › [net](../../README.md) › [mta_sts](../README.md) › [policy](README.md)

# sgcl::net::mta_sts::policy::expired

```cpp
bool expired(const time::datetime& at = time::now()) const noexcept;
```

Whether the policy's `max_age` has passed since it was `fetched`, at the time given. A policy never fetched (parsed,
or made by the program) never expires.

## Parameters

| Parameter | Description |
|---|---|
| `at` | the time compared; now by default |

## Return value

`true` when `fetched + max_age` is before `at`.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    net::mta_sts::policy p("version: STSv1\nmode: enforce\nmx: mx.example.com\nmax_age: 86400\n");
    println("{}", p.expired());
    p.fetched = time::datetime::from_unix(1000000000, time::zone::utc());
    println("{}", p.expired(time::datetime::from_unix(1000000000 + 86401, time::zone::utc())));
}
```

Output:

```text
false
true
```

## See also

- [cache](../cache/README.md)
- [policy](README.md)
