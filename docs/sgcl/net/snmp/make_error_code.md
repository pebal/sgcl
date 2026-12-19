[sgcl](../../README.md) › [net](../README.md) › [snmp](README.md)

# sgcl::net::snmp::make_error_code

```cpp
error_code make_error_code(errc e) noexcept;
```

`e` as an `error_code` of the [category](category.md) `"snmp"`; it is what makes an `errc` convert to an
`error_code` and compare with one.

## Parameters

| Parameter | Description |
|---|---|
| `e` | the code |

## Return value

The `error_code`.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/snmp.h>

using namespace sgcl;

int main() {
    error_code e = net::snmp::make_error_code(net::snmp::errc::weak_password);
    println("{} {}", e.value(), e == net::snmp::errc::weak_password);
}
```

Output:

```text
110 true
```

## See also

- [errc](errc.md)
- [snmp](README.md)
