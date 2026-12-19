[sgcl](../../../README.md) › [net](../../README.md) › [ntp](../README.md) › [client](README.md)

# sgcl::net::ntp::client::operator==

```cpp
friend bool operator==(const client& a, const client& b) noexcept;
```

Whether `a` and `b` are the same client: copies of one handle, sharing its keys and cookies. `!=` is its negation.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the handles |

## Return value

`true` for the same client.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/ntp.h>

using namespace sgcl;

int main() {
    net::ntp::client a("time.example");
    net::ntp::client b = a;
    println("{} {}", a == b, a == net::ntp::client("time.example"));
}
```

Output:

```text
true false
```

## See also

- [operator bool](operator_bool.md)
- [client](README.md)
